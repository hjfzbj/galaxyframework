# -*- coding: utf-8 -*-
"""S10 第 14 章真机协议级验收：V14-5 / V14-7 / V14-8 的自动可判定部分。

用法：python tests/check_s10_ch14_real.py
前置：
  · install-release/windows-x64-mingw/galaxy_server.exe
  · examples/install-release/sanguosha_client/bin/sgs_headless.exe
退出码：0 = 全绿；1 = 有 FAIL；2 = 前置缺失（BLOCKED，不是 PASS）。

判据纪律：
  · 真实 galaxy_server + 多个真实 sgs_headless，不用 Mock 冒充真机；
  · V14-5：8 个真人座位同房，采集每端 ask_state，断言同一 seq 至少两端收到
    （其中必有一端不是 decider），decider/actor/ask_type/turn/phase 全场一致，
    timeout_ms 差 ≤1s，且无 version_mismatch / fp_mismatch；
  · V14-7 / V14-8：复用第 6 章 check_s10_ch6_manual.py 的 --m6-8 真机门禁；
  · GUI 双客户端同观与画面显秒无法在本机脚本化，登记为 M14 手动项，不在此冒充；
  · 证据全部落 examples/build-release/sanguosha_client/ch14_verify/real/。
"""
import io
import os
import re
import shutil
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
EXAMPLES = os.path.dirname(CLIENT)
ROOT = os.path.dirname(EXAMPLES)
SERVER_DIR = os.path.join(ROOT, "install-release", "windows-x64-mingw")
SERVER_EXE = os.path.join(SERVER_DIR, "galaxy_server.exe")
CLIENT_BIN = os.path.join(EXAMPLES, "install-release", "sanguosha_client", "bin")
HEADLESS = os.path.join(CLIENT_BIN, "sgs_headless.exe")
WORK = os.path.join(EXAMPLES, "build-release", "sanguosha_client",
                    "ch14_verify", "real")
PORT = 7777
CREATED = 0x08000000


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
            print("  [PASS] %s" % name)
        else:
            self.failed += 1
            print("  [FAIL] %s  %s" % (name, detail))


def read(path):
    with io.open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def port_open(port=PORT, timeout=0.5):
    try:
        s = socket.create_connection(("127.0.0.1", port), timeout)
        s.close()
        return True
    except Exception:
        return False


def start_server(log_path):
    """前台常驻方式启动服务端；stdin 保持打开，避免控制台线程 EOF 退出。"""
    fo = io.open(log_path, "wb")
    p = subprocess.Popen([SERVER_EXE], cwd=SERVER_DIR, stdin=subprocess.PIPE,
                         stdout=fo, stderr=subprocess.STDOUT,
                         creationflags=CREATED)
    for _ in range(150):
        if port_open():
            return p, fo, True
        if p.poll() is not None:
            fo.close()
            return None, None, False
        time.sleep(0.2)
    fo.close()
    p.kill()
    return None, None, False


def stop_server(p, fo):
    if not p:
        return
    try:
        p.terminate()
        p.wait(timeout=8)
    except Exception:
        try:
            p.kill()
        except Exception:
            pass
    try:
        if fo:
            fo.close()
    except Exception:
        pass


def start_client(args, log_path):
    fo = io.open(log_path, "wb")
    p = subprocess.Popen([HEADLESS] + args, cwd=CLIENT_BIN, stdout=fo,
                         stderr=subprocess.STDOUT, creationflags=CREATED)
    return p, fo


def wait_file(path, timeout=45):
    end = time.time() + timeout
    while time.time() < end:
        if os.path.isfile(path):
            txt = read(path).strip()
            if txt:
                return txt
        time.sleep(0.2)
    return ""


def wait_all(paths, pattern, timeout=90):
    rx = re.compile(pattern)
    end = time.time() + timeout
    while time.time() < end:
        if all(os.path.isfile(p) and rx.search(read(p)) for p in paths):
            return True
        time.sleep(0.3)
    return False


def parse_ask_state(path):
    out = []
    if not os.path.isfile(path):
        return out
    rx = re.compile(
        r"ask_state seq=(\d+) decider=(-?\d+) actor=(-?\d+) ask_type=(-?\d+) "
        r"timeout_ms=(-?\d+) turn=(-?\d+) phase=(-?\d+)")
    for line in read(path).splitlines():
        m = rx.search(line)
        if m:
            out.append(tuple(int(x) for x in m.groups()))
    return out


def main():
    r = Checker()
    if not os.path.isfile(SERVER_EXE) or not os.path.isfile(HEADLESS):
        print("BLOCKED: 缺少真机前置")
        print("  server   : %s  %s" % ("OK" if os.path.isfile(SERVER_EXE) else "MISS", SERVER_EXE))
        print("  headless : %s  %s" % ("OK" if os.path.isfile(HEADLESS) else "MISS", HEADLESS))
        return 2

    if os.path.isdir(WORK):
        shutil.rmtree(WORK)
    os.makedirs(WORK)
    server_log = os.path.join(WORK, "server.log")
    tag = time.strftime("%H%M%S")
    procs = []
    files = []
    srv, srv_fo, srv_owned = None, None, False
    try:
        # ------------------------------------------------------------------
        print("\n== V14-5 8 人身份局 AskStatePush 全场广播 ==")
        if port_open():
            print("  复用已在 %d 端口运行的服务端" % PORT)
        else:
            srv, srv_fo, ok = start_server(server_log)
            srv_owned = True
            r.check("V14-5-0/真实服务端启动并监听 %d" % PORT, ok)
            if not ok:
                print("BLOCKED: 服务端未能在 30s 内监听 %d" % PORT)
                return 2

        room_file = os.path.join(WORK, "room_id.txt")
        if os.path.isfile(room_file):
            os.remove(room_file)
        host_args = [
            "--host", "127.0.0.1", "--port", str(PORT),
            "--user", "c14host_%s@test.com" % tag, "--password", "C14passw0rd!",
            "--auto-register", "--mode", "identity_normal", "--room-role", "host",
            "--expect-players", "8", "--rounds", "1", "--max-rounds", "20000",
            "--room-timeout", "90", "--auto-play", "--room-id-output", room_file,
        ]
        host_log = os.path.join(WORK, "host.log")
        p, f = start_client(host_args, host_log)
        procs.append(p)
        files.append(f)
        room_id = wait_file(room_file, 50)
        r.check("V14-5-1/房主建房并输出 room_id", bool(room_id), "room_id=%r" % room_id)
        if not room_id:
            return 1

        guest_logs = []
        for i in range(7):
            log = os.path.join(WORK, "guest%d.log" % i)
            guest_logs.append(log)
            args = [
                "--host", "127.0.0.1", "--port", str(PORT),
                "--user", "c14g%d_%s@test.com" % (i, tag), "--password", "C14passw0rd!",
                "--auto-register", "--mode", "identity_normal", "--room-role", "guest",
                "--room-id", room_id, "--expect-players", "8", "--rounds", "1",
                "--max-rounds", "20000", "--room-timeout", "90", "--auto-play",
            ]
            gp, gf = start_client(args, log)
            procs.append(gp)
            files.append(gf)

        logs = [host_log] + guest_logs
        got = wait_all(logs, r"ask_state seq=\d+", timeout=100)
        r.check("V14-5-2/8 个真人座位都进入对局并收到 ask_state", got,
                "未收到的日志: %s" % [os.path.basename(x) for x in logs
                                      if not parse_ask_state(x)])
        time.sleep(4)  # 多收几帧，便于按 seq 对齐
        per = {os.path.basename(x): parse_ask_state(x) for x in logs}

        # 同一 seq 至少两个客户端（必有一端不是 decider）收到，且字段一致
        by_seq = {}
        for name, rows in per.items():
            for row in rows:
                by_seq.setdefault(row[0], []).append((name, row))
        best = None
        for seq, items in by_seq.items():
            clients = set(n for n, _ in items)
            if best is None or len(clients) > len(best[1]):
                best = (seq, clients, items)
        multi = best is not None and len(best[1]) >= 2
        r.check("V14-5-3/同一 Ask 被至少两个客户端收到（含非 decider 座位）",
                multi, "seq=%s clients=%s" % (
                    best[0] if best else None, sorted(best[1]) if best else []))
        if multi:
            seq, clients, items = best
            rows = [row for _, row in items]
            sig = set((row[1], row[2], row[3], row[5], row[6]) for row in rows)
            r.check("V14-5-4/decider/actor/ask_type/turn/phase 全场一致",
                    len(sig) == 1, "不一致: %s" % list(sig)[:4])
            touts = [row[4] for row in rows]
            r.check("V14-5-5/timeout_ms 全场差 ≤1s",
                    (max(touts) - min(touts)) <= 1000,
                    "min=%d max=%d" % (min(touts), max(touts)))
            # 脱敏：ask_state 日志恰好 7 个字段，不含 options/cards/heroes
            leaked = []
            for name in clients:
                for line in read(os.path.join(WORK, name)).splitlines():
                    if "ask_state seq=" in line and (
                            "options=" in line or "cards=" in line
                            or "heroes=" in line or "hand=" in line):
                        leaked.append(line)
            r.check("V14-5-6/AskStatePush 无私有选项/牌/候选武将字段",
                    not leaked, str(leaked[:2]))
            r.check("V14-5-7/广播覆盖 8 个真人座位",
                    len(clients) >= 8, "实际收到端数=%d" % len(clients))

        all_text = "\n".join(read(x) for x in logs)
        r.check("V14-5-8/全程无 version_mismatch", "version_mismatch" not in all_text)
        r.check("V14-5-9/全程无 fp_mismatch", "fp_mismatch" not in all_text)

        # ------------------------------------------------------------------
        print("\n== V14-7 / V14-8 倒计时同步与归零请离（复用第 6 章真机门禁） ==")
        for p in procs:
            try:
                p.terminate()
            except Exception:
                pass
        for p in procs:
            try:
                p.wait(timeout=8)
            except Exception:
                try:
                    p.kill()
                except Exception:
                    pass
        for f in files:
            try:
                f.close()
            except Exception:
                pass
        procs, files = [], []

        # 房间可能残留；重启服务端得到干净状态
        stop_server(srv, srv_fo)
        srv, srv_fo, ok = start_server(server_log)
        srv_owned = True
        r.check("V14-7-0/服务端重启到干净房间状态", ok)
        if not ok:
            print("BLOCKED: 服务端重启失败")
            return 2

        manual = os.path.join(HERE, "check_s10_ch6_manual.py")
        cmd = [sys.executable, manual, "--headless", HEADLESS,
               "--server-log", server_log, "--m6-8"]
        p = subprocess.run(cmd, cwd=CLIENT, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=360)
        mout = (p.stdout or b"").decode("utf-8", "replace")
        with io.open(os.path.join(WORK, "ch6_manual_m6_7_8.out.txt"), "w",
                     encoding="utf-8") as fo:
            fo.write(mout)
        r.check("V14-7-1/第 6 章 M6-7 双端 room_timer 采样通过",
                p.returncode == 0 and "M6-7" in mout and "FAIL" not in mout,
                mout[-600:])
        r.check("V14-8-1/第 6 章 M6-8 归零请离真机门禁通过",
                p.returncode == 0 and "M6-8" in mout and "FAIL" not in mout,
                mout[-600:])
        m = re.search(r"结果：(\d+) 通过 / (\d+) 失败", mout)
        r.check("V14-7-2/真机门禁失败数为 0", bool(m) and int(m.group(2)) == 0,
                m.group(0) if m else "未找到汇总行")

    finally:
        for p in procs:
            try:
                p.terminate()
            except Exception:
                pass
        for p in procs:
            try:
                p.wait(timeout=5)
            except Exception:
                try:
                    p.kill()
                except Exception:
                    pass
        for f in files:
            try:
                f.close()
            except Exception:
                pass
        if srv_owned:
            stop_server(srv, srv_fo)

    print("\n== 汇总 ==")
    print("通过 %d / 失败 %d（证据：%s）" % (r.passed, r.failed, WORK))
    if r.failed:
        print("结果：FAIL")
        return 1
    print("结果：PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
