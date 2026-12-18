#!/usr/bin/env python3
"""
GalaxyFramework §2.4 chat system blackbox tests (C-01 ~ C-14).

Tests the chat subsystem (world channel, room channel, DM channel
normalization, DM cap, history, length limit, world cooldown, explicit
join/leave, DM join no-op, onChatMessage hook intercept/modify, DM offline
persistence, room-channel destruction, message retention cleanup) through the
framework protocol over TLS.

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

Message IDs (§2.4 / §4.6, request=even, response=odd):
  0x0040 JoinChannel         / 0x0041 JoinChannelResp
  0x0042 LeaveChannel        / 0x0043 LeaveChannelResp
  0x0044 SendChannelMessage  / 0x0045 SendChannelMessageResp
  0x0046 GetChannelHistory   / 0x0047 GetChannelHistoryResp
  0x0048 ChatMessagePush (server push, no response)
  0x0020 CreateRoom / 0x0022 JoinRoom (§2.2, room channel dependency)

Error codes (§2.4, protocol_constants.hpp 6000-6099):
  6001 MessageTooLong, 6002 Cooldown, 6003 ChannelNotFound,
  6004 DmLimitExceeded.

SDK-only operations (no client message ID, exercised via test_plugin RPCs):
  test/chat_hook — set onChatMessage mode (0=pass, 1=intercept, 2=modify).
  test/dismiss_room — dismiss a room (room channel destruction, C-13).
"""

import glob
import gzip
import json
import os
import re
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
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGOUT = 0x0004
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_RECONNECT = 0x0012
MSG_CREATE_ROOM = 0x0020
MSG_JOIN_ROOM = 0x0022
MSG_LEAVE_ROOM = 0x0026
MSG_JOIN_CHANNEL = 0x0040
MSG_LEAVE_CHANNEL = 0x0042
MSG_SEND_CHANNEL_MSG = 0x0044
MSG_GET_CHANNEL_HISTORY = 0x0046
MSG_CHAT_PUSH = 0x0048
MSG_RPC = 0x0F00

# Error codes
ERR_SUCCESS = 0
ERR_MSG_TOO_LONG = 6001
ERR_COOLDOWN = 6002
ERR_CHANNEL_NOT_FOUND = 6003
ERR_DM_LIMIT_EXCEEDED = 6004

# World channel id (section 2.4).
WORLD_CHANNEL = "__world__"

# ---------------------------------------------------------------------------
# Unique identifier generators
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]


def unique_email(prefix="chat"):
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


def encode_int32_field(field_num, value):
    tag = (field_num << 3) | 0
    return encode_varint(tag) + encode_varint(value & 0xFFFFFFFF)


def encode_int64_field(field_num, value):
    tag = (field_num << 3) | 0
    return encode_varint(tag) + encode_varint(value & 0xFFFFFFFFFFFFFFFF)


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


def parse_protobuf_repeated(data):
    """Parse protobuf preserving repeated fields as lists keyed by field num."""
    fields = {}
    offset = 0
    while offset < len(data):
        tag, offset = decode_varint(data, offset)
        field_num = tag >> 3
        wire_type = tag & 0x07
        if wire_type == 0:
            val, offset = decode_varint(data, offset)
            fields.setdefault(field_num, []).append(val)
        elif wire_type == 2:
            ln, offset = decode_varint(data, offset)
            payload = data[offset:offset + ln]
            offset += ln
            fields.setdefault(field_num, []).append(payload)
        else:
            break
    return fields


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


def try_recv_frame(sock, timeout=2.0):
    try:
        return recv_frame(sock, timeout=timeout)
    except (socket.timeout, ConnectionError, OSError, ssl.SSLError):
        return None


K_FLAG_GZIP = 0x01


def maybe_decompress(flags, payload):
    if flags & K_FLAG_GZIP:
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


def send_logout(sock):
    sock.sendall(encode_frame(MSG_LOGOUT, b""))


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


def get_access_token(login_fields):
    return proto_get_str(login_fields, 2)


# ---------------------------------------------------------------------------
# Room message senders (§2.2 dependency for room channel tests)
# ---------------------------------------------------------------------------

def send_create_room(sock, category="test", max_players=4, encrypted=False,
                     password="", metadata=b"", label="", auto_start=False):
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players) +
               encode_string_field(3, "true" if encrypted else "false") +
               encode_string_field(4, password) +
               encode_string_field(5, "") +
               encode_string_field(6, label))
    sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)


def send_join_room(sock, room_id, password=""):
    payload = encode_int32_field(1, room_id) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_JOIN_ROOM, payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)


# ---------------------------------------------------------------------------
# Chat message senders (§2.4)
# ---------------------------------------------------------------------------

def send_join_channel(sock, channel_id):
    """Send JoinChannel (0x0040). Returns error_code."""
    payload = encode_string_field(1, channel_id)
    sock.sendall(encode_frame(MSG_JOIN_CHANNEL, payload))
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)


def send_leave_channel(sock, channel_id):
    """Send LeaveChannel (0x0042). Returns error_code."""
    payload = encode_string_field(1, channel_id)
    sock.sendall(encode_frame(MSG_LEAVE_CHANNEL, payload))
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)


# Per-socket pending ChatMessagePush queue. send_channel_message and
# send_get_history skip 0x0048 push frames while waiting for the response;
# those pushes are buffered here (keyed by sock.fileno()) so recv_chat_push
# can return them. This preserves the sender's own echo that arrives before
# the SendChannelMessageResp (broadcast fires before the response is sent).
_PENDING_PUSHES = {}


def _push_pending(sock, fields_dict):
    _PENDING_PUSHES.setdefault(sock.fileno(), []).append(fields_dict)


def _pop_pending(sock):
    q = _PENDING_PUSHES.get(sock.fileno())
    if q:
        return q.pop(0)
    return None


def _clear_pending(sock):
    _PENDING_PUSHES.pop(sock.fileno(), None)


def _parse_chat_push(resp, flags):
    resp = maybe_decompress(flags, resp)
    fields = parse_protobuf(resp)
    return {
        "channel_id": proto_get_str(fields, 1),
        "sender_id": proto_get_int(fields, 2),
        "message": proto_get_str(fields, 3),
        "timestamp": proto_get_int(fields, 4),
    }


def send_channel_message(sock, channel_id, message):
    """Send SendChannelMessage (0x0044). Returns (error_code, timestamp).

    Buffers ChatMessagePush frames (0x0048) that arrive before the response
    (the sender receives its own echo) into the per-socket pending queue;
    retrieve them later via recv_chat_push.
    """
    payload = (encode_string_field(1, channel_id) +
               encode_string_field(2, message))
    sock.sendall(encode_frame(MSG_SEND_CHANNEL_MSG, payload))
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_SEND_CHANNEL_MSG + 1:  # 0x0045 SendChannelMessageResp
            resp = maybe_decompress(flags, resp)
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1), proto_get_int(fields, 3)
        if msg_id == MSG_CHAT_PUSH:
            _push_pending(sock, _parse_chat_push(resp, flags))


def send_get_history(sock, channel_id, before_time=0, count=50):
    """Send GetChannelHistory (0x0046). Returns list of message dicts.

    Each dict: {id, channel_id, sender_id, message, timestamp}.
    Buffers push frames before the response into the pending queue.
    """
    payload = (encode_string_field(1, channel_id) +
               encode_int64_field(2, before_time) +
               encode_int32_field(3, count))
    sock.sendall(encode_frame(MSG_GET_CHANNEL_HISTORY, payload))
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_GET_CHANNEL_HISTORY + 1:  # 0x0047
            resp = maybe_decompress(flags, resp)
            raw = parse_protobuf_repeated(resp)
            err = proto_get_int({"err": raw[1][0] if 1 in raw else 0}, "err")
            messages = []
            # Field 3 is repeated ChatMessageEntry (length-delimited nested).
            for entry_bytes in raw.get(3, []):
                ef = parse_protobuf(entry_bytes)
                messages.append({
                    "id": proto_get_int(ef, 1),
                    "channel_id": proto_get_str(ef, 2),
                    "sender_id": proto_get_int(ef, 3),
                    "message": proto_get_str(ef, 4),
                    "timestamp": proto_get_int(ef, 5),
                })
            return messages
        if msg_id == MSG_CHAT_PUSH:
            _push_pending(sock, _parse_chat_push(resp, flags))


def recv_chat_push(sock, timeout=5.0):
    """Receive a ChatMessagePush (0x0048) frame. Returns dict or None.

    Returns buffered pushes first (captured by send_channel_message /
    send_get_history), then reads from the socket. Skips non-push frames.
    """
    pending = _pop_pending(sock)
    if pending is not None:
        return pending
    deadline = time.time() + timeout
    while time.time() < deadline:
        remaining = max(0.3, deadline - time.time())
        frame = try_recv_frame(sock, timeout=remaining)
        if frame is None:
            return None
        msg_id, flags, _, resp = frame
        if msg_id == MSG_CHAT_PUSH:
            return _parse_chat_push(resp, flags)
    return None


# ---------------------------------------------------------------------------
# RPC helpers (msg_id=0x0F00, section 6.3)
# ---------------------------------------------------------------------------

def encode_rpc_payload(rpc_id, binary_payload=b""):
    rpc_bytes = rpc_id.encode("ascii")
    return struct.pack("!B", len(rpc_bytes)) + rpc_bytes + binary_payload


def decode_rpc_payload(data):
    if len(data) < 1:
        return "", b""
    rpc_len = data[0]
    rpc_id = data[1:1 + rpc_len].decode("ascii", errors="replace")
    rest = data[1 + rpc_len:]
    return rpc_id, rest


def do_rpc(sock, rpc_id, payload=b"", timeout=10.0):
    """Send RPC, return response binary payload. Skips non-RPC frames."""
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            resp = maybe_decompress(flags, resp)
            _, rest = decode_rpc_payload(resp)
            return rest
        # Skip non-RPC frames (push messages)


def rpc_text(sock, rpc_id, text_payload, timeout=10.0):
    resp = do_rpc(sock, rpc_id, text_payload.encode("ascii"), timeout=timeout)
    return resp.decode("ascii", errors="replace") if resp else ""


def rpc_set_chat_hook(sock, mode):
    """Set onChatMessage hook mode: 0=pass, 1=intercept, 2=modify."""
    return rpc_text(sock, "test/chat_hook", str(mode))


def rpc_dismiss_room(sock, room_id, reason=0):
    return rpc_text(sock, "test/dismiss_room", f"{room_id} {reason}")


# ---------------------------------------------------------------------------
# Utilities
# ---------------------------------------------------------------------------

def safe_close(sock):
    if sock is not None:
        try:
            sock.close()
        except Exception:
            pass


def drain_push_messages(sock, timeout=1.0):
    """Drain any pending push/notification frames without blocking.

    Also clears the per-socket pending push queue so stale echoes from a
    prior send_channel_message call do not leak into the next test step.
    """
    _clear_pending(sock)
    deadline = time.time() + timeout
    while time.time() < deadline:
        frame = try_recv_frame(sock, timeout=0.3)
        if frame is None:
            break


def db_execute(sql, params=(), timeout=10.0):
    """Execute SQL on the server's SQLite DB (WAL mode allows concurrent read)."""
    conn = sqlite3.connect(DB_PATH, timeout=timeout)
    try:
        conn.execute("PRAGMA journal_mode=WAL")
        cur = conn.execute(sql, params)
        if sql.strip().upper().startswith("SELECT"):
            rows = cur.fetchall()
            return rows
        conn.commit()
        return None
    finally:
        conn.close()


# ---------------------------------------------------------------------------
# Server lifecycle + config management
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
    config.setdefault("logging", {}).setdefault("file", {})["flush_interval_sec"] = 1
    # Chat test config: small DM cap (C-04), short cleanup interval (C-14),
    # 5s world cooldown (C-07), 7-day retention (C-14).
    config.setdefault("chat", {})["max_dm_channels_per_player"] = 2
    config.setdefault("chat", {})["cleanup_interval_sec"] = 2
    config.setdefault("chat", {})["message_retention_days"] = 7
    config.setdefault("chat", {})["global_cooldown_sec"] = 5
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


# ---------------------------------------------------------------------------
# Test result recording
# ---------------------------------------------------------------------------

RESULTS = []


def record(test_id, status, detail):
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")


def run_phase(tests, label):
    print(f"\n{'='*60}\n{label}\n{'='*60}")
    for t in tests:
        try:
            t()
        except Exception as e:
            record(t.__name__.upper()[:8], "FAIL", f"uncaught: {e}")


# ===========================================================================
# Tests
# ===========================================================================

def test_c01_world_channel_send():
    """C-01: send to __world__ -> all online players receive 0x0048 push."""
    print("\n--- C-01: world channel send ---")
    sock_a = sock_b = None
    try:
        sock_a, _ = register_and_login(unique_email(), "Abc12345")
        sock_b, _ = register_and_login(unique_email(), "Abc12345")
        # Drain any login-related pushes.
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        # A sends "Hello" to world channel.
        err, ts = send_channel_message(sock_a, WORLD_CHANNEL, "HelloC01")
        if err != ERR_SUCCESS:
            record("C-01", "FAIL", f"send failed err={err}")
            return
        # B should receive the push.
        push_b = recv_chat_push(sock_b, timeout=5.0)
        # A should also receive its own echo.
        push_a = recv_chat_push(sock_a, timeout=3.0)
        ok = (push_b is not None and push_b["message"] == "HelloC01" and
              push_b["channel_id"] == WORLD_CHANNEL and
              push_a is not None and push_a["message"] == "HelloC01")
        record("C-01", "PASS" if ok else "FAIL",
               f"err={err} push_b={push_b} push_a={'yes' if push_a else 'no'}")
    except Exception as e:
        record("C-01", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_c02_room_channel_auto_create():
    """C-02: room channel auto-created; only room members can send/receive."""
    print("\n--- C-02: room channel auto-create ---")
    sock_a = sock_b = sock_c = None
    try:
        sock_a, _ = register_and_login(unique_email(), "Abc12345")
        sock_b, _ = register_and_login(unique_email(), "Abc12345")
        sock_c, _ = register_and_login(unique_email(), "Abc12345")
        # A creates a room.
        err, room_id = send_create_room(sock_a, category="c02", max_players=4)
        if err != ERR_SUCCESS or room_id <= 0:
            record("C-02", "FAIL", f"create room failed err={err} rid={room_id}")
            return
        # B joins the room.
        jerr = send_join_room(sock_b, room_id)
        if jerr != ERR_SUCCESS:
            record("C-02", "FAIL", f"join room failed err={jerr}")
            return
        channel = f"room:{room_id}"
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        drain_push_messages(sock_c)
        # A sends to room channel -> B should receive, C should not.
        err, ts = send_channel_message(sock_a, channel, "RoomHi")
        if err != ERR_SUCCESS:
            record("C-02", "FAIL", f"send to room channel failed err={err}")
            return
        push_b = recv_chat_push(sock_b, timeout=5.0)
        push_c = recv_chat_push(sock_c, timeout=2.0)
        member_ok = (push_b is not None and push_b["message"] == "RoomHi" and
                     push_b["channel_id"] == channel)
        nonmember_ok = (push_c is None)
        # C (not in room) tries to send -> ChannelNotFound.
        cerr, _ = send_channel_message(sock_c, channel, "Intruder")
        nonmember_send_ok = (cerr == ERR_CHANNEL_NOT_FOUND)
        ok = member_ok and nonmember_ok and nonmember_send_ok
        record("C-02", "PASS" if ok else "FAIL",
               f"member_ok={member_ok} nonmember_recv={nonmember_ok} "
               f"nonmember_send_err={cerr}")
    except Exception as e:
        record("C-02", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)
        safe_close(sock_c)


def test_c03_dm_channel_normalization():
    """C-03: dm:X:Y and dm:Y:X both map to dm:min:max."""
    print("\n--- C-03: DM channel normalization ---")
    sock_a = sock_b = None
    try:
        sock_a, login_a = register_and_login(unique_email(), "Abc12345")
        sock_b, login_b = register_and_login(unique_email(), "Abc12345")
        pid_a = get_player_id(login_a)
        pid_b = get_player_id(login_b)
        lo, hi = (pid_a, pid_b) if pid_a < pid_b else (pid_b, pid_a)
        canonical = f"dm:{lo}:{hi}"
        # A sends to B using canonical id (dm:lo:hi).
        non_canon_a = f"dm:{pid_a}:{pid_b}"
        non_canon_b = f"dm:{pid_b}:{pid_a}"
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        # A sends using dm:A:B (may or may not be canonical).
        err1, _ = send_channel_message(sock_a, non_canon_a, "FromA")
        # B receives push with canonical channel id.
        push1 = recv_chat_push(sock_b, timeout=5.0)
        # A also receives its own echo with canonical channel id.
        echo1 = recv_chat_push(sock_a, timeout=3.0)
        # B replies using dm:B:A (non-canonical if pid_b > pid_a).
        err2, _ = send_channel_message(sock_b, non_canon_b, "FromB")
        push2 = recv_chat_push(sock_a, timeout=5.0)
        echo2 = recv_chat_push(sock_b, timeout=3.0)
        ok = (err1 == ERR_SUCCESS and err2 == ERR_SUCCESS and
              push1 is not None and push1["message"] == "FromA" and
              push1["channel_id"] == canonical and
              push2 is not None and push2["message"] == "FromB" and
              push2["channel_id"] == canonical)
        record("C-03", "PASS" if ok else "FAIL",
               f"pid_a={pid_a} pid_b={pid_b} canonical={canonical} "
               f"err1={err1} err2={err2} "
               f"push1_ch={push1['channel_id'] if push1 else None} "
               f"push2_ch={push2['channel_id'] if push2 else None}")
    except Exception as e:
        record("C-03", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_c04_dm_channel_limit():
    """C-04: DM channel cap (max_dm_channels_per_player=2) -> 3rd returns 6004."""
    print("\n--- C-04: DM channel limit ---")
    socks = []
    try:
        sock_a, login_a = register_and_login(unique_email(), "Abc12345")
        socks.append(sock_a)
        pid_a = get_player_id(login_a)
        # Create 3 partner players.
        partners = []
        for i in range(3):
            s, l = register_and_login(unique_email(), "Abc12345")
            socks.append(s)
            partners.append(get_player_id(l))
        drain_push_messages(sock_a)
        for s in socks[1:]:
            drain_push_messages(s)
        # A sends DM to partner 0 -> success (channel 1).
        ch0 = f"dm:{min(pid_a, partners[0])}:{max(pid_a, partners[0])}"
        err1, _ = send_channel_message(sock_a, ch0, "DM0")
        # Drain echoes.
        recv_chat_push(sock_a, timeout=2.0)
        # A sends DM to partner 1 -> success (channel 2, cap reached).
        ch1 = f"dm:{min(pid_a, partners[1])}:{max(pid_a, partners[1])}"
        err2, _ = send_channel_message(sock_a, ch1, "DM1")
        recv_chat_push(sock_a, timeout=2.0)
        # A sends DM to partner 2 -> DmLimitExceeded (6004).
        ch2 = f"dm:{min(pid_a, partners[2])}:{max(pid_a, partners[2])}"
        err3, _ = send_channel_message(sock_a, ch2, "DM2")
        ok = (err1 == ERR_SUCCESS and err2 == ERR_SUCCESS and
              err3 == ERR_DM_LIMIT_EXCEEDED)
        record("C-04", "PASS" if ok else "FAIL",
               f"err1={err1} err2={err2} err3={err3} (cap=2)")
    except Exception as e:
        record("C-04", "FAIL", f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


def test_c05_channel_history():
    """C-05: getChannelHistory returns sent message, oldest-first."""
    print("\n--- C-05: channel history ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        drain_push_messages(sock)
        # Send two messages to world channel (need to wait for cooldown).
        send_channel_message(sock, WORLD_CHANNEL, "Hist1")
        # Drain echo.
        recv_chat_push(sock, timeout=2.0)
        # Wait for cooldown (5s) before sending the second.
        time.sleep(5.5)
        send_channel_message(sock, WORLD_CHANNEL, "Hist2")
        recv_chat_push(sock, timeout=2.0)
        # Query history.
        msgs = send_get_history(sock, WORLD_CHANNEL, before_time=0, count=10)
        # History is oldest-first; the last two should be Hist1, Hist2.
        texts = [m["message"] for m in msgs]
        # Problem 16: before_time is an exclusive message-id cursor. Request
        # older messages with before_time = id of the newest message (Hist2).
        newest_id = msgs[-1]["id"] if msgs else 0
        prev_id = msgs[-2]["id"] if len(msgs) >= 2 else 0
        older = send_get_history(sock, WORLD_CHANNEL, before_time=newest_id,
                                 count=10)
        older_texts = [m["message"] for m in older]
        older_ids = [m["id"] for m in older]
        cursor_ok = (newest_id > 0 and prev_id > 0 and len(older) >= 1 and
                     all(i < newest_id for i in older_ids) and
                     older_ids == sorted(older_ids) and
                     older[-1]["id"] == prev_id)
        ok = ("Hist1" in texts and "Hist2" in texts and
              texts.index("Hist1") < texts.index("Hist2") and cursor_ok)
        record("C-05", "PASS" if ok else "FAIL",
               f"msgs={texts} newest_id={newest_id} older={older_texts} "
               f"cursor_ok={cursor_ok}")
    except Exception as e:
        record("C-05", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_c06_message_too_long():
    """C-06: 4097-byte message -> 6001 MessageTooLong."""
    print("\n--- C-06: message too long ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        drain_push_messages(sock)
        # 4097 bytes (1 over the 4096 limit).
        long_msg = "A" * 4097
        err, _ = send_channel_message(sock, WORLD_CHANNEL, long_msg)
        ok = (err == ERR_MSG_TOO_LONG)
        record("C-06", "PASS" if ok else "FAIL",
               f"err={err} (expected {ERR_MSG_TOO_LONG})")
    except Exception as e:
        record("C-06", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_c07_world_cooldown():
    """C-07: two world-channel sends 2s apart (cooldown=5s) -> 2nd returns 6002."""
    print("\n--- C-07: world cooldown ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        drain_push_messages(sock)
        # First send -> success.
        err1, _ = send_channel_message(sock, WORLD_CHANNEL, "Cool1")
        recv_chat_push(sock, timeout=2.0)
        # Second send after 2s (within 5s cooldown) -> 6002.
        time.sleep(2.0)
        err2, _ = send_channel_message(sock, WORLD_CHANNEL, "Cool2")
        ok = (err1 == ERR_SUCCESS and err2 == ERR_COOLDOWN)
        record("C-07", "PASS" if ok else "FAIL",
               f"err1={err1} err2={err2} (expected err2={ERR_COOLDOWN})")
    except Exception as e:
        record("C-07", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_c08_explicit_join_leave():
    """C-08: explicit join -> send ok; leave -> send fails (ChannelNotFound)."""
    print("\n--- C-08: explicit join/leave ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        drain_push_messages(sock)
        # Explicit join world channel (no-op for managed, but should succeed).
        jerr = send_join_channel(sock, WORLD_CHANNEL)
        # Send -> success.
        err1, _ = send_channel_message(sock, WORLD_CHANNEL, "JoinTest")
        recv_chat_push(sock, timeout=2.0)
        # Explicit leave world channel.
        lerr = send_leave_channel(sock, WORLD_CHANNEL)
        # Wait for cooldown then send -> ChannelNotFound (not a member).
        time.sleep(5.5)
        err2, _ = send_channel_message(sock, WORLD_CHANNEL, "LeaveTest")
        ok = (jerr == ERR_SUCCESS and err1 == ERR_SUCCESS and
              lerr == ERR_SUCCESS and err2 == ERR_CHANNEL_NOT_FOUND)
        record("C-08", "PASS" if ok else "FAIL",
               f"jerr={jerr} err1={err1} lerr={lerr} err2={err2} "
               f"(expected err2={ERR_CHANNEL_NOT_FOUND})")
    except Exception as e:
        record("C-08", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_c09_dm_join_noop():
    """C-09: third party joinChannel on a DM channel is no-op (not added)."""
    print("\n--- C-09: DM join no-op ---")
    sock_a = sock_b = sock_c = None
    try:
        sock_a, login_a = register_and_login(unique_email(), "Abc12345")
        sock_b, login_b = register_and_login(unique_email(), "Abc12345")
        sock_c, login_c = register_and_login(unique_email(), "Abc12345")
        pid_a = get_player_id(login_a)
        pid_b = get_player_id(login_b)
        lo, hi = (pid_a, pid_b) if pid_a < pid_b else (pid_b, pid_a)
        dm_channel = f"dm:{lo}:{hi}"
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        drain_push_messages(sock_c)
        # A sends DM to B -> channel created.
        err1, _ = send_channel_message(sock_a, dm_channel, "DMSetup")
        recv_chat_push(sock_b, timeout=3.0)
        recv_chat_push(sock_a, timeout=2.0)
        # C (third party) tries to join the DM channel -> no-op (returns success).
        jerr = send_join_channel(sock_c, dm_channel)
        # C tries to send to the DM channel -> ChannelNotFound (not a member).
        serr, _ = send_channel_message(sock_c, dm_channel, "Intruder")
        # A sends again -> C should NOT receive the push.
        time.sleep(5.5)  # cooldown only applies to world channel, but wait to be safe
        err2, _ = send_channel_message(sock_a, dm_channel, "DMSecond")
        push_c = recv_chat_push(sock_c, timeout=2.0)
        ok = (jerr == ERR_SUCCESS and serr == ERR_CHANNEL_NOT_FOUND and
              err2 == ERR_SUCCESS and push_c is None)
        record("C-09", "PASS" if ok else "FAIL",
               f"jerr={jerr} serr={serr} err2={err2} push_c={'yes' if push_c else 'no'}")
    except Exception as e:
        record("C-09", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)
        safe_close(sock_c)


def test_c10_hook_intercept():
    """C-10: onChatMessage hook returns empty -> message not broadcast."""
    print("\n--- C-10: hook intercept ---")
    sock_a = sock_b = None
    try:
        sock_a, _ = register_and_login(unique_email(), "Abc12345")
        sock_b, _ = register_and_login(unique_email(), "Abc12345")
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        # Set hook mode = 1 (intercept).
        rpc_set_chat_hook(sock_a, 1)
        # Wait for cooldown from any prior world sends.
        time.sleep(5.5)
        # A sends to world channel -> error_code=0 (send "succeeded"), but...
        err, _ = send_channel_message(sock_a, WORLD_CHANNEL, "Intercepted")
        # ... B should NOT receive a push (message was dropped by the hook).
        push_b = recv_chat_push(sock_b, timeout=3.0)
        # A should also NOT receive an echo.
        push_a = recv_chat_push(sock_a, timeout=2.0)
        ok = (err == ERR_SUCCESS and push_b is None and push_a is None)
        record("C-10", "PASS" if ok else "FAIL",
               f"err={err} push_b={'yes' if push_b else 'no'} "
               f"push_a={'yes' if push_a else 'no'}")
    except Exception as e:
        record("C-10", "FAIL", f"exception: {e}")
    finally:
        # Reset hook mode.
        try:
            rpc_set_chat_hook(sock_a, 0)
        except Exception:
            pass
        safe_close(sock_a)
        safe_close(sock_b)


def test_c11_hook_modify():
    """C-11: onChatMessage hook replaces 'bad' with '***'."""
    print("\n--- C-11: hook modify ---")
    sock_a = sock_b = None
    try:
        sock_a, _ = register_and_login(unique_email(), "Abc12345")
        sock_b, _ = register_and_login(unique_email(), "Abc12345")
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        # Set hook mode = 2 (modify "bad" -> "***").
        rpc_set_chat_hook(sock_a, 2)
        time.sleep(5.5)  # cooldown from prior sends.
        # A sends message containing "bad".
        err, _ = send_channel_message(sock_a, WORLD_CHANNEL, "hello bad world")
        # B should receive the modified message.
        push_b = recv_chat_push(sock_b, timeout=5.0)
        ok = (err == ERR_SUCCESS and push_b is not None and
              push_b["message"] == "hello *** world")
        record("C-11", "PASS" if ok else "FAIL",
               f"err={err} msg={push_b['message'] if push_b else None}")
    except Exception as e:
        record("C-11", "FAIL", f"exception: {e}")
    finally:
        # Reset hook mode.
        try:
            rpc_set_chat_hook(sock_a, 0)
        except Exception:
            pass
        safe_close(sock_a)
        safe_close(sock_b)


def test_c12_dm_offline_persistence():
    """C-12: DM channel persists across disconnect/reconnect."""
    print("\n--- C-12: DM offline persistence ---")
    sock_a = sock_b = None
    email_a = unique_email("dm12a")
    email_b = unique_email("dm12b")
    password = "Abc12345"
    try:
        # Initial login: A and B.
        sock_a, login_a = register_and_login(email_a, password)
        sock_b, login_b = register_and_login(email_b, password)
        pid_a = get_player_id(login_a)
        pid_b = get_player_id(login_b)
        lo, hi = (pid_a, pid_b) if pid_a < pid_b else (pid_b, pid_a)
        dm_channel = f"dm:{lo}:{hi}"
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        # A sends DM to B.
        err1, _ = send_channel_message(sock_a, dm_channel, "Offline1")
        recv_chat_push(sock_b, timeout=3.0)
        recv_chat_push(sock_a, timeout=2.0)
        # Both disconnect.
        send_logout(sock_a)
        send_logout(sock_b)
        safe_close(sock_a)
        safe_close(sock_b)
        sock_a = sock_b = None
        time.sleep(1.0)
        # Both reconnect.
        sock_a = connect_and_version()
        login_a2 = send_login(sock_a, email_a, password)
        sock_b = connect_and_version()
        login_b2 = send_login(sock_b, email_b, password)
        if (proto_get_int(login_a2, 1) != ERR_SUCCESS or
                proto_get_int(login_b2, 1) != ERR_SUCCESS):
            record("C-12", "FAIL", "reconnect login failed")
            return
        drain_push_messages(sock_a)
        drain_push_messages(sock_b)
        # A sends another DM -> should succeed (channel still exists).
        err2, _ = send_channel_message(sock_a, dm_channel, "Offline2")
        push_b = recv_chat_push(sock_b, timeout=5.0)
        # B queries history -> should contain both messages.
        msgs = send_get_history(sock_b, dm_channel, before_time=0, count=10)
        texts = [m["message"] for m in msgs]
        ok = (err1 == ERR_SUCCESS and err2 == ERR_SUCCESS and
              push_b is not None and push_b["message"] == "Offline2" and
              "Offline1" in texts and "Offline2" in texts)
        record("C-12", "PASS" if ok else "FAIL",
               f"err1={err1} err2={err2} push_b={'yes' if push_b else 'no'} "
               f"history={texts}")
    except Exception as e:
        record("C-12", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_c13_room_channel_destroy():
    """C-13: room dismissed -> room channel no longer exists (send fails)."""
    print("\n--- C-13: room channel destroy ---")
    sock_a = None
    try:
        sock_a, _ = register_and_login(unique_email(), "Abc12345")
        err, room_id = send_create_room(sock_a, category="c13", max_players=4)
        if err != ERR_SUCCESS or room_id <= 0:
            record("C-13", "FAIL", f"create room failed err={err} rid={room_id}")
            return
        channel = f"room:{room_id}"
        drain_push_messages(sock_a)
        # Send to room channel -> success.
        serr, _ = send_channel_message(sock_a, channel, "BeforeDestroy")
        recv_chat_push(sock_a, timeout=2.0)
        # Dismiss the room via test RPC.
        rpc_dismiss_room(sock_a, room_id, reason=0)
        time.sleep(0.5)
        # Send to room channel -> ChannelNotFound (6003).
        derr, _ = send_channel_message(sock_a, channel, "AfterDestroy")
        ok = (serr == ERR_SUCCESS and derr == ERR_CHANNEL_NOT_FOUND)
        record("C-13", "PASS" if ok else "FAIL",
               f"serr={serr} derr={derr} (expected derr={ERR_CHANNEL_NOT_FOUND})")
    except Exception as e:
        record("C-13", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)


def test_c14_retention_cleanup():
    """C-14: message older than retention_days is cleaned up by periodic cleanup."""
    print("\n--- C-14: retention cleanup ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        drain_push_messages(sock)
        # Send a message to world channel (gets persisted with current timestamp).
        err, _ = send_channel_message(sock, WORLD_CHANNEL, "CleanupTest")
        recv_chat_push(sock, timeout=2.0)
        if err != ERR_SUCCESS:
            record("C-14", "FAIL", f"send failed err={err}")
            return
        # Verify the message is in history.
        msgs_before = send_get_history(sock, WORLD_CHANNEL, before_time=0, count=50)
        texts_before = [m["message"] for m in msgs_before]
        if "CleanupTest" not in texts_before:
            record("C-14", "FAIL", "message not found in history before cleanup")
            return
        # Use direct SQL to age the message to 8 days ago (retention is 7 days).
        cutoff_ms = int(time.time() * 1000) - 8 * 86400 * 1000
        db_execute(
            "UPDATE chat_messages SET timestamp = ? WHERE message = 'CleanupTest'",
            (cutoff_ms,))
        # Wait for the cleanup timer to fire (interval=2s) + db_io drain.
        time.sleep(4.0)
        # Query history again -> the aged message should be gone.
        msgs_after = send_get_history(sock, WORLD_CHANNEL, before_time=0, count=50)
        texts_after = [m["message"] for m in msgs_after]
        ok = ("CleanupTest" not in texts_after)
        record("C-14", "PASS" if ok else "FAIL",
               f"before_count={len(texts_before)} after_count={len(texts_after)} "
               f"CleanupTest_in_after={'CleanupTest' in texts_after}")
    except Exception as e:
        record("C-14", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


# ===========================================================================
# Main
# ===========================================================================

PHASE1_TESTS = [
    test_c01_world_channel_send,
    test_c02_room_channel_auto_create,
    test_c03_dm_channel_normalization,
    test_c04_dm_channel_limit,
    test_c06_message_too_long,
    test_c07_world_cooldown,
    test_c08_explicit_join_leave,
    test_c09_dm_join_noop,
    test_c10_hook_intercept,
    test_c11_hook_modify,
    test_c13_room_channel_destroy,
    test_c14_retention_cleanup,
]

# C-05 and C-12 are in a separate phase because they involve cooldown waits
# and disconnect/reconnect flows that benefit from a fresh server.
PHASE2_TESTS = [
    test_c05_channel_history,
    test_c12_dm_offline_persistence,
]


def main():
    print("=" * 60)
    print("GalaxyFramework §2.4 Chat System Blackbox Tests")
    print("=" * 60)

    save_config()

    # Phase 1: main tests (default chat config with cap=2, cleanup=2s).
    write_config()
    truncate_log()
    proc, rc = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (rc={rc})")
        restore_config()
        return 1
    try:
        run_phase(PHASE1_TESTS, "Phase 1: main chat tests")
    finally:
        stop_server(proc)

    # Phase 2: history + offline persistence (fresh server for clean state).
    write_config()
    truncate_log()
    proc, rc = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (rc={rc})")
        restore_config()
        return 1
    try:
        run_phase(PHASE2_TESTS, "Phase 2: history + offline persistence")
    finally:
        stop_server(proc)

    restore_config()

    # Summary
    print("\n" + "=" * 60)
    print("SUMMARY")
    print("=" * 60)
    total = len(RESULTS)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print(f"Total: {total}  PASS: {passed}  FAIL: {failed}")
    if failed:
        print("\nFailed tests:")
        for tid, status, detail in RESULTS:
            if status == "FAIL":
                print(f"  [{tid}] {detail}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
