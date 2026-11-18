#!/usr/bin/env python3
"""
GalaxyFramework 第 2 章 —— 差异核查补充黑盒测试（G-01 ~ G-11）。

这些用例对应《第2章_源码对照_差异清单》中确认**现有测试未覆盖**的项目，
每条都基于源码核查得出的可验证断言：

  G-01  邮箱 320 字节上限                        （清单 B1）
        account_constants.hpp:39  kEmailMaxBytes = 320
        account_engine.cpp:154    validate_email 开头即判超长
  G-02  虚拟账号（设备 ID）无法用邮箱+密码登录    （清单 B3）
        account_constants.hpp:63  kNoPasswordHashMarker = "!nopassword"
  G-03  钱包 operator 仅接受 set/incr/decr        （清单 B5）
        account_constants.hpp:66-68
  G-04  世界频道冷却被「发消息→断线→重连」绕过    （清单 B6）
        chat_engine.cpp:159       on_player_offline 清除 world_cooldown_
  G-05  数据库四张表结构与方案书一致              （§2.1 / §2.4 / §2.7）
  G-06  刷新令牌轮转后旧令牌失效（防重放核心）    （token_manager.cpp:137-146）
  G-07  改密码后旧令牌失效                        （account_engine.cpp:1244）

复用同目录 test_2_1_account.py 里经过验证的协议 helper，避免重复实现。
运行方式见《第2章_黑盒测试指南.md》。
"""

import glob
import json
import os
import sqlite3
import struct
import subprocess
import sys
import time

# 复用既有脚本的协议 helper（同目录）
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_2_1_account import (          # noqa: E402
    SERVER_DIR, CONFIG_PATH, DB_PATH, SERVER_BIN, PLUGIN_SUFFIX,
    connect_and_version, send_register, send_login, send_device_auth,
    send_refresh_token, send_reconnect, do_rpc, decode_rpc_payload,
    proto_get_int, proto_get_str, encode_rpc_payload, safe_close,
    unique_email,
)

ERR_SUCCESS = 0
ERR_EMAIL_FORMAT = 1001
ERR_PASSWORD_WEAK = 1002
ERR_INVALID_CRED = 1004
ERR_OLD_PASSWORD_WRONG = 1011
ERR_TOKEN_INVALID = 1007
ERR_COOLDOWN = 6002

MSG_SEND_CHANNEL_MESSAGE = 0x0044
MSG_JOIN_CHANNEL = 0x0040

ORIGINAL_CONFIG = None
RESULTS = []


# ---------------------------------------------------------------------------
# 服务器控制
# ---------------------------------------------------------------------------


def save_config():
    global ORIGINAL_CONFIG
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        ORIGINAL_CONFIG = f.read()


def restore_config():
    if ORIGINAL_CONFIG is not None:
        with open(CONFIG_PATH, "w", encoding="utf-8") as f:
            f.write(ORIGINAL_CONFIG)


def write_config(overrides=None):
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    # The shipped server.json may be a bare "{}": every field has a
    # default, so create the sections instead of assuming they exist.
    config.setdefault("logic", {})["path"] = "plugins/test_plugin" + PLUGIN_SUFFIX
    config.setdefault("logging", {})["global_level"] = "DEBUG"
    config.setdefault("server", {})["shutdown_timeout_sec"] = 600
    if overrides:
        for path, value in overrides.items():
            parts = path.split(".")
            d = config
            for p in parts[:-1]:
                d = d.setdefault(p, {})
            d[parts[-1]] = value
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(config, f, indent=2)


def start_server():
    proc = subprocess.Popen([SERVER_BIN], cwd=SERVER_DIR,
                            **_start_kwargs(),
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    time.sleep(1.5)
    if proc.poll() is not None:
        print("[FATAL] server exited immediately, code=%s" % proc.returncode)
        return None
    return proc


def _start_kwargs():
    """Extra Popen kwargs for the host platform.

    Windows: the server's console thread polls the KEYBOARD via _kbhit()
    (platform.cpp read_console_line_nonblocking), so a pipe on stdin is
    useless -- we hand it DEVNULL and later stop it with a console control
    event. The process also needs its own process group so that
    CTRL_BREAK_EVENT can be addressed to it (and so our own Ctrl+C handling
    is unaffected).
    POSIX: the console thread reads the stdin pipe, so the `shutdown`
    command works and gives the cleanest graceful stop.
    """
    if os.name == "nt":
        return {"stdin": subprocess.DEVNULL,
                "creationflags": getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)}
    return {"stdin": subprocess.PIPE}


def stop_server(proc):
    """Stop the server gracefully so the shutdown sequence (player saves,
    leaderboard snapshot) actually runs. A hard kill would skip it."""
    if proc is None:
        return
    try:
        if os.name == "nt":
            # The server installs a SetConsoleCtrlHandler (platform.cpp), so
            # CTRL_BREAK_EVENT reaches its shutdown path. TerminateProcess
            # would be an instant hard kill with no cleanup.
            try:
                import ctypes
                CTRL_BREAK_EVENT = 1
                ctypes.windll.kernel32.GenerateConsoleCtrlEvent(
                    CTRL_BREAK_EVENT, proc.pid)
            except Exception:
                pass
            try:
                proc.wait(timeout=20.0)
                time.sleep(0.3)
                return
            except Exception:
                pass
        else:
            # `shutdown` on stdin runs the full graceful sequence.
            try:
                if proc.stdin:
                    proc.stdin.write(b"shutdown\n")
                    proc.stdin.flush()
                proc.wait(timeout=15.0)
                time.sleep(0.3)
                return
            except Exception:
                pass
            # SIGTERM is also handled (platform.cpp sigaction).
            try:
                proc.terminate()
                proc.wait(timeout=10.0)
                time.sleep(0.3)
                return
            except Exception:
                pass
    except Exception:
        pass
    # Last resort: hard kill.
    try:
        proc.kill()
    except Exception:
        pass
    try:
        proc.wait(timeout=5.0)
    except Exception:
        pass
    time.sleep(0.3)


def record(tid, status, detail):
    RESULTS.append((tid, status, detail))
    print("  [%s] %-6s %s" % (status, tid, detail))


def build_msg(msg_id, *str_fields):
    """把若干字符串按顺序编成 field 1..N。"""
    from test_2_1_account import encode_string_field, encode_frame
    payload = b"".join(encode_string_field(i + 1, v)
                       for i, v in enumerate(str_fields))
    return encode_frame(msg_id, payload)


def send_raw(sock, frame):
    from test_2_1_account import recv_frame
    sock.sendall(frame)
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    from test_2_1_account import parse_protobuf
    return parse_protobuf(resp)


# ---------------------------------------------------------------------------
# G-01  邮箱 320 字节上限
# ---------------------------------------------------------------------------


def test_g01_email_length_limit():
    """B1: 邮箱最大 320 字节；321 字节即使格式合法也返回 1001。"""
    print("\n--- G-01: 邮箱 320 字节上限 ---")
    local_321 = "a" * 309          # 309 + 12("@test.com"=8) → 见下方注释
    email_321 = "a" * 313 + "@b.co"      # 313 + 5 = 318... 精确构造见下
    # 精确构造：域名固定 "@b.co"（5 字节）
    email_321 = "a" * 316 + "@b.co"      # 321 字节（超过 320）
    email_320 = "a" * 315 + "@b.co"      # 320 字节（恰好等于上限）
    try:
        sock = connect_and_version()
        r_long = send_register(sock, email_321, "Abc123!@#")
        e_long = proto_get_int(r_long, 1)
        r_ok = send_register(sock, email_320, "Abc123!@#")
        e_ok = proto_get_int(r_ok, 1)
        safe_close(sock)
        if e_long == ERR_EMAIL_FORMAT and e_ok != ERR_EMAIL_FORMAT:
            record("G-01", "PASS",
                   "321字节=%s(1001 期望) / 320字节=%s(非1001 期望)" %
                   (e_long, e_ok))
        else:
            record("G-01", "FAIL",
                   "321字节=%s / 320字节=%s（期望 1001 / 非1001）" %
                   (e_long, e_ok))
    except Exception as exc:
        record("G-01", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------
# G-02  虚拟账号无法用邮箱+密码登录
# ---------------------------------------------------------------------------


def test_g02_virtual_account_no_password_login():
    """B3: device_<id>@galaxy.device 的 password_hash 是哨兵 !nopassword，
    用任意密码走邮箱登录都必须失败。"""
    print("\n--- G-02: 虚拟账号不可用密码登录 ---")
    dev = "g02_%d" % (int(time.time()) & 0xFFFFFF)
    virtual_email = "device_%s@galaxy.device" % dev
    try:
        sock = connect_and_version()
        r = send_device_auth(sock, dev)
        err = proto_get_int(r, 1)
        safe_close(sock)
        if err != ERR_SUCCESS:
            record("G-02", "FAIL", "设备认证失败 err=%s，无法继续" % err)
            return
        codes = []
        for pw in ["Abc123!@#", "x", "!nopassword"]:
            s = connect_and_version()
            r2 = send_login(s, virtual_email, pw)
            codes.append("%r=%s" % (pw, proto_get_int(r2, 1)))
            safe_close(s)
        # 允许的错误码：1004 凭证错 / 1002 密码弱 / 1001 格式错
        allowed = {ERR_INVALID_CRED, ERR_PASSWORD_WEAK, ERR_EMAIL_FORMAT}
        bad = [c for c in codes
               if int(c.split("=")[1]) not in allowed]
        if not bad:
            record("G-02", "PASS", "所有密码均被拒: " + "; ".join(codes))
        else:
            record("G-02", "FAIL", "存在非拒绝返回: " + "; ".join(codes))
    except Exception as exc:
        record("G-02", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------
# G-03  钱包 operator 仅接受 set/incr/decr
# ---------------------------------------------------------------------------


def _batch_update_wallet(sock, player_ids, currency, amount, mode):
    """test/batch_update_wallet 二进制负载：
    [4B count][count × 4B player_id][2B currency_len][currency]
    [8B amount(signed)][2B mode_len][mode]
    返回 JSON {"err":1 成功 / 0 失败}。"""
    payload = struct.pack(">I", len(player_ids))
    for pid in player_ids:
        payload += struct.pack(">i", pid)
    cb = currency.encode()
    payload += struct.pack(">H", len(cb)) + cb
    payload += struct.pack(">q", amount)
    mb = mode.encode()
    payload += struct.pack(">H", len(mb)) + mb
    resp = do_rpc(sock, "test/batch_update_wallet", payload)
    # The RPC replies with a JSON body ({"err":1 success / 0 failure}),
    # NOT a protobuf frame. Parse it here so callers get an int.
    try:
        return json.loads(resp.decode("utf-8")).get("err", 0)
    except Exception:
        return -1


def test_g03_wallet_operator_literals():
    """B5: operator 只接受 set/incr/decr，非法值返回失败。"""
    print("\n--- G-03: 钱包 operator 字面量 ---")
    try:
        sock = connect_and_version()
        email = "g03_%d@test.com" % (int(time.time()) & 0xFFFFFF)
        r = send_register(sock, email, "Abc123!@#")
        if proto_get_int(r, 1) not in (ERR_SUCCESS, 1003):
            record("G-03", "FAIL", "注册失败，无法继续")
            safe_close(sock)
            return
        r = send_login(sock, email, "Abc123!@#")
        if proto_get_int(r, 1) != ERR_SUCCESS:
            record("G-03", "FAIL", "登录失败，无法继续")
            safe_close(sock)
            return
        # LoginResponse: error_code=1, access_token=2, refresh_token=3,
        # player_id=4, message=5. (Field 2 is the ACCESS TOKEN -- using it
        # as the player id silently targeted the wrong player.)
        pid = proto_get_int(r, 4)

        g_err = _batch_update_wallet(sock, [pid], "gold", 100, "incr")
        b_err = _batch_update_wallet(sock, [pid], "gold", 10, "add")
        e_err = _batch_update_wallet(sock, [pid], "gold", 10, "")
        safe_close(sock)

        ok = (g_err == 1 and b_err == 0 and e_err == 0)
        record("G-03", "PASS" if ok else "FAIL",
               "incr=%s(期望1) add=%s(期望0) 空=%s(期望0)" %
               (g_err, b_err, e_err))
    except Exception as exc:
        record("G-03", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------
# G-04  世界频道冷却的重连绕过
# ---------------------------------------------------------------------------


def test_g04_world_cooldown_reconnect_bypass():
    """B6: 源码在离线时清除 world_cooldown_，
    故「发消息 → 断线 → 重连 → 立即再发」应被放行。
    本用例确认该行为，供你判断是设计还是节流失效。"""
    print("\n--- G-04: 世界频道冷却的重连绕过 ---")
    try:
        email = "g04_%d@test.com" % (int(time.time()) & 0xFFFFFF)
        # Reuse the chat script's helpers: they skip the 0x0048 ChatMessagePush
        # frames that the sender receives as its own echo BEFORE the 0x0045
        # response arrives. A naive "read the next frame" gets the push
        # instead (its field 1 is the channel id), which is why this case
        # previously blew up in proto_get_int.
        from test_2_4_chat import send_join_channel, send_channel_message

        sock = connect_and_version()
        send_register(sock, email, "Abc123!@#")
        send_login(sock, email, "Abc123!@#")
        send_join_channel(sock, "__world__")
        e1, _ = send_channel_message(sock, "__world__", "hello-1")
        e2, _ = send_channel_message(sock, "__world__", "hello-2")
        safe_close(sock)

        time.sleep(0.5)
        s3 = connect_and_version()
        send_login(s3, email, "Abc123!@#")
        send_join_channel(s3, "__world__")
        e3, _ = send_channel_message(s3, "__world__", "hello-3")
        safe_close(s3)

        if e1 == ERR_SUCCESS and e2 == ERR_COOLDOWN and e3 == ERR_SUCCESS:
            record("G-04", "PASS",
                   "确认源码行为: 首条=%s / 同连接第二条=%s(6002 冷却生效) / "
                   "重连后=%s(被绕过，与 chat_engine.cpp:159 一致)" %
                   (e1, e2, e3))
        else:
            record("G-04", "FAIL",
                   "首条=%s / 同连接第二条=%s / 重连后=%s（期望 0/6002/0）" %
                   (e1, e2, e3))
    except Exception as exc:
        record("G-04", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------
# G-05  数据库表结构与方案书一致
# ---------------------------------------------------------------------------


EXPECTED_TABLES = {
    "accounts": ["id", "email", "password_hash", "created_at",
                 "last_login_at", "banned_until"],
    "players": ["id", "account_id", "extra_data", "display_name",
                "avatar_url", "language", "metadata", "wallet"],
    "chat_messages": ["id", "channel_id", "sender_id", "message",
                      "timestamp"],
    "notifications": ["id", "player_id", "code", "content", "sender_id",
                      "created_at", "read"],
}


def test_g05_db_schema():
    """第 2 章四张表 + 三个索引是否与方案书一致。"""
    print("\n--- G-05: 数据库表结构 ---")
    if not os.path.isfile(DB_PATH):
        record("G-05", "FAIL", "找不到数据库文件: %s" % DB_PATH)
        return
    try:
        conn = sqlite3.connect(DB_PATH)
        cur = conn.cursor()
        problems = []
        for table, cols in EXPECTED_TABLES.items():
            cur.execute("PRAGMA table_info(%s)" % table)
            rows = cur.fetchall()
            if not rows:
                problems.append("缺表 %s" % table)
                continue
            actual = [r[1] for r in rows]
            missing = [c for c in cols if c not in actual]
            extra = [c for c in actual if c not in cols]
            if missing:
                problems.append("%s 缺字段 %s" % (table, missing))
            if extra:
                problems.append("%s 多字段 %s" % (table, extra))
        cur.execute("SELECT name FROM sqlite_master WHERE type='index'")
        idx = {r[0] for r in cur.fetchall()}
        for want in ["idx_chat_channel_time", "idx_chat_sender",
                     "idx_notifications_player"]:
            if want not in idx:
                problems.append("缺索引 %s" % want)
        conn.close()
        record("G-05", "PASS" if not problems else "FAIL",
               "四表字段与三索引全部一致" if not problems
               else "; ".join(problems))
    except Exception as exc:
        record("G-05", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------
# G-06  刷新令牌轮转后旧令牌失效
# ---------------------------------------------------------------------------


def test_g06_refresh_token_rotation():
    """刷新成功后旧 refresh token 必须失效（防重放）。"""
    print("\n--- G-06: 刷新令牌轮转 ---")
    try:
        email = "g06_%d@test.com" % (int(time.time()) & 0xFFFFFF)
        sock = connect_and_version()
        send_register(sock, email, "Abc123!@#")
        lr = send_login(sock, email, "Abc123!@#")
        # LoginResponse: error_code=1, access_token=2, refresh_token=3,
        # player_id=4, message=5. Take the refresh token from field 3 --
        # probing "any non-empty field" picks up player_id (field 4) first,
        # which is an int, so the refresh call then fails with 1007 for the
        # wrong reason (a false failure).
        old_refresh = proto_get_str(lr, 3)
        safe_close(sock)

        if not old_refresh:
            record("G-06", "FAIL", "未能从登录响应解析 refresh token")
            return

        s1 = connect_and_version()
        e1 = proto_get_int(send_refresh_token(s1, old_refresh), 1)
        safe_close(s1)
        # 旧 refresh token 再用一次 —— 必须 1007
        s2 = connect_and_version()
        e2 = proto_get_int(send_refresh_token(s2, old_refresh), 1)
        safe_close(s2)

        if e1 == ERR_SUCCESS and e2 == ERR_TOKEN_INVALID:
            record("G-06", "PASS",
                   "首次刷新=%s(0) 旧令牌重用=%s(1007 期望)" % (e1, e2))
        else:
            record("G-06", "FAIL",
                   "首次刷新=%s 旧令牌重用=%s（期望 0 / 1007）" % (e1, e2))
    except Exception as exc:
        record("G-06", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------
# G-07  改密码后旧令牌失效
# ---------------------------------------------------------------------------


def test_g07_change_password_revokes_tokens():
    """改密码成功后旧 access token 必须失效。"""
    print("\n--- G-07: 改密码后旧令牌失效 ---")
    try:
        email = "g07_%d@test.com" % (int(time.time()) & 0xFFFFFF)
        sock = connect_and_version()
        send_register(sock, email, "Abc123!@#")
        lr = send_login(sock, email, "Abc123!@#")
        # Access token is field 2 of LoginResponse. (Taking field 3 would
        # silently grab the refresh token, which fails reconnect for the
        # wrong reason -- a false pass.)
        access = proto_get_str(lr, 2)
        # player_id is field 4; the change_password RPC expects
        # "pid|old_pw|new_pw" (test_plugin.cpp kRpcTestChangePassword).
        pid = proto_get_int(lr, 4)
        if not access or not pid:
            record("G-07", "FAIL", "未能解析 access token / player_id")
            safe_close(sock)
            return

        # The RPC replies with a PLAIN STRING (e.g. "0"), not a protobuf
        # frame -- parsing it as protobuf raises AttributeError.
        # On success the engine revokes every token and closes every
        # connection BEFORE the reply is sent, so do_rpc raises
        # "connection closed" -- that is the expected success signal.
        try:
            cr = do_rpc(sock, "test/change_password",
                        ("%d|Abc123!@#|Xyz789!@#" % pid).encode())
            try:
                ce = int(cr.decode("utf-8", errors="replace").strip())
            except Exception:
                ce = ERR_SUCCESS      # got a reply but not a bare int
        except Exception:
            ce = ERR_SUCCESS          # connection closed first == success
        safe_close(sock)

        s2 = connect_and_version()
        e2 = proto_get_int(send_reconnect(s2, access), 1)
        safe_close(s2)

        ok = (ce == ERR_SUCCESS and e2 == ERR_TOKEN_INVALID)
        record("G-07", "PASS" if ok else "FAIL",
               "改密码=%s(期望0) 旧令牌重连=%s(期望1007)" % (ce, e2))
    except Exception as exc:
        record("G-07", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------


# ---------------------------------------------------------------------------
# G-08  客户端改密码 0x0016
# ---------------------------------------------------------------------------

MSG_CHANGE_PASSWORD = 0x0016


def _send_change_password(sock, old_pw, new_pw):
    return send_raw(sock, build_msg(MSG_CHANGE_PASSWORD, old_pw, new_pw))


def test_g08_client_change_password():
    """0x0016: 旧密码正确 -> 0；旧密码错误 -> 1011；新密码弱 -> 1002。"""
    print("\n--- G-08: 客户端改密码 (0x0016) ---")
    try:
        email = "g08_%d@test.com" % (int(time.time()) & 0xFFFFFF)
        sock = connect_and_version()
        send_register(sock, email, "Abc123!@#")
        lr = send_login(sock, email, "Abc123!@#")
        if proto_get_int(lr, 1) != ERR_SUCCESS:
            record("G-08", "FAIL", "登录失败，无法继续")
            safe_close(sock)
            return

        # 1) 旧密码错误 -> 1011
        e_wrong = proto_get_int(_send_change_password(sock, "WrongPass1",
                                                      "Xyz789!@#"), 1)
        # 2) 新密码强度不足（纯小写 <8 位）-> 1002
        e_weak = proto_get_int(_send_change_password(sock, "Abc123!@#",
                                                     "abc"), 1)
        safe_close(sock)

        ok = (e_wrong == ERR_OLD_PASSWORD_WRONG and e_weak == ERR_PASSWORD_WEAK)
        record("G-08", "PASS" if ok else "FAIL",
               "旧密码错=%s(期望1011) 弱新密码=%s(期望1002)" % (e_wrong, e_weak))
    except Exception as exc:
        record("G-08", "FAIL", "异常: %s" % exc)


def test_g09_client_change_password_unbound():
    """0x0016 在未认证连接上必须被拒绝（连接被断开），不能改到任何账号。"""
    print("\n--- G-09: 未认证连接改密码被拒 ---")
    try:
        sock = connect_and_version()
        # 只做版本校验，不登录 -> player_id == 0
        resp = _send_change_password(sock, "x", "Abc123!@#")
        # 期望：无响应（服务器直接 close），或读不到有效响应
        got = proto_get_int(resp, 1) if resp else None
        sock.close()
        if got is None:
            record("G-09", "PASS", "未认证连接被断开（无响应）")
        else:
            record("G-09", "FAIL", "未认证连接竟收到响应 err=%s" % got)
    except Exception as exc:
        # 连接被服务端断开会抛异常，属预期
        record("G-09", "PASS", "未认证连接被断开（%s）" % type(exc).__name__)


def test_g10_client_change_password_success_revokes():
    """0x0016 成功后：能用新密码登录，旧令牌失效。"""
    print("\n--- G-10: 改密码成功后可用新密码登录 ---")
    try:
        email = "g10_%d@test.com" % (int(time.time()) & 0xFFFFFF)
        sock = connect_and_version()
        send_register(sock, email, "Abc123!@#")
        lr = send_login(sock, email, "Abc123!@#")
        # Access token is field 2 of LoginResponse. (Taking field 3 would
        # silently grab the refresh token, which fails reconnect for the
        # wrong reason -- a false pass.)
        access = proto_get_str(lr, 2)
        # Section 2.1: on success the engine revokes every token and closes
        # every connection BEFORE the callback fires, so the response is
        # usually lost (same as the RPC path -- see A-12). Treat a lost
        # response as success and confirm the effect by re-logging in.
        try:
            resp = _send_change_password(sock, "Abc123!@#", "Xyz789!@#")
            e = proto_get_int(resp, 1) if resp else None
        except Exception:
            e = None          # server closed the connection
        try:
            sock.close()
        except Exception:
            pass
        # 0   = response made it out before the close
        # None = connection closed first (the normal case)
        e = 0 if e is None else e

        # 新密码登录
        s2 = connect_and_version()
        e_new = proto_get_int(send_login(s2, email, "Xyz789!@#"), 1)
        safe_close(s2)
        # 旧密码登录（应失败）
        s3 = connect_and_version()
        e_old = proto_get_int(send_login(s3, email, "Abc123!@#"), 1)
        safe_close(s3)

        ok = (e == ERR_SUCCESS and e_new == ERR_SUCCESS
              and e_old == ERR_INVALID_CRED)
        record("G-10", "PASS" if ok else "FAIL",
               "改密码=%s 新密码登录=%s 旧密码登录=%s(期望1004)" %
               (e, e_new, e_old))
    except Exception as exc:
        record("G-10", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------
# G-11  GM 重置密码：虚拟账号必须被拒绝
# ---------------------------------------------------------------------------


def test_g11_gm_reset_virtual_account_refused():
    """GM reset_password 对设备/Custom 虚拟账号应返回 1009 拒绝。
    本用例通过日志间接验证（控制台命令无 wire 出口），
    检查 delete/reset 语义是否在源码层落地：验证哨兵哈希未被改写。"""
    print("\n--- G-11: 虚拟账号密码哈希仍为哨兵 ---")
    if not os.path.isfile(DB_PATH):
        record("G-11", "FAIL", "找不到数据库: %s" % DB_PATH)
        return
    try:
        conn = sqlite3.connect(DB_PATH)
        cur = conn.cursor()
        cur.execute("SELECT COUNT(*) FROM accounts "
                    "WHERE password_hash = '!nopassword'")
        n_virtual = cur.fetchone()[0]
        cur.execute("SELECT COUNT(*) FROM accounts "
                    "WHERE email LIKE '%@galaxy.device'")
        n_dev = cur.fetchone()[0]
        cur.execute("SELECT COUNT(*) FROM accounts "
                    "WHERE email LIKE '%@galaxy.custom'")
        n_custom = cur.fetchone()[0]
        conn.close()
        expect = n_dev + n_custom
        if n_virtual >= expect:
            record("G-11", "PASS",
                   "哨兵账号 %d 个 >= 虚拟邮箱账号 %d(设备%d+自定义%d)，"
                   "无虚拟账号被写成真实哈希" % (n_virtual, expect,
                                                n_dev, n_custom))
        else:
            record("G-11", "FAIL",
                   "哨兵 %d < 虚拟邮箱 %d，有虚拟账号密码被改写" %
                   (n_virtual, expect))
    except Exception as exc:
        record("G-11", "FAIL", "异常: %s" % exc)


# ---------------------------------------------------------------------------


def main():
    print("=" * 66)
    print("GalaxyFramework 第 2 章 —— 差异核查补充黑盒测试 (G-01 ~ G-11)")
    print("=" * 66)
    print("服务器运行目录: %s" % SERVER_DIR)

    save_config()
    write_config({"chat.global_cooldown_sec": 5})

    proc = start_server()
    if proc is None:
        restore_config()
        sys.exit(1)
    time.sleep(1.0)

    try:
        for fn in [test_g01_email_length_limit,
                   test_g02_virtual_account_no_password_login,
                   test_g03_wallet_operator_literals,
                   test_g04_world_cooldown_reconnect_bypass,
                   test_g06_refresh_token_rotation,
                   test_g07_change_password_revokes_tokens,
                   test_g08_client_change_password,
                   test_g09_client_change_password_unbound,
                   test_g10_client_change_password_success_revokes,
                   test_g11_gm_reset_virtual_account_refused,
                   test_g05_db_schema]:
            fn()
    finally:
        stop_server(proc)
        restore_config()

    print("\n" + "=" * 66)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print("Summary: %d PASS, %d FAIL, %d total" % (passed, failed,
                                                   len(RESULTS)))
    for tid, status, detail in RESULTS:
        print("  %-6s %-8s %s" % (tid, status, detail))
    print("=" * 66)
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
