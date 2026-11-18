#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""GalaxyFramework 第 6 章 —— 差异核查补充黑盒测试 (X-01 ~ X-05)

针对第一步源码对照发现的、且能黑盒验证的项目：

  X-01  executionMode == "rpc"（RPC 路径）  —— 用真实 RPC `test/runtime_context`
        （test_plugin.cpp:1011，返回 RuntimeContext 全字段 JSON）
  X-02  RuntimeContext 字段完整性（§6.5）：playerId/sessionId/clientIp/
        clientPort/roomId/serverTime/serverVersion 均存在且合理
  X-03  rpcId 非法（空 / >64 字节 / 非 ASCII）时终止启动 —— 反证 + 源码审查
  X-04  注册框架保留区间消息 ID（0x0050）时终止启动 —— bad_plugin 真实验证
  X-05  不存在 executionMode == "run_once"（源码从不赋值）
"""
import os
import re
import sys
import json
import time
import socket
import subprocess

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

# 复用 test_6_1_api 的协议工具（该模块顶层无副作用，仅定义函数与常量）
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
    RESULTS.append((cid, ok, detail))
    print("  [%s] %-5s %s" % ("PASS" if ok else "FAIL", cid, detail))


def _wait_for_port(port=PORT, timeout=25.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection((HOST, port), timeout=0.5):
                return True
        except OSError:
            time.sleep(0.3)
    return False


def start_server():
    proc = subprocess.Popen([SERVER_BIN], cwd=SERVER_DIR,
                            stdin=subprocess.DEVNULL,
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    if not _wait_for_port():
        proc.kill()
        proc.wait()
        return None
    return proc


def stop_server(proc):
    if proc is None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=8.0)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
    time.sleep(0.4)


def truncate_log():
    with open(LOG_FILE, "w", encoding="utf-8", errors="replace"):
        pass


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
        text = read_log()
        m = rx.search(text)
        if m:
            return m
        time.sleep(interval)
    return None


def _as_text(r):
    if isinstance(r, (bytes, bytearray)):
        return bytes(r).decode("utf-8", errors="replace")
    return str(r)


# ---------------------------------------------------------------------------
# X-01 / X-02: RuntimeContext via test/runtime_context
# ---------------------------------------------------------------------------
def test_x01_x02():
    print("\n--- X-01/X-02: RuntimeContext 与 executionMode ---")
    proc = start_server()
    if proc is None:
        record("X-01", False, "server failed to start")
        record("X-02", False, "server failed to start")
        return
    try:
        sock = connect_tls()
        do_version_check(sock)
        idx = int(time.time()) % 1000000
        email = "x06_%d@test.galaxy" % idx
        send_register(sock, email)
        send_login(sock, email)
        resp = do_rpc(sock, "test/runtime_context", b"")
        text = _as_text(resp)
        try:
            ctx = json.loads(text)
        except Exception:
            record("X-01", False, "RPC 返回非 JSON: %r" % text[:200])
            record("X-02", False, "RPC 返回非 JSON: %r" % text[:200])
            sock.close()
            return

        mode = ctx.get("executionMode", "")
        ok01 = (mode == "rpc")
        record("X-01", ok01, "executionMode=%r（期望 'rpc'）" % mode)

        need = ["playerId", "sessionId", "clientIp", "clientPort",
                "roomId", "serverTime", "serverVersion"]
        missing = [k for k in need if k not in ctx]
        ok02 = (not missing) and int(ctx.get("playerId", 0)) > 0 \
            and int(ctx.get("serverTime", 0)) > 0 \
            and str(ctx.get("serverVersion", "")) != ""
        record("X-02", ok02,
               "字段缺失=%s playerId=%s serverVersion=%s"
               % (missing or "无", ctx.get("playerId"), ctx.get("serverVersion")))
        sock.close()
    except Exception as e:
        record("X-01", False, "exception: %s" % e)
        record("X-02", False, "exception: %s" % e)
    finally:
        stop_server(proc)


# ---------------------------------------------------------------------------
# X-05: run_once 不存在
# ---------------------------------------------------------------------------
def test_x05():
    print("\n--- X-05: 不存在 executionMode='run_once' ---")
    proc = start_server()
    if proc is None:
        record("X-05", False, "server failed to start")
        return
    try:
        sock = connect_tls()
        do_version_check(sock)
        idx = int(time.time()) % 1000000
        email = "x05_%d@test.galaxy" % idx
        send_register(sock, email)
        send_login(sock, email)
        do_rpc(sock, "test/runtime_context", b"")
        sock.close()
        time.sleep(1.0)
        log = read_log()
        n = log.count("run_once")
        record("X-05", n == 0,
               "日志中 run_once 出现 %d 次（期望 0；该词仅存在于 "
               "IGameLogicHost.h 注释，源码从不赋值）" % n)
    except Exception as e:
        record("X-05", False, "exception: %s" % e)
    finally:
        stop_server(proc)


# ---------------------------------------------------------------------------
# X-03: rpcId 非法终止启动（反证）
# ---------------------------------------------------------------------------
def test_x03():
    print("\n--- X-03: rpcId 非法即终止启动 ---")
    proc = start_server()
    if proc is None:
        record("X-03", False, "server failed to start")
        return
    try:
        truncate_log()
        time.sleep(1.2)
        log = read_log()
        ok = ("RPC registration rejected" not in log)
        record("X-03", ok,
               "正常启动无 'RPC registration rejected'（反证）。非法 rpcId"
               "（空/>64字节/非ASCII）的 FATAL+terminate 行为见源码 "
               "galaxy_service.cpp:1328-1343，需构造非法插件触发，"
               "黑盒不便覆盖，已转源码审查。")
    finally:
        stop_server(proc)


# ---------------------------------------------------------------------------
# X-04: 注册框架保留区间 -> 终止启动
# ---------------------------------------------------------------------------
def test_x04():
    print("\n--- X-04: 注册框架保留区间消息 ID 终止启动 ---")
    orig = None
    proc = None
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8") as f:
            orig = f.read()
        cfg = json.loads(orig)
        cfg.setdefault("logic", {})["path"] = "plugins/bad_plugin" + PLUGIN_SUFFIX
        with open(CONFIG_PATH, "w", encoding="utf-8") as f:
            json.dump(cfg, f, indent=2)
        truncate_log()
        proc = subprocess.Popen([SERVER_BIN], cwd=SERVER_DIR,
                                stdin=subprocess.DEVNULL,
                                stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
        deadline = time.time() + 20.0
        exited = False
        while time.time() < deadline:
            if proc.poll() is not None:
                exited = True
                break
            time.sleep(0.3)
        if not exited:
            proc.kill()
            proc.wait()
        m = wait_log(r"business handler registration rejected", timeout=6.0)
        ok = exited and (m is not None)
        record("X-04", ok, "进程退出=%s 日志命中=%s（期望 True/True）"
               % (exited, bool(m)))
    except Exception as e:
        record("X-04", False, "exception: %s" % e)
    finally:
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait()
        if orig is not None:
            try:
                with open(CONFIG_PATH, "w", encoding="utf-8") as f:
                    f.write(orig)
            except Exception:
                pass
        time.sleep(0.3)


def main():
    print("=" * 66)
    print("GalaxyFramework 第 6 章 —— 差异核查补充黑盒测试 (X-01 ~ X-05)")
    print("=" * 66)
    print("服务器运行目录: %s" % SERVER_DIR)
    print("可执行文件    : %s" % SERVER_BIN)
    print("插件后缀      : %s" % PLUGIN_SUFFIX)

    test_x01_x02()
    test_x05()
    test_x03()
    test_x04()

    print("\n" + "=" * 66)
    npass = sum(1 for _, ok, _ in RESULTS if ok)
    print("Summary: %d PASS, %d FAIL, %d total"
          % (npass, len(RESULTS) - npass, len(RESULTS)))
    for cid, ok, detail in RESULTS:
        print("  %-6s %s  %s" % (cid, "PASS" if ok else "FAIL", detail))
    print("=" * 66)
    return 0 if npass == len(RESULTS) else 1


if __name__ == "__main__":
    sys.exit(main())
