#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""GalaxyFramework 日志质量黑盒测试（对标专业游戏服务器日志系统）

Q-01  启动 Logo/版本横幅固定在 stdout 最开头（不得被日志行插入/挤到中间）
Q-02  高并发日志下每行日志完整（多线程打印不得把一条日志拆散到多行）
Q-03  控制台颜色按级别着色（INFO=默认色、DEBUG=暗灰、WARN=黄、ERROR=红）
Q-04  stdout 重定向（非 TTY）时不得泄漏任何 ANSI 颜色转义序列

运行前提：
  - 安装目录 install-release/{triplet}/ 已部署（galaxy_server.exe + 运行时 DLL
    + plugins/ + config/server.json + certs/），见 docs/server_design.md §9.2.3。
  - 无其它 galaxy_server 占用 7777 端口。
  - Windows：Q-03 通过「隐藏控制台 + 读取控制台屏幕缓冲区属性」验证真实渲染色，
    需要 kernel32 控制台 API（本脚本自带 ctypes 实现，无第三方依赖）。

用法：
  python test_7_8b_log_quality.py
  （或设置 GALAXY_SERVER_DIR 指定安装目录）
"""
import os
import re
import sys
import json
import time
import socket
import subprocess
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_6_1_api import (  # noqa: E402
    SERVER_DIR, SERVER_BIN, PLUGIN_SUFFIX,
    connect_tls, do_version_check, send_register, send_login, do_rpc,
)

HOST = "127.0.0.1"
PORT = 7777
CONFIG_PATH = os.path.join(SERVER_DIR, "config", "server.json")
LOG_FILE = os.path.join(SERVER_DIR, "logs", "server.log")

RESULTS = []


def record(cid, ok, detail=""):
    status = "SKIPPED" if ok is None else ("PASS" if ok else "FAIL")
    RESULTS.append((cid, status, detail))
    print("  [%s] %-5s %s" % (status, cid, detail))


def save_config(cfg):
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(cfg, f, indent=2, ensure_ascii=False)


def load_config():
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8", errors="replace") as f:
            return json.load(f)
    except Exception:
        return {}


def read_log():
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except Exception:
        return ""


def remove_log():
    try:
        os.remove(LOG_FILE)
    except OSError:
        pass


def _wait_for_port(port=PORT, timeout=25.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection((HOST, port), timeout=0.5):
                return True
        except OSError:
            time.sleep(0.3)
    return False


def start_server(extra_flags=None):
    """Start galaxy_server.exe DIRECTLY from the install directory.

    The exe must run standalone on its bundled runtime DLLs (never launched
    inside an MSYS2 shell) — this is exactly how production and the rest of
    the black-box suite run it.

    stdout is drained by a reader thread: a pipe nobody reads fills its
    buffer and then BLOCKS the server's log thread (back-pressure), which
    would stall the whole logging pipeline during heavy-output tests.
    """
    env = dict(os.environ)
    env.pop("MSYSTEM", None)
    proc = subprocess.Popen(
        [SERVER_BIN] + (extra_flags or []),
        cwd=SERVER_DIR,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
    )
    chunks = []
    def _drain(stream, sink):
        try:
            while True:
                b = stream.read(4096)
                if not b:
                    break
                sink.append(b)
        except Exception:
            pass
    t_out = threading.Thread(target=_drain, args=(proc.stdout, chunks),
                             daemon=True)
    t_err = threading.Thread(target=_drain, args=(proc.stderr, chunks),
                             daemon=True)
    t_out.start()
    t_err.start()
    proc._q_chunks = chunks
    if not _wait_for_port():
        proc.poll() or proc.kill()
        return None
    return proc


def stop_server(proc):
    if proc is None:
        return
    proc.kill()
    try:
        proc.wait(timeout=5.0)
    except Exception:
        pass
    time.sleep(0.3)


def collected_stdout(proc):
    return b"".join(getattr(proc, "_q_chunks", [])).decode(
        "utf-8", errors="replace")


CANON = re.compile(
    r"^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3} "
    r"\[(DEBUG|INFO|WARN|ERROR|FATAL)\] \[.+\] \[thread \d+\] .*$")


# ---------------------------------------------------------------------------
# Q-01: startup logo pinned at the very top of stdout
# ---------------------------------------------------------------------------
def test_q01_logo_first():
    print("\n--- Q-01: 启动 Logo 固定在 stdout 开头 ---")
    remove_log()
    cfg = {"server": {"shutdown_timeout_sec": 600}}
    save_config(cfg)
    proc = start_server()
    if proc is None:
        record("Q-01", False, "server failed to start")
        return False
    try:
        time.sleep(3.0)
    finally:
        stop_server(proc)
    text = collected_stdout(proc)
    lines = text.splitlines()
    non_empty = [l for l in lines if l.strip()]
    if not non_empty:
        record("Q-01", False, "stdout 为空")
        return False
    # The very first content must be the logo block (a ==== frame + product
    # name + version). No log line may precede it.
    head = "\n".join(lines[:20])
    ok_first = non_empty[0].startswith("====")
    ok_logo = ("GalaxyFramework Server" in head and
               re.search(r"GalaxyFramework Server \d+\.\d+\.\d+", head))
    ok_art = "F  R  A  M  E  W  O  R  K" in head
    # any canonical log line before the logo block counts as pollution
    first_logo_end = None
    for i, l in enumerate(lines):
        if "Started  :" in l:
            first_logo_end = i
            break
    polluted = []
    if first_logo_end is not None:
        for l in lines[:first_logo_end]:
            if CANON.match(l.strip()):
                polluted.append(l.strip()[:60])
    ok = bool(ok_first and ok_logo and ok_art and not polluted)
    record("Q-01", ok,
           "首行=%r logo=%s art=%s 前置日志污染=%s" %
           (non_empty[0][:40], bool(ok_logo), bool(ok_art),
            polluted or "无"))
    return ok


# ---------------------------------------------------------------------------
# Q-02: every log line complete under concurrent load
# ---------------------------------------------------------------------------
def _stress_worker(idx, errors):
    try:
        sock = connect_tls()
        do_version_check(sock)
        ts = int(time.time() * 1000000) & 0xFFFFFF
        email = "q02_w%d_%d@test.galaxy" % (idx, ts)
        send_register(sock, email)
        send_login(sock, email)
        for _ in range(15):
            do_rpc(sock, "test/log_levels")
            do_rpc(sock, "test/would_log")
        sock.close()
    except Exception as e:  # noqa: BLE001
        errors.append("w%d: %s" % (idx, e))


def test_q02_line_integrity():
    print("\n--- Q-02: 并发日志行完整性 ---")
    remove_log()
    cfg = {
        "logging": {"global_level": "DEBUG"},
        "logic": {"path": "plugins/test_plugin" + PLUGIN_SUFFIX},
        "server": {"shutdown_timeout_sec": 600},
    }
    save_config(cfg)
    proc = start_server()
    if proc is None:
        record("Q-02", False, "server failed to start")
        return False
    try:
        errors = []
        threads = [threading.Thread(target=_stress_worker, args=(i, errors))
                   for i in range(8)]
        for t in threads:
            t.start()
        for t in threads:
            t.join(timeout=60.0)
        time.sleep(4.0)  # allow the async log queue to drain + flush
        text = read_log()
        lines = [l for l in text.splitlines() if l.strip()]
        bad = [l for l in lines if not CANON.match(l)]
        markers = len(re.findall(r"Api-07 \w+ log marker", text))
        ok = (not errors) and (not bad) and len(lines) > 50 and markers >= 40
        record("Q-02", ok,
               "行数=%d marker=%d 连接错误=%s 拆散/畸形行=%s" %
               (len(lines), markers, errors or "无",
                [b[:60] for b in bad[:3]] or "无"))
        return ok
    finally:
        stop_server(proc)


# ---------------------------------------------------------------------------
# Q-03: per-level console colour (Windows hidden-console attribute read)
# ---------------------------------------------------------------------------
# Expected Win32 console attributes (FOREGROUND_* bits):
#   INFO  -> 0x07 default grey      (terminal default, no colour)
#   DEBUG -> 0x08 dark grey (dim)
#   WARN  -> 0x0E bright yellow     (R|G|INTENSITY)
#   ERROR -> 0x0C bright red        (R|INTENSITY)
EXPECT_ATTR = {"INFO": 0x07, "DEBUG": 0x08, "WARN": 0x0E, "ERROR": 0x0C}


# The screen-buffer read runs in a SEPARATE helper process: it must call
# FreeConsole()/AttachConsole(), and detaching THIS test process from its
# console would kill its own stdout mid-report.
_HELPER_SOURCE = r'''
import ctypes, json, sys
from ctypes import wintypes

pid = int(sys.argv[1])
k32 = ctypes.WinDLL("kernel32", use_last_error=True)

class COORD(ctypes.Structure):
    _fields_ = [("X", ctypes.c_short), ("Y", ctypes.c_short)]
class SMALL_RECT(ctypes.Structure):
    _fields_ = [("Left", ctypes.c_short), ("Top", ctypes.c_short),
                ("Right", ctypes.c_short), ("Bottom", ctypes.c_short)]
class CSBI(ctypes.Structure):
    _fields_ = [("dwSize", COORD), ("dwCursorPosition", COORD),
                ("wAttributes", wintypes.WORD),
                ("srWindow", SMALL_RECT), ("dwMaximumWindowSize", COORD)]

k32.FreeConsole.restype = wintypes.BOOL
k32.AttachConsole.argtypes = [wintypes.DWORD]; k32.AttachConsole.restype = wintypes.BOOL
k32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                            wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD,
                            wintypes.HANDLE]
k32.CreateFileW.restype = wintypes.HANDLE
k32.GetConsoleScreenBufferInfo.argtypes = [wintypes.HANDLE, ctypes.POINTER(CSBI)]
k32.GetConsoleScreenBufferInfo.restype = wintypes.BOOL
k32.ReadConsoleOutputCharacterW.argtypes = [wintypes.HANDLE, wintypes.LPWSTR,
                                             wintypes.DWORD, COORD,
                                             ctypes.POINTER(wintypes.DWORD)]
k32.ReadConsoleOutputCharacterW.restype = wintypes.BOOL
k32.ReadConsoleOutputAttribute.argtypes = [wintypes.HANDLE,
                                           ctypes.POINTER(wintypes.WORD),
                                           wintypes.DWORD, COORD,
                                           ctypes.POINTER(wintypes.DWORD)]
k32.ReadConsoleOutputAttribute.restype = wintypes.BOOL
k32.CloseHandle.argtypes = [wintypes.HANDLE]
INVALID_HANDLE = ctypes.c_void_p(-1).value

k32.FreeConsole()
if not k32.AttachConsole(pid):
    print(json.dumps({"error": "AttachConsole failed: %d" % ctypes.get_last_error()}))
    sys.exit(0)
h = k32.CreateFileW("CONOUT$", 0xC0000000, 3, None, 3, 0, None)
if not h or h == INVALID_HANDLE:
    print(json.dumps({"error": "CreateFileW(CONOUT$) failed"}))
    sys.exit(0)
csbi = CSBI()
if not k32.GetConsoleScreenBufferInfo(h, ctypes.byref(csbi)):
    print(json.dumps({"error": "GetConsoleScreenBufferInfo failed"}))
    sys.exit(0)
cols, rows = csbi.dwSize.X, csbi.dwSize.Y
buf = ctypes.create_unicode_buffer(cols + 2)
attrbuf = (wintypes.WORD * (cols + 2))()
out = []
for y in range(min(rows, 400)):
    n = wintypes.DWORD(0); n2 = wintypes.DWORD(0)
    pos = COORD(0, y)
    if not k32.ReadConsoleOutputCharacterW(h, buf, cols, pos, ctypes.byref(n)):
        continue
    if not k32.ReadConsoleOutputAttribute(h, attrbuf, cols, pos, ctypes.byref(n2)):
        continue
    t = buf.value.rstrip()
    if t:
        out.append([t, int(attrbuf[min(n2.value, len(t)) - 1]) if t else -1])
k32.CloseHandle(h)
k32.FreeConsole()
print(json.dumps({"rows": out}))
'''


def _read_console_rows(pid):
    """Return [(text, mid_attr), ...] via the detached helper process."""
    import sys
    import subprocess as sp
    helper = sp.run([sys.executable, "-c", _HELPER_SOURCE, str(pid)],
                    capture_output=True, text=True, timeout=30,
                    creationflags=0x08000000)
    try:
        data = json.loads(helper.stdout.strip().splitlines()[-1])
    except Exception as e:  # noqa: BLE001
        return None, "helper output parse failed: %s / stdout=%r stderr=%r" % (
            e, helper.stdout[:200], helper.stderr[:200])
    if "error" in data:
        return None, data["error"]
    # Convert to the (text, per-cell attrs) shape used below: the helper
    # returns the attribute sampled at the LAST text cell of each row, which
    # is where the level tag colour lives as well (whole-line colouring).
    return [(t, [a] * len(t)) for t, a in data["rows"]], None


def test_q03_colors():
    print("\n--- Q-03: 控制台按级别着色（隐藏控制台 + 屏幕缓冲区属性）---")
    if os.name != "nt":
        record("Q-03", None, "仅 Windows 实现（POSIX 另走 ANSI 路径）")
        return None
    remove_log()
    cfg = {
        "logging": {"global_level": "DEBUG", "console": {"enabled": True,
                                                         "color": True}},
        "logic": {"path": "plugins/test_plugin" + PLUGIN_SUFFIX},
        "server": {"shutdown_timeout_sec": 600},
    }
    save_config(cfg)
    # CREATE_NO_WINDOW + close_fds: the child gets a REAL hidden console as
    # its stdio (TTY => colours on) without flashing a window, and no pipe
    # handles are inherited (which would otherwise capture stdout away from
    # the console).
    CREATE_NO_WINDOW = 0x08000000
    proc = subprocess.Popen(
        [SERVER_BIN], cwd=SERVER_DIR, close_fds=True,
        creationflags=CREATE_NO_WINDOW)
    try:
        if not _wait_for_port():
            record("Q-03", False, "server failed to start")
            return False
        # Emit one marker per level through the plugin log API.
        sock = connect_tls()
        do_version_check(sock)
        email = "q03_%d@test.galaxy" % (int(time.time()) % 1000000)
        send_register(sock, email)
        send_login(sock, email)
        do_rpc(sock, "test/log_levels")
        sock.close()
        time.sleep(4.0)  # flush interval + margin
        rows, err = _read_console_rows(proc.pid)
        if rows is None:
            record("Q-03", None, "无法读取控制台缓冲区: %s" % err)
            return None
        # Baseline = the attribute of the logo rows (written in the terminal's
        # DEFAULT colour before any coloured log line). INFO must match it.
        baseline = None
        for text, attrs in rows:
            if "GalaxyFramework Server" in text and attrs:
                baseline = attrs[-1] & 0x0F
                break
        if baseline is None:
            baseline = 0x07
        expect = dict(EXPECT_ATTR)
        expect["INFO"] = baseline
        found = {}
        for text, attrs in rows:
            for lvl in expect:
                needle = "Api-07 %s log marker" % lvl
                if needle in text and lvl not in found:
                    x = text.index(needle)
                    found[lvl] = (attrs[x] if x < len(attrs) else None)
        bad = []
        for lvl, exp in expect.items():
            got = found.get(lvl)
            if got is None:
                bad.append("%s=未找到" % lvl)
            elif (got & 0x0F) != exp:
                bad.append("%s=0x%02X(期望0x%02X)" % (lvl, got & 0x0F, exp))
        ok = not bad and set(found) == set(expect)
        record("Q-03", ok, "属性=%s %s" %
               ({k: "0x%02X" % (v & 0x0F) for k, v in found.items()},
                ("异常: " + ", ".join(bad)) if bad else "（INFO=默认色）"))
        return ok
    finally:
        stop_server(proc)


# ---------------------------------------------------------------------------
# Q-04: redirected stdout must contain no ANSI escapes
# ---------------------------------------------------------------------------
def test_q04_no_ansi_when_redirected():
    print("\n--- Q-04: 重定向输出无 ANSI 转义泄漏 ---")
    remove_log()
    cfg = {
        "logging": {"global_level": "DEBUG",
                    "console": {"enabled": True, "color": True}},
        "server": {"shutdown_timeout_sec": 600},
    }
    save_config(cfg)
    proc = start_server()
    if proc is None:
        record("Q-04", False, "server failed to start")
        return False
    try:
        time.sleep(3.0)
    finally:
        stop_server(proc)
    text = collected_stdout(proc)
    esc = re.findall(r"\x1b\[[0-9;]*m", text)
    ok = not esc and bool(text.strip())
    record("Q-04", ok, "stdout %d 字符, ANSI 转义=%s" %
           (len(text), esc[:5] if esc else "无"))
    return ok


def main():
    print("GalaxyFramework 日志质量测试")
    print("  SERVER_DIR = %s" % SERVER_DIR)
    print("  SERVER_BIN = %s" % SERVER_BIN)
    save_config({"server": {"shutdown_timeout_sec": 600}})
    try:
        test_q01_logo_first()
        test_q02_line_integrity()
        test_q03_colors()
        test_q04_no_ansi_when_redirected()
    finally:
        # restore a minimal sane config
        save_config({})
    print("\n==== SUMMARY ====")
    fails = 0
    for cid, status, detail in RESULTS:
        print("  %-5s %s  %s" % (status, cid, detail))
        if status == "FAIL":
            fails += 1
    print("RESULT: %s (%d failed)" % ("ALL PASS" if fails == 0 else "FAIL", fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
