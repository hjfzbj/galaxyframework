#!/usr/bin/env python3
"""
GalaxyFramework §2.5 match system blackbox tests (M-01 ~ M-12).

Tests the matchmaking subsystem (enqueue, disconnect cancel, auto-room
creation, required_players clamping, criteria expansion, timeout cancel,
client cancel, metadata limit, criteria length limit, onMatchRequest
validation, room-creation failure, getMatchQueueSize) through the framework
protocol over TLS.

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

Message IDs (§2.5 / §4.6, request=even, response=odd):
  0x0060 MatchEnqueue  / 0x0061 MatchEnqueueResp
  0x0062 MatchCancel   / 0x0063 MatchCancelResp
  0x0010 Login / 0x0011 Register (§2.1, account dependency)
  0x0020 CreateRoom / 0x0022 JoinRoom (§2.2, M-11 needs a player already
  in a room so join_room in form_room fails)

Error codes (§2.5, protocol_constants.hpp 3000-3099):
  3001 CriteriaTooLong, 3002 MatchDataTooLarge, 3003 AlreadyInQueue.

SDK-only operations (no client message ID, exercised via test_plugin RPCs):
  test/match       - control onMatchRequest mode (0=default, 1=append bogus
                     id for M-10, 2=return empty) and query getMatchQueueSize
                     (M-12).
  test/dismiss_room - dismiss a room (M-11 helper).

Match hook log lines (server.log) used for black-box observation:
  "[test_plugin] onMatchEnqueued pid=<id> need=<n> criteria=<c>"
  "[test_plugin] onMatchRequest entries=<n> need=<n>"
  "[test_plugin] onMatchCriteriaExpand round=<n> criteria=<c>"
  "[test_plugin] onMatchCanceled pid=<id> reason=<n>"
  "[test_plugin] onMatchSuccess count=<n>"

Match cancel reasons (§2.5):
  1 = client-initiated cancel
  2 = disconnect
  3 = timeout
  4 = room creation failure
"""

import glob
import gzip
import json
import os
import re
import socket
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
ORIGINAL_CONFIG = None

# Message IDs
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGOUT = 0x0004
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_CREATE_ROOM = 0x0020
MSG_JOIN_ROOM = 0x0022
MSG_LEAVE_ROOM = 0x0026
MSG_MATCH_ENQUEUE = 0x0060
MSG_MATCH_CANCEL = 0x0062
MSG_RPC = 0x0F00

# Error codes
ERR_SUCCESS = 0
ERR_CRITERIA_TOO_LONG = 3001
ERR_MATCH_DATA_TOO_LARGE = 3002
ERR_ALREADY_IN_QUEUE = 3003

# Match cancel reasons (§2.5)
REASON_CLIENT_CANCEL = 1
REASON_DISCONNECT = 2
REASON_TIMEOUT = 3
REASON_ROOM_FAIL = 4

# ---------------------------------------------------------------------------
# Unique identifier generators
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]


def unique_email(prefix="match"):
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


def encode_bytes_field(field_num, value):
    tag = (field_num << 3) | 2
    data = value if isinstance(value, (bytes, bytearray)) else bytes(value)
    return encode_varint(tag) + encode_varint(len(data)) + data


def encode_int32_field(field_num, value):
    tag = (field_num << 3) | 0
    return encode_varint(tag) + encode_varint(value & 0xFFFFFFFF)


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


def send_heartbeat(sock):
    sock.sendall(encode_frame(MSG_HEARTBEAT, b""))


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
# Match message senders
# ---------------------------------------------------------------------------

def send_match_enqueue(sock, required_players, match_criteria="", user_match_data=b""):
    """Send MatchEnqueue (0x0060). Returns error_code from 0x0061 resp."""
    payload = (encode_int32_field(1, required_players) +
               encode_string_field(2, match_criteria) +
               encode_bytes_field(3, user_match_data))
    sock.sendall(encode_frame(MSG_MATCH_ENQUEUE, payload))
    # The server may push other frames first (e.g. notifications); skip them
    # until the MatchEnqueueResp (0x0061) arrives.
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_MATCH_ENQUEUE + 1:  # 0x0061
            resp = maybe_decompress(flags, resp)
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1)
        # Skip non-response frames (push notifications etc.)


def send_match_cancel(sock):
    """Send MatchCancel (0x0062). Returns error_code from 0x0063 resp."""
    sock.sendall(encode_frame(MSG_MATCH_CANCEL, b""))
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_MATCH_CANCEL + 1:  # 0x0063
            resp = maybe_decompress(flags, resp)
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1)
        # Skip non-response frames


# ---------------------------------------------------------------------------
# Room message senders (M-11 helper: pre-seat a player in a room)
# ---------------------------------------------------------------------------

def send_create_room(sock, category="test", max_players=4, encrypted=False,
                     password="", auto_start=False):
    # CreateRoomRequest proto: 1=category, 2=max_players, 3=encrypted,
    # 4=password, 5=auto_start (§2.2). Only send the fields we need.
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players))
    if encrypted:
        payload += encode_varint((3 << 3) | 0) + encode_varint(1)
    if password:
        payload += encode_string_field(4, password)
    if auto_start:
        payload += encode_varint((5 << 3) | 0) + encode_varint(1)
    sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_CREATE_ROOM + 1:  # 0x0021
            resp = maybe_decompress(flags, resp)
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1), proto_get_int(fields, 2)
        # Skip pushes


def send_join_room(sock, room_id, password=""):
    payload = encode_int32_field(1, room_id)
    if password:
        payload += encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_JOIN_ROOM, payload))
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_JOIN_ROOM + 1:  # 0x0023
            resp = maybe_decompress(flags, resp)
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1)
        # Skip pushes


# ---------------------------------------------------------------------------
# RPC helpers (test_plugin)
# ---------------------------------------------------------------------------

def encode_rpc_payload(rpc_id, payload=b""):
    # RPC frame format (§6.3): [1 byte rpcId length][rpcId ASCII][payload].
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
        # Skip non-RPC frames


def rpc_text(sock, rpc_id, text_payload, timeout=10.0):
    resp = do_rpc(sock, rpc_id, text_payload.encode("ascii"), timeout=timeout)
    return resp.decode("ascii", errors="replace") if resp else ""


def rpc_match_mode(sock, mode, bogus_id=None):
    """Set onMatchRequest mode. 0=default, 1=append bogus id (M-10), 2=empty."""
    body = f"mode {mode}"
    if bogus_id is not None:
        body += f" bogus {bogus_id}"
    return rpc_text(sock, "test/match", body)


def rpc_match_queue_size(sock):
    """Query getMatchQueueSize() via test_plugin (M-12)."""
    return rpc_text(sock, "test/match", "queue_size")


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
    """Drain any pending push/notification frames without blocking."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        frame = try_recv_frame(sock, timeout=0.3)
        if frame is None:
            break


def grep_log(pattern):
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        return re.findall(pattern, text)
    except FileNotFoundError:
        return []


def wait_log_since(pattern, since_lines=0, timeout=6.0, interval=0.3):
    """Poll the log until `pattern` matches, or give up after `timeout`.

    The file sink flushes on logging.file.flush_interval_sec (1s in the test
    config), so a hook that fired immediately may not be visible for up to
    a second. A fixed short sleep races that flush; polling removes the race.
    """
    deadline = time.time() + timeout
    while True:
        matches, offset = grep_log_since(pattern, since_lines)
        if matches:
            return matches, offset
        if time.time() >= deadline:
            return [], offset
        time.sleep(interval)


def grep_log_since(pattern, since_lines=0):
    """Grep log lines after offset since_lines. Returns (matches, new_offset)."""
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
    except FileNotFoundError:
        return [], 0
    relevant = lines[since_lines:]
    text = "".join(relevant)
    return re.findall(pattern, text), len(lines)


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
    # Match test config: 1s tick (fast match attempt), 3s timeout (M-06),
    # 2s criteria expand interval (M-05), default_required_players=2.
    config.setdefault("matchmaker", {})["interval_sec"] = 1
    config.setdefault("matchmaker", {})["timeout_sec"] = 3
    config.setdefault("matchmaker", {})["default_required_players"] = 2
        # 1s (was 2s): the entry must be expanded well before
    # matchmaker.timeout_sec (3s) cancels it, otherwise M-05 races the
    # timeout sweep instead of observing the expand timer.
    config.setdefault("matchmaker", {})["criteria_expand_interval_sec"] = 1
    config.setdefault("matchmaker", {})["criteria_expand_max_rounds"] = 5
    # Reset chat config to defaults (avoid leftover cap=2 from §2.4).
    config.setdefault("chat", {})["max_dm_channels_per_player"] = 100
    config.setdefault("chat", {})["cleanup_interval_sec"] = 3600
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


def wait_for_port(port, host=HOST, timeout=20.0, interval=0.2):
    """Wait until the server actually accepts TCP connections.

    A fixed sleep after Popen races the server's startup (plugin load, DB
    open, TLS init). When it loses, the first test gets WinError 10061
    "connection refused" -- an environment race, not a framework defect.
    """
    deadline = time.time() + timeout
    last_err = None
    while time.time() < deadline:
        try:
            with socket.create_connection((host, port), timeout=0.5):
                return True
        except OSError as exc:
            last_err = exc
            time.sleep(interval)
    print(f"[WARN] port {port} not accepting connections after "
          f"{timeout}s ({last_err})")
    return False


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
    # Don't hand the process back until it is really listening.
    wait_for_port(TCP_PORT)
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
# Test cases (M-01 ~ M-12)
# ===========================================================================

def test_m01_enqueue():
    """M-01: enqueue with required_players=2 -> success + onMatchEnqueued."""
    print("\n--- M-01: enqueue ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        err = send_match_enqueue(sock, required_players=2,
                                 match_criteria="skill=100;mode=ranked")
        # Poll instead of a fixed sleep: the file sink flushes on
        # flush_interval_sec (1s), so a 0.5s sleep can miss the hook line
        # even though the server logged it immediately.
        matches, _ = wait_log_since(
            r"\[test_plugin\] onMatchEnqueued pid=" + str(pid) +
            r" need=2", before)
        ok = (err == ERR_SUCCESS and len(matches) >= 1)
        record("M-01", "PASS" if ok else "FAIL",
               f"err={err} enqueued_logs={len(matches)} (expected err=0)")
    except Exception as e:
        record("M-01", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m02_disconnect_cancel():
    """M-02: enqueue then close socket -> onMatchCanceled(reason=2)."""
    print("\n--- M-02: disconnect cancel ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        err = send_match_enqueue(sock, required_players=2)
        if err != ERR_SUCCESS:
            record("M-02", "FAIL", f"enqueue failed err={err}")
            return
        # Block matching so the player stays in the pool until disconnect.
        rpc_match_mode(sock, 2)
        # Close the socket abruptly -> server detects disconnect -> cancel.
        sock.close()
        sock = None
        time.sleep(2.0)
        matches, _ = grep_log_since(
            r"\[test_plugin\] onMatchCanceled pid=" + str(pid) +
            r" reason=2", before)
        ok = (len(matches) >= 1)
        record("M-02", "PASS" if ok else "FAIL",
               f"canceled_reason2_logs={len(matches)} (expected >=1)")
    except Exception as e:
        record("M-02", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m03_match_success_auto_room():
    """M-03: 2 players match -> auto-create PLAYING room + onMatchSuccess."""
    print("\n--- M-03: match success (auto room) ---")
    sock_a = sock_b = None
    try:
        sock_a, login_a = register_and_login(unique_email(), "Abc12345")
        pid_a = get_player_id(login_a)
        sock_b, login_b = register_and_login(unique_email(), "Abc12345")
        pid_b = get_player_id(login_b)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        # Default match mode (0) -> take first 2 entries.
        rpc_match_mode(sock_a, 0)
        err_a = send_match_enqueue(sock_a, required_players=2)
        err_b = send_match_enqueue(sock_b, required_players=2)
        # Wait for the match tick (interval_sec=1) + room creation.
        time.sleep(2.5)
        success_logs, _ = grep_log_since(
            r"\[test_plugin\] onMatchSuccess count=2", before)
        # A PLAYING room is created; both players should be in a room.
        # Verify via room API is SDK-only; rely on log + absence of cancel.
        cancel_logs, _ = grep_log_since(
            r"\[test_plugin\] onMatchCanceled", before)
        ok = (err_a == ERR_SUCCESS and err_b == ERR_SUCCESS and
              len(success_logs) >= 1 and len(cancel_logs) == 0)
        record("M-03", "PASS" if ok else "FAIL",
               f"err_a={err_a} err_b={err_b} success={len(success_logs)} "
               f"cancel={len(cancel_logs)}")
    except Exception as e:
        record("M-03", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_m04_required_players_clamp():
    """M-04: required_players=1 (invalid) -> clamped to 2, no error."""
    print("\n--- M-04: required_players clamp ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        # Block matching so the player stays in pool (we only check enqueue
        # behavior, not match outcome).
        rpc_match_mode(sock, 2)
        err = send_match_enqueue(sock, required_players=1)
        # onMatchEnqueued should report need=2 (clamped from 1).
        matches, _ = wait_log_since(
            r"\[test_plugin\] onMatchEnqueued pid=" + str(pid) +
            r" need=2", before)
        ok = (err == ERR_SUCCESS and len(matches) >= 1)
        record("M-04", "PASS" if ok else "FAIL",
               f"err={err} need2_logs={len(matches)} (expected err=0,need=2)")
    except Exception as e:
        record("M-04", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m05_criteria_expand():
    """M-05: wait criteria_expand_interval_sec -> onMatchCriteriaExpand fired."""
    print("\n--- M-05: criteria expand ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        # Block matching so the player stays in the pool long enough for the
        # expand timer to fire (interval=2s).
        rpc_match_mode(sock, 2)
        err = send_match_enqueue(sock, required_players=2,
                                 match_criteria="skill=100")
        if err != ERR_SUCCESS:
            record("M-05", "FAIL", f"enqueue failed err={err}")
            return
        # Poll instead of one long sleep. Two hazards:
        #  1. the file sink flushes on flush_interval_sec (1s), so the line
        #     may not be on disk yet when we look;
        #  2. matchmaker.timeout_sec is 3s in the test config, so the entry
        #     is cancelled (reason=3) shortly after -- sleeping 5s waits
        #     past the window in which the expand can still fire.
        # Accept ANY round: the hook arg is entry.expand_round+1, and how
        # far it has advanced when we observe it is not the thing under
        # test; that the timer fired and called the hook is.
        matches, _ = wait_log_since(
            r"\[test_plugin\] onMatchCriteriaExpand round=\d+",
            before, timeout=6.0)
        ok = (len(matches) >= 1)
        record("M-05", "PASS" if ok else "FAIL",
               f"expand_logs={len(matches)} (expected >=1)")
    except Exception as e:
        record("M-05", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m06_timeout_cancel():
    """M-06: wait timeout_sec -> onMatchCanceled(reason=3)."""
    print("\n--- M-06: timeout cancel ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        # Block matching so the player is never matched -> must time out.
        rpc_match_mode(sock, 2)
        err = send_match_enqueue(sock, required_players=2)
        if err != ERR_SUCCESS:
            record("M-06", "FAIL", f"enqueue failed err={err}")
            return
        # timeout_sec=3; wait for the timeout sweep + a tick (interval=1).
        time.sleep(5.0)
        matches, _ = grep_log_since(
            r"\[test_plugin\] onMatchCanceled pid=" + str(pid) +
            r" reason=3", before)
        ok = (len(matches) >= 1)
        record("M-06", "PASS" if ok else "FAIL",
               f"timeout_reason3_logs={len(matches)} (expected >=1)")
    except Exception as e:
        record("M-06", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m07_client_cancel():
    """M-07: client sends MatchCancel -> onMatchCanceled(reason=1)."""
    print("\n--- M-07: client cancel ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        rpc_match_mode(sock, 2)
        err = send_match_enqueue(sock, required_players=2)
        if err != ERR_SUCCESS:
            record("M-07", "FAIL", f"enqueue failed err={err}")
            return
        cerr = send_match_cancel(sock)
        time.sleep(1.0)
        matches, _ = grep_log_since(
            r"\[test_plugin\] onMatchCanceled pid=" + str(pid) +
            r" reason=1", before)
        ok = (cerr == ERR_SUCCESS and len(matches) >= 1)
        record("M-07", "PASS" if ok else "FAIL",
               f"cerr={cerr} cancel_reason1_logs={len(matches)} "
               f"(expected cerr=0,reason=1)")
    except Exception as e:
        record("M-07", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m08_metadata_too_large():
    """M-08: user_match_data > 1KB -> MatchDataTooLarge (3002)."""
    print("\n--- M-08: metadata too large ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        big_data = b"x" * 1536  # 1.5KB > 1KB limit
        err = send_match_enqueue(sock, required_players=2,
                                 user_match_data=big_data)
        ok = (err == ERR_MATCH_DATA_TOO_LARGE)
        record("M-08", "PASS" if ok else "FAIL",
               f"err={err} (expected {ERR_MATCH_DATA_TOO_LARGE})")
    except Exception as e:
        record("M-08", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m09_criteria_too_long():
    """M-09: match_criteria > 256 bytes -> CriteriaTooLong (3001)."""
    print("\n--- M-09: criteria too long ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        long_criteria = "k=" + ("v" * 300)  # > 256 bytes
        err = send_match_enqueue(sock, required_players=2,
                                 match_criteria=long_criteria)
        ok = (err == ERR_CRITERIA_TOO_LONG)
        record("M-09", "PASS" if ok else "FAIL",
               f"err={err} (expected {ERR_CRITERIA_TOO_LONG})")
    except Exception as e:
        record("M-09", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_m10_invalid_match_request():
    """M-10: onMatchRequest returns list with out-of-pool id -> discarded."""
    print("\n--- M-10: invalid match request ---")
    sock_a = sock_b = None
    try:
        sock_a, login_a = register_and_login(unique_email(), "Abc12345")
        pid_a = get_player_id(login_a)
        sock_b, login_b = register_and_login(unique_email(), "Abc12345")
        pid_b = get_player_id(login_b)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        # Mode 1: append bogus id 999999 (not in pool) to every match list.
        rpc_match_mode(sock_a, 1, bogus_id=999999)
        err_a = send_match_enqueue(sock_a, required_players=2)
        err_b = send_match_enqueue(sock_b, required_players=2)
        # Wait several match ticks (interval=1s). The framework must discard
        # each invalid result and re-arm; neither player should be matched.
        time.sleep(4.0)
        success_logs, _ = grep_log_since(
            r"\[test_plugin\] onMatchSuccess", before)
        # A WARN log is emitted by validate_match on discard. Use grep_log
        # (full-file) as a cross-check in case log buffering shifts the
        # line offset between the before snapshot and the post-sleep read.
        warn_since, _ = grep_log_since(
            r"onMatchRequest returned an invalid match list", before)
        warn_full = grep_log(
            r"onMatchRequest returned an invalid match list")
        warn_count = max(len(warn_since), len(warn_full))
        ok = (err_a == ERR_SUCCESS and err_b == ERR_SUCCESS and
              len(success_logs) == 0 and warn_count >= 1)
        record("M-10", "PASS" if ok else "FAIL",
               f"err_a={err_a} err_b={err_b} success={len(success_logs)} "
               f"warn_since={len(warn_since)} warn_full={len(warn_full)} "
               f"(expected success=0,warn>=1)")
    except Exception as e:
        record("M-10", "FAIL", f"exception: {e}")
    finally:
        # Reset match mode so subsequent tests use default.
        if sock_a is not None:
            try:
                rpc_match_mode(sock_a, 0)
            except Exception:
                pass
        safe_close(sock_a)
        safe_close(sock_b)


def test_m11_room_creation_failure():
    """M-11: room creation fails (player already in a room) -> reason=4."""
    print("\n--- M-11: room creation failure ---")
    sock_a = sock_b = sock_c = None
    try:
        # A and B will be matched; C is pre-seated in a room. We make the
        # matchmaker pick (A, C) so form_room's join_room(C) fails because C
        # is already in another room -> room dissolved -> reason=4 for both.
        sock_a, login_a = register_and_login(unique_email(), "Abc12345")
        pid_a = get_player_id(login_a)
        sock_b, login_b = register_and_login(unique_email(), "Abc12345")
        pid_b = get_player_id(login_b)
        sock_c, login_c = register_and_login(unique_email(), "Abc12345")
        pid_c = get_player_id(login_c)
        before = len(open(LOG_FILE, encoding="utf-8").readlines())
        # Pre-seat C in a room (so a later join_room(C) in form_room fails).
        rc, room_id = send_create_room(sock_c, max_players=4)
        if rc != ERR_SUCCESS:
            record("M-11", "FAIL", f"pre-seat create_room failed rc={rc}")
            return
        # Enqueue A and C (NOT B). Default match mode picks first 2 entries.
        # The pool snapshot order is unspecified (unordered_map), but with
        # only A and C in the pool, onMatchRequest will return [A, C].
        rpc_match_mode(sock_a, 0)
        err_a = send_match_enqueue(sock_a, required_players=2)
        err_c = send_match_enqueue(sock_c, required_players=2)
        # Wait for match tick + form_room + dissolve.
        time.sleep(3.0)
        cancel_logs, _ = grep_log_since(
            r"\[test_plugin\] onMatchCanceled pid=" + str(pid_a) +
            r" reason=4", before)
        # Also check C got reason=4.
        cancel_c_logs, _ = grep_log_since(
            r"\[test_plugin\] onMatchCanceled pid=" + str(pid_c) +
            r" reason=4", before)
        ok = (err_a == ERR_SUCCESS and err_c == ERR_SUCCESS and
              len(cancel_logs) >= 1 and len(cancel_c_logs) >= 1)
        record("M-11", "PASS" if ok else "FAIL",
               f"err_a={err_a} err_c={err_c} cancel_a_r4={len(cancel_logs)} "
               f"cancel_c_r4={len(cancel_c_logs)}")
    except Exception as e:
        record("M-11", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)
        safe_close(sock_c)


def test_m12_get_match_queue_size():
    """M-12: enqueue N players -> getMatchQueueSize returns N."""
    print("\n--- M-12: getMatchQueueSize ---")
    socks = []
    try:
        # Block matching so players stay in the pool.
        # Use 3 players; the first one's RPC sets mode=2 for the plugin.
        emails = [unique_email() for _ in range(3)]
        for i, em in enumerate(emails):
            s, _ = register_and_login(em, "Abc12345")
            socks.append(s)
            if i == 0:
                rpc_match_mode(s, 2)
        # Enqueue 3 players.
        for s in socks:
            err = send_match_enqueue(s, required_players=2)
            if err != ERR_SUCCESS:
                record("M-12", "FAIL", f"enqueue failed err={err}")
                return
        time.sleep(0.5)
        resp = rpc_match_queue_size(socks[0])
        # Expected queue_size >= 3 (other tests may have leftover entries,
        # but with a fresh server per phase this should be exactly 3).
        try:
            sz = int(re.search(r'"queue_size":\s*(\d+)', resp).group(1))
        except (AttributeError, ValueError):
            sz = -1
        ok = (sz >= 3)
        record("M-12", "PASS" if ok else "FAIL",
               f"queue_size={sz} (expected >=3) resp={resp!r}")
    except Exception as e:
        record("M-12", "FAIL", f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


# ===========================================================================
# Main
# ===========================================================================

PHASE1_TESTS = [
    test_m01_enqueue,
    test_m02_disconnect_cancel,
    test_m03_match_success_auto_room,
    test_m04_required_players_clamp,
    test_m05_criteria_expand,
    test_m06_timeout_cancel,
    test_m07_client_cancel,
    test_m08_metadata_too_large,
    test_m09_criteria_too_long,
    test_m10_invalid_match_request,
    test_m11_room_creation_failure,
    test_m12_get_match_queue_size,
]


def main():
    print("=" * 60)
    print("GalaxyFramework §2.5 Match System Blackbox Tests")
    print("=" * 60)

    save_config()

    # Single phase: all 12 tests with match config (1s tick, 3s timeout,
    # 2s expand). Fresh server for clean pool state.
    write_config()
    truncate_log()
    proc, rc = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (rc={rc})")
        restore_config()
        return 1
    try:
        run_phase(PHASE1_TESTS, "Phase 1: match system tests")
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
