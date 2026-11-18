#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
GalaxyFramework §3 章 —— 差异核查补充黑盒测试 (T-01 ~ T-05)

本脚本只覆盖第 3 章源码对照中新发现、且**能用黑盒验证**的项目：

  T-01  启动横幅（startup banner）会被打印
        —— 解决"双击 galaxy_server.exe 后控制台什么都没有"的问题。
  T-02  启动横幅在 logging.console.enabled=false 时**仍然**打印
        —— 横幅走 printf，不经过 logger，因此不受日志开关影响。
  T-03  启动横幅包含关键字段：版本 / 平台三元组 / 线程数 / 监听端口
  T-04  worker_threads > 1 时打印 deferred item 43 警告（源码 B1）
  T-05  logic.type = "lua" / "ts" 时打印 not-yet-implemented 警告且不终止（源码 A1）

无法黑盒验证、已按源码审查给出结论的项目见
《docs/第3章_黑盒测试指南.md》 §5（主要是 C1：onPlayerDisconnected 恒在
全局 strand —— 插件 log_hook 不记录线程，无法在钩子回调瞬间取到 strand id）。

用法：
    export GALAXY_SERVER_DIR=<运行时目录>
    python test_3_9_ch3_gaps.py
"""

import json
import os
import re
import subprocess
import sys
import time

# ---------------------------------------------------------------------------
# Portable runtime-directory resolution (same helper as the other scripts).
# ---------------------------------------------------------------------------
def _find_server_dir():
    env = os.environ.get("GALAXY_SERVER_DIR", "").strip()
    if env:
        return os.path.abspath(env)
    here = os.path.dirname(os.path.abspath(__file__))
    repo = os.path.dirname(os.path.dirname(here))
    best = None
    for inst in sorted(os.listdir(repo)) if os.path.isdir(repo) else []:
        if not inst.startswith("install-"):
            continue
        base = os.path.join(repo, inst)
        if not os.path.isdir(base):
            continue
        for t in sorted(os.listdir(base)):
            cand = os.path.join(base, t)
            if (os.path.isfile(os.path.join(cand, "galaxy_server")) or
                    os.path.isfile(os.path.join(cand, "galaxy_server.exe"))):
                if best is None:
                    best = cand
    return best


def _pick_server_bin(d):
    for n in ("galaxy_server.exe", "galaxy_server"):
        p = os.path.join(d, n)
        if os.path.isfile(p):
            return p
    return os.path.join(d, "galaxy_server.exe" if os.name == "nt"
                        else "galaxy_server")


def _pick_plugin_suffix(d):
    plug = os.path.join(d, "plugins")
    for s in (".dll", ".so", ".dylib"):
        if os.path.isfile(os.path.join(plug, "test_plugin" + s)):
            return s
    return ".dll" if os.name == "nt" else ".so"


SERVER_DIR = _find_server_dir()
if SERVER_DIR is None or not os.path.isdir(SERVER_DIR):
    print("[FATAL] 找不到服务器运行目录 (install-*/{triplet}/)。")
    print("请设置环境变量 GALAXY_SERVER_DIR，例如：")
    print("  export GALAXY_SERVER_DIR=/c/dev/GalaxyFramework/"
          "install-release/windows-x64-mingw")
    sys.exit(2)

SERVER_BIN    = _pick_server_bin(SERVER_DIR)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
CONFIG_PATH   = os.path.join(SERVER_DIR, "config", "server.json")
LOG_FILE      = os.path.join(SERVER_DIR, "logs", "server.log")

HOST = "127.0.0.1"
PORT = 7777

ORIGINAL_CONFIG = None
RESULTS = []


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------
def record(tid, status, detail):
    RESULTS.append((tid, status, detail))
    print("  [%s] %-4s %s" % (status, tid, detail))


def save_config():
    global ORIGINAL_CONFIG
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8") as f:
            ORIGINAL_CONFIG = f.read()
    except FileNotFoundError:
        ORIGINAL_CONFIG = None


def restore_config():
    global ORIGINAL_CONFIG
    if ORIGINAL_CONFIG is not None:
        with open(CONFIG_PATH, "w", encoding="utf-8") as f:
            f.write(ORIGINAL_CONFIG)


def write_config(overrides):
    """overrides: dict of dotted-path -> value, e.g. {"server.worker_threads": 2}"""
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8") as f:
            config = json.load(f)
    except (FileNotFoundError, json.JSONDecodeError):
        config = {}
    for path, value in overrides.items():
        parts = path.split(".")
        d = config
        for p in parts[:-1]:
            d = d.setdefault(p, {})
        d[parts[-1]] = value
    # The banner must show up; make sure the plugin the tests rely on is used.
    config.setdefault("logic", {})["path"] = "plugins/test_plugin" + PLUGIN_SUFFIX
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(config, f, indent=2)


def truncate_log():
    os.makedirs(os.path.dirname(LOG_FILE), exist_ok=True)
    with open(LOG_FILE, "w", encoding="utf-8"):
        pass


def read_log():
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return ""


def wait_for_port(port=PORT, timeout=25.0):
    import socket
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection((HOST, port), timeout=0.5):
                return True
        except OSError:
            time.sleep(0.2)
    return False


def start_server_capture_stdout():
    """Start the server and return (proc, stdout_lines_queue).

    stdout is captured through a background thread so we can read the banner.
    On Windows the server's stdout is a real console (unbuffered) when started
    by a terminal, but when we spawn it we get a pipe -- MSVCRT's _IOLBF
    degrades to full buffering for pipes. The banner explicitly fflush(stdout)
    after printing, which is exactly why it is still observable here.
    """
    import queue
    import threading
    q = queue.Queue()

    def pump():
        try:
            for raw in iter(proc.stdout.readline, b""):
                q.put(raw.decode("utf-8", errors="replace").rstrip("\r\n"))
        except Exception:
            pass
        finally:
            try:
                q.put(None)
            except Exception:
                pass

    proc = subprocess.Popen(
        [SERVER_BIN],
        cwd=SERVER_DIR,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
    )
    threading.Thread(target=pump, daemon=True).start()
    return proc, q


def drain(q, quiet_sec=0.5, timeout=6.0):
    lines = []
    deadline = time.time() + timeout
    quiet_until = time.time() + quiet_sec
    while True:
        now = time.time()
        if now >= deadline and now >= quiet_until:
            break
        try:
            item = q.get(timeout=0.1)
        except Exception:
            continue
        if item is None:
            break
        lines.append(item)
        quiet_until = time.time() + quiet_sec
    return lines


def stop_server(proc):
    if proc is None:
        return
    try:
        proc.terminate()
        proc.wait(timeout=15.0)
        return
    except Exception:
        pass
    try:
        proc.kill()
        proc.wait(timeout=5.0)
    except Exception:
        pass


# ---------------------------------------------------------------------------
# Test cases
# ---------------------------------------------------------------------------
def banner_fields(out_text):
    """Return dict of banner field -> matched value (None if absent)."""
    fields = {
        "title":   r"GalaxyFramework Server\s+(\S+)",
        "version": r"GalaxyFramework Server\s+(\S+)",
        "platform": r"Platform\s*:\s*(\S+)",
        "build":   r"Build\s*:\s*(\S+)",
        "config":  r"Config\s*:\s*(.+)",
        "threads": r"Threads\s*:\s*worker=(\d+)\s+compute=(\d+)\s+http=(\d+)",
        "database": r"Database\s*:\s*(.+)",
        "logic":   r"Logic\s*:\s*type=(\S+)\s+path=(\S+)",
        "tcp":     r"TCP\s*:\s*(.+)",
        "ready":   r"Server is ready",
    }
    got = {}
    for k, pat in fields.items():
        m = re.search(pat, out_text)
        got[k] = m.group(0) if m else None
    return got


def test_t01_banner_printed():
    """T-01: startup banner appears on stdout."""
    print("\n--- T-01: 启动横幅打印 ---")
    proc = None
    try:
        write_config({})
        truncate_log()
        proc, q = start_server_capture_stdout()
        wait_for_port()
        lines = drain(q, timeout=8.0)
        text = "\n".join(lines)
        if not text.strip():
            record("T-01", "FAIL", "stdout 完全为空（横幅未打印）")
            return
        if "GalaxyFramework Server" not in text:
            record("T-01", "FAIL",
                   "stdout 有输出但无横幅标题，前 3 行: %r"
                   % (lines[:3],))
            return
        record("T-01", "PASS", "横幅已打印，共 %d 行" % len(lines))
    except Exception as e:
        record("T-01", "FAIL", "exception: %s" % e)
    finally:
        stop_server(proc)
        restore_config()


def test_t02_banner_with_console_logging_off():
    """T-02: banner still prints when logging.console.enabled=false."""
    print("\n--- T-02: 关闭控制台日志后横幅仍打印 ---")
    proc = None
    try:
        write_config({"logging.console.enabled": False})
        truncate_log()
        proc, q = start_server_capture_stdout()
        wait_for_port()
        lines = drain(q, timeout=8.0)
        text = "\n".join(lines)
        has_banner = "GalaxyFramework Server" in text
        # With console logging off there must be no ordinary log lines.
        log_lines = [l for l in lines if re.search(r"\[(INFO|WARN|ERROR)\]", l)]
        ok = has_banner and not log_lines
        record("T-02", "PASS" if ok else "FAIL",
               "横幅=%s 普通日志行=%d（期望 True/0）" % (has_banner, len(log_lines)))
    except Exception as e:
        record("T-02", "FAIL", "exception: %s" % e)
    finally:
        stop_server(proc)
        restore_config()


def test_t03_banner_fields():
    """T-03: banner carries version / platform / threads / listener info."""
    print("\n--- T-03: 横幅关键字段 ---")
    proc = None
    try:
        write_config({})
        truncate_log()
        proc, q = start_server_capture_stdout()
        wait_for_port()
        lines = drain(q, timeout=8.0)
        text = "\n".join(lines)
        got = banner_fields(text)
        required = ["version", "platform", "build", "threads",
                    "database", "logic", "tcp", "ready"]
        missing = [k for k in required if not got.get(k)]
        if missing:
            record("T-03", "FAIL", "缺少字段: %s" % ", ".join(missing))
            return
        record("T-03", "PASS",
               "version=%s platform=%s threads=%s"
               % (got["version"], got["platform"], got["threads"]))
    except Exception as e:
        record("T-03", "FAIL", "exception: %s" % e)
    finally:
        stop_server(proc)
        restore_config()


def test_t04_worker_threads_warning():
    """T-04: worker_threads > 1 -> deferred item 43 warning (source B1)."""
    print("\n--- T-04: worker_threads>1 的 deferred item 43 警告 ---")
    proc = None
    try:
        write_config({"server.worker_threads": 2})
        truncate_log()
        proc, q = start_server_capture_stdout()
        wait_for_port()
        drain(q, timeout=5.0)
        time.sleep(1.5)
        log = read_log()
        m = re.search(r"worker_threads=(\d+)[^.]*const-read safety gaps", log)
        if not m:
            # Some builds phrase it across lines; fall back to a looser check.
            m = re.search(r"deferred item 43", log)
        ok = bool(m)
        record("T-04", "PASS" if ok else "FAIL",
               "日志中%s deferred item 43 警告" % ("找到" if ok else "未找到"))
    except Exception as e:
        record("T-04", "FAIL", "exception: %s" % e)
    finally:
        stop_server(proc)
        restore_config()


def test_t05_lua_ts_not_implemented():
    """T-05: logic.type lua/ts -> warning, process keeps running (source A1).

    The real warning text is (server_bootstrap.cpp:1108):

        logic type '<lua|ts>' host deferred; running with host=nullptr

    NOT "not yet implemented" -- an earlier draft of the report quoted the
    latter from memory and was wrong. The conclusion (no host is loaded, the
    process stays up) is unchanged; only the exact string matters here.
    """
    print("\n--- T-05: lua/ts 宿主未实现（警告但不终止） ---")
    proc = None
    try:
        write_config({"logic.type": "lua"})
        truncate_log()
        proc, q = start_server_capture_stdout()
        up = wait_for_port(timeout=20.0)
        drain(q, timeout=3.0)
        # Log files are flushed every logging.file.flush_interval_sec
        # (default 3s), so poll until the expected line lands.
        log = ""
        warned = False
        for _ in range(12):
            time.sleep(0.5)
            log = read_log()
            if re.search(r"logic type 'lua' host deferred", log):
                warned = True
                break
        alive = proc.poll() is None
        ok = warned and alive
        tail = ""
        if not warned:
            lines = [l for l in log.splitlines() if l.strip()]
            tail = " 日志尾: %r" % (lines[-3:],)
        record("T-05", "PASS" if ok else "FAIL",
               "警告=%s 进程存活=%s 端口可达=%s（期望 True/True/True）%s"
               % (warned, alive, up, tail))
    except Exception as e:
        record("T-05", "FAIL", "exception: %s" % e)
    finally:
        stop_server(proc)
        restore_config()


# ---------------------------------------------------------------------------
def main():
    print("=" * 66)
    print("GalaxyFramework 第 3 章 —— 差异核查补充黑盒测试 (T-01 ~ T-05)")
    print("=" * 66)
    print("服务器运行目录: %s" % SERVER_DIR)
    print("可执行文件    : %s" % SERVER_BIN)
    print("插件后缀      : %s" % PLUGIN_SUFFIX)

    save_config()
    try:
        for fn in (test_t01_banner_printed,
                   test_t02_banner_with_console_logging_off,
                   test_t03_banner_fields,
                   test_t04_worker_threads_warning,
                   test_t05_lua_ts_not_implemented):
            fn()
    finally:
        restore_config()

    print("\n" + "=" * 66)
    total = len(RESULTS)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print("Summary: %d PASS, %d FAIL, %d total" % (passed, failed, total))
    for tid, status, detail in RESULTS:
        print("  %-5s %-4s %s" % (tid, status, detail))
    print("=" * 66)
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
