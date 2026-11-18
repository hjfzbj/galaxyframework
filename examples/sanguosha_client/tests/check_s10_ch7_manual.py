#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""tests/check_s10_ch7_manual.py —— 第 7 章「手动项」真机自动化（L4）

背景：
    `S10_ch7_测试与验收.md` §4 的 M7-1…M7-8 原判据是「GUI 人手点 + 抓包 + 目测帧率」。
    其中协议级整局（M7-1）、线级抓包核对（M7-7）、帧率量测（M7-5）都可以落成可复跑
    的脚本门禁；纯 GUI 点击链路（取消/再来一局/占位入口）由本轮人工驱动并截图取证，
    证据文件名登记在验收文档 §4.1。

覆盖：
    fullgame        M7-1 协议链路整局到结算：0x1050(S-16 扩展) → pve_echo →
                    pve_session_started(session_id>0) → 选将 → GameStartPush →
                    自动走子打完整局 → GameOverPush（assert_game_over）
    relay+verify   M7-7 抓包核对：TCP 中继逐帧解析 wire 帧（be32 len + be16 msg_id），
                    GUI 全程（含点击竞技场卡进 comingSoon）跑完后断言
                    0x1082/0x1084/0x1086/0x1088 **零出现**，并输出消息号直方图
    fps            M7-5 帧率量测：解析 Qt `QSG_RENDER_TIMING=1` 渲染日志，
                    给出匹配动画期间的平均帧时长/帧率（判据 8 人局 ≥55fps）

前置：
    1) galaxy_server.exe 已从 install-release/windows-x64-mingw 启动（端口 7777）；
    2) 客户端已安装（install-release/sanguosha_client/bin）。

用法：
    python tests/check_s10_ch7_manual.py fullgame [--seats 5]
    python tests/check_s10_ch7_manual.py relay --log <msgids.log> [--seconds 600]
    python tests/check_s10_ch7_manual.py verify-capture --log <msgids.log>
    python tests/check_s10_ch7_manual.py fps --log <qsg_render.log> [--min-fps 55]
"""
import argparse
import json
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_HEADLESS = os.path.join(
    ROOT, "examples", "install-release", "sanguosha_client", "bin", "sgs_headless.exe")
FULLGAME_SRC = os.path.join(HERE, "m7_pve_fullgame.json")

# 竞技场匹配族消息（7.2「明确不做」：本期一律零发出）
ARENA_MSGS = (0x1082, 0x1084, 0x1086, 0x1088)

PASS, FAIL = [], []


def check(name, ok, detail=""):
    (PASS if ok else FAIL).append(name)
    print(("  [PASS] " if ok else "  [FAIL] ") + name + ("" if ok else "  " + str(detail)))


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


# ---------------------------------------------------------------- fullgame
def prepare_script(dst, run_tag, seats, connect_port=0):
    """复制样例剧本并改写账号（避免同账号 120s 宽限期导致不可复跑）与人数。
    connect_port 非 0 时把 connect 端口改写为中继监听口（M7-7 抓包用）。"""
    with open(FULLGAME_SRC, "r", encoding="utf-8") as f:
        doc = json.load(f)
    for st in doc.get("steps", []):
        user = st.get("user")
        if isinstance(user, str) and "@" in user:
            name, domain = user.split("@", 1)
            st["user"] = "%s_%s@%s" % (name, run_tag, domain)
        if st.get("action") == "pve_create":
            st["seat_count"] = int(seats)
        if connect_port and st.get("action") == "connect":
            st["port"] = int(connect_port)
    with open(dst, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=2)
    return dst


def run_fullgame(args):
    print("[M7-1 协议链路整局到结算（7.1.1/7.1.3 开局链路）]")
    run_tag = str(int(time.time()))
    script = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                          "_m7_fullgame_%s.json" % run_tag)
    prepare_script(script, run_tag, args.seats, getattr(args, "connect_port", 0))
    log_path = os.path.join(args.log_dir, "l4_fullgame.log") if args.log_dir else None
    try:
        p = subprocess.Popen([args.headless, "--script", script],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out, _ = p.communicate(timeout=args.timeout)
        rc = p.returncode
        txt = out.decode("utf-8", "replace")
    except subprocess.TimeoutExpired:
        p.kill()
        rc, txt = -9, "TIMEOUT after %ss" % args.timeout
    if log_path:
        with open(log_path, "w", encoding="utf-8") as fh:
            fh.write(txt)
    try:
        os.remove(script)
    except OSError:
        pass

    check("M7-1a/剧本退出码 0（整局跑完不崩）", rc == 0,
          "rc=%s tail=%s" % (rc, txt[-200:]))
    check("M7-1b/0x1050 带 S-16 扩展字段创建会话",
          "pve_create_with_config" in txt, "未走扩展路径")
    m = re.search(r"pve_session_started session_id=(\d+)", txt)
    check("M7-1c/pve_session_started 且 sessionId>0", bool(m) and int(m.group(1)) > 0,
          m.group(0) if m else "缺会话开始")
    check("M7-1d/选将链路（hero_candidates / ask type=17）",
          "hero_candidates" in txt or "ask type=17" in txt, "缺选将")
    check("M7-1e/GameStartPush 开局（game_state）", "game_state" in txt, "缺开局")
    check("M7-1f/整局打到结算（GameOverPush / assert_game_over 通过）",
          "assert_game_over ok" in txt
          or bool(re.search(r"game_over winner_side=-?\d+", txt)),
          "未到结算")
    check("M7-1g/全程无错误码（error code 空）",
          not re.search(r"error code=[1-9]", txt), "出现业务错误码")
    print("  日志：%s" % (log_path or "<stdout>"))


# ---------------------------------------------------------------- relay（M7-7）
class FrameLog:
    def __init__(self, path):
        self.f = open(path, "w", encoding="utf-8")
        self.lock = threading.Lock()
        self.counts = {}

    def add(self, direction, msg_id, plen):
        with self.lock:
            self.counts[msg_id] = self.counts.get(msg_id, 0) + 1
            self.f.write("%s msg=0x%04X len=%d\n" % (direction, msg_id, plen))
            self.f.flush()

    def close(self):
        with self.lock:
            self.f.close()


def pump(src, dst, direction, flog):
    """逐帧转发并记消息号。wire 帧：be32 payload_len + payload（be16 msg_id 打头）。"""
    buf = b""
    try:
        while True:
            chunk = src.recv(65536)
            if not chunk:
                break
            dst.sendall(chunk)
            buf += chunk
            while len(buf) >= 4:
                plen = struct.unpack(">I", buf[:4])[0]
                if plen < 2 or plen > 64 * 1024 * 1024:
                    buf = b""
                    break
                if len(buf) < 4 + plen:
                    break
                msg_id = struct.unpack(">H", buf[4:6])[0]
                flog.add(direction, msg_id, plen)
                buf = buf[4 + plen:]
    except OSError:
        pass
    finally:
        try:
            dst.shutdown(socket.SHUT_WR)
        except OSError:
            pass


def run_relay(args):
    print("[M7-7 抓包中继启动] listen=%d -> upstream=%d  log=%s"
          % (args.listen_port, args.upstream_port, args.log))
    flog = FrameLog(args.log)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", args.listen_port))
    srv.listen(4)
    srv.settimeout(1.0)
    end = time.time() + args.seconds
    nconn = 0
    try:
        while time.time() < end:
            try:
                cli, addr = srv.accept()
            except socket.timeout:
                continue
            up = socket.create_connection(("127.0.0.1", args.upstream_port), timeout=10)
            # ★抓包中继必须关 Nagle：否则交互小包被 Nagle+延迟 ACK 拖慢，整局会超窗
            cli.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            up.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            nconn += 1
            print("  [relay] #%d %s connected" % (nconn, addr))
            t1 = threading.Thread(target=pump, args=(cli, up, "C2S", flog), daemon=True)
            t2 = threading.Thread(target=pump, args=(up, cli, "S2C", flog), daemon=True)
            t1.start(); t2.start()
    finally:
        flog.close()
        srv.close()
    print("  [relay] 结束，共 %d 条连接；快照消息号直方图：" % nconn)
    for mid, cnt in sorted(flog.counts.items(), key=lambda kv: -kv[1])[:20]:
        print("    0x%04X x%d" % (mid, cnt))


def run_verify(args):
    print("[M7-7 抓包核对：竞技场消息族零发出]")
    txt = read(args.log)
    ids = [int(m, 16) for m in re.findall(r"msg=0x([0-9A-Fa-f]{4})", txt)]
    check("M7-7a/抓包非空（会话真实经过中继）", len(ids) > 0, "日志为空")
    c2s = [int(m, 16) for m in re.findall(r"C2S msg=0x([0-9A-Fa-f]{4})", txt)]
    for mid in ARENA_MSGS:
        check("M7-7b/0x%04X 零出现（全双工）" % mid, mid not in ids, "出现 %d 次" % ids.count(mid))
    check("M7-7c/客户端→服务端方向零 0x1082 startMatch",
          0x1082 not in c2s, "C2S 出现 %d 次" % c2s.count(0x1082))
    hist = {}
    for i in ids:
        hist[i] = hist.get(i, 0) + 1
    print("  消息号直方图（全部 %d 帧，top10）：" % len(ids))
    for mid, cnt in sorted(hist.items(), key=lambda kv: -kv[1])[:10]:
        print("    0x%04X x%d" % (mid, cnt))


# ---------------------------------------------------------------- fps（M7-5）
def run_fps(args):
    print("[M7-5 匹配动画帧率量测（QSG_RENDER_TIMING）]")
    txt = read(args.log)
    # Qt5.15 threaded renderloop 实际行（qsgthreadedrenderloop）：
    #   Frame rendered with 'threaded' renderloop in 278ms, sync=57, render=219, swap=2 - (on render thread)
    #   Frame prepared with 'threaded' renderloop, polish=9, lock=0, blockedForSync=4, animations=0 - (on Gui thread)
    # 旧版 `sync: 0.12ms  render: 0.85ms` 行格式一并兼容。
    frames = [int(x) for x in
              re.findall(r"Frame rendered with '[a-z]+' renderloop in (\d+)ms", txt)]
    comps = [(int(a), int(b), int(c)) for a, b, c in
             re.findall(r"sync=(\d+), render=(\d+), swap=(\d+)", txt)]
    syncs = [float(x) for x in re.findall(r"sync:\s*([\d.]+)\s*ms", txt)]
    renders = [float(x) for x in re.findall(r"render:\s*([\d.]+)\s*ms", txt)]
    check("M7-5f1/渲染日志含帧计时", len(frames) + len(comps) + len(syncs) > 0,
          "未解析到 Frame rendered / sync= 计时行")
    if not frames and comps:
        frames = [a + b + c for a, b, c in comps]
    if not frames and syncs:
        frames = [s + r for s, r in zip(syncs, renders)]
    active = [f for f in frames if f > 0]
    check("M7-5f0/动画在跑（非零渲染帧 ≥30）", len(active) >= 30,
          "非零帧仅 %d（窗口内动画未持续渲染）" % len(active))
    costs = active if active else frames
    if costs:
        avg = sum(costs) / len(costs)
        worst = max(costs)
        fps = 1000.0 / avg if avg > 0 else 0.0
        print("  帧样本 %d 个（非零 %d）：均值 %.2fms（≈%.1ffps） 最差 %.2fms"
              % (len(frames), len(active), avg, fps, worst))
        check("M7-5f2/匹配动画 ≥%dfps（按均值帧时长换算）" % args.min_fps,
              fps >= args.min_fps, "avg=%.2fms fps=%.1f" % (avg, fps))
    else:
        check("M7-5f2/匹配动画 ≥%dfps（按均值帧时长换算）" % args.min_fps,
              False, "无帧样本")


# ---------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)

    fg = sub.add_parser("fullgame")
    fg.add_argument("--headless", default=DEFAULT_HEADLESS)
    fg.add_argument("--seats", type=int, default=5)
    fg.add_argument("--timeout", type=int, default=600)
    fg.add_argument("--connect-port", type=int, default=0,
                    help="非 0 时改写剧本 connect 端口（走 M7-7 中继）")
    fg.add_argument("--log-dir", default=os.path.join(
        ROOT, "examples", "build-release", "ch7_shots"))

    rl = sub.add_parser("relay")
    rl.add_argument("--listen-port", type=int, default=7778)
    rl.add_argument("--upstream-port", type=int, default=7777)
    rl.add_argument("--log", default=os.path.join(
        ROOT, "examples", "build-release", "ch7_shots", "l4_msgids.log"))
    rl.add_argument("--seconds", type=int, default=600)

    vc = sub.add_parser("verify-capture")
    vc.add_argument("--log", required=True)

    fp = sub.add_parser("fps")
    fp.add_argument("--log", required=True)
    fp.add_argument("--min-fps", type=int, default=55)

    args = ap.parse_args()
    {"fullgame": run_fullgame, "relay": run_relay,
     "verify-capture": run_verify, "fps": run_fps}[args.cmd](args)

    print("\n==== 结果：%d 通过 / %d 失败 ====" % (len(PASS), len(FAIL)))
    sys.exit(1 if FAIL else 0)


if __name__ == "__main__":
    main()
