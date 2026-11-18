#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
batch_heroes.py —— 轮换批量跑对局（方案书第 4/5 章 / P-11）

目的
────
把武将全集**打乱后按批**上场跑对局，把每局的事件日志汇总成交给 judge.py 判定。
客户端只负责"忠实记录"，**判定一律在本脚本之外**（judge.py），符合
"客户端不承载测试策略"的原则（方案书 5.1）。

为什么必须轮换 + 打乱
────────────────────
单局只能上 3~8 人，27 个武将不可能全部同时登场；且武将之间存在交互
（配合/克制），固定顺序会系统性遗漏某些组合。每轮重新 shuffle 可让
覆盖随时间均匀化。

★为什么必须多进程（源码核实，不是猜测）
──────────────────────────────────────
框架 src/room/room_engine.cpp:610：

    if (!room->is_full() || !room->all_ready()) {
        return err_code::NotReadyToStart;
    }

即 **"满员且全员就绪"** 才允许 startGame。单个无头客户端永远只有 1 个玩家，
`--expect-players 8` 的普通场**永远等不到开局**，会一直挂到 --room-timeout
然后退出码非 0，被误计为"崩溃"。
框架亦**无 AI 补位能力**（全仓 grep addAIPlayer/addBot/fillAI/autoStart 零命中）。

故：普通场每个座位必须起一个真实进程（1 host + N-1 guest），由 host 统一
下发 --hero 指定全部座位武将、下发 --server-seed、记录 --event-log。

（PVE 由服务端补 AI，单进程即可跑多座位；但 PVE 只支持 1 个 forced hero ——
 源码 plugin_main.cpp:1711，不能满足"一批 8 个武将同时上场"。）

余数规则（关键）
──────────────
--expect-players 硬边界是 [3,8]（main.cpp qFatal），**1 人开不了局**。
最后一批人数 r：
    r >= 3 → 直接开局
    r == 2 → 从本轮已用过的武将回补 1 个 → 3 人局
    r == 1 → 回补 2 个 → 3 人局
    r == 0 → 整除，跳过
回补优先选"本轮触达次数最少"的武将，且其触发的技能**仍计入**触达清单。

用法
────
python tests/batch_heroes.py \
    --headless <sgs_headless.exe> \
    --server-bin <galaxy_server.exe> --cwd <server_dir> \
    --rounds 0            # 0 = 无限跑，直到 Ctrl-C
    --batch-size 8 \
    --out <workdir>

# L4 黄金用例：按 golden_cases.json 的 heroes/seed 逐例跑固定阵容
python tests/batch_heroes.py ... --golden-cases tests/golden_cases.json --out run/
"""
from __future__ import annotations

import argparse
import json
import os
import random
import signal
import subprocess
import sys
import tempfile
import time

STOP = False


def _on_sigint(_sig, _frm):
    global STOP
    STOP = True


signal.signal(signal.SIGINT, _on_sigint)


def log(msg: str) -> None:
    print(msg, flush=True)


def dump_list(headless: str, flag: str) -> list:
    """从客户端权威导出（--dump-heroes / --dump-skills），不硬编码数量。"""
    r = subprocess.run([headless, flag], capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=60)
    if r.returncode != 0:
        raise SystemExit("%s failed rc=%d: %s" % (flag, r.returncode, r.stderr[-500:]))
    out = [x.strip() for x in r.stdout.splitlines() if x.strip()]
    if not out:
        raise SystemExit("%s returned empty" % flag)
    return out


def split_batches(heroes: list, batch: int) -> list:
    return [heroes[i:i + batch] for i in range(0, len(heroes), batch)]


def backfill(batch: list, used: list, all_heroes: list, touch_count: dict) -> list:
    """把不足 3 人的最后一批补到 3 人。回补本轮触达次数最少的武将。"""
    need = 3 - len(batch)
    if need <= 0:
        return batch
    cand = [h for h in used if h not in batch]
    if not cand:                      # 兜底：本轮还没用过任何人（武将总数 < 3 等极端）
        cand = [h for h in all_heroes if h not in batch]
    cand.sort(key=lambda h: touch_count.get(h, 0))
    extra = cand[:need]
    return batch + extra


class Server:
    def __init__(self, bin_path: str, cwd: str, port: int):
        self.bin = bin_path
        self.cwd = cwd
        self.port = port
        self.proc = None

    def start(self) -> None:
        if not self.bin:
            return
        self.proc = subprocess.Popen([self.bin], cwd=self.cwd,
                                     stdout=subprocess.DEVNULL,
                                     stderr=subprocess.DEVNULL)
        import socket
        for _ in range(100):
            try:
                s = socket.create_connection(("127.0.0.1", self.port), 0.3)
                s.close()
                return
            except Exception:
                time.sleep(0.1)
        raise SystemExit("server did not listen on %d" % self.port)

    def stop(self) -> None:
        if self.proc:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=10)
            except Exception:
                self.proc.kill()


def _base_cmd(headless: str, n: int, port: int, user: str) -> list:
    """每个进程的公共参数。★必须带 --user/--password/--register：
    不带账号则 client.login("") 必然失败 → 永远不建房 → 挂死到看门狗。
    ★这里账号每次都是全新的，必须用 --register 直接注册；若用
    --auto-register 会先试一次登录，一批 8 个新号就产生 8 次登录失败，
    累积超过框架 IP 暴力破解阈值（默认 15 分钟 30 次）后整个 127.0.0.1
    被拉黑，后续所有连接都在 accept 阶段被拒（error code=1005）。"""
    return [headless,
            "--mode", "identity_normal",
            "--expect-players", str(n),
            "--auto-play",
            "--debug-tools",          # ★0x120A/0x120C 仅此时注册，否则静默失效
            "--rounds", "1",
            "--port", str(port),
            "--user", user,
            "--password", "S9passw0rd!",
            "--register"]


def run_one(headless: str, heroes: list, seed: int, event_log: str,
            record_dir: str, timeout: int, port: int, work: str, tag: str) -> dict:
    """跑一局普通场：1 host + (N-1) guest 真实进程，host 指定全部武将并记录。"""
    n = len(heroes)
    stamp = "%d_%s" % (int(time.time() * 1000) % 100000, tag)
    host_user = "s9h_%s@test.com" % stamp

    room_id_file = os.path.join(work, "roomid_%s.txt" % tag)
    if os.path.exists(room_id_file):
        os.remove(room_id_file)

    cmd = _base_cmd(headless, n, port, host_user)
    cmd += ["--room-role", "host", "--room-id-output", room_id_file]
    for seat, hero in enumerate(heroes):
        cmd += ["--hero", "%d:%s" % (seat, hero)]
    if seed:
        cmd += ["--server-seed", str(seed)]
    if event_log:
        cmd += ["--event-log", event_log]
    if record_dir:
        cmd += ["--record-dir", record_dir]

    t0 = time.time()
    guests = []
    guest_logs = []
    try:
        host = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, encoding="utf-8", errors="replace")

        # 等 host 建好房并落盘 roomId（进房即写，通常 1~2 秒内）
        room_id = None
        for _ in range(300):
            if host.poll() is not None:
                break
            if os.path.exists(room_id_file):
                try:
                    txt = open(room_id_file, "r", encoding="utf-8").read().strip()
                    if txt and txt.lstrip("-").isdigit():
                        room_id = int(txt)
                        break
                except Exception:
                    pass
            time.sleep(0.1)

        if room_id is None:
            try:
                host.wait(timeout=10)
            except Exception:
                host.kill()
            out = host.stdout.read() if host.stdout else ""
            return {"rc": host.returncode if host.returncode is not None else 124,
                    "out": out, "err": "room-id never appeared", "sec": round(time.time() - t0, 2),
                    "heroes": heroes, "seed": seed, "cmd": cmd}

        # 起 N-1 个 guest 加入同一房间（各用独立账号，避免互踢）
        # ★必须留存 guest 日志：10021 可能只出现在**非 host** 客户端，
        #   丢弃 guest 输出会让"全程无 10021"变成只看 1/8 席位的假绿。
        for gi in range(1, n):
            gcmd = _base_cmd(headless, n, port, "s9g%s_%s@test.com" % (gi, stamp))
            gcmd += ["--room-role", "guest", "--room-id", str(room_id)]
            glog = open(os.path.join(work, "client_%s_g%d.log" % (tag, gi)), "w",
                        encoding="utf-8", errors="replace")
            guest_logs.append(glog)
            guests.append(subprocess.Popen(gcmd, stdout=glog,
                                           stderr=subprocess.STDOUT, text=True))

        try:
            out, _ = host.communicate(timeout=timeout)
            rc = host.returncode
            err = ""
        except subprocess.TimeoutExpired:
            host.kill()
            out, _ = host.communicate()
            rc, err = 124, "TIMEOUT"
    finally:
        for g in guests:
            if g.poll() is None:
                g.terminate()
                try:
                    g.wait(timeout=5)
                except Exception:
                    g.kill()
        for glog in guest_logs:
            try:
                glog.close()
            except Exception:
                pass

    # 落盘 host 输出 + 汇总**所有席位**的 10021（L1 是全局判据，不是只看 host）
    out = out or ""
    with open(os.path.join(work, "client_%s_host.log" % tag), "w",
              encoding="utf-8", errors="replace") as f:
        f.write(out)
    # ★S9 实测修复：只认**错误日志行** `error code=10021`。
    #   修复前用子串 `"10021" in out`，而客户端正常日志里的
    #   `[s9] ask type=13 seq=10021`（Ask 序号恰好是 10021）也会命中
    #   → 把合法对局误报成 10021，L1 判据产生假红。
    illegal = "error code=10021" in out
    for gi in range(1, n):
        p = os.path.join(work, "client_%s_g%d.log" % (tag, gi))
        try:
            if "error code=10021" in open(p, "r", encoding="utf-8", errors="replace").read():
                illegal = True
        except Exception:
            pass

    return {"rc": rc, "out": out, "err": err, "sec": round(time.time() - t0, 2),
            "heroes": heroes, "seed": seed, "cmd": cmd, "illegal": illegal}


def collect_events(event_log: str) -> list:
    if not event_log or not os.path.exists(event_log):
        return []
    evs = []
    with open(event_log, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                evs.append(json.loads(line))
            except Exception:
                pass
    return evs


def run_golden_cases(args, work: str, heroes_all: list) -> int:
    """L4：逐条按黄金用例的 heroes/seed 跑固定阵容对局。

    ★此前 golden_cases.json 里的 heroes/seed 无人消费：batch_heroes 只做随机
      轮换，黄盖是否上场、能否轮到出牌全凭运气，L4 会随机假红（用例声明
      "座位 0 = 黄盖、seed 12345"却从未被执行）。本模式用 --hero seat:hero
      钉死阵容、--server-seed 钉死随机源，判定仍交给 judge.py --golden。
    未指定的座位按武将名排序补齐（保持可复现），总人数不足 3 时补到 3。
    """
    with open(args.golden_cases, "r", encoding="utf-8") as f:
        doc = json.load(f)
    cases = doc.get("cases", []) if isinstance(doc, dict) else doc
    if not cases:
        log("ERROR: golden cases empty: %s" % args.golden_cases)
        return 2

    pool = sorted(heroes_all)
    bad = 0
    for ci, case in enumerate(cases, 1):
        name = case.get("name", "case%d" % ci)
        want = case.get("heroes") or {}
        if not isinstance(want, dict):
            log("ERROR: case %d heroes 必须是 {seat: hero}" % ci)
            return 2
        try:
            seats = {int(k): str(v) for k, v in want.items()}
        except Exception:
            log("ERROR: case %d heroes 的键必须是整数座位" % ci)
            return 2
        unknown = sorted({h for h in seats.values() if h not in heroes_all})
        if unknown:
            log("ERROR: case %d 未知武将：%s" % (ci, ",".join(unknown)))
            return 2
        n = max(3, (max(seats) + 1) if seats else 3)
        if n > 8:
            log("ERROR: case %d 需要 %d 个座位，超过上限 8" % (ci, n))
            return 2
        fill = [h for h in pool if h not in set(seats.values())]
        for s in range(n):
            if s not in seats:
                seats[s] = fill.pop(0)
        heroes = [seats[s] for s in range(n)]
        seed = int(case.get("seed") or args.fixed_seed or (9000 + ci))

        tag = "golden_g%02d" % ci
        ev_log = os.path.join(work, "events_%s.jsonl" % tag)
        if os.path.exists(ev_log):
            os.remove(ev_log)
        log("---- golden %d/%d %s : %s seed=%d"
            % (ci, len(cases), name, ",".join(heroes), seed))
        res = run_one(args.headless, heroes, seed, ev_log, "",
                      args.timeout, args.port, work, tag)
        evs = collect_events(ev_log)
        log("  rc=%d events=%d sec=%.1f%s"
            % (res["rc"], len(evs), res["sec"],
               " ILLEGAL(10021)" if res.get("illegal") else ""))
        if res["rc"] != 0 or res.get("illegal"):
            bad += 1
    log("==== golden done cases=%d bad=%d" % (len(cases), bad))
    return 1 if bad else 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--headless", required=True)
    ap.add_argument("--server-bin", default="")
    ap.add_argument("--cwd", default="")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--rounds", type=int, default=0, help="0 = 无限")
    ap.add_argument("--batch-size", type=int, default=8)
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--out", default="")
    ap.add_argument("--fixed-seed", type=int, default=0,
                    help="非 0 = 每局用同一服务端种子（确定性对拍用）")
    ap.add_argument("--determinism", action="store_true",
                    help="每批再跑一次（同 seed 同阵容）落 *_b.jsonl，供 judge.py --compare 做 L5 对拍")
    ap.add_argument("--golden-cases", default="",
                    help="L4：逐条按黄金用例的 heroes/seed 跑固定阵容（替代随机轮换）")
    args = ap.parse_args()

    if args.determinism and not args.fixed_seed:
        # 两次用不同种子 → 比的是两局不同的对局，"比对通过"毫无意义
        log("ERROR: --determinism 必须配 --fixed-seed（非零），否则对拍无意义")
        return 2

    work = args.out or tempfile.mkdtemp(prefix="s9batch_")
    os.makedirs(work, exist_ok=True)
    rec_dir = os.path.join(work, "rec")
    os.makedirs(rec_dir, exist_ok=True)

    heroes_all = dump_list(args.headless, "--dump-heroes")
    try:
        skills_all = dump_list(args.headless, "--dump-skills")
    except SystemExit:
        skills_all = []
    log("heroes_total=%d" % len(heroes_all))
    log("skills_total=%d" % len(skills_all))
    log("heroes=%s" % ",".join(heroes_all))

    # 技能全集落盘，供 judge.py 做触达差集（方案书 5.3：由权威源导出，不硬编码）
    if skills_all:
        with open(os.path.join(work, "skills_all.txt"), "w", encoding="utf-8") as f:
            f.write("\n".join(skills_all) + "\n")

    srv = Server(args.server_bin, args.cwd, args.port)
    srv.start()

    touch_count = {h: 0 for h in heroes_all}
    skills_touched = set()
    games = []
    crashes = 0
    illegal = 0
    round_no = 0

    try:
        if args.golden_cases:
            return run_golden_cases(args, work, heroes_all)
        while not STOP:
            round_no += 1
            if args.rounds and round_no > args.rounds:
                break
            pool = list(heroes_all)
            random.shuffle(pool)               # ★每轮重新打乱
            batches = split_batches(pool, args.batch_size)
            used_this_round = []
            log("---- round %d : batches=%s" % (round_no, [len(b) for b in batches]))

            for bi, batch in enumerate(batches):
                if STOP:
                    break
                r = len(batch)
                if r == 0:
                    continue
                if r < 3:
                    batch = backfill(batch, used_this_round, heroes_all, touch_count)
                    if len(batch) < 3:
                        log("skip under-filled batch (n=%d)" % len(batch))
                        continue
                    log("batch %d backfilled -> %d (%s)" % (bi + 1, len(batch), ",".join(batch)))
                used_this_round.extend(batch)

                tag = "r%02d_b%02d" % (round_no, bi + 1)
                ev_log = os.path.join(work, "events_%s.jsonl" % tag)
                if os.path.exists(ev_log):
                    os.remove(ev_log)
                seed = args.fixed_seed or (round_no * 1000 + bi + 1)
                res = run_one(args.headless, batch, seed, ev_log,
                              rec_dir, args.timeout, args.port, work, tag)
                evs = collect_events(ev_log)
                res["events"] = len(evs)
                games.append(res)

                # ★L5 确定性对拍（方案书 §5.5）：同 seed 同阵容再跑一次。
                #   两次事件序列必须逐条全等；不等即存在未受控随机源。
                #   ★--fixed-seed 必须非零，否则两次用不同种子，对拍无意义
                #     （脚本侧已校验，避免"比对通过"其实是比了两局不同的对局）。
                if args.determinism:
                    tag_b = tag + "_b"
                    ev_log_b = os.path.join(work, "events_%s.jsonl" % tag_b)
                    if os.path.exists(ev_log_b):
                        os.remove(ev_log_b)
                    res_b = run_one(args.headless, batch, seed, ev_log_b,
                                    rec_dir, args.timeout, args.port, work, tag_b)
                    evs_b = collect_events(ev_log_b)
                    res_b["events"] = len(evs_b)
                    games.append(res_b)
                    log("batch %s determinism: A=%d events, B=%d events"
                        % (tag, len(evs), len(evs_b)))

                for e in evs:
                    if e.get("kind") == "skill":
                        sid = e.get("skill")
                        if sid:
                            skills_touched.add(sid)
                    if e.get("kind") == "seat_hero":
                        h = e.get("hero")
                        if h in touch_count:
                            touch_count[h] += 1
                if res["rc"] != 0:
                    crashes += 1
                if res.get("illegal"):
                    illegal += 1
                    log("  WARN batch %s 出现 10021（含 guest），日志见 client_%s_*.log"
                        % (tag, tag))

                log("  batch %d/%d n=%d rc=%d events=%d sec=%.1f skills_now=%d"
                    % (bi + 1, len(batches), len(batch), res["rc"], len(evs),
                       res["sec"], len(skills_touched)))

                cov = {
                    "round": round_no,
                    "heroes_total": len(heroes_all),
                    "skills_total": len(skills_all),
                    "touched_skills": sorted(skills_touched),
                    "untouched_skills": sorted(set(skills_all) - skills_touched),
                    "touch_count": touch_count,
                    "games": len(games),
                    "crashes": crashes,
                    "illegal_answers": illegal,
                }
                with open(os.path.join(work, "coverage.json"), "w", encoding="utf-8") as f:
                    json.dump(cov, f, ensure_ascii=False, indent=2)
    finally:
        srv.stop()

    log("==== done rounds=%d games=%d crashes=%d illegal=%d skills=%d"
        % (round_no, len(games), crashes, illegal, len(skills_touched)))
    log("workdir=%s" % work)
    return 0


if __name__ == "__main__":
    sys.exit(main())
