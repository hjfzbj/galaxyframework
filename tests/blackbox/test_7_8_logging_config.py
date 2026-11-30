#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""GalaxyFramework 第 7 章（日志系统）与第 8 章（框架配置）黑盒测试

第 7 章 —— 日志系统（L-01 ~ L-08）
  L-01  日志格式：UTC 时间戳 + 级别 + 模块 + 线程标识
  L-02  插件 log API 五个级别的 marker 均落盘
  L-03  级别过滤：global_level 生效（低于该级别的记录不落盘）
  L-04  would_log API 随 global_level 返回
  L-05  parse_level API（"INFO" -> 1，"invalid" -> 失败）
  L-06  logging.enabled=false 时不创建日志文件、日志线程不启动
  L-07  日志文件权限 owner-only（POSIX 0600）
  L-08  C1 修复：logging.enabled=false 时 reload 不重建 sink

第 8 章 —— 框架配置（C-01 ~ C-04）
  C-01  默认配置生效（关键默认值可从启动日志中读出）
  C-02  数值越界 -> 终止启动（禁止静默降级）
  C-03  边界内合法值 -> 正常启动
  C-04  reload 只热更新可热更项（级别/控制台匹配/聊天参数），需重启项被忽略

说明：
  - 需要多次以不同配置重启服务器，因此本脚本会自行拉起/关闭 galaxy_server。
  - Windows 下控制台命令（reload）无法从脚本注入（服务器用 _kbhit 读键盘），
    相关用例在 Windows 上自动转为源码静态检查或 SKIPPED；Linux 下全自动。
"""
import os
import re
import sys
import json
import time
import stat
import socket
import subprocess

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_6_1_api import (  # noqa: E402
    SERVER_DIR, SERVER_BIN,
    connect_tls, do_version_check, send_register, send_login, do_rpc,
)

HOST = "127.0.0.1"
PORT = 7777
CONFIG_PATH = os.path.join(SERVER_DIR, "config", "server.json")
LOG_FILE = os.path.join(SERVER_DIR, "logs", "server.log")
REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))

RESULTS = []
_SKIPPED = "SKIPPED"


def record(cid, ok, detail=""):
    status = _SKIPPED if ok is None else ("PASS" if ok else "FAIL")
    RESULTS.append((cid, status, detail))
    print("  [%s] %-5s %s" % (status, cid, detail))


# ---------------------------------------------------------------------------
# 基础设施
# ---------------------------------------------------------------------------
def _wait_for_port(port=PORT, timeout=25.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection((HOST, port), timeout=0.5):
                return True
        except OSError:
            time.sleep(0.3)
    return False


def _port_ready(port=PORT, timeout=1.0):
    try:
        with socket.create_connection((HOST, port), timeout=timeout):
            return True
    except OSError:
        return False


def load_config():
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8", errors="replace") as f:
            return json.load(f)
    except Exception:
        return {}


def save_config(cfg):
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(cfg, f, indent=2, ensure_ascii=False)


# The pristine config is snapshotted at start-up and restored before every
# case. Without this, overrides LEAK between cases: e.g. L-03 sets
# logging.global_level=ERROR, and a later case that only means to test
# defaults would still run at ERROR -- where the INFO line
# "worker_threads=1 compute_threads=1 http_threads=0" is filtered out and
# the test fails for the wrong reason.
_BASE_CONFIG = None
_USER_CONFIG = None


# Bounds copied from config_loader.cpp -- used only to sanity-check the
# pre-existing server.json before adopting it as the per-case baseline.
# NOTE: server.http_* numeric bounds are enforced ONLY when
# server.http_enabled=true (default is false since 2026-11-30); when the
# HTTP client is disabled those keys are ignored and 0 is legal.
_BASE_BOUNDS = {
    "server.worker_threads": (1, None),
    "server.compute_threads": (1, None),
    "server.http_threads": (1, None),
    "server.http_max_concurrent": (1, None),
    "server.http_max_response_size": (1, None),
    "server.max_message_size": (1, None),
    "server.handshake_timeout_sec": (1, None),
    "server.max_timers": (1, None),
    "server.shutdown_timeout_sec": (1, None),
    "server.global_strand_warn_threshold": (1, None),
    "server.tcp.port": (1, 65535),
    "server.ws.port": (1, 65535),
    "server.heartbeat_interval_sec": (1, None),
    "server.heartbeat_timeout_sec": (1, None),
    "security.access_token_expire_sec": (1, None),
    "security.refresh_token_expire_sec": (1, None),
    "security.bcrypt_cost": (4, 31),
    "security.compute_max_queue_size": (1, None),
    "matchmaker.default_required_players": (2, None),
    "room.max_players_limit": (2, None),
    "chat.max_message_length": (1, None),
    "logging.file.flush_interval_sec": (1, None),
}


def _out_of_range(cfg):
    """Return [(dotted_path, value)] for out-of-range fields (may be [])."""
    bad = []
    # server.http_* bounds apply only while the HTTP client is enabled
    # (config_loader.cpp: when http_enabled=false those keys are ignored
    # and may legally be omitted or 0).
    http_on = True
    try:
        http_on = bool(cfg.get("server", {}).get("http_enabled", False))
    except AttributeError:
        http_on = False
    for dotted, (lo, hi) in _BASE_BOUNDS.items():
        if not http_on and dotted.startswith("server.http_"):
            continue
        d = cfg
        ok = True
        for p in dotted.split("."):
            if not isinstance(d, dict) or p not in d:
                ok = False
                break
            d = d[p]
        if not ok:
            continue
        try:
            value = int(d)
        except (TypeError, ValueError):
            bad.append((dotted, d))
            continue
        if value < lo or (hi is not None and value > hi):
            bad.append((dotted, value))
    return bad


def _minimal_config():
    """A known-good minimal config: everything else falls back to defaults."""
    return {"logic": {"type": "cpp",
                      "path": "plugins/test_plugin" + _plugin_suffix()}}


def save_base_config():
    """Snapshot a SANITIZED baseline, and separately remember the user's file.

    Why sanitize: this script deliberately writes out-of-range values
    (C-02) and aborts the server. If a previous run was interrupted, or if
    the operator left a bad value behind, the on-disk server.json may be
    invalid at start-up. Adopting it verbatim as the baseline would then
    make EVERY subsequent case fail with "server failed to start" -- which
    is exactly what happened (C-02's last case left tcp.port=70000 behind).
    """
    global _BASE_CONFIG, _USER_CONFIG
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8", errors="replace") as fh:
            raw = fh.read()
    except OSError:
        raw = None
    _USER_CONFIG = raw

    cfg = None
    if raw:
        try:
            parsed = json.loads(raw)
            if isinstance(parsed, dict):
                cfg = parsed
        except ValueError:
            cfg = None

    if cfg is None:
        _BASE_CONFIG = json.dumps(_minimal_config(), ensure_ascii=False)
        print("  [warn] 现有 config/server.json 不是合法 JSON，"
              "本次使用最小默认配置作为基线")
        return

    bad = _out_of_range(cfg)
    if bad:
        base = _minimal_config()
        # Keep sections the operator plausibly customised (TLS paths etc.)
        # but drop the offending leaf values.
        for dotted, _value in bad:
            parts = dotted.split(".")
            d = cfg
            for p in parts[:-1]:
                if not isinstance(d, dict):
                    d = None
                    break
                d = d.get(p)
            if isinstance(d, dict) and parts[-1] in d:
                del d[parts[-1]]
        for key in ("server", "security", "logic"):
            if isinstance(cfg.get(key), dict):
                base.setdefault(key, {}).update(cfg[key])
        # Pin the baseline port so every case binds a known port. (C-03
        # probes other ports explicitly and restores afterwards.)
        base.setdefault("server", {}).setdefault("tcp", {})["port"] = PORT
        _BASE_CONFIG = json.dumps(base, ensure_ascii=False)
        print("  [warn] 现有 config/server.json 含越界值 (%s)；"
              "已剔除这些字段后作为基线，避免污染全部用例"
              % ", ".join("%s=%s" % (k, v) for k, v in bad))
        return

    cfg.setdefault("server", {}).setdefault("tcp", {})["port"] = PORT
    _BASE_CONFIG = json.dumps(cfg, ensure_ascii=False)


def restore_base_config():
    """Put the SANITIZED baseline back. Used between test cases."""
    if _BASE_CONFIG is None:
        return
    with open(CONFIG_PATH, "w", encoding="utf-8") as fh:
        fh.write(_BASE_CONFIG)


def restore_user_config():
    """Put the operator's original server.json back, verbatim. End of run."""
    if _USER_CONFIG is None:
        return
    with open(CONFIG_PATH, "w", encoding="utf-8") as fh:
        fh.write(_USER_CONFIG)


def current_port():
    """The port the server will actually bind, read from the config.

    Hard-coding 7777 was wrong: if server.json sets server.tcp.port to
    something else (a legit customisation, or a leftover from an earlier
    run), the server listens there while the test waits on 7777 and times
    out after 25s -- which is exactly what happened.
    """
    cfg = load_config()
    try:
        return int(cfg["server"]["tcp"]["port"])
    except (KeyError, TypeError, ValueError):
        return PORT


def write_config(overrides=None):
    """Restore the pristine config, then apply dotted-path overrides.

    Two things matter here:
      * setdefault -- an empty `{}` server.json must work (a plain
        config["logging"]["enabled"] = ... raises KeyError otherwise).
      * restore-first -- so overrides from earlier cases cannot leak in.
    """
    if _BASE_CONFIG is None:
        cfg = load_config()
    else:
        try:
            cfg = json.loads(_BASE_CONFIG)
        except ValueError:
            cfg = {}
    if not isinstance(cfg, dict):
        cfg = {}
    for dotted, value in (overrides or {}).items():
        parts = dotted.split(".")
        d = cfg
        for p in parts[:-1]:
            d = d.setdefault(p, {})
        d[parts[-1]] = value
    # Always point at the test plugin so its RPCs exist.
    cfg.setdefault("logic", {})["path"] = "plugins/test_plugin" + \
        _plugin_suffix()
    save_config(cfg)


def _plugin_suffix():
    plug = os.path.join(SERVER_DIR, "plugins")
    for s in (".dll", ".so", ".dylib"):
        if os.path.isfile(os.path.join(plug, "test_plugin" + s)):
            return s
    return ".dll" if os.name == "nt" else ".so"


def start_server(expect_fail=False, stdin_pipe=False, fail_timeout=20.0):
    kwargs = {
        "cwd": SERVER_DIR,
        "stdout": subprocess.DEVNULL,
        "stderr": subprocess.DEVNULL,
    }
    if stdin_pipe and os.name != "nt":
        kwargs["stdin"] = subprocess.PIPE
    else:
        kwargs["stdin"] = subprocess.DEVNULL
    if os.name == "nt":
        # CREATE_NEW_PROCESS_GROUP: gives the child its own process group so
        # GenerateConsoleCtrlEvent(CTRL_BREAK, pid) targets ONLY the child.
        # Without this, the pid is interpreted as a process-group id shared
        # with this Python process, so the CTRL_BREAK would also be delivered
        # to Python itself -- the script would appear to hang / abort.
        kwargs["creationflags"] = 0x00000200
    proc = subprocess.Popen([SERVER_BIN], **kwargs)
    if expect_fail:
        deadline = time.time() + fail_timeout
        while time.time() < deadline:
            if proc.poll() is not None:
                return None, proc.returncode
            time.sleep(0.3)
        return proc, 0
    if not _wait_for_port(current_port()):
        if proc.poll() is not None:
            return None, proc.returncode
        return None, -1
    time.sleep(0.3)
    return proc, 0


def stop_server(proc):
    if proc is None:
        return
    if proc.poll() is not None:
        return
    graceful = False
    if os.name == "nt":
        try:
            import ctypes
            # 1 == CTRL_BREAK_EVENT. Safe only because start_server() launched
            # the child with CREATE_NEW_PROCESS_GROUP (see above).
            ctypes.windll.kernel32.GenerateConsoleCtrlEvent(1, proc.pid)
            try:
                proc.wait(timeout=6.0)
                graceful = True
            except subprocess.TimeoutExpired:
                pass
        except Exception:
            pass
    else:
        try:
            proc.send_signal(15)  # SIGTERM
            try:
                proc.wait(timeout=6.0)
                graceful = True
            except subprocess.TimeoutExpired:
                pass
        except Exception:
            pass
    if not graceful and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
    # Wait until the port is actually free. Without this the NEXT test case
    # can connect to the OLD server (still listening) and silently validate
    # against the previous configuration.
    deadline = time.time() + 10.0
    port = current_port()
    while time.time() < deadline and _port_ready(port, timeout=0.5):
        time.sleep(0.3)
    time.sleep(0.3)


def remove_log():
    try:
        os.remove(LOG_FILE)
    except FileNotFoundError:
        pass
    except OSError as e:
        print("  [warn] 无法删除日志文件（可能被占用）: %s" % e)


def read_log():
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return ""


def wait_log(pattern, timeout=8.0, interval=0.3):
    rx = re.compile(pattern)
    deadline = time.time() + timeout
    while time.time() < deadline:
        m = rx.search(read_log())
        if m:
            return m
        time.sleep(interval)
    return None


def _as_text(r):
    if isinstance(r, (bytes, bytearray)):
        return bytes(r).decode("utf-8", errors="replace")
    return str(r)


def connect_and_login(tag="lg"):
    sock = connect_tls()
    do_version_check(sock)
    email = "%s_%d@example.com" % (tag, int(time.time() * 1000) % 1000000)
    password = "Test1234!"
    send_register(sock, email, password)
    send_login(sock, email, password)
    return sock


# ---------------------------------------------------------------------------
# 第 7 章：日志系统
# ---------------------------------------------------------------------------
def test_l01_format():
    """L-01: 日志格式为 YYYY-MM-DD HH:MM:SS.mmm [LEVEL] [module] [thread N]."""
    print("\n--- L-01: 日志格式 ---")
    # Any level works for a pure format check, but logging must be ON and at
    # least INFO so the file is guaranteed non-empty.
    write_config({"logging.enabled": True,
                  "logging.global_level": "INFO",
                  "logging.file.enabled": True})
    remove_log()
    proc, _ = start_server()
    if proc is None:
        _diag_start_failure(-1)
        record("L-01", False, "server failed to start")
        return
    try:
        m = wait_log(r"^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3} "
                     r"\[(DEBUG|INFO|WARN|ERROR|FATAL)\] \[.+\] \[thread \d+\] ",
                     timeout=10.0)
        if m:
            record("L-01", True, "格式匹配: %s" % m.group(0)[:60].strip())
        else:
            tail = read_log().strip().splitlines()[-1:] or ["(empty)"]
            record("L-01", False, "未匹配到预期格式; 末行=%s" % tail[0][:100])
    finally:
        stop_server(proc)


def test_l02_l03_levels_and_filter():
    """L-02: 插件 log API 五级别落盘; L-03: global_level 过滤生效."""
    print("\n--- L-02/L-03: 插件 log API 与级别过滤 ---")

    # --- L-02: global_level=DEBUG，五个 marker 都应出现 ---
    write_config({"logging.global_level": "DEBUG"})
    remove_log()
    proc, _ = start_server()
    if proc is None:
        _diag_start_failure(-1)
        record("L-02", False, "server failed to start")
        record("L-03", False, "server failed to start")
        return
    try:
        sock = connect_and_login("l02")
        do_rpc(sock, "test/log_levels")
        sock.close()
        # Poll ONCE for all markers (max 10s) instead of waiting 8s per level.
        rxs = {lvl: re.compile(r"\[%s\].*Api-07 %s log marker" % (lvl, lvl))
               for lvl in ("DEBUG", "INFO", "WARN", "ERROR")}
        found = {lvl: False for lvl in rxs}
        deadline = time.time() + 10.0
        while time.time() < deadline:
            text = read_log()
            for lvl, rx in rxs.items():
                if rx.search(text):
                    found[lvl] = True
            if all(found.values()):
                break
            time.sleep(0.3)
        missing = [k for k, v in found.items() if not v]
        record("L-02", not missing,
               "落盘级别=%s%s" % ([k for k, v in found.items() if v],
                                  "" if not missing else " 缺失=%s" % missing))
    finally:
        stop_server(proc)

    # --- L-03: global_level=ERROR，DEBUG/INFO/WARN 不应出现 ---
    write_config({"logging.global_level": "ERROR"})
    remove_log()
    proc, _ = start_server()
    if proc is None:
        record("L-03", False, "server failed to start")
        return
    try:
        sock = connect_and_login("l03")
        do_rpc(sock, "test/log_levels")
        sock.close()
        wait_log(r"Api-07 ERROR log marker", timeout=10.0)  # 等刷盘
        time.sleep(1.0)
        text = read_log()
        has_error = re.search(r"\[ERROR\].*Api-07 ERROR log marker", text)
        low = [lvl for lvl in ("DEBUG", "INFO", "WARN")
               if re.search(r"\[%s\].*Api-07 %s log marker" % (lvl, lvl), text)]
        ok = bool(has_error) and not low
        record("L-03", ok,
               "ERROR 落盘=%s 低级别误落盘=%s" % (bool(has_error), low or "无"))
    finally:
        stop_server(proc)
        restore_base_config()


def test_l04_would_log():
    """L-04: would_log API 随 global_level 返回 0/1。"""
    print("\n--- L-04: would_log API ---")
    write_config({"logging.global_level": "WARN"})
    proc, _ = start_server()
    if proc is None:
        _diag_start_failure(-1)
        record("L-04", False, "server failed to start")
        return
    try:
        sock = connect_and_login("l04")
        resp = do_rpc(sock, "test/would_log")
        sock.close()
        text = _as_text(resp)
        try:
            data = json.loads(text)
        except ValueError:
            record("L-04", False, "响应不是 JSON: %r" % text[:120])
            return
        # global_level=WARN(2): debug/info 应为 0，warn/error/fatal 应为 1
        expect = {"debug": 0, "info": 0, "warn": 1, "error": 1, "fatal": 1}
        bad = {k: (data.get(k), v) for k, v in expect.items()
               if data.get(k) != v}
        record("L-04", not bad,
               "global_level=WARN -> %s%s" % (
                   data, "" if not bad else " 不符=%s" % bad))
    finally:
        stop_server(proc)
        restore_base_config()


def test_l05_parse_level():
    """L-05: parse_level API 解析合法/非法级别名。"""
    print("\n--- L-05: parse_level API ---")
    write_config()
    proc, _ = start_server()
    if proc is None:
        _diag_start_failure(-1)
        record("L-05", False, "server failed to start")
        return
    try:
        sock = connect_and_login("l05")
        resp = do_rpc(sock, "test/parse_level")
        sock.close()
        text = _as_text(resp)
        try:
            data = json.loads(text)
        except ValueError:
            record("L-05", False, "响应不是 JSON: %r" % text[:120])
            return
        ok = (data.get("infoOk") == 1 and data.get("infoLevel") == 1
              and data.get("invalidOk") == 0)
        record("L-05", ok,
               "INFO->%s(ok=%s) invalid->ok=%s" % (
                   data.get("infoLevel"), data.get("infoOk"),
                   data.get("invalidOk")))
    finally:
        stop_server(proc)


def test_l06_logging_disabled():
    """L-06: logging.enabled=false -> 不启动日志线程、不创建日志文件。"""
    print("\n--- L-06: logging.enabled=false ---")
    write_config({"logging.enabled": False})
    remove_log()
    proc, _ = start_server()
    if proc is None:
        _diag_start_failure(-1)
        record("L-06", False, "server failed to start")
        restore_base_config()
        return
    try:
        time.sleep(2.0)
        exists = os.path.exists(LOG_FILE)
        # 服务器仍应正常监听（禁用日志不影响服务）
        alive = _port_ready(current_port())
        record("L-06", (not exists) and alive,
               "日志文件存在=%s 端口可达=%s（期望 False/True）"
               % (exists, alive))
    finally:
        stop_server(proc)
        restore_base_config()


def test_l07_file_permissions():
    """L-07: 日志文件权限 owner-only（POSIX 0600）。"""
    print("\n--- L-07: 日志文件权限 ---")
    if os.name == "nt":
        # Windows 没有 POSIX mode bits；restrict_file_permissions() 在
        # platform.cpp 的 _WIN32 分支是显式 no-op。该约束只能在 POSIX 上
        # 验证，Windows 下按源码审查结论处理（见差异清单 B/已核实项）。
        record("L-07", None,
               "Windows 无 POSIX 权限位（restrict_file_permissions 的 "
               "_WIN32 分支为 no-op）；请在 Linux 上验证 0600")
        return

    restore_base_config()
    remove_log()
    proc, _ = start_server()
    if proc is None:
        record("L-07", False, "server failed to start")
        return
    try:
        wait_log(r".", timeout=8.0)
        if not os.path.exists(LOG_FILE):
            record("L-07", False, "日志文件不存在")
            return
        mode = stat.S_IMODE(os.stat(LOG_FILE).st_mode)
        record("L-07", mode == 0o600,
               "mode=%s（期望 0600）" % oct(mode))
    finally:
        stop_server(proc)


def _read_or_empty(path):
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def test_l08_c1_reload_guard():
    """L-08 (C1): logging.enabled=false 时 reload 不重建 sink。

    Linux: 真的发 `reload` 命令并确认日志文件仍未被创建。
    Windows: 控制台命令无法从脚本注入（_kbhit 读键盘），转为源码静态检查
             —— 确认 set_console_enabled() 入口有 enabled_ 短路。
    """
    print("\n--- L-08 (C1): 禁用时 reload 不重建 sink ---")
    logger_cpp = os.path.join(REPO_ROOT, "src", "core", "log", "logger.cpp")
    src = _read_or_empty(logger_cpp)
    static_ok = bool(re.search(
        r"void\s+Logger::set_console_enabled\s*\([^)]*\)\s*\{[^}]*?"
        r"if\s*\(!enabled_\.load", src, re.DOTALL))
    print("  源码静态检查（set_console_enabled 入口短路）: %s" % static_ok)

    if os.name == "nt":
        record("L-08", static_ok,
               "Windows 无法注入控制台命令，按源码审查判定: "
               "set_console_enabled 入口 %s enabled_ 短路"
               % ("存在" if static_ok else "缺失"))
        return

    # Linux: 真 reload
    write_config({"logging.enabled": False,
                  "logging.file.enabled": True})
    remove_log()
    proc, _ = start_server(stdin_pipe=True)
    if proc is None:
        record("L-08", False, "server failed to start")
        write_config()
        return
    try:
        time.sleep(1.5)
        try:
            proc.stdin.write(b"reload\n")
            proc.stdin.flush()
        except Exception as e:
            record("L-08", False, "写入 reload 失败: %s" % e)
            return
        time.sleep(2.5)
        exists = os.path.exists(LOG_FILE)
        record("L-08", (not exists) and static_ok,
               "reload 后日志文件存在=%s（期望 False）; 源码短路=%s"
               % (exists, static_ok))
    finally:
        stop_server(proc)
        restore_base_config()


# ---------------------------------------------------------------------------
# 第 8 章：框架配置
# ---------------------------------------------------------------------------
def test_c01_defaults():
    """C-01: 默认配置生效。

    The "worker_threads=... compute_threads=... http_threads=..." line is
    emitted at INFO (server_bootstrap.cpp). So it is NOT enough to rely
    on whatever logging.global_level the operator's server.json carries: at
    WARN or above that line is filtered out and this case fails for the
    wrong reason (the earlier failure showed a log tail of only [WARN]
    lines). Force INFO and enable logging explicitly.

    http_threads=0: server.http_enabled defaults to FALSE (2026-11-30), so
    the HTTP thread pool is not started and the effective thread count is 0
    (the log line reports effective pool sizes, matching the banner).
    """
    print("\n--- C-01: 默认配置生效 ---")
    write_config({"logging.enabled": True,
                  "logging.global_level": "INFO",
                  "logging.file.enabled": True})
    remove_log()
    proc, _ = start_server()
    if proc is None:
        _diag_start_failure(-1)
        record("C-01", False, "server failed to start")
        return
    try:
        # 启动日志会打印 worker_threads/compute_threads/http_threads
        m = wait_log(r"worker_threads=(\d+) compute_threads=(\d+) "
                     r"http_threads=(\d+)", timeout=12.0)
        if not m:
            tail = _log_tail(6)
            record("C-01", False,
                   "未找到线程数日志行（该行是 INFO 级别，若 global_level "
                   "高于 INFO 会被过滤）; 日志尾部: %s"
                   % " | ".join(tail[-3:])[:300])
            return
        got = tuple(int(x) for x in m.groups())
        ok = got == (1, 1, 0)
        record("C-01", ok,
               "worker/compute/http=%s（期望 1/1/0，http 默认禁用）" % (got,))
    finally:
        stop_server(proc)


def test_c02_out_of_range():
    """C-02: 数值越界 -> 终止启动（禁止静默降级）。"""
    print("\n--- C-02: 越界值终止启动 ---")
    # (field, bad_value, rule, extra_overrides) -- http_max_response_size is
    # only bounds-checked while the HTTP client is enabled (http_enabled
    # defaults to false and disables validation of server.http_*), so that
    # case must flip http_enabled on for the check to apply.
    cases = [
        ("server.worker_threads", 0, ">= 1", {}),
        ("server.http_max_response_size", 0, ">= 1",
         {"server.http_enabled": True}),
        ("security.bcrypt_cost", 3, "4..31", {}),
        ("server.tcp.port", 70000, "1..65535", {}),
    ]
    all_ok = True
    details = []
    for field, bad_value, rule, extra in cases:
        overrides = dict(extra)
        overrides[field] = bad_value
        write_config(overrides)
        remove_log()
        proc, code = start_server(expect_fail=True)
        if proc is not None:
            stop_server(proc)
            all_ok = False
            details.append("%s=%s 未终止" % (field, bad_value))
            continue
        # 退出码非 0 即终止；MSVCRT abort() 表现为 0xC0000409
        ok = code != 0
        if not ok:
            all_ok = False
        details.append("%s=%s -> exit=%s" % (field, bad_value, code))
    write_config()
    record("C-02", all_ok, "; ".join(details))


def _diag_start_failure(code):
    """Explain why the server would not start: show config + log tail."""
    print("  [diag] 启动失败 (exit=%s), 等待端口=%d" % (code, current_port()))
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8", errors="replace") as fh:
            raw = fh.read()
        cfg = json.loads(raw)
        interesting = {}
        for dotted in ("server.worker_threads", "server.tcp.port",
                       "security.bcrypt_cost",
                       "server.http_max_response_size",
                       "logging.enabled", "logging.global_level",
                       "logic.path"):
            d = cfg
            ok = True
            for p in dotted.split("."):
                if not isinstance(d, dict) or p not in d:
                    ok = False
                    break
                d = d[p]
            if ok:
                interesting[dotted] = d
        if interesting:
            print("  [diag] 当前配置: %s" % interesting)
        bad = _out_of_range(cfg)
        if bad:
            print("  [diag] 检测到越界值: %s"
                  % ", ".join("%s=%s" % (k, v) for k, v in bad))
    except Exception as e:
        print("  [diag] 读取配置失败: %s" % e)
    tail = _log_tail(5)
    print("  [diag] 日志尾部: %s" % " | ".join(tail[-3:])[:300])


def _log_tail(n=8):
    lines = read_log().strip().splitlines()
    return lines[-n:] if lines else ["(empty)"]


def test_c03_boundary_ok():
    """C-03: 边界内合法值 -> 正常启动。

    Note: the framework's default port is 7777; 65535 is only probed to
    confirm the upper bound is accepted. If 65535 is already in use on the
    host, we fall back to the default port rather than failing the case.
    """
    print("\n--- C-03: 边界内合法值 ---")
    probe_port = 65535
    if _port_ready(probe_port, timeout=0.8):
        print("  [info] 端口 %d 已被占用，改用默认 7777 验证下边界" % probe_port)
        probe_port = None

    overrides = {"server.worker_threads": 1, "security.bcrypt_cost": 4}
    if probe_port:
        overrides["server.tcp.port"] = probe_port

    write_config(overrides)
    remove_log()
    proc, code = start_server()
    if proc is None:
        tail = _log_tail()
        record("C-03", False,
               "合法边界值无法启动 (exit=%s); 日志尾部: %s"
               % (code, " | ".join(tail[-3:])[:300]))
        restore_base_config()
        return
    port_note = "port=%d" % probe_port if probe_port else "port=默认7777"
    record("C-03", True,
           "worker_threads=1/bcrypt_cost=4/%s 启动成功" % port_note)
    stop_server(proc)
    restore_base_config()


def test_c04_reload_scope():
    """C-04: reload 只热更新可热更项。

    Linux: 写 stdin 执行 reload，日志应出现 "config reloaded" 且
           "restart-required items ... ignored"。
    Windows: 控制台命令无法注入 -> SKIPPED（需手工验证）。
    """
    print("\n--- C-04: reload 热更新范围 ---")
    if os.name == "nt":
        record("C-04", None,
               "Windows 无法注入控制台命令，需手工验证: 在服务器控制台输入 "
               "`reload`，应打印 'Config reloaded (log level, match params, "
               "chat params)' 并记 WARN 'restart-required items ... ignored'")
        return
    restore_base_config()
    remove_log()
    proc, _ = start_server(stdin_pipe=True)
    if proc is None:
        record("C-04", False, "server failed to start")
        return
    try:
        try:
            proc.stdin.write(b"reload\n")
            proc.stdin.flush()
        except Exception as e:
            record("C-04", False, "写入 reload 失败: %s" % e)
            return
        hot = wait_log(r"config reloaded: log level=", timeout=8.0)
        ignored = wait_log(r"restart-required items", timeout=8.0)
        record("C-04", bool(hot) and bool(ignored),
               "热更新日志=%s 需重启项忽略提示=%s"
               % (bool(hot), bool(ignored)))
    finally:
        stop_server(proc)


# ---------------------------------------------------------------------------
def main():
    print("=" * 62)
    print("GalaxyFramework 第 7 章（日志）与第 8 章（配置）黑盒测试")
    print("=" * 62)
    print("  服务器目录: %s" % SERVER_DIR)
    print("  可执行文件: %s" % SERVER_BIN)
    print("  日志文件  : %s" % LOG_FILE)
    if _port_ready(timeout=0.8):
        print("  [WARN] 端口 7777 已被占用，请先关闭正在运行的服务器")
        return 2

    save_base_config()
    write_config()
    print("  已快照原始 config/server.json（每个用例前自动恢复）")
    print("  基线监听端口: %d（从 config/server.json 读取）"
          % current_port())

    tests = [
        test_l01_format,
        test_l02_l03_levels_and_filter,
        test_l04_would_log,
        test_l05_parse_level,
        test_l06_logging_disabled,
        test_l07_file_permissions,
        test_l08_c1_reload_guard,
        test_c01_defaults,
        test_c02_out_of_range,
        test_c03_boundary_ok,
        test_c04_reload_scope,
    ]
    try:
        _run_tests(tests)
    except KeyboardInterrupt:
        print("\n[中断] 用户终止，正在恢复配置...")
        restore_user_config()
        print("\n" + "=" * 62)
        print("SUMMARY (中断)")
        print("=" * 62)
        for cid, status, detail in RESULTS:
            print("  %-6s %-8s %s" % (cid, status, detail))
        return 130
    except Exception:
        restore_user_config()
        raise

    print("\n" + "=" * 62)
    print("SUMMARY")
    print("=" * 62)
    total = len(RESULTS)
    passed = sum(1 for _, s_, _ in RESULTS if s_ == "PASS")
    failed = sum(1 for _, s_, _ in RESULTS if s_ == "FAIL")
    skipped = sum(1 for _, s_, _ in RESULTS if s_ == _SKIPPED)
    for cid, status, detail in RESULTS:
        print("  %-6s %-8s %s" % (cid, status, detail))
    print("\nTotal: %d  PASS: %d  FAIL: %d  SKIPPED: %d"
          % (total, passed, failed, skipped))
    restore_user_config()
    print("\n已恢复你原始的 config/server.json")
    return 0 if failed == 0 else 1


def _run_tests(tests):
    for i, t in enumerate(tests, 1):
        t0 = time.time()
        print("\n>>> [%d/%d] %s ..." % (i, len(tests), t.__name__))
        sys.stdout.flush()
        try:
            t()
        except Exception as e:
            import traceback
            traceback.print_exc()
            record(t.__name__, False, "exception: %s" % e)
        print("<<< [%d/%d] %s done in %.1fs"
              % (i, len(tests), t.__name__, time.time() - t0))
        sys.stdout.flush()


if __name__ == "__main__":
    sys.exit(main())
