#!/usr/bin/env python3
"""
GalaxyFramework §2.7 notification system blackbox tests (N-01 ~ N-10).

Tests the notification subsystem (sendNotification, sendNotificationBatch,
getNotifications, markNotificationsRead, deleteNotifications, content size
limit, senderId=-1, retention cleanup) by:

  1. Sending test_plugin RPCs (0x0F00) that invoke the IGalaxyService
     notification APIs (these have no client-facing message ID routed by
     the framework).
  2. Receiving server-pushed NotificationPush frames (0x0086) for online
     realtime/persistent notifications.
  3. Directly querying the SQLite `notifications` table to verify persistence.

Note: the test plan V5.0 says N-01 expects "0x0080 push frame", but 0x0080
is GetNotifications (client request) per protocol_constants.hpp. The actual
push frame is 0x0086 (NotificationPush). Tests use 0x0086 as the source of
truth (code is the authority; the plan has a typo).

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]

Message IDs (§2.1 / §2.7):
  0x0002 VersionCheck
  0x0010 Login / 0x0011 Register
  0x0086 NotificationPush (server-pushed)
  0x0F00 RPC (test_plugin notification RPCs)

Error codes (§2.1):
  0 Success
"""

import glob
import json
import os
import re
import select
import socket
import sqlite3
import ssl
import struct
import subprocess
import sys
import time

# ---------------------------------------------------------------------------
# Configuration
# ---------------------------------------------------------------------------
HOST = "127.0.0.1"
TCP_PORT = 7777
def _normalize_dir(p):
    """Accept both MSYS (/c/dev/...) and native Windows (C:/dev/...) forms.

    The UCRT64 Python from pacman is a NATIVE Windows Python: it does not
    understand MSYS paths like /c/dev/... Conversely the msys Python
    (/usr/bin/python) does not see C:/dev/... Detect a leading /<letter>/ and
    rewrite it to <letter>:/ so either shell convention works.
    """
    if not p:
        return p
    m = re.match(r'^/([A-Za-z])/(.*)$', p.replace("\\", "/"))
    if m and os.name == "nt":
        cand = "%s:/%s" % (m.group(1).upper(), m.group(2))
        return cand
    return p


def _find_server_dir():
    """Locate the runtime dir: env GALAXY_SERVER_DIR, else auto-detect under
    <repo>/install-*/{triplet}/galaxy_server[.exe]."""
    env = os.environ.get("GALAXY_SERVER_DIR")
    if env:
        return _normalize_dir(os.path.abspath(env))
    root = os.path.normpath(os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    found = None
    for inst in sorted(glob.glob(os.path.join(root, "install-*"))):
        for cand in sorted(glob.glob(os.path.join(inst, "*"))):
            if (os.path.isfile(os.path.join(cand, "galaxy_server")) or
                    os.path.isfile(os.path.join(cand, "galaxy_server.exe"))):
                found = os.path.join(cand)
    return found


SERVER_DIR = _find_server_dir()
if SERVER_DIR is None or not os.path.isdir(SERVER_DIR):
    print("[FATAL] \u627e\u4e0d\u5230\u670d\u52a1\u5668\u8fd0\u884c\u76ee\u5f55 (install-*/{triplet}/)\u3002")
    print("\u8bf7\u8bbe\u7f6e\u73af\u5883\u53d8\u91cf GALAXY_SERVER_DIR\uff0c\u4f8b\u5982\uff1a")
    print("  export GALAXY_SERVER_DIR=/c/dev/GalaxyFramework/install-release/windows-x64-mingw")
    print("  # \u6216\u539f\u751f Windows \u8def\u5f84\uff1aC:/dev/GalaxyFramework/install-release/windows-x64-mingw")
    sys.exit(2)

# Platform detection is done by PROBING THE FILES, not by os.name: the MSYS2
# /usr/bin/python reports os.name == "posix" even when running on Windows,
# which would pick the wrong executable name.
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


SERVER_BIN = _pick_server_bin(SERVER_DIR)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
CONFIG_PATH = os.path.join(SERVER_DIR, "config", "server.json")
LOG_FILE = os.path.join(SERVER_DIR, "logs", "server.log")
DB_PATH = os.path.join(SERVER_DIR, "data", "galaxy.db")
ORIGINAL_CONFIG = None

# Message IDs
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_NOTIFICATION_PUSH = 0x0086
MSG_RPC = 0x0F00

# Error codes
ERR_SUCCESS = 0

# Notification content size limit (§2.7: 4096 bytes)
NOTIF_CONTENT_MAX = 4096

# ---------------------------------------------------------------------------
# Unique identifier generators
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]


def unique_email(prefix="notif"):
    _email_counter[0] += 1
    return f"{prefix}_{RUN_TS}_{_email_counter[0]}@test.galaxy"


# ---------------------------------------------------------------------------
# Protobuf encoding helpers
# ---------------------------------------------------------------------------

def encode_varint(value):
    out = bytearray()
    while value > 0x7F:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value & 0x7F)
    return bytes(out)


def encode_string_field(field_num, value):
    tag = (field_num << 3) | 2
    data = value.encode("utf-8") if isinstance(value, str) else value
    return encode_varint(tag) + encode_varint(len(data)) + data


def decode_varint(data, offset=0):
    result = 0
    shift = 0
    while offset < len(data):
        b = data[offset]
        result |= (b & 0x7F) << shift
        offset += 1
        if not (b & 0x80):
            break
        shift += 7
    return result, offset


def parse_protobuf(data):
    fields = {}
    offset = 0
    while offset < len(data):
        tag, offset = decode_varint(data, offset)
        field_num = tag >> 3
        wire_type = tag & 0x07
        if wire_type == 0:
            val, offset = decode_varint(data, offset)
            fields[field_num] = val
        elif wire_type == 2:
            ln, offset = decode_varint(data, offset)
            fields[field_num] = data[offset:offset + ln]
            offset += ln
        else:
            break
    return fields


def proto_get_str(fields, num):
    v = fields.get(num)
    if v is None:
        return ""
    return v.decode("utf-8") if isinstance(v, bytes) else str(v)


def proto_get_int(fields, num):
    v = fields.get(num)
    return int(v) if v is not None else 0


# ---------------------------------------------------------------------------
# Galaxy frame encoding/decoding (§4.2)
# ---------------------------------------------------------------------------

def encode_frame(msg_id, payload=b"", flags=0, ser_type=0):
    length = 2 + 1 + 1 + len(payload)
    return (struct.pack("!I", length) +
            struct.pack("!H", msg_id) +
            struct.pack("!B", flags) +
            struct.pack("!B", ser_type) +
            payload)


def recv_exact(sock, n):
    data = bytearray()
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("connection closed")
        data.extend(chunk)
    return bytes(data)


def recv_frame(sock, timeout=10.0):
    sock.settimeout(timeout)
    header = recv_exact(sock, 4)
    length = struct.unpack("!I", header)[0]
    if length < 4:
        raise ValueError(f"frame length too short: {length}")
    body = recv_exact(sock, length)
    msg_id = struct.unpack("!H", body[0:2])[0]
    flags = body[2]
    ser_type = body[3]
    payload = body[4:]
    return msg_id, flags, ser_type, payload


K_FLAG_GZIP = 0x01


def maybe_decompress(flags, payload):
    if flags & K_FLAG_GZIP:
        import gzip
        return gzip.decompress(payload)
    return payload


# ---------------------------------------------------------------------------
# TLS connection + handshake
# ---------------------------------------------------------------------------

def connect_tls(port=TCP_PORT):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.create_connection((HOST, port), timeout=10.0)
    return ctx.wrap_socket(raw, server_hostname="localhost")


def do_version_check(sock, version="1.0.0-test"):
    vc_payload = encode_string_field(1, version)
    sock.sendall(encode_frame(MSG_VERSION_CHECK, vc_payload))
    _, _, _, resp = recv_frame(sock)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)


def connect_and_version(version="1.0.0-test"):
    sock = connect_tls()
    success, err = do_version_check(sock, version)
    if not success:
        sock.close()
        raise ConnectionError(f"version check failed: err={err}")
    return sock


# ---------------------------------------------------------------------------
# Account message senders
# ---------------------------------------------------------------------------

def send_register(sock, email, password):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_REGISTER, payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)


def send_login(sock, email, password):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_LOGIN, payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)


def register_and_login(email, password):
    """Full flow: TLS + version check + register + login. Returns (sock, fields)."""
    sock = connect_and_version()
    reg = send_register(sock, email, password)
    if proto_get_int(reg, 1) != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"register failed: err={proto_get_int(reg, 1)}")
    login = send_login(sock, email, password)
    if proto_get_int(login, 1) != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"login failed: err={proto_get_int(login, 1)}")
    return sock, login


def get_player_id(login_fields):
    return proto_get_int(login_fields, 4)


# ---------------------------------------------------------------------------
# RPC helpers (test_plugin notification RPCs)
# ---------------------------------------------------------------------------

def encode_rpc_payload(rpc_id, payload=b""):
    rpc_id_b = rpc_id.encode("ascii")
    return struct.pack("!B", len(rpc_id_b)) + rpc_id_b + payload


def decode_rpc_payload(resp):
    if len(resp) < 1:
        return "", b""
    rpc_id_len = resp[0]
    rpc_id = resp[1:1 + rpc_id_len].decode("ascii", errors="replace")
    rest = resp[1 + rpc_id_len:]
    return rpc_id, rest


def do_rpc(sock, rpc_id, payload=b"", timeout=10.0):
    """Send RPC and receive response, skipping NotificationPush frames."""
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            resp = maybe_decompress(flags, resp)
            _, rest = decode_rpc_payload(resp)
            return rest
        # Skip push frames (0x0086) and others


def do_rpc_and_collect_pushes(sock, rpc_id, payload=b"", timeout=10.0):
    """Send RPC, collect NotificationPush frames received before RPC response.

    Returns (rpc_response_bytes, list_of_push_field_dicts).
    """
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    pushes = []
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            resp = maybe_decompress(flags, resp)
            _, rest = decode_rpc_payload(resp)
            return rest, pushes
        elif msg_id == MSG_NOTIFICATION_PUSH:
            resp = maybe_decompress(flags, resp)
            pushes.append(parse_protobuf(resp))
        # Skip other frames


def recv_notification_push(sock, timeout=5.0):
    """Receive a NotificationPush frame (0x0086). Returns parsed fields or None."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        remaining = max(0.5, deadline - time.time())
        try:
            msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        except (socket.timeout, ConnectionError, OSError, ssl.SSLError):
            return None
        if msg_id == MSG_NOTIFICATION_PUSH:
            resp = maybe_decompress(flags, resp)
            return parse_protobuf(resp)
        # Skip other frames
    return None


# ---------------------------------------------------------------------------
# Notification RPC wrappers
# ---------------------------------------------------------------------------

def rpc_send_notification(sock, pid, code, content, persistent):
    """Send notification via test_plugin RPC. Returns RPC response text."""
    payload = f"{pid} {code} {1 if persistent else 0}|{content}"
    resp = do_rpc(sock, "test/send_notification", payload.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


def rpc_send_notification_batch(sock, pids, code, content, persistent):
    """Batch send notification via test_plugin RPC."""
    pid_str = ",".join(str(p) for p in pids)
    payload = f"{pid_str} {code} {1 if persistent else 0}|{content}"
    resp = do_rpc(sock, "test/send_notification_batch", payload.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


def rpc_get_notifications(sock, pid, cursor=0, limit=10):
    """Get notifications via test_plugin RPC. Returns list of dicts."""
    payload = f"{pid} {cursor} {limit}"
    resp = do_rpc(sock, "test/get_notifications", payload.encode("ascii"))
    if not resp:
        return []
    try:
        return json.loads(resp.decode("utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError):
        return []


def rpc_mark_read(sock, pid, notification_ids):
    """Mark notifications as read via test_plugin RPC."""
    ids_str = ",".join(str(i) for i in notification_ids)
    payload = f"{pid} {ids_str}"
    resp = do_rpc(sock, "test/mark_read", payload.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


def rpc_delete_notifications(sock, pid, before_time):
    """Delete notifications with id < before_time (exclusive id cursor)."""
    payload = f"{pid} {before_time}"
    resp = do_rpc(sock, "test/delete_notifications", payload.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


def rpc_send_notification_via_timer(sock, pid, code, content):
    """Send a notification from the onTimer hook (system context)."""
    payload = f"{pid} {code}|{content}"
    resp = do_rpc(sock, "test/notify_via_timer", payload.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


# ---------------------------------------------------------------------------
# Database direct query
# ---------------------------------------------------------------------------

def query_notifications(pid):
    """Query notifications table for a player. Returns list of dicts."""
    try:
        conn = sqlite3.connect(DB_PATH)
        rows = conn.execute(
            "SELECT id, code, content, sender_id, created_at, read "
            "FROM notifications WHERE player_id = ? ORDER BY id", (pid,)).fetchall()
        conn.close()
        return [{"id": r[0], "code": r[1], "content": r[2],
                 "sender_id": r[3], "created_at": r[4], "read": r[5]}
                for r in rows]
    except sqlite3.Error:
        return []


def count_notifications(pid):
    """Count notifications for a player."""
    try:
        conn = sqlite3.connect(DB_PATH)
        row = conn.execute(
            "SELECT COUNT(*) FROM notifications WHERE player_id = ?", (pid,)).fetchone()
        conn.close()
        return row[0] if row else 0
    except sqlite3.Error:
        return 0


# ---------------------------------------------------------------------------
# Server lifecycle + config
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
    config.setdefault("logging", {})["global_level"] = "INFO"
    config.setdefault("logging", {}).setdefault("console", {})["enabled"] = False
    config.setdefault("logging", {}).setdefault("file", {})["flush_interval_sec"] = 1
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


def truncate_log():
    with open(LOG_FILE, "w", encoding="utf-8") as f:
        pass


def start_server():
    proc = subprocess.Popen(
        [SERVER_BIN],
        cwd=SERVER_DIR,
        **_start_kwargs(),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    time.sleep(1.0)
    if proc.poll() is not None:
        print(f"[FATAL] server exited immediately with code {proc.returncode}")
        return None, proc.returncode
    return proc, 0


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


def grep_log(pattern):
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        return re.findall(pattern, text)
    except FileNotFoundError:
        return []


def wait_for_log(pattern, timeout=5.0, interval=0.3):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if grep_log(pattern):
            return grep_log(pattern)
        time.sleep(interval)
    return grep_log(pattern)


def safe_close(sock):
    if sock is not None:
        try:
            sock.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# Test result recording
# ---------------------------------------------------------------------------

RESULTS = []


def record(test_id, status, detail):
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")


# ===========================================================================
# Phase 1 tests: N-01 ~ N-07, N-09, N-10 (default config, 30-day retention)
# ===========================================================================

def test_n01_online_push():
    """N-01: online push (realtime notification).

    A is online, send sendNotification(A, 1001, "{}", false) from A's own
    RPC context. A should immediately receive a 0x0086 push frame with
    code=1001, content="{}", sender_id=A's player id (problem 18: player
    context records the caller as sender), persistent=false.
    """
    print("\n--- N-01: online push ---")
    try:
        email = unique_email()
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Send notification to self (persistent=false, realtime only).
        resp, pushes = do_rpc_and_collect_pushes(
            sock, "test/send_notification",
            f"{pid} 1001 0|{{}}".encode("ascii"))
        # If push wasn't received before RPC response, try reading more.
        if not pushes:
            push_fields = recv_notification_push(sock, timeout=3.0)
            if push_fields:
                pushes.append(push_fields)
        ok = False
        if pushes:
            p = pushes[0]
            code = proto_get_int(p, 1)
            content = proto_get_str(p, 2)
            sender_id = proto_get_int(p, 3)
            # protobuf int32 field: -1 is encoded as a 10-byte varint
            # (0xFFFFFFFFFFFFFFFF, sign-extended to 64 bits). Truncate to
            # 32 bits and interpret as signed int32 to recover -1.
            sender_id &= 0xFFFFFFFF
            if sender_id >= 0x80000000:
                sender_id -= 0x100000000
            persistent = proto_get_int(p, 5)
            ok = (code == 1001 and content == "{}" and sender_id == pid
                  and persistent == 0)
            detail = (f"pushes={len(pushes)} code={code} content={content!r} "
                      f"sender_id={sender_id} persistent={persistent}")
        else:
            detail = "no push frame received"
        record("N-01", "PASS" if ok else "FAIL", detail)
        safe_close(sock)
    except Exception as e:
        record("N-01", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_n02_offline_persist():
    """N-02: offline persistence.

    A is offline, send sendNotification(A, 1002, "{}", true).
    Database notifications table should have a record for A.
    """
    print("\n--- N-02: offline persist ---")
    sock_a = None
    sock_b = None
    try:
        email_a = unique_email()
        sock_a, login_a = register_and_login(email_a, "Abc12345")
        pid_a = get_player_id(login_a)
        safe_close(sock_a)
        sock_a = None
        # A is now offline. B sends a persistent notification to A.
        email_b = unique_email("sender")
        sock_b, login_b = register_and_login(email_b, "Abc12345")
        resp = rpc_send_notification(sock_b, pid_a, 1002, "{}", persistent=True)
        # Wait for DB write (db_io is async).
        time.sleep(0.5)
        notifs = query_notifications(pid_a)
        ok = (resp == "ok" and len(notifs) >= 1 and
              any(n["code"] == 1002 and n["content"] == "{}" for n in notifs))
        detail = (f"resp={resp!r} db_count={len(notifs)} "
                  f"codes={[n['code'] for n in notifs]}")
        record("N-02", "PASS" if ok else "FAIL", detail)
        safe_close(sock_b)
    except Exception as e:
        record("N-02", "FAIL", f"exception: {e}")
        safe_close(sock_a)
        safe_close(sock_b)


def test_n03_offline_pull():
    """N-03: offline pull.

    A comes online and calls getNotifications(cursor=0, limit=10).
    Should return notifications from N-02 with read=0.
    """
    print("\n--- N-03: offline pull ---")
    try:
        # Reuse the player from N-02 (same email/pid).
        # Register a fresh player to have a known-empty state, then send
        # an offline notification and pull.
        email = unique_email("pull")
        # Register and immediately disconnect (offline).
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        safe_close(sock)
        # Sender sends persistent notification to the offline player.
        sock_s, _ = register_and_login(unique_email("s"), "Abc12345")
        rpc_send_notification(sock_s, pid, 1003, '{"msg":"hello"}', persistent=True)
        time.sleep(0.5)
        safe_close(sock_s)
        # Player comes online and pulls notifications.
        sock2, _ = send_login_via_new_connection(email, "Abc12345")
        notifs = rpc_get_notifications(sock2, pid, cursor=0, limit=10)
        ok = (len(notifs) >= 1 and
              any(n["code"] == 1003 and n["read"] == 0 for n in notifs))
        detail = (f"count={len(notifs)} "
                  f"codes={[n['code'] for n in notifs]} "
                  f"reads={[n['read'] for n in notifs]}")
        record("N-03", "PASS" if ok else "FAIL", detail)
        safe_close(sock2)
    except Exception as e:
        record("N-03", "FAIL", f"exception: {e}")


def send_login_via_new_connection(email, password):
    """Connect fresh, version check, login (no register). Returns (sock, fields)."""
    sock = connect_and_version()
    login = send_login(sock, email, password)
    if proto_get_int(login, 1) != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"login failed: err={proto_get_int(login, 1)}")
    return sock, login


def test_n04_cursor_pagination():
    """N-04: cursor pagination.

    Insert 20 notifications, pull with limit=10 twice.
    Both pages should have 10 items, no overlap.
    """
    print("\n--- N-04: cursor pagination ---")
    try:
        email = unique_email("page")
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Send 20 persistent notifications.
        for i in range(20):
            rpc_send_notification(sock, pid, 2000 + i, f'{{"i":{i}}}',
                                  persistent=True)
        time.sleep(0.5)
        # Page 1: cursor=0, limit=10
        page1 = rpc_get_notifications(sock, pid, cursor=0, limit=10)
        ids1 = [n["id"] for n in page1]
        # Page 2: cursor=last id of page1, limit=10
        next_cursor = ids1[-1] if ids1 else 0
        page2 = rpc_get_notifications(sock, pid, cursor=next_cursor, limit=10)
        ids2 = [n["id"] for n in page2]
        # Verify: both pages have 10 items, no overlap.
        overlap = set(ids1) & set(ids2)
        ok = (len(page1) == 10 and len(page2) == 10 and len(overlap) == 0)
        detail = (f"page1={len(page1)} page2={len(page2)} "
                  f"overlap={len(overlap)} ids1={ids1[:3]}... ids2={ids2[:3]}...")
        record("N-04", "PASS" if ok else "FAIL", detail)
        safe_close(sock)
    except Exception as e:
        record("N-04", "FAIL", f"exception: {e}")


def test_n05_mark_read():
    """N-05: mark as read.

    Send notifications, mark 2 as read, verify read=1.
    """
    print("\n--- N-05: mark read ---")
    try:
        email = unique_email("read")
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Send 3 persistent notifications.
        for i in range(3):
            rpc_send_notification(sock, pid, 3000 + i, "{}", persistent=True)
        time.sleep(0.5)
        # Get all notifications (newest first, DESC).
        notifs = rpc_get_notifications(sock, pid, cursor=0, limit=10)
        if len(notifs) < 2:
            record("N-05", "FAIL", f"not enough notifications: {len(notifs)}")
            safe_close(sock)
            return
        # Mark the first 2 as read.
        ids_to_mark = [notifs[0]["id"], notifs[1]["id"]]
        resp = rpc_mark_read(sock, pid, ids_to_mark)
        time.sleep(0.3)
        # Verify: the 2 marked are read=1, the 3rd is read=0.
        notifs2 = rpc_get_notifications(sock, pid, cursor=0, limit=10)
        id_to_read = {n["id"]: n["read"] for n in notifs2}
        marked_ok = all(id_to_read.get(i) == 1 for i in ids_to_mark)
        unmarked = [n for n in notifs2 if n["id"] not in ids_to_mark]
        unmarked_ok = all(n["read"] == 0 for n in unmarked) if unmarked else True
        ok = (resp == "ok" and marked_ok and unmarked_ok)
        detail = (f"resp={resp!r} marked={[id_to_read.get(i) for i in ids_to_mark]} "
                  f"unmarked_reads={[n['read'] for n in unmarked]}")
        record("N-05", "PASS" if ok else "FAIL", detail)
        safe_close(sock)
    except Exception as e:
        record("N-05", "FAIL", f"exception: {e}")


def test_n06_batch_send():
    """N-06: batch send notification.

    sendNotificationBatch([p1,p2,p3], 2001, "...", true).
    All 3 players should receive push + have DB records.
    """
    print("\n--- N-06: batch send ---")
    sock1 = sock2 = sock3 = None
    try:
        # Register 3 players, all online.
        sock1, login1 = register_and_login(unique_email("b1"), "Abc12345")
        pid1 = get_player_id(login1)
        sock2, login2 = register_and_login(unique_email("b2"), "Abc12345")
        pid2 = get_player_id(login2)
        sock3, login3 = register_and_login(unique_email("b3"), "Abc12345")
        pid3 = get_player_id(login3)
        # P1 sends batch notification to all 3 (persistent).
        content = '{"batch":"test"}'
        resp, pushes1 = do_rpc_and_collect_pushes(
            sock1, "test/send_notification_batch",
            f"{pid1},{pid2},{pid3} 2001 1|{content}".encode("ascii"))
        # Collect pushes for P2 and P3 (they may already be buffered).
        push2 = recv_notification_push(sock2, timeout=3.0)
        push3 = recv_notification_push(sock3, timeout=3.0)
        # If P1's push wasn't collected before RPC response, try now.
        if not pushes1:
            p = recv_notification_push(sock1, timeout=2.0)
            if p:
                pushes1.append(p)
        # Wait for DB writes.
        time.sleep(0.5)
        # Verify DB records.
        c1 = count_notifications(pid1)
        c2 = count_notifications(pid2)
        c3 = count_notifications(pid3)
        # Verify push received.
        push_ok = (len(pushes1) >= 1 and push2 is not None and push3 is not None)
        db_ok = (c1 >= 1 and c2 >= 1 and c3 >= 1)
        # do_rpc_and_collect_pushes returns raw bytes; decode for comparison.
        resp_text = resp.decode("ascii", errors="replace") if isinstance(
            resp, (bytes, bytearray)) else resp
        ok = (resp_text == "ok" and push_ok and db_ok)
        detail = (f"resp={resp!r} push1={len(pushes1)} push2={push2 is not None} "
                  f"push3={push3 is not None} db=({c1},{c2},{c3})")
        record("N-06", "PASS" if ok else "FAIL", detail)
        safe_close(sock1)
        safe_close(sock2)
        safe_close(sock3)
    except Exception as e:
        record("N-06", "FAIL", f"exception: {e}")
        safe_close(sock1)
        safe_close(sock2)
        safe_close(sock3)


def test_n07_delete_notifications():
    """N-07: delete notifications by exclusive id cursor.

    Send 3 notifications, delete with before_time = id of the 3rd, verify only
    the 3rd remains; then delete with before_time=0 -> all remaining removed.
    """
    print("\n--- N-07: delete notifications ---")
    try:
        email = unique_email("del")
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Send 2 notifications.
        rpc_send_notification(sock, pid, 4001, "{}", persistent=True)
        rpc_send_notification(sock, pid, 4002, "{}", persistent=True)
        time.sleep(0.5)
        notifs_before = query_notifications(pid)
        if len(notifs_before) < 2:
            record("N-07", "FAIL", f"not enough notifs: {len(notifs_before)}")
            safe_close(sock)
            return
        # Send the 3rd notification.
        rpc_send_notification(sock, pid, 4003, "{}", persistent=True)
        time.sleep(0.5)
        all_notifs = query_notifications(pid)
        third = [n for n in all_notifs if n["code"] == 4003]
        if not third:
            record("N-07", "FAIL", f"3rd notif not persisted: {all_notifs}")
            safe_close(sock)
            return
        third_id = third[0]["id"]
        # Delete notifications with id < third_id (exclusive) -> removes the
        # first 2, keeps the 3rd.
        resp = rpc_delete_notifications(sock, pid, third_id)
        time.sleep(0.5)
        notifs_after = query_notifications(pid)
        remaining_codes = [n["code"] for n in notifs_after]
        first_ok = (resp == "ok" and remaining_codes == [4003])
        # before_time <= 0 deletes all of the player's notifications.
        rpc_send_notification(sock, pid, 4004, "{}", persistent=True)
        time.sleep(0.5)
        resp2 = rpc_delete_notifications(sock, pid, 0)
        time.sleep(0.5)
        notifs_final = query_notifications(pid)
        second_ok = (resp2 == "ok" and len(notifs_final) == 0)
        ok = first_ok and second_ok
        detail = (f"resp={resp!r} third_id={third_id} "
                  f"before={len(notifs_before)} after={len(notifs_after)} "
                  f"codes={remaining_codes} delete_all_resp={resp2!r} "
                  f"final={len(notifs_final)}")
        record("N-07", "PASS" if ok else "FAIL", detail)
        safe_close(sock)
    except Exception as e:
        record("N-07", "FAIL", f"exception: {e}")


def test_n09_content_limit():
    """N-09: content 4KB limit.

    Send 4097-byte content (rejected), then 4096-byte (succeeds).
    """
    print("\n--- N-09: content 4KB limit ---")
    try:
        email = unique_email("limit")
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Count notifications before.
        count_before = count_notifications(pid)
        # Send 4097-byte content (should be rejected).
        content_oversized = "x" * (NOTIF_CONTENT_MAX + 1)
        resp1 = rpc_send_notification(sock, pid, 5001, content_oversized,
                                      persistent=True)
        time.sleep(0.5)
        count_after_oversized = count_notifications(pid)
        # The file sink flushes periodically (flush_interval_sec=1), so poll
        # the log briefly instead of assuming the WARN is already on disk.
        deadline = time.time() + 4.0
        warn_logs = grep_log(r"content too large")
        while not warn_logs and time.time() < deadline:
            time.sleep(0.25)
            warn_logs = grep_log(r"content too large")
        # Send 4096-byte content (should succeed).
        content_exact = "x" * NOTIF_CONTENT_MAX
        resp2 = rpc_send_notification(sock, pid, 5002, content_exact,
                                      persistent=True)
        time.sleep(0.5)
        count_after_exact = count_notifications(pid)
        ok = (resp1 == "ok" and  # RPC returns ok even if notification dropped
              count_after_oversized == count_before and  # no new record
              len(warn_logs) >= 1 and  # WARN logged
              resp2 == "ok" and
              count_after_exact == count_before + 1)  # 1 new record
        detail = (f"resp1={resp1!r} resp2={resp2!r} "
                  f"db_before={count_before} db_oversized={count_after_oversized} "
                  f"db_exact={count_after_exact} warns={len(warn_logs)}")
        record("N-09", "PASS" if ok else "FAIL", detail)
        safe_close(sock)
    except Exception as e:
        record("N-09", "FAIL", f"exception: {e}")


def test_n10_system_sender():
    """N-10: senderId semantics (problem 18).

    * Player-context RPC sendNotification -> sender_id = caller player id.
    * System-context send (onTimer hook) -> sender_id = -1 (system).
    """
    print("\n--- N-10: sender id (player vs system) ---")
    try:
        email = unique_email("sys")
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Player context: RPC invoked by this player.
        rpc_send_notification(sock, pid, 6001, '{"ctx":"player"}',
                              persistent=True)
        # System context: notification sent from the onTimer hook.
        resp_timer = rpc_send_notification_via_timer(
            sock, pid, 6002, '{"ctx":"system"}')
        time.sleep(1.0)
        notifs = query_notifications(pid)
        by_code = {n["code"]: n for n in notifs}
        n1 = by_code.get(6001)
        n2 = by_code.get(6002)
        ok = (n1 is not None and n1["sender_id"] == pid and
              resp_timer == "ok" and
              n2 is not None and n2["sender_id"] == -1)
        detail = (f"player_sender={n1['sender_id'] if n1 else 'N/A'} "
                  f"(expected {pid}) timer_resp={resp_timer!r} "
                  f"system_sender={n2['sender_id'] if n2 else 'N/A'} "
                  f"(expected -1)")
        record("N-10", "PASS" if ok else "FAIL", detail)
        safe_close(sock)
    except Exception as e:
        record("N-10", "FAIL", f"exception: {e}")


# ===========================================================================
# Phase 2 test: N-08 (retention cleanup, needs special config)
# ===========================================================================

def test_n08_retention_cleanup():
    """N-08: notification retention cleanup.

    With max_retention_days=0 and a 12s cleanup interval, the first sent
    notification exists before the first cleanup tick and is removed once that
    tick runs. The interval is deliberately long enough that the register +
    send + pre-check (~2s) cannot race the cleanup tick; the post-cleanup
    check polls instead of assuming a fixed sleep.
    """
    print("\n--- N-08: retention cleanup ---")
    proc = None
    try:
        # Start server with aggressive retention but a first-tick gap that
        # cannot overlap the pre-cleanup existence check.
        write_config(overrides={
            "notification.max_retention_days": 0,
            "notification.cleanup_interval_sec": 12,
        })
        truncate_log()
        proc, rc = start_server()
        if proc is None:
            record("N-08", "FAIL", f"cannot start server (rc={rc})")
            return
        email = unique_email("ret")
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Send a persistent notification.
        rpc_send_notification(sock, pid, 7001, "{}", persistent=True)
        time.sleep(0.5)
        # Verify notification exists before cleanup (first tick is at ~12s).
        count_before = count_notifications(pid)
        if count_before < 1:
            record("N-08", "FAIL", f"notification not persisted: count={count_before}")
            safe_close(sock)
            stop_server(proc)
            return
        # Poll until the cleanup tick removes it (12s interval + margin).
        deadline = time.time() + 25.0
        count_after = count_before
        while count_after > 0 and time.time() < deadline:
            time.sleep(0.5)
            count_after = count_notifications(pid)
        ok = (count_before >= 1 and count_after == 0)
        detail = f"before={count_before} after={count_after}"
        record("N-08", "PASS" if ok else "FAIL", detail)
        safe_close(sock)
        stop_server(proc)
    except Exception as e:
        record("N-08", "FAIL", f"exception: {e}")
        stop_server(proc)


# ===========================================================================
# Main
# ===========================================================================

PHASE1_TESTS = [
    test_n01_online_push,
    test_n02_offline_persist,
    test_n03_offline_pull,
    test_n04_cursor_pagination,
    test_n05_mark_read,
    test_n06_batch_send,
    test_n07_delete_notifications,
    test_n09_content_limit,
    test_n10_system_sender,
]

PHASE2_TESTS = [
    test_n08_retention_cleanup,
]


def run_phase(tests, label):
    print(f"\n{'=' * 60}\n{label}\n{'=' * 60}")
    for t in tests:
        try:
            t()
        except Exception as e:
            import traceback
            traceback.print_exc()
            tid = getattr(t, "__name__", "unknown").upper().replace("TEST_", "")
            record(tid, "FAIL", f"unhandled exception: {e}")


def main():
    global G_PROC
    save_config()

    # ---- Phase 1: default config ----
    write_config()
    truncate_log()
    proc, rc = start_server()
    if proc is None:
        print(f"FATAL: cannot start server (rc={rc})")
        restore_config()
        sys.exit(1)
    run_phase(PHASE1_TESTS, "Phase 1: notification (default config)")
    stop_server(proc)

    # ---- Phase 2: retention cleanup (special config) ----
    run_phase(PHASE2_TESTS, "Phase 2: retention cleanup (special config)")

    # ---- Summary ----
    restore_config()
    print(f"\n{'=' * 60}\nSUMMARY\n{'=' * 60}")
    total = len(RESULTS)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    for tid, status, detail in RESULTS:
        print(f"  {tid}: {status} — {detail}")
    print(f"\nTotal: {total}  PASS: {passed}  FAIL: {failed}")
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
