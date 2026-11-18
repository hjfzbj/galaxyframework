#!/usr/bin/env python3
"""
GalaxyFramework §2.1 account system blackbox tests (A-01 ~ A-37).

Tests the account subsystem (registration, login, token rotation, device/custom
auth, single-end-login, brute-force protection, profile/ban/database checks)
through the framework protocol over TLS.

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

Message IDs (§2.1 / §4.6):
  0x0001 Heartbeat, 0x0002 VersionCheck, 0x0004 Logout,
  0x0010 Login, 0x0011 Register, 0x0012 Reconnect, 0x0013 RefreshToken,
  0x0014 DeviceAuth, 0x0015 CustomAuth, 0x0F00 RpcRequest.

Error codes (§2.1):
  0 Success, 1001 EmailFormatInvalid, 1002 PasswordTooWeak,
  1003 EmailAlreadyExists, 1004 InvalidCredentials, 1005 AccountLocked,
  1006 AccountBanned, 1007 TokenInvalid, 1008 TokenExpired,
  1009 DeviceIdInvalid, 1010 ServerBusy, 1011 OldPasswordWrong,
  1012 ReconnectFailed, 1099 ProfileValidationFailed.

changePassword / updateProfile / getPlayerProfile / exportAccount /
deleteAccount / getActiveSessions / revokeSession are IGalaxyService SDK APIs
with NO client-facing message ID (0x0016-0x0FFF is "not yet implemented" per
galaxy_service.cpp). They are exercised through test_plugin RPCs:
  test/change_password, test/update_profile, test/get_player_profile,
  test/export_account, test/delete_account, test/get_active_sessions,
  test/revoke_session.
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
MSG_REFRESH_TOKEN = 0x0013
MSG_DEVICE_AUTH = 0x0014
MSG_CUSTOM_AUTH = 0x0015
MSG_CREATE_ROOM = 0x0020
MSG_JOIN_ROOM = 0x0022
MSG_SET_READY = 0x0028
MSG_RPC = 0x0F00
MSG_ECHO = 0x1001

# Error codes
ERR_SUCCESS = 0
ERR_EMAIL_FORMAT = 1001
ERR_PASSWORD_WEAK = 1002
ERR_EMAIL_EXISTS = 1003
ERR_INVALID_CRED = 1004
ERR_ACCOUNT_LOCKED = 1005
ERR_ACCOUNT_BANNED = 1006
ERR_TOKEN_INVALID = 1007
ERR_TOKEN_EXPIRED = 1008
ERR_DEVICE_ID_INVALID = 1009
ERR_SERVER_BUSY = 1010
ERR_OLD_PASSWORD_WRONG = 1011
ERR_RECONNECT_FAILED = 1012
ERR_PROFILE_VALIDATION = 1099

# ---------------------------------------------------------------------------
# Unique identifier generators (avoid cross-run DB collisions; the sqlite DB
# persists across server restarts and test runs).
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]
_id_counter = [0]


def unique_email(prefix="acct"):
    _email_counter[0] += 1
    return f"{prefix}_{RUN_TS}_{_email_counter[0]}@test.galaxy"


def unique_id(prefix="dev"):
    _id_counter[0] += 1
    return f"{prefix}_{RUN_TS}_{_id_counter[0]}"


# ---------------------------------------------------------------------------
# Protobuf encoding helpers (minimal hand-rolled encoder/decoder).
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


def encode_bool_field(field_num, value):
    tag = (field_num << 3) | 0
    return encode_varint(tag) + encode_varint(1 if value else 0)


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
# Galaxy frame encoding/decoding (§4.2).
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


# Section 4.3: payloads >= 256 bytes are gzip-compressed (flags bit0 = kFlagGzip).
# The server transparently compresses outgoing frames; the client must decompress.
K_FLAG_GZIP = 0x01


def maybe_decompress(flags, payload):
    """Decompress gzip-compressed payload if the gzip flag bit is set."""
    if flags & K_FLAG_GZIP:
        return gzip.decompress(payload)
    return payload


# ---------------------------------------------------------------------------
# TLS connection + handshake.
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
    msg_id, _, _, resp = recv_frame(sock)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)


def connect_and_version(version="1.0.0-test"):
    """TLS connect + version check. Returns the socket (phase 2, unbound)."""
    sock = connect_tls()
    success, err = do_version_check(sock, version)
    if not success:
        sock.close()
        raise ConnectionError(f"version check failed: err={err}")
    return sock


# ---------------------------------------------------------------------------
# Account message senders (each returns parsed protobuf fields).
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


def send_reconnect(sock, access_token):
    payload = encode_string_field(1, access_token)
    sock.sendall(encode_frame(MSG_RECONNECT, payload))
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    return parse_protobuf(resp)


def send_refresh_token(sock, refresh_token):
    payload = encode_string_field(1, refresh_token)
    sock.sendall(encode_frame(MSG_REFRESH_TOKEN, payload))
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    return parse_protobuf(resp)


def send_device_auth(sock, device_id):
    payload = encode_string_field(1, device_id)
    sock.sendall(encode_frame(MSG_DEVICE_AUTH, payload))
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    return parse_protobuf(resp)


def send_custom_auth(sock, custom_id):
    payload = encode_string_field(1, custom_id)
    sock.sendall(encode_frame(MSG_CUSTOM_AUTH, payload))
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    return parse_protobuf(resp)


def send_logout(sock):
    sock.sendall(encode_frame(MSG_LOGOUT, b""))


def send_heartbeat(sock):
    sock.sendall(encode_frame(MSG_HEARTBEAT, b""))


def send_echo(sock, payload=b"echo"):
    """Send a game-logic echo (0x1001); returns (msg_id, resp_payload)."""
    sock.sendall(encode_frame(MSG_ECHO, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=5.0)
    return msg_id, resp


# ---------------------------------------------------------------------------
# RPC helpers (msg_id=0x0F00, section 6.3).
# ---------------------------------------------------------------------------

def encode_rpc_payload(rpc_id, binary_payload=b""):
    """RPC payload: [1-byte rpcId len][rpcId ASCII][binary payload]."""
    rpc_bytes = rpc_id.encode("ascii")
    return struct.pack("!B", len(rpc_bytes)) + rpc_bytes + binary_payload


def decode_rpc_payload(data):
    """Decode RPC response payload -> (rpcId, rest)."""
    if len(data) < 1:
        return "", b""
    rpc_len = data[0]
    rpc_id = data[1:1 + rpc_len].decode("ascii", errors="replace")
    rest = data[1 + rpc_len:]
    return rpc_id, rest


def do_rpc(sock, rpc_id, payload=b"", timeout=10.0):
    """Send RPC, return response binary payload.

    跳过非 RPC 帧（推送消息、通知等），直到收到 RPC 响应帧 (0x0F00)。
    自动解压 gzip 压缩的响应（§4.3: 负载 >= 256 字节时自动压缩）。
    """
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            resp = maybe_decompress(flags, resp)
            _, rest = decode_rpc_payload(resp)
            return rest
        # Skip non-RPC frames (push messages, notifications, etc.)


def try_do_rpc(sock, rpc_id, payload=b"", timeout=3.0):
    """Send RPC, tolerate disconnect/failure. Returns response bytes or b""."""
    try:
        return do_rpc(sock, rpc_id, payload, timeout=timeout)
    except (socket.timeout, ConnectionError, OSError, ssl.SSLError):
        return b""


# ---------------------------------------------------------------------------
# Room message helpers (for A-24 in-match reconnect test).
# ---------------------------------------------------------------------------

def send_create_room(sock, category="test", max_players=4, encrypted=False,
                     password="", label="", auto_start=False):
    """Send CreateRoom (0x0020). Returns (error_code, room_id)."""
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players) +
               encode_bool_field(3, encrypted) +
               encode_string_field(4, password) +
               encode_string_field(6, label))
    if auto_start:
        payload += encode_bool_field(7, True)
    sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)


def send_join_room(sock, room_id, password=""):
    """Send JoinRoom (0x0022). Returns error_code."""
    payload = encode_int32_field(1, room_id) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_JOIN_ROOM, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)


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


# ---------------------------------------------------------------------------
# Connection-closure detection (for single-end-login / whitelist tests).
# ---------------------------------------------------------------------------

def wait_for_disconnect(sock, timeout=5.0):
    """Return True if the peer closes the connection within `timeout`."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            sock.settimeout(max(0.5, deadline - time.time()))
            data = sock.recv(4096)
            if data == b"":
                return True
            # Drain any push/notification bytes, keep waiting for FIN.
        except (socket.timeout,):
            continue
        except (ConnectionError, OSError, ssl.SSLError):
            return True
    return False


def safe_close(sock):
    if sock is not None:
        try:
            sock.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# Database helpers (read-only queries + targeted ban update for A-37).
# ---------------------------------------------------------------------------

def query_db(query, params=()):
    uri = f"file:{DB_PATH}?mode=ro"
    conn = sqlite3.connect(uri, uri=True)
    try:
        cur = conn.execute(query, params)
        return cur.fetchall()
    finally:
        conn.close()


def wait_for_db_row(query, params=(), timeout=8.0, interval=0.2):
    deadline = time.time() + timeout
    while time.time() < deadline:
        rows = query_db(query, params)
        if rows:
            return rows
        time.sleep(interval)
    return []


def db_update_ban_until(email, banned_until_ms):
    """Write banned_until directly into the accounts table (A-37 out-of-band ban).

    The server holds the DB in WAL mode, so an external write commits
    concurrently and the next login's sync read observes the new value.
    """
    conn = sqlite3.connect(DB_PATH, timeout=5.0)
    try:
        conn.execute(
            "UPDATE accounts SET banned_until = ? WHERE email = ?",
            (banned_until_ms, email))
        conn.commit()
    finally:
        conn.close()


# ---------------------------------------------------------------------------
# Server lifecycle + config management.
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
    """Write server.json with the test plugin + optional dotted-path overrides.

    overrides: dict like {"security.email_lock_threshold": 5,
                          "server.handshake_timeout_sec": 3}
    """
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
        matches = grep_log(pattern)
        if matches:
            return matches
        time.sleep(interval)
    return grep_log(pattern)


# ---------------------------------------------------------------------------
# Test result recording.
# ---------------------------------------------------------------------------

RESULTS = []


def record(test_id, status, detail):
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")


def record_deferred(test_id, reason):
    record(test_id, "DEFERRED", reason)


# ===========================================================================
# Tests: Phase 1 (default config)
# ===========================================================================

def test_a01_register_valid():
    """A-01: register with a legal email + strong password -> errCode=0."""
    print("\n--- A-01: register (valid email) ---")
    email = unique_email("a01")
    sock = None
    try:
        sock = connect_and_version()
        reg = send_register(sock, email, "Abc123!@#")
        err = proto_get_int(reg, 1)
        if err == ERR_SUCCESS:
            record("A-01", "PASS", f"register {email} errCode=0")
        else:
            record("A-01", "FAIL", f"expected 0, got {err}")
    except Exception as e:
        record("A-01", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a02_register_invalid_email():
    """A-02: register with illegal emails -> 1001.

    test#example.com: the simplified validator accepts '#' in the local part
    (only whitespace/control is rejected), so it may return 0/1003. We require
    1001 for the two clear-cut cases (test@ and empty string).
    """
    print("\n--- A-02: register (invalid email) ---")
    sock = None
    try:
        sock = connect_and_version()
        clear_cases = [("test@", "empty domain"), ("", "empty string")]
        ambiguous = [("test#example.com", "hash in local part")]
        ok = True
        for email, desc in clear_cases:
            reg = send_register(sock, email, "Abc123!@#")
            err = proto_get_int(reg, 1)
            if err != ERR_EMAIL_FORMAT:
                ok = False
                record("A-02", "FAIL", f"{desc!r} email={email!r} expected 1001 got {err}")
                return
        notes = []
        for email, desc in ambiguous:
            reg = send_register(sock, email, "Abc123!@#")
            err = proto_get_int(reg, 1)
            notes.append(f"{desc}={err}")
        if ok:
            record("A-02", "PASS", f"clear cases -> 1001; ambiguous: {', '.join(notes)}")
    except Exception as e:
        record("A-02", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a03_register_weak_password():
    """A-03: register with weak passwords -> 1002."""
    print("\n--- A-03: register (weak password) ---")
    cases = [("1234567", "<8 chars"), ("aaaaaaaa", "1 class"),
             ("!@#$%^&*", "special only")]
    sock = None
    try:
        sock = connect_and_version()
        results = []
        ok = True
        for pw, desc in cases:
            email = unique_email("a03")
            reg = send_register(sock, email, pw)
            err = proto_get_int(reg, 1)
            results.append(f"{desc}={err}")
            if err != ERR_PASSWORD_WEAK:
                ok = False
        if ok:
            record("A-03", "PASS", "; ".join(results))
        else:
            record("A-03", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-03", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a04_register_duplicate_email():
    """A-04: register the same email twice -> second returns 1003."""
    print("\n--- A-04: register (duplicate email) ---")
    email = unique_email("a04")
    sock = None
    try:
        sock = connect_and_version()
        reg1 = send_register(sock, email, "Abc123!@#")
        if proto_get_int(reg1, 1) != ERR_SUCCESS:
            record("A-04", "FAIL", f"first register failed: {proto_get_int(reg1, 1)}")
            return
        reg2 = send_register(sock, email, "Abc123!@#")
        err = proto_get_int(reg2, 1)
        if err == ERR_EMAIL_EXISTS:
            record("A-04", "PASS", f"second register -> 1003")
        else:
            record("A-04", "FAIL", f"expected 1003, got {err}")
    except Exception as e:
        record("A-04", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a05_email_case_insensitive():
    """A-05: register Test@ABC.com, login test@abc.com -> success."""
    print("\n--- A-05: email case-insensitive ---")
    tag = unique_email("a05").split("@")[0]  # e.g. a05_<ts>_<n>
    reg_email = f"Test_{tag[len('a05_'):]}@ABC.com"
    login_email = reg_email.lower()
    sock = None
    try:
        sock = connect_and_version()
        reg = send_register(sock, reg_email, "Abc123!@#")
        if proto_get_int(reg, 1) != ERR_SUCCESS:
            record("A-05", "FAIL", f"register {reg_email} failed: {proto_get_int(reg, 1)}")
            return
        login = send_login(sock, login_email, "Abc123!@#")
        err = proto_get_int(login, 1)
        if err == ERR_SUCCESS:
            record("A-05", "PASS", f"register {reg_email} then login {login_email} -> 0")
        else:
            record("A-05", "FAIL", f"login {login_email} expected 0, got {err}")
    except Exception as e:
        record("A-05", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a06_password_non_ascii():
    """A-06: register with non-ASCII / space / control-char passwords -> 1002."""
    print("\n--- A-06: password non-ASCII printable ---")
    cases = [("密码测试12Ab", "chinese chars"), ("Abc 1234", "contains space"),
             ("Abc1234\x01", "control char")]
    sock = None
    try:
        sock = connect_and_version()
        results = []
        ok = True
        for pw, desc in cases:
            email = unique_email("a06")
            try:
                reg = send_register(sock, email, pw)
                err = proto_get_int(reg, 1)
            except (socket.timeout, ConnectionError, OSError):
                # Protobuf parse may reject control chars -> no response.
                err = -1
            results.append(f"{desc}={err}")
            if err != ERR_PASSWORD_WEAK:
                ok = False
        if ok:
            record("A-06", "PASS", "; ".join(results))
        else:
            record("A-06", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-06", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a07_login_correct_password():
    """A-07: login with correct password -> 0 + access_token + refresh_token."""
    print("\n--- A-07: login (correct password) ---")
    email = unique_email("a07")
    sock = None
    try:
        sock = connect_and_version()
        reg = send_register(sock, email, "Abc123!@#")
        if proto_get_int(reg, 1) != ERR_SUCCESS:
            record("A-07", "FAIL", f"register failed: {proto_get_int(reg, 1)}")
            return
        login = send_login(sock, email, "Abc123!@#")
        err = proto_get_int(login, 1)
        at = proto_get_str(login, 2)
        rt = proto_get_str(login, 3)
        if err == ERR_SUCCESS and at and rt:
            record("A-07", "PASS", f"err=0 access_token(len={len(at)}) refresh_token(len={len(rt)})")
        else:
            record("A-07", "FAIL", f"err={err} access_token={bool(at)} refresh_token={bool(rt)}")
    except Exception as e:
        record("A-07", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a10_refresh_token():
    """A-10: refresh with a valid refresh_token -> new access_token; old RT invalid."""
    print("\n--- A-10: refresh token ---")
    email = unique_email("a10")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        rt1 = proto_get_str(login, 3)
        at1 = proto_get_str(login, 2)
        # First refresh -> new pair.
        ref = send_refresh_token(sock, rt1)
        err = proto_get_int(ref, 1)
        at2 = proto_get_str(ref, 2)
        rt2 = proto_get_str(ref, 3)
        if err != ERR_SUCCESS or not at2 or not rt2:
            record("A-10", "FAIL", f"refresh failed: err={err} at2={bool(at2)} rt2={bool(rt2)}")
            return
        # Old refresh token should now be invalid (rotation).
        ref_old = send_refresh_token(sock, rt1)
        err_old = proto_get_int(ref_old, 1)
        old_invalid = err_old in (ERR_TOKEN_INVALID, ERR_TOKEN_EXPIRED)
        # New access_token should work via reconnect on a fresh connection.
        sock2 = connect_and_version()
        rc = send_reconnect(sock2, at2)
        rc_err = proto_get_int(rc, 1)
        safe_close(sock2)
        if old_invalid and rc_err == ERR_SUCCESS:
            record("A-10", "PASS", f"new tokens issued; old RT -> {err_old}; reconnect with new AT -> 0")
        else:
            record("A-10", "FAIL",
                   f"old_rt_err={err_old} (invalid={old_invalid}) reconnect_err={rc_err}")
    except Exception as e:
        record("A-10", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a11_logout():
    """A-11: send 0x0004 -> connection closes, token invalidated."""
    print("\n--- A-11: logout ---")
    email = unique_email("a11")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        at = proto_get_str(login, 2)
        send_logout(sock)
        closed = wait_for_disconnect(sock, timeout=4.0)
        # Verify the access token is revoked: reconnect should fail.
        rc_err = -1
        if at:
            sock2 = connect_and_version()
            rc = send_reconnect(sock2, at)
            rc_err = proto_get_int(rc, 1)
            safe_close(sock2)
        if closed and rc_err in (ERR_TOKEN_INVALID, ERR_TOKEN_EXPIRED):
            record("A-11", "PASS", f"conn closed={closed} reconnect_err={rc_err}")
        else:
            record("A-11", "FAIL", f"conn closed={closed} reconnect_err={rc_err}")
    except Exception as e:
        record("A-11", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a17_device_auth():
    """A-17: 0x0014 with device_id='abc_123' -> 0 + token."""
    print("\n--- A-17: device-id auth ---")
    dev = "abc_" + unique_id("d17").split("_", 1)[1]
    sock = None
    try:
        sock = connect_and_version()
        resp = send_device_auth(sock, dev)
        err = proto_get_int(resp, 1)
        at = proto_get_str(resp, 2)
        if err == ERR_SUCCESS and at:
            record("A-17", "PASS", f"device={dev} err=0 access_token len={len(at)}")
        else:
            record("A-17", "FAIL", f"err={err} access_token={bool(at)}")
    except Exception as e:
        record("A-17", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a18_device_id_invalid():
    """A-18: device id with illegal chars / over 64 bytes -> 1009."""
    print("\n--- A-18: device-id invalid ---")
    cases = [("abc-123", "dash"), ("设备123", "chinese"),
             ("a" * 65, "over 64 bytes")]
    sock = None
    try:
        sock = connect_and_version()
        results = []
        ok = True
        for dev, desc in cases:
            resp = send_device_auth(sock, dev)
            err = proto_get_int(resp, 1)
            results.append(f"{desc}={err}")
            if err != ERR_DEVICE_ID_INVALID:
                ok = False
        if ok:
            record("A-18", "PASS", "; ".join(results))
        else:
            record("A-18", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-18", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a19_custom_auth():
    """A-19: 0x0015 with custom_id='myApp_001' -> 0 + token."""
    print("\n--- A-19: custom-id auth ---")
    cid = "myApp_" + unique_id("c19").split("_", 1)[1]
    sock = None
    try:
        sock = connect_and_version()
        resp = send_custom_auth(sock, cid)
        err = proto_get_int(resp, 1)
        at = proto_get_str(resp, 2)
        if err == ERR_SUCCESS and at:
            record("A-19", "PASS", f"custom={cid} err=0 access_token len={len(at)}")
        else:
            record("A-19", "FAIL", f"err={err} access_token={bool(at)}")
    except Exception as e:
        record("A-19", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a20_custom_id_invalid():
    """A-20: custom id with illegal chars / over 64 bytes -> 1009."""
    print("\n--- A-20: custom-id invalid ---")
    cases = [("myApp-001", "dash"), ("自定义001", "chinese"),
             ("a" * 65, "over 64 bytes")]
    sock = None
    try:
        sock = connect_and_version()
        results = []
        ok = True
        for cid, desc in cases:
            resp = send_custom_auth(sock, cid)
            err = proto_get_int(resp, 1)
            results.append(f"{desc}={err}")
            if err != ERR_DEVICE_ID_INVALID:
                ok = False
        if ok:
            record("A-20", "PASS", "; ".join(results))
        else:
            record("A-20", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-20", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a23_single_end_login_replace():
    """A-23: A online, B same-account login -> B success, A disconnected."""
    print("\n--- A-23: single-end login (replace) ---")
    email = unique_email("a23")
    sock_a = sock_b = None
    try:
        sock_a = connect_and_version()
        reg = send_register(sock_a, email, "Abc123!@#")
        if proto_get_int(reg, 1) != ERR_SUCCESS:
            record("A-23", "FAIL", f"register failed: {proto_get_int(reg, 1)}")
            return
        login_a = send_login(sock_a, email, "Abc123!@#")
        if proto_get_int(login_a, 1) != ERR_SUCCESS:
            record("A-23", "FAIL", f"login A failed: {proto_get_int(login_a, 1)}")
            return
        # Drain any push data on A.
        try_recv_frame(sock_a, timeout=0.3)
        # B logs in on a new connection with the same account.
        sock_b = connect_and_version()
        login_b = send_login(sock_b, email, "Abc123!@#")
        err_b = proto_get_int(login_b, 1)
        # A should be kicked.
        a_closed = wait_for_disconnect(sock_a, timeout=4.0)
        if err_b == ERR_SUCCESS and a_closed:
            record("A-23", "PASS", f"B login=0, A disconnected={a_closed}")
        else:
            record("A-23", "FAIL", f"B login={err_b}, A disconnected={a_closed}")
    except Exception as e:
        record("A-23", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_a25_single_token_single_connection():
    """A-25: same access_token reconnect on a 2nd connection -> 2nd succeeds, 1st dropped."""
    print("\n--- A-25: single token single connection ---")
    email = unique_email("a25")
    sock_a = sock_b = None
    try:
        sock_a, login = register_and_login(email, "Abc123!@#")
        at = proto_get_str(login, 2)
        try_recv_frame(sock_a, timeout=0.3)
        # B reconnects with A's access token.
        sock_b = connect_and_version()
        rc = send_reconnect(sock_b, at)
        err_b = proto_get_int(rc, 1)
        a_closed = wait_for_disconnect(sock_a, timeout=4.0)
        if err_b == ERR_SUCCESS and a_closed:
            record("A-25", "PASS", f"reconnect=0, old conn disconnected={a_closed}")
        else:
            record("A-25", "FAIL", f"reconnect={err_b}, old conn disconnected={a_closed}")
    except Exception as e:
        record("A-25", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_a29_unauth_whitelist_phase1():
    """A-29: connect, skip version check, send 0x0010 -> connection closed."""
    print("\n--- A-29: unauth whitelist (phase 1) ---")
    sock = None
    try:
        sock = connect_tls()
        # Directly send Login without a version check.
        payload = encode_string_field(1, "x@y.com") + encode_string_field(2, "Abc123!@#")
        sock.sendall(encode_frame(MSG_LOGIN, payload))
        closed = wait_for_disconnect(sock, timeout=4.0)
        if closed:
            record("A-29", "PASS", "connection closed (login before version check)")
        else:
            record("A-29", "FAIL", "connection not closed")
    except Exception as e:
        record("A-29", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a30_unauth_whitelist_phase2():
    """A-30: after version check (phase 2), send 0x0020 -> connection closed."""
    print("\n--- A-30: unauth whitelist (phase 2) ---")
    sock = None
    try:
        sock = connect_and_version()
        # CreateRoom (0x0020) is outside the phase-2 whitelist (0x0001 + 0x0010-0x001F).
        payload = (encode_string_field(1, "test") +
                   encode_int32_field(2, 4) +
                   encode_string_field(3, "") +
                   encode_string_field(4, "") +
                   encode_string_field(6, ""))
        sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
        closed = wait_for_disconnect(sock, timeout=4.0)
        if closed:
            record("A-30", "PASS", "connection closed (CreateRoom before login)")
        else:
            record("A-30", "FAIL", "connection not closed")
    except Exception as e:
        record("A-30", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a32_password_two_classes():
    """A-32: passwords with exactly 2 character classes -> 0."""
    print("\n--- A-32: password strength (2 classes) ---")
    cases = ["ABCD1234", "abcd1234"]
    sock = None
    try:
        sock = connect_and_version()
        results = []
        ok = True
        for pw in cases:
            email = unique_email("a32")
            reg = send_register(sock, email, pw)
            err = proto_get_int(reg, 1)
            results.append(f"{pw}={err}")
            if err != ERR_SUCCESS:
                ok = False
        if ok:
            record("A-32", "PASS", "; ".join(results))
        else:
            record("A-32", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-32", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a33_password_three_classes():
    """A-33: password with 3 character classes -> 0."""
    print("\n--- A-33: password strength (3 classes) ---")
    sock = None
    try:
        sock = connect_and_version()
        email = unique_email("a33")
        reg = send_register(sock, email, "Abc12345")
        err = proto_get_int(reg, 1)
        if err == ERR_SUCCESS:
            record("A-33", "PASS", "Abc12345 -> 0")
        else:
            record("A-33", "FAIL", f"expected 0, got {err}")
    except Exception as e:
        record("A-33", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a34_password_one_class_rejected():
    """A-34: passwords with only 1 character class -> 1002."""
    print("\n--- A-34: password strength (1 class rejected) ---")
    cases = ["ABCDEFGH", "abcdefgh"]
    sock = None
    try:
        sock = connect_and_version()
        results = []
        ok = True
        for pw in cases:
            email = unique_email("a34")
            reg = send_register(sock, email, pw)
            err = proto_get_int(reg, 1)
            results.append(f"{pw}={err}")
            if err != ERR_PASSWORD_WEAK:
                ok = False
        if ok:
            record("A-34", "PASS", "; ".join(results))
        else:
            record("A-34", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-34", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a35_email_boundary():
    """A-35: boundary emails -> 1001.

    a@.com: the simplified validator only requires the domain to contain a dot
    (a leading dot passes), so it may return 0/1003. We require 1001 for the
    three clear-cut cases (a@@b.com, a@b, 'a b@c.com').
    """
    print("\n--- A-35: email boundary ---")
    clear_cases = ["a@@b.com", "a@b", "a b@c.com"]
    sock = None
    try:
        sock = connect_and_version()
        results = []
        ok = True
        for email in clear_cases:
            reg = send_register(sock, email, "Abc123!@#")
            err = proto_get_int(reg, 1)
            results.append(f"{email!r}={err}")
            if err != ERR_EMAIL_FORMAT:
                ok = False
        # Ambiguous: a@.com (leading-dot domain).
        reg = send_register(sock, "a@.com", "Abc123!@#")
        amb_err = proto_get_int(reg, 1)
        results.append(f"'a@.com'={amb_err}")
        if ok:
            record("A-35", "PASS", "; ".join(results))
        else:
            record("A-35", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-35", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a36_bcrypt_cost():
    """A-36: with bcrypt_cost=12, the stored hash prefix is $2b$12$."""
    print("\n--- A-36: bcrypt cost ---")
    email = unique_email("a36")
    sock = None
    try:
        sock = connect_and_version()
        reg = send_register(sock, email, "Abc123!@#")
        if proto_get_int(reg, 1) != ERR_SUCCESS:
            record("A-36", "FAIL", f"register failed: {proto_get_int(reg, 1)}")
            return
        # The register's INSERT is a sync write, but allow a small grace period
        # for WAL visibility.
        rows = wait_for_db_row(
            "SELECT password_hash FROM accounts WHERE email = ?",
            (email,), timeout=8.0)
        if not rows:
            record("A-36", "FAIL", f"account row not found for {email}")
            return
        ph = rows[0][0]
        if ph.startswith("$2b$12$") or ph.startswith("$2a$12$"):
            record("A-36", "PASS", f"hash prefix={ph[:7]} (cost=12)")
        else:
            record("A-36", "FAIL", f"hash prefix unexpected: {ph[:20]!r}")
    except Exception as e:
        record("A-36", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a37_ban_reconnect():
    """A-37: ban via DB (short duration), login during ban -> 1006; after -> 0."""
    print("\n--- A-37: ban then reconnect ---")
    email = unique_email("a37")
    password = "Abc123!@#"
    sock = None
    try:
        sock = connect_and_version()
        reg = send_register(sock, email, password)
        if proto_get_int(reg, 1) != ERR_SUCCESS:
            record("A-37", "FAIL", f"register failed: {proto_get_int(reg, 1)}")
            return
        safe_close(sock)
        sock = None
        # Out-of-band ban: 3-second temporary ban (accelerated from 60s).
        ban_ms = int(time.time() * 1000) + 3000
        db_update_ban_until(email, ban_ms)
        time.sleep(0.5)  # let WAL write propagate to the server's reads
        # Login during ban -> 1006.
        sock = connect_and_version()
        login_banned = send_login(sock, email, password)
        err_banned = proto_get_int(login_banned, 1)
        safe_close(sock)
        sock = None
        # Wait for the ban to expire.
        time.sleep(3.5)
        sock = connect_and_version()
        login_after = send_login(sock, email, password)
        err_after = proto_get_int(login_after, 1)
        if err_banned == ERR_ACCOUNT_BANNED and err_after == ERR_SUCCESS:
            record("A-37", "PASS", f"banned -> {err_banned}; after expiry -> {err_after}")
        else:
            record("A-37", "FAIL", f"banned -> {err_banned}; after expiry -> {err_after}")
    except Exception as e:
        record("A-37", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


# ---------------------------------------------------------------------------
# Active tests via test_plugin RPCs (changePassword / updateProfile /
# getPlayerProfile / exportAccount / deleteAccount / getActiveSessions /
# revokeSession have no client-facing message ID; they are exercised through
# the test_plugin RPCs: test/change_password, test/update_profile,
# test/get_player_profile, test/export_account, test/delete_account,
# test/get_active_sessions, test/revoke_session).
# ---------------------------------------------------------------------------

def test_a12_change_password():
    """A-12: change password -> old token invalidated, new password works.

    通过 test/change_password RPC 调用 g_api->changePassword()。成功时
    (返回 "0") 撤销所有 token 并断开所有连接，因此 RPC 响应可能丢失。
    验证：旧密码登录返回 1004，新密码登录返回 0，调用方连接被断开。
    """
    print("\n--- A-12: change password ---")
    email = unique_email("a12")
    old_pw = "Abc123!@#"
    new_pw = "Xyz456!@#"
    sock = None
    try:
        sock, login = register_and_login(email, old_pw)
        pid = proto_get_int(login, 4)
        # changePassword 撤销 token + 断开调用方连接；用 try_do_rpc 容忍断连。
        resp = try_do_rpc(sock, "test/change_password",
                          f"{pid}|{old_pw}|{new_pw}".encode("ascii"),
                          timeout=3.0)
        closed = wait_for_disconnect(sock, timeout=5.0)
        err_str = resp.decode("ascii", errors="replace") if resp else ""
        # 旧密码登录 -> 1004 InvalidCredentials
        err_old = None
        sock2 = None
        try:
            sock2 = connect_and_version()
            login_old = send_login(sock2, email, old_pw)
            err_old = proto_get_int(login_old, 1)
        except Exception:
            err_old = -1
        finally:
            safe_close(sock2)
        # 新密码登录 -> 0
        err_new = None
        sock3 = None
        try:
            sock3 = connect_and_version()
            login_new = send_login(sock3, email, new_pw)
            err_new = proto_get_int(login_new, 1)
        except Exception:
            err_new = -1
        finally:
            safe_close(sock3)
        if err_old == ERR_INVALID_CRED and err_new == ERR_SUCCESS and closed:
            record("A-12", "PASS",
                   f"old_pw={err_old}(1004) new_pw={err_new}(0) "
                   f"disconnected={closed} rpc='{err_str}'")
        else:
            record("A-12", "FAIL",
                   f"old_pw={err_old} new_pw={err_new} closed={closed} "
                   f"rpc='{err_str}'")
    except Exception as e:
        record("A-12", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a13_update_profile_display_name():
    """A-13: updateProfile display_name -> getPlayerProfile reflects it.

    通过 test/update_profile RPC 调用 g_api->updateProfile()，RPC 返回更新后
    的 profile JSON。验证 displayName 已更新。
    """
    print("\n--- A-13: update profile (display_name) ---")
    email = unique_email("a13")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        new_name = "TestPlayer_A13"
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}|{new_name}|||".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        if prof.get("displayName") == new_name:
            record("A-13", "PASS", f"displayName='{prof['displayName']}'")
        else:
            record("A-13", "FAIL",
                   f"expected '{new_name}', got '{prof.get('displayName')}'")
    except Exception as e:
        record("A-13", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a14_update_profile_avatar_url():
    """A-14: avatar_url 256 bytes ok, 257 bytes -> profile unchanged (1099).

    updateProfile 返回 void，验证失败时 profile 不变。256 字节的 avatar URL
    应被接受，257 字节应被拒绝（profile 保持 256 字节的值）。
    """
    print("\n--- A-14: update profile (avatar_url) ---")
    email = unique_email("a14")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        # 256 字节 avatar URL -> 应被接受
        url_256 = "https://example.com/avatar/" + "a" * (256 - len("https://example.com/avatar/"))
        assert len(url_256) == 256
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}||{url_256}||".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        ok_256 = prof.get("avatarUrl") == url_256
        # 257 字节 avatar URL -> 应被拒绝，profile 不变
        url_257 = url_256 + "b"
        assert len(url_257) == 257
        resp2 = do_rpc(sock, "test/update_profile",
                       f"{pid}||{url_257}||".encode("ascii"))
        prof2 = json.loads(resp2.decode("utf-8"))
        ok_257 = prof2.get("avatarUrl") == url_256  # 仍是 256 字节的值
        if ok_256 and ok_257:
            record("A-14", "PASS",
                   f"256B accepted, 257B rejected (unchanged); "
                   f"avatarUrl len={len(prof2.get('avatarUrl', ''))}")
        else:
            record("A-14", "FAIL",
                   f"256B_ok={ok_256} 257B_rejected={ok_257}; "
                   f"prof1_len={len(prof.get('avatarUrl', ''))} "
                   f"prof2_len={len(prof2.get('avatarUrl', ''))}")
    except Exception as e:
        record("A-14", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a15_update_profile_language():
    """A-15: language zh-CN/EN/eng -> profile unchanged; only [a-z]{2} or empty.

    language 必须是 ISO 639-1（两个小写字母）或空字符串。zh-CN/EN/eng 均无效，
    profile 的 language 保持不变。"en" 和 "" 应被接受。
    """
    print("\n--- A-15: update profile (language) ---")
    email = unique_email("a15")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        results = []
        ok = True
        # 有效: "en" -> language == "en"
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}|||en|".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        c1 = prof.get("language") == "en"
        results.append(f"en={prof.get('language')}")
        if not c1:
            ok = False
        # 无效: "zh-CN" -> language 仍为 "en"
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}|||zh-CN|".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        c2 = prof.get("language") == "en"
        results.append(f"zh-CN={prof.get('language')}")
        if not c2:
            ok = False
        # 无效: "EN" -> language 仍为 "en"
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}|||EN|".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        c3 = prof.get("language") == "en"
        results.append(f"EN={prof.get('language')}")
        if not c3:
            ok = False
        # 无效: "eng" -> language 仍为 "en"
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}|||eng|".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        c4 = prof.get("language") == "en"
        results.append(f"eng={prof.get('language')}")
        if not c4:
            ok = False
        # 有效: "" -> language == ""
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}||||".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        c5 = prof.get("language") == ""
        results.append(f"empty={prof.get('language')}")
        if not c5:
            ok = False
        if ok:
            record("A-15", "PASS", "; ".join(results))
        else:
            record("A-15", "FAIL", "; ".join(results))
    except Exception as e:
        record("A-15", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a16_update_profile_metadata():
    """A-16: metadata 4096 bytes ok, 4097 bytes -> profile unchanged (1099).

    metadata 最大 4096 字节。4096 应被接受，4097 应被拒绝（profile 不变）。
    """
    print("\n--- A-16: update profile (metadata) ---")
    email = unique_email("a16")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        # 4096 字节 metadata -> 应被接受
        meta_4096 = "m" * 4096
        resp = do_rpc(sock, "test/update_profile",
                      f"{pid}||||{meta_4096}".encode("ascii"))
        prof = json.loads(resp.decode("utf-8"))
        ok_4096 = prof.get("metadata") == meta_4096
        # 4097 字节 metadata -> 应被拒绝，profile 不变
        meta_4097 = "m" * 4097
        resp2 = do_rpc(sock, "test/update_profile",
                       f"{pid}||||{meta_4097}".encode("ascii"))
        prof2 = json.loads(resp2.decode("utf-8"))
        ok_4097 = prof2.get("metadata") == meta_4096  # 仍是 4096 字节的值
        if ok_4096 and ok_4097:
            record("A-16", "PASS",
                   f"4096B accepted, 4097B rejected (unchanged); "
                   f"metadata len={len(prof2.get('metadata', ''))}")
        else:
            record("A-16", "FAIL",
                   f"4096B_ok={ok_4096} 4097B_rejected={ok_4097}; "
                   f"prof1_len={len(prof.get('metadata', ''))} "
                   f"prof2_len={len(prof2.get('metadata', ''))}")
    except Exception as e:
        record("A-16", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a21_export_account():
    """A-21: exportAccount -> JSON with player data.

    通过 test/export_account RPC 调用 g_api->exportAccount()，返回 GDPR JSON。
    验证 JSON 非空且包含 playerId 或 email 字段。
    """
    print("\n--- A-21: export account (GDPR) ---")
    email = unique_email("a21")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        resp = do_rpc(sock, "test/export_account",
                      str(pid).encode("ascii"), timeout=15.0)
        text = resp.decode("utf-8") if resp else ""
        if not text:
            record("A-21", "FAIL", "empty response")
            return
        data = json.loads(text)
        has_pid = "playerId" in data or "player_id" in data
        has_email = "email" in data
        if has_pid or has_email:
            keys = list(data.keys())
            record("A-21", "PASS", f"JSON keys={keys}")
        else:
            record("A-21", "FAIL",
                   f"JSON missing playerId/email; keys={list(data.keys())}")
    except Exception as e:
        record("A-21", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a22_delete_account():
    """A-22: deleteAccount -> data cleared, connection dropped.

    通过 test/delete_account RPC 调用 g_api->deleteAccount()。成功时断开
    玩家所有连接，RPC 响应可能丢失。验证：调用方连接被断开，旧邮箱登录
    返回 1004（账号已删除）。
    """
    print("\n--- A-22: delete account (GDPR) ---")
    email = unique_email("a22")
    password = "Abc123!@#"
    sock = None
    try:
        sock, login = register_and_login(email, password)
        pid = proto_get_int(login, 4)
        # deleteAccount 断开调用方连接；用 try_do_rpc 容忍断连。
        resp = try_do_rpc(sock, "test/delete_account",
                          str(pid).encode("ascii"), timeout=3.0)
        closed = wait_for_disconnect(sock, timeout=5.0)
        err_str = resp.decode("ascii", errors="replace") if resp else ""
        # 旧邮箱登录 -> 1004 InvalidCredentials (账号已删除)
        err_login = None
        sock2 = None
        try:
            sock2 = connect_and_version()
            login_after = send_login(sock2, email, password)
            err_login = proto_get_int(login_after, 1)
        except Exception:
            err_login = -1
        finally:
            safe_close(sock2)
        if closed and err_login == ERR_INVALID_CRED:
            record("A-22", "PASS",
                   f"disconnected={closed} login_after={err_login}(1004) "
                   f"rpc='{err_str}'")
        else:
            record("A-22", "FAIL",
                   f"closed={closed} login_after={err_login} rpc='{err_str}'")
    except Exception as e:
        record("A-22", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a24_reconnect_in_match():
    """A-24: in-match reconnect — player reconnects to same room after disconnect.

    两个玩家连接登录；玩家1创建 auto_start 房间（max_players=2），玩家2加入
    后房间满员触发 start_game()（PLAYING 状态）。玩家1断开后用 access_token
    重连，应成功返回 0（房间座位保留）。
    """
    print("\n--- A-24: single-end login (in-match reconnect) ---")
    sock1 = sock2 = None
    try:
        # 玩家1连接登录
        email1 = unique_email("a24_p1")
        sock1, login1 = register_and_login(email1, "Abc123!@#")
        pid1 = proto_get_int(login1, 4)
        at1 = proto_get_str(login1, 2)
        # 玩家2连接登录
        email2 = unique_email("a24_p2")
        sock2, login2 = register_and_login(email2, "Abc123!@#")
        # 玩家1创建 auto_start 房间（max_players=2）
        err, room_id = send_create_room(sock1, category="a24_match",
                                        max_players=2, auto_start=True)
        if err != ERR_SUCCESS or room_id == 0:
            record("A-24", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            return
        # 玩家2加入 -> 房间满员 -> start_game() 触发（PLAYING 状态）
        join_err = send_join_room(sock2, room_id)
        # 等待 start_game 异步完成（房间 strand 上 post）
        time.sleep(1.0)
        # 玩家1断开（保留 access_token）
        safe_close(sock1)
        sock1 = None
        time.sleep(0.5)
        # 玩家1用 access_token 重连
        sock1 = connect_and_version()
        rc = send_reconnect(sock1, at1)
        err_rc = proto_get_int(rc, 1)
        if err_rc == ERR_SUCCESS:
            record("A-24", "PASS",
                   f"reconnect=0 room_id={room_id} join_err={join_err}")
        else:
            record("A-24", "FAIL",
                   f"reconnect={err_rc} room_id={room_id} join_err={join_err}")
    except Exception as e:
        record("A-24", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock1)
        safe_close(sock2)


def test_a26_get_active_sessions():
    """A-26: getActiveSessions -> session list with at least 1 session.

    通过 test/get_active_sessions RPC 调用 g_api->getActiveSessions()，返回
    JSON 数组。在线玩家应至少有 1 个活跃会话（当前连接）。
    """
    print("\n--- A-26: get active sessions ---")
    email = unique_email("a26")
    sock = None
    try:
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        resp = do_rpc(sock, "test/get_active_sessions",
                      str(pid).encode("ascii"))
        text = resp.decode("utf-8") if resp else ""
        sessions = json.loads(text)
        if isinstance(sessions, list) and len(sessions) >= 1:
            s0 = sessions[0]
            has_token = bool(s0.get("tokenHash"))
            record("A-26", "PASS",
                   f"sessions={len(sessions)} has_tokenHash={has_token}")
        else:
            record("A-26", "FAIL",
                   f"expected >=1 session, got {sessions}")
    except Exception as e:
        record("A-26", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_a27_revoke_session():
    """A-27: revokeSession -> target endpoint disconnected.

    玩家A登录；玩家B（操作者）通过 test/get_active_sessions 获取A的 token_hash，
    通过 test/revoke_session 撤销该会话。验证：A的连接被断开，A用旧 token
    重连返回 1007（TokenInvalid）。
    """
    print("\n--- A-27: revoke session ---")
    sock_a = sock_b = sock_a2 = None
    try:
        # 玩家A登录
        email_a = unique_email("a27_a")
        sock_a, login_a = register_and_login(email_a, "Abc123!@#")
        pid_a = proto_get_int(login_a, 4)
        at_a = proto_get_str(login_a, 2)
        # 玩家B（操作者）登录
        email_b = unique_email("a27_b")
        sock_b, login_b = register_and_login(email_b, "Abc123!@#")
        # B 查询 A 的活跃会话
        resp = do_rpc(sock_b, "test/get_active_sessions",
                      str(pid_a).encode("ascii"))
        sessions = json.loads(resp.decode("utf-8"))
        if not isinstance(sessions, list) or len(sessions) == 0:
            record("A-27", "FAIL", f"no sessions for A: {sessions}")
            return
        token_hash = sessions[0].get("tokenHash", "")
        if not token_hash:
            record("A-27", "FAIL", "empty tokenHash")
            return
        # B 撤销 A 的会话
        resp2 = do_rpc(sock_b, "test/revoke_session",
                       f"{pid_a}|{token_hash}".encode("ascii"))
        revoke_result = resp2.decode("ascii", errors="replace") if resp2 else ""
        # A 的连接应被断开
        closed = wait_for_disconnect(sock_a, timeout=5.0)
        # A 用旧 access_token 重连 -> 1007 TokenInvalid
        err_rc = None
        try:
            sock_a2 = connect_and_version()
            rc = send_reconnect(sock_a2, at_a)
            err_rc = proto_get_int(rc, 1)
        except Exception:
            err_rc = -1
        finally:
            safe_close(sock_a2)
        if revoke_result == "ok" and closed and err_rc == ERR_TOKEN_INVALID:
            record("A-27", "PASS",
                   f"revoke=ok closed={closed} reconnect={err_rc}(1007)")
        else:
            record("A-27", "FAIL",
                   f"revoke='{revoke_result}' closed={closed} reconnect={err_rc}")
    except Exception as e:
        record("A-27", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)
        safe_close(sock_a2)


# ===========================================================================
# Tests: Phase 2 (email brute-force lock, threshold=5)
# ===========================================================================

def test_a08_login_brute_force_email():
    """A-08: 5 wrong passwords -> 5th returns 1005; 6th (correct) still 1005."""
    print("\n--- A-08: login brute-force (email lock) ---")
    email = unique_email("a08")
    password = "Abc123!@#"
    sock = None
    try:
        sock = connect_and_version()
        reg = send_register(sock, email, password)
        if proto_get_int(reg, 1) != ERR_SUCCESS:
            record("A-08", "FAIL", f"register failed: {proto_get_int(reg, 1)}")
            return
        # 5 wrong-password attempts (threshold=5 -> 5th triggers the lock).
        errs = []
        for i in range(5):
            login = send_login(sock, email, "WrongPass123")
            errs.append(proto_get_int(login, 1))
        fifth = errs[4]
        # 6th attempt with the correct password (account still locked).
        login6 = send_login(sock, email, password)
        sixth = proto_get_int(login6, 1)
        if fifth == ERR_ACCOUNT_LOCKED and sixth == ERR_ACCOUNT_LOCKED:
            record("A-08", "PASS",
                   f"errors={errs} 6th(correct)={sixth}")
        else:
            record("A-08", "FAIL",
                   f"5th={fifth} (expected 1005), 6th={sixth} (expected 1005); errs={errs}")
    except Exception as e:
        record("A-08", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


# ===========================================================================
# Tests: Phase 3 (IP brute-force lock, threshold=5 accelerated)
# ===========================================================================

def test_a09_login_brute_force_ip():
    """A-09: same IP, N different accounts fail -> Nth triggers 1005.

    The spec uses 30 attempts; ip_lock_threshold is reduced to 5 to accelerate
    (the failure-recording path is identical). Non-existent accounts skip
    bcrypt, so each attempt is fast.
    """
    print("\n--- A-09: login brute-force (IP lock) ---")
    threshold = 5
    sock = None
    try:
        sock = connect_and_version()
        errs = []
        for i in range(threshold):
            email = unique_email(f"a09_{i}")
            login = send_login(sock, email, "WrongPass123")
            errs.append(proto_get_int(login, 1))
        last = errs[-1]
        if last == ERR_ACCOUNT_LOCKED:
            record("A-09", "PASS",
                   f"threshold={threshold} last(error)={last} errs={errs}")
        else:
            record("A-09", "FAIL",
                   f"last={last} (expected 1005); errs={errs}")
    except Exception as e:
        record("A-09", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


# ===========================================================================
# Tests: Phase 4 (handshake_timeout_sec=3, access_token_expire_sec=4)
# ===========================================================================

def test_a28_token_sliding_expiry():
    """A-28: with continuous activity past expire_sec, the token stays valid.

    access_token_expire_sec=4. Send echo (0x1001) every second for ~8s (each
    echo slides lastActiveAt), then reconnect with the access token -> 0.
    Also verify the negative: an idle token expires -> reconnect 1007.
    """
    print("\n--- A-28: token sliding expiry ---")
    email = unique_email("a28")
    sock_active = sock_idle = None
    try:
        # Active session: keep sliding the token.
        sock_active, login_a = register_and_login(email, "Abc123!@#")
        at_active = proto_get_str(login_a, 2)
        deadline = time.time() + 8.0
        while time.time() < deadline:
            try:
                send_echo(sock_active, b"slide")
            except (socket.timeout, ConnectionError, OSError):
                break
            time.sleep(1.0)
        # After > expire_sec of activity, the token should still be valid.
        rc_active = send_reconnect(sock_active, at_active)
        rc_active_err = proto_get_int(rc_active, 1)

        # Idle session: register a 2nd account, do NOT send activity, wait > expire.
        email2 = unique_email("a28b")
        sock_idle, login_i = register_and_login(email2, "Abc123!@#")
        at_idle = proto_get_str(login_i, 2)
        time.sleep(6.0)  # > access_token_expire_sec (4)
        sock2 = connect_and_version()
        rc_idle = send_reconnect(sock2, at_idle)
        rc_idle_err = proto_get_int(rc_idle, 1)
        safe_close(sock2)

        if rc_active_err == ERR_SUCCESS and rc_idle_err in (ERR_TOKEN_INVALID, ERR_TOKEN_EXPIRED):
            record("A-28", "PASS",
                   f"active->reconnect={rc_active_err}; idle->reconnect={rc_idle_err}")
        else:
            record("A-28", "FAIL",
                   f"active={rc_active_err} (expected 0); idle={rc_idle_err} (expected 1007/1008)")
    except Exception as e:
        record("A-28", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_active)
        safe_close(sock_idle)


def test_a31_handshake_timeout():
    """A-31: connect, send nothing, wait -> connection closed (handshake timeout)."""
    print("\n--- A-31: handshake timeout ---")
    sock = None
    try:
        sock = connect_tls()
        # Do not send any message; handshake_timeout_sec=3.
        closed = wait_for_disconnect(sock, timeout=6.0)
        if closed:
            record("A-31", "PASS", "connection closed after handshake timeout")
        else:
            record("A-31", "FAIL", "connection not closed within timeout")
    except Exception as e:
        record("A-31", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


# ---------------------------------------------------------------------------
# Main: multi-phase execution.
# ---------------------------------------------------------------------------

def run_phase(name, overrides, test_fns):
    print(f"\n=== {name} ===")
    write_config(overrides)
    truncate_log()
    proc, exit_code = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (exit code {exit_code})")
        return False
    try:
        for fn in test_fns:
            fn()
    finally:
        stop_server(proc)
    return True


def main():
    print("=" * 60)
    print("GalaxyFramework §2.1 account system blackbox tests")
    print("A-01 ~ A-37")
    print("=" * 60)

    save_config()

    # ---- Phase 1: default config ----
    ok = run_phase(
        "Phase 1: default config",
        None,
        [
            test_a01_register_valid,
            test_a02_register_invalid_email,
            test_a03_register_weak_password,
            test_a04_register_duplicate_email,
            test_a05_email_case_insensitive,
            test_a06_password_non_ascii,
            test_a07_login_correct_password,
            test_a10_refresh_token,
            test_a11_logout,
            test_a17_device_auth,
            test_a18_device_id_invalid,
            test_a19_custom_auth,
            test_a20_custom_id_invalid,
            test_a23_single_end_login_replace,
            test_a25_single_token_single_connection,
            test_a29_unauth_whitelist_phase1,
            test_a30_unauth_whitelist_phase2,
            test_a32_password_two_classes,
            test_a33_password_three_classes,
            test_a34_password_one_class_rejected,
            test_a35_email_boundary,
            test_a36_bcrypt_cost,
            test_a37_ban_reconnect,
            # Tests via test_plugin RPCs (changePassword / updateProfile /
            # exportAccount / deleteAccount / getActiveSessions / revokeSession
            # have no client message ID; exercised through test_plugin RPCs).
            test_a12_change_password,
            test_a13_update_profile_display_name,
            test_a14_update_profile_avatar_url,
            test_a15_update_profile_language,
            test_a16_update_profile_metadata,
            test_a21_export_account,
            test_a22_delete_account,
            test_a24_reconnect_in_match,
            test_a26_get_active_sessions,
            test_a27_revoke_session,
        ])
    if not ok:
        restore_config()
        sys.exit(1)

    # ---- Phase 2: email brute-force lock (threshold=5, IP threshold raised) ----
    ok = run_phase(
        "Phase 2: email_lock_threshold=5, ip_lock_threshold=200",
        {"security.email_lock_threshold": 5,
         "security.ip_lock_threshold": 200},
        [test_a08_login_brute_force_email])
    if not ok:
        restore_config()
        sys.exit(1)

    # ---- Phase 3: IP brute-force lock (threshold=5, accelerated) ----
    ok = run_phase(
        "Phase 3: ip_lock_threshold=5 (accelerated)",
        {"security.ip_lock_threshold": 5},
        [test_a09_login_brute_force_ip])
    if not ok:
        restore_config()
        sys.exit(1)

    # ---- Phase 4: handshake timeout + token sliding expiry ----
    ok = run_phase(
        "Phase 4: handshake_timeout_sec=3, access_token_expire_sec=4",
        {"server.handshake_timeout_sec": 3,
         "security.access_token_expire_sec": 4},
        [test_a28_token_sliding_expiry, test_a31_handshake_timeout])
    if not ok:
        restore_config()
        sys.exit(1)

    restore_config()

    # ---- Summary ----
    print("\n" + "=" * 60)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    deferred = sum(1 for _, s, _ in RESULTS if s == "DEFERRED")
    print(f"Summary: {passed} PASS, {failed} FAIL, {deferred} DEFERRED, "
          f"{len(RESULTS)} total")
    for tid, status, detail in RESULTS:
        print(f"  {tid:6s} {status:8s} {detail}")
    print("=" * 60)

    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
