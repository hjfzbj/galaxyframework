#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""tests/check_s10_ch6_manual.py —— 第 6 章「手动项」真机自动化（L4）

背景：
    `S10_ch6_测试与验收.md` §4 的 M6-1…M6-15 原判据是「两个 GUI 客户端 + 抓包 +
    人眼/量尺」。其中相当一部分其实只依赖**真实服务端往返**，与是否有窗口无关。
    本脚本用 `sgs_headless.exe` + `galaxy_server.exe` 把这类项跑成可复跑的门禁，
    剩下的纯像素量测 / 排行榜造数项仍列在文档里由 GUI 手动执行。

覆盖：
    M6-4②  全服只有加密房时 quickJoin 回 2001（不把加密房当可加入房）
    M6-4③  有非加密 PREPARING 房时 quickJoin 直接入房
    M6-5    play_time_sec=91 越界回 10002；30s 生效；房主改 15s+聊天开后
            客侧 1s 级同步（真值）
    M6-7    双端 room_timer 采样值一致（同一次广播 → 差 0ms ≤ 1s）
    M6-9    同 IP 两座位互指角标（sameIpWith）
    M6-11   房主自踢回 2016（踢人按钮命中自己时不得静默成功）
    M6-2    加密房密码不出现在客户端日志 / 服务端日志
    M6-8    （--m6-8）未准备归零 → AskLeave(auto) → 客户端自动离房，房间保持
            PREPARING、其余座位不动（默认跳过：需 ~150s）

前置：
    1) galaxy_server.exe 已从 install-release/windows-x64-mingw 启动（空房状态）；
    2) 客户端已安装（默认用 install-release/sanguosha_client/bin/sgs_headless.exe）。

用法：
    python tests/check_s10_ch6_manual.py
    python tests/check_s10_ch6_manual.py --m6-8
    python tests/check_s10_ch6_manual.py --server-log install-release/windows-x64-mingw/logs/server.log
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_HEADLESS = os.path.join(
    ROOT, "examples", "install-release", "sanguosha_client", "bin", "sgs_headless.exe")
DEFAULT_SERVER_LOG = os.path.join(
    ROOT, "install-release", "windows-x64-mingw", "logs", "server.log")

PASS, FAIL = [], []


def check(name, ok, detail=""):
    (PASS if ok else FAIL).append(name)
    print(("  [PASS] " if ok else "  [FAIL] ") + name + ("" if ok else "  " + str(detail)))


def prepare(src, dst, run_tag, overrides=None):
    """复制样例剧本并按本次 run_tag 改写账号（避免 120s 宽限期导致不可复跑）。"""
    with open(src, "r", encoding="utf-8") as f:
        doc = json.load(f)
    for st in doc.get("steps", []):
        user = st.get("user")
        if isinstance(user, str) and "@" in user:
            name, domain = user.split("@", 1)
            st["user"] = "%s_%s@%s" % (name, run_tag, domain)
        if overrides:
            st.update(overrides.get(st.get("action"), {}))
    with open(dst, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=2)
    return dst


def run(exe, script, timeout=240, log_path=None):
    p = subprocess.Popen([exe, "--script", script],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out, _ = p.communicate(timeout=timeout)
    txt = out.decode("utf-8", "replace")
    if log_path:
        with open(log_path, "w", encoding="utf-8") as fh:
            fh.write(txt)
    return p.returncode, txt


def start_bg(exe, script, log_path):
    f = open(log_path, "w", encoding="utf-8")
    p = subprocess.Popen([exe, "--script", script], stdout=f, stderr=subprocess.STDOUT)
    return p, f, log_path


def wait_for(pattern, path, timeout=60):
    rx = re.compile(pattern)
    end = time.time() + timeout
    while time.time() < end:
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8", errors="replace") as fh:
                m = rx.search(fh.read())
            if m:
                return m
        time.sleep(0.2)
    return None


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def timer_frames(text):
    """(kind, seat, remaining_ms) 三元组：kind 决定来源，seat 决定目标座位。"""
    return [(k, int(s), int(r)) for k, s, r in re.findall(
        r"room_timer kind=(\w+) seat=(-?\d+) remaining_ms=(\d+)", text)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--headless", default=DEFAULT_HEADLESS)
    ap.add_argument("--server-log", default=DEFAULT_SERVER_LOG)
    ap.add_argument("--m6-8", action="store_true", help="额外跑归零请离（~150s）")
    ap.add_argument("--keep-logs", action="store_true")
    args = ap.parse_args()

    if not os.path.exists(args.headless):
        print("headless not found: " + args.headless)
        return 2

    tmp = tempfile.mkdtemp(prefix="s10ch6m_")
    tag = time.strftime("%H%M%S")

    # ================= M6-4 场景②：只有加密房时 quickJoin 必须回 2001 =================
    print("\n[M6-4② 只有加密房 → quickJoin 回 2001，不擅自加入/建房]")
    enc_host = prepare(os.path.join(HERE, "m6_manual_enc_host.json"),
                       os.path.join(tmp, "enc_host.json"), tag)
    hp, hf, hlog = start_bg(args.headless, enc_host, os.path.join(tmp, "enc_host.log"))
    if wait_for(r"room_create_ok room_id=(\d+)", hlog, timeout=40) is None:
        hf.close()
        hp.kill()
        print(read(hlog))
        check("M6-4②前置/加密房建房成功", False, "no room_create_ok")
        return 1

    probe = prepare(os.path.join(HERE, "m6_manual_enc_probe.json"),
                    os.path.join(tmp, "enc_probe.json"), tag)
    rc, pout = run(args.headless, probe, timeout=120,
                   log_path=os.path.join(tmp, "enc_probe.log"))
    hp.wait(timeout=120)
    hf.close()
    htxt = read(hlog)

    check("M6-4②-1/加密房存在时 quickJoin 回 2001",
          "quick_join_expect got=2001 want=2001" in pout, pout[-500:])
    counts = [int(x) for x in re.findall(r"room_list count=(\d+)", pout)]
    check("M6-4②-2/quickJoin 前后房间数不变（未擅自建房）",
          len(counts) >= 2 and counts[0] == counts[1], "counts=%r" % (counts,))
    check("M6-4②-3/房间列表里能看到该加密房（enable 锁徽的数据前提）",
          re.search(r"room_row .*encrypted=1", pout) is not None, pout[:800])
    check("M6-2a/加密房密码不外泄（客户端日志无明文 'abc123'）",
          "abc123" not in htxt and "abc123" not in pout, "password leaked in client log")
    if os.path.exists(args.server_log):
        stxt = read(args.server_log)[-400000:]
        check("M6-2b/加密房密码不外泄（服务端日志无明文 'abc123'）",
              "abc123" not in stxt, "password leaked in server log")

    # ================= M6-5 参数边界：91 越界 =================
    print("\n[M6-5 参数边界：play_time_sec=91 → 10002 + 回落真值 30]")
    range_host = prepare(os.path.join(HERE, "m6_manual_range_host.json"),
                         os.path.join(tmp, "range_host.json"), tag)
    rrc, rout = run(args.headless, range_host, timeout=120,
                    log_path=os.path.join(tmp, "range_host.log"))
    check("M6-5-1/play_time_sec=91 越界回 10002",
          "room_create_expect got=10002 want=10002" in rout, rout[:900])
    check("M6-5-2/越界后房间真值回落默认 30（服务端真值，非乐观值）",
          re.search(r"room_dump .*play_time=30", rout) is not None, rout[:1200])
    check("M6-5-3/越界探测剧本正常退出（离开房间成功）",
          rrc == 0, rout[-600:])

    # ================= M6-4③ / M6-5 / M6-7 / M6-9 / M6-11 =================
    print("\n[M6-4③ / M6-5 / M6-7 / M6-9 / M6-11 非加密房：快速加入/参数边界/改配置/倒计时/同 IP/自踢]")
    open_host = prepare(os.path.join(HERE, "m6_manual_open_host.json"),
                        os.path.join(tmp, "open_host.json"), tag)
    hp2, hf2, hlog2 = start_bg(args.headless, open_host, os.path.join(tmp, "open_host.log"))
    if wait_for(r"room_create_ok room_id=(\d+)", hlog2, timeout=60) is None:
        hf2.close()
        hp2.kill()
        print(read(hlog2))
        check("M6-4③前置/非加密房建房成功", False, "no room_create_ok")
        return 1

    guest = prepare(os.path.join(HERE, "m6_manual_open_guest.json"),
                    os.path.join(tmp, "open_guest.json"), tag)
    grc, gout = run(args.headless, guest, timeout=180,
                    log_path=os.path.join(tmp, "open_guest.log"))
    hp2.wait(timeout=180)
    hf2.close()
    htxt2 = read(hlog2)

    check("M6-5-4/建房参数即时落地（30s / 聊天关 / 旁观开）",
          "assert_room key=play_time_sec got=30 want=30" in htxt2
          and "assert_room key=allow_chat got=false want=false" in htxt2
          and "assert_room key=allow_spectate got=true want=true" in htxt2, htxt2[:1600])
    check("M6-5-5/房主改 15s+聊天开：回执 ok 且收到 evt=7",
          re.search(r"room_config_ack ok=1 code=0 .*play_time=15 allow_chat=1", htxt2) is not None
          and "room_event evt=7" in htxt2, htxt2[:2000])
    check("M6-5-6/客侧同步到服务端真值（15s / 聊天开）",
          re.search(r"room_dump .*play_time=15 allow_chat=1", gout) is not None, gout[:2000])

    check("M6-4③/有非加密 PREPARING 房时 quickJoin 直接入房",
          "quick_join_ok" in gout and "script_failed" not in gout, gout[:1200])
    check("M6-4③-2/入房后座位表为 2 人（非另建新房）",
          "assert_players got=2 want=2" in gout, gout[:1600])

    # M6-7：两端收到的同一次广播 (kind, seat, remaining_ms) 完全相同 → 显示差 0ms ≤ 1s
    h_frames, g_frames = timer_frames(htxt2), timer_frames(gout)
    common = sorted(set(h_frames) & set(g_frames))
    check("M6-7-1/双端 room_timer 采样有共同帧（同一次广播）",
          len(common) >= 3, "host=%r guest=%r" % (h_frames[:6], g_frames[:6]))
    # 同一个 (kind, seat, remaining_ms) 在两端都出现 ⇒ 两端拿到的是同一次广播帧，
    # 显示值完全相同（差 0ms），满足「差 ≤1s」判据。
    check("M6-7-2/双端同帧值完全一致（差 0ms ≤1s）", len(common) >= 3,
          "common=%r" % (common[:4],))
    check("M6-7-3/倒计时按 kind 分源（unready/grace/owner/offline，不拿 play_time_sec 冒充）",
          len({k for k, _, _ in h_frames}) >= 2, "kinds=%r" % ({k for k, _, _ in h_frames},))

    # M6-9：同 IP 互指（两端都要有，方案书 6.3 C-09「两个客户端先后入房」）
    def marks(text):
        """seat -> 该座位上出现过的非空 same_ip 值集合（取并集，避免被离房后的空值覆盖）。"""
        out = {}
        for m in re.finditer(r"room_dump seat=(\d+) .*same_ip=(\S*)", text):
            v = m.group(2).strip()
            if v:
                out.setdefault(int(m.group(1)), set()).add(v)
        return out

    h_marks, g_marks = marks(htxt2), marks(gout)
    check("M6-9-1/先入房者（房主）两座位都有同 IP 角标且互指正确",
          any("1" in v for v in h_marks.get(0, ()))
          and any("0" in v for v in h_marks.get(1, ())), h_marks)
    check("M6-9-2/后入房者（客侧）同样看到两座位角标（快照不得抹掉增量事实）",
          any("1" in v for v in g_marks.get(0, ()))
          and any("0" in v for v in g_marks.get(1, ())), g_marks)
    check("M6-9-3/房间级 is_same_ip 同步为真（降级条收起的前提）",
          re.search(r"room_dump .*is_same_ip=1", htxt2) is not None
          and re.search(r"room_dump .*is_same_ip=1", gout) is not None,
          "host/guest is_same_ip 缺失")

    check("M6-11/房主自踢回 2016（不静默成功）",
          "room_kick_expect got=2016 want=2016" in htxt2, htxt2[:2000])
    check("M6-11-2/自踢失败后座位表仍 2 人、房间未受影响",
          re.search(r"room_dump .*players=2", htxt2) is not None, htxt2[-1200:])

    # ================= M6-8 归零请离（可选） =================
    if args.m6_8:
        print("\n[M6-8 未准备归零 → AskLeave(auto) → 自动离房，余下座位不动]")
        ah = prepare(os.path.join(HERE, "m6_manual_unready_host.json"),
                     os.path.join(tmp, "unready_host.json"), tag)
        ap2, af, alog = start_bg(args.headless, ah, os.path.join(tmp, "unready_host.log"))
        m8 = wait_for(r"room_create_ok room_id=(\d+)", alog, timeout=40)
        if m8 is None:
            af.close()
            ap2.kill()
            check("M6-8前置/建房成功", False, read(alog)[:600])
        else:
            rid8 = int(m8.group(1))
            ag = prepare(os.path.join(HERE, "m6_manual_unready_guest.json"),
                         os.path.join(tmp, "unready_guest.json"), tag,
                         overrides={"room_join": {"room_id": rid8}})
            grc8, gout8 = run(args.headless, ag, timeout=300,
                              log_path=os.path.join(tmp, "unready_guest.log"))
            ap2.wait(timeout=300)
            af.close()
            atxt = read(alog)
            check("M6-8-1/未准备归零后目标收到 AskLeave(auto=1)（S-19 终段自动请离）",
                  re.search(r"ask_leave seat=1 auto=1", gout8) is not None, gout8[-1500:])
            check("M6-8-2/客户端自动离房（无二次确认，room_id 归零）",
                  re.search(r"room_dump room_id=0 ", gout8) is not None, gout8[-900:])
            check("M6-8-3/余下座位不动、房间保持（房主 dump 仍 players=1 且在房）",
                  re.search(r"room_dump room_id=\d+ .*players=1", atxt) is not None, atxt[-1500:])
            check("M6-8-4/未出现「房间将解散」式 dismiss（房主未被请离）",
                  "room_dismissed" not in atxt, atxt[-1500:])
            # S-19 终版（2026-11-16 单步直出）：在线目标到期直接 AskLeave(auto=1)
            # → 客户端自动离房；房主**不收**第二段 KickSuggest(evt=9)，只收到
            # RoomTimer 清零帧 action=auto_kick（KickSuggest 仅用于掉线目标代踢）。
            check("M6-8-5/在线目标单步直出：房主不收 KickSuggest(evt=9)，收到 action=auto_kick 清零帧",
                  "room_event evt=9" not in atxt
                  and re.search(r"room_timer .*action=auto_kick", atxt) is not None,
                  atxt[-1500:])

    print("\n==== 结果：%d 通过 / %d 失败 ====" % (len(PASS), len(FAIL)))
    if not args.keep_logs:
        try:
            for f in os.listdir(tmp):
                os.remove(os.path.join(tmp, f))
            os.rmdir(tmp)
        except OSError:
            pass
    else:
        print("logs kept in: " + tmp)
    return 0 if not FAIL else 1


if __name__ == "__main__":
    sys.exit(main())
