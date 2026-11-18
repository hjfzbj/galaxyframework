#!/usr/bin/env python3
"""
GalaxyFramework §6.4 Sdk-08 blackbox tests (sub-cases g through ab).

Tests hook timing monitoring (§3.1) for the room/match/reconnect hooks that
were previously blocked by BLOCK-001 (FrameworkBusiness messages 0x0016-0x0FFF
were not routed). Now that routing is implemented, these hooks can be triggered
end-to-end via client messages.

Method: for each hook, set g_slow_hook_ms=100 via the test/slow_hook_ms RPC,
trigger the hook via the corresponding client message (CreateRoom 0x0020,
JoinRoom 0x0022, LeaveRoom 0x0026, SetReady 0x0028, MatchEnqueue 0x0060,
MatchCancel 0x0062, Reconnect 0x0012) or test RPC (test/kick_player,
test/dismiss_room, test/end_game), then check the log for the HookTimer
ERROR pattern:
  hook <HookName> (player=<pid> msg=0x<hex>) took <elapsed>us (>50ms)

The slow_hook_counter increments at >50ms (kHookErrorUs), so the ERROR log
implies the counter was incremented (per hook_timer.hpp L92-93).

Sdk-08q/r/s (onBeforeGameStart/onGameStart/onGameEnd) are triggered via a
2-player auto_start room: CreateRoom with auto_start=true (proto field 7) and
max_players=2; when the second player joins, Room::add_player auto-calls
start_game() (room.cpp:109-110) firing onBeforeGameStart + onGameStart. The
test/end_game RPC then calls g_api->endGame() to fire onGameEnd.

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

Test cases (19 total, all PASS candidates):
  Room events (9): Sdk-08g~o
  Ready/Game (4): Sdk-08p, Sdk-08q/r/s (via auto_start room)
  Reconnect (1): Sdk-08u
  Match events (5): Sdk-08x~ab
"""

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
# ---------------------------------------------------------------------------
# Portable runtime-directory resolution.
#
# The original script hard-coded a previous validator's sandbox path
# (/workspace/install-*/linux-x64-gcc), which does not exist anywhere else.
# We now resolve the runtime directory from the GALAXY_SERVER_DIR env var,
# falling back to scanning install-*/{triplet}/ under the repo root.
# Executable name and plugin suffix are chosen by PROBING REAL FILES, not by
# os.name: MSYS2's /usr/bin/python reports os.name == "posix" even on Windows,
# which would pick "galaxy_server" instead of "galaxy_server.exe".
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
        for t in sorted(os.listdir(base)) if os.path.isdir(base) else []:
            cand = os.path.join(base, t)
            if os.path.isfile(os.path.join(cand, "galaxy_server")) or \
               os.path.isfile(os.path.join(cand, "galaxy_server.exe")):
                if os.environ.get("GALAXY_BUILD_FLAVOUR", "") in inst:
                    return cand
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
    print("[FATAL] cannot find the server runtime directory "
          "(install-*/{triplet}/). Set GALAXY_SERVER_DIR.")
    sys.exit(2)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
SERVER_BIN = _pick_server_bin(SERVER_DIR)
REPO_ROOT = os.path.dirname(os.path.dirname(
    os.path.dirname(os.path.abspath(__file__))))

CONFIG_PATH = SERVER_DIR + "/config/server.json"
LOG_FILE = SERVER_DIR + "/logs/server.log"
ORIGINAL_CONFIG = None

# Message IDs (§4.6).
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_RECONNECT = 0x0012
MSG_RPC = 0x0F00

# Room messages (0x0020-0x002B)
MSG_CREATE_ROOM = 0x0020
MSG_CREATE_ROOM_RESP = 0x0021
MSG_JOIN_ROOM = 0x0022
MSG_JOIN_ROOM_RESP = 0x0023
MSG_QUICK_JOIN = 0x0024
MSG_LEAVE_ROOM = 0x0026
MSG_LEAVE_ROOM_RESP = 0x0027
MSG_SET_READY = 0x0028
MSG_SET_READY_RESP = 0x0029

# Match messages (0x0060-0x0063)
MSG_MATCH_ENQUEUE = 0x0060
MSG_MATCH_ENQUEUE_RESP = 0x0061
MSG_MATCH_CANCEL = 0x0062
MSG_MATCH_CANCEL_RESP = 0x0063

# Error codes
ERR_SUCCESS = 0
ERR_EMAIL_EXISTS = 1003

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
    """Try to receive a frame. Returns the tuple or None on timeout/error."""
    try:
        return recv_frame(sock, timeout=timeout)
    except (socket.timeout, ConnectionError, OSError):
        return None

# ---------------------------------------------------------------------------
# RPC encoding/decoding (msg_id=0x0F00).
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
    """Send RPC, return response binary payload (after rpcId prefix)."""
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    msg_id, _, _, resp = recv_frame(sock, timeout=timeout)
    _, rest = decode_rpc_payload(resp)
    return rest

def try_do_rpc(sock, rpc_id, payload=b"", timeout=2.0):
    """Send RPC, return response or None on timeout (no response)."""
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    result = try_recv_frame(sock, timeout=timeout)
    if result is None:
        return None
    _, _, _, resp = result
    _, rest = decode_rpc_payload(resp)
    return rest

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

def send_register(sock, email, password="Test1234!"):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_REGISTER, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)

def send_login(sock, email, password="Test1234!"):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_LOGIN, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)

def send_reconnect(sock, access_token):
    """Send Reconnect (0x0012). Returns (error_code, player_id)."""
    payload = encode_string_field(1, access_token)
    sock.sendall(encode_frame(MSG_RECONNECT, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)

def connect_and_login(player_idx=1, version="1.0.0-test"):
    """Full handshake: TLS + version check + register + login.
    Returns (socket, player_id)."""
    sock = connect_tls()
    success, err = do_version_check(sock, version)
    if not success:
        sock.close()
        raise ConnectionError(f"version check failed: err={err}")
    ts = int(time.time() * 1000000) & 0xFFFFFF
    email = f"s64_p{player_idx}_{ts}@test.galaxy"
    reg = send_register(sock, email)
    reg_err = proto_get_int(reg, 1)
    if reg_err not in (ERR_SUCCESS, ERR_EMAIL_EXISTS):
        sock.close()
        raise ConnectionError(f"register failed: err={reg_err}")
    login = send_login(sock, email)
    login_err = proto_get_int(login, 1)
    if login_err != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"login failed: err={login_err}")
    player_id = proto_get_int(login, 4)
    return sock, player_id

def connect_and_login_with_token(player_idx=1):
    """Full handshake. Returns (socket, player_id, access_token)."""
    sock = connect_tls()
    success, err = do_version_check(sock)
    if not success:
        sock.close()
        raise ConnectionError(f"version check failed: err={err}")
    ts = int(time.time() * 1000000) & 0xFFFFFF
    email = f"s64_p{player_idx}_{ts}@test.galaxy"
    reg = send_register(sock, email)
    reg_err = proto_get_int(reg, 1)
    if reg_err not in (ERR_SUCCESS, ERR_EMAIL_EXISTS):
        sock.close()
        raise ConnectionError(f"register failed: err={reg_err}")
    login = send_login(sock, email)
    login_err = proto_get_int(login, 1)
    if login_err != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"login failed: err={login_err}")
    player_id = proto_get_int(login, 4)
    access_token = proto_get_str(login, 2)
    return sock, player_id, access_token

# ---------------------------------------------------------------------------
# Room/match message helpers.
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
        # Field 7 (bool auto_start) — only emitted when true so older servers
        # that don't know the field still receive the default false.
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

def send_leave_room(sock):
    """Send LeaveRoom (0x0026). Returns error_code."""
    sock.sendall(encode_frame(MSG_LEAVE_ROOM, b""))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)

def send_set_ready(sock, ready=True):
    """Send SetReady (0x0028). Returns error_code."""
    payload = encode_bool_field(1, ready)
    sock.sendall(encode_frame(MSG_SET_READY, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)

def send_match_enqueue(sock, required_players=2, criteria="", user_data=b""):
    """Send MatchEnqueue (0x0060). Returns error_code."""
    payload = (encode_int32_field(1, required_players) +
               encode_string_field(2, criteria) +
               encode_string_field(3, user_data))
    sock.sendall(encode_frame(MSG_MATCH_ENQUEUE, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)

def send_match_cancel(sock):
    """Send MatchCancel (0x0062). Returns error_code."""
    sock.sendall(encode_frame(MSG_MATCH_CANCEL, b""))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)

def do_kick_player(sock, room_id, target_pid, reason=1):
    """Call test/kick_player RPC to kick a player from a room."""
    payload = f"{room_id} {target_pid} {reason}".encode("ascii")
    return do_rpc(sock, "test/kick_player", payload)

def do_dismiss_room(sock, room_id, reason=0):
    """Call test/dismiss_room RPC to destroy a room."""
    payload = f"{room_id} {reason}".encode("ascii")
    return do_rpc(sock, "test/dismiss_room", payload)

def do_end_game(sock, room_id):
    """Call test/end_game RPC to end a room's game (fires onGameEnd)."""
    return do_rpc(sock, "test/end_game", str(room_id).encode("ascii"))

# ---------------------------------------------------------------------------
# Server lifecycle.
# ---------------------------------------------------------------------------

def save_config():
    global ORIGINAL_CONFIG
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        ORIGINAL_CONFIG = f.read()

def restore_config():
    if ORIGINAL_CONFIG is not None:
        with open(CONFIG_PATH, "w", encoding="utf-8") as f:
            f.write(ORIGINAL_CONFIG)

def write_config(plugin_path=None):
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    if plugin_path is not None:
        config.setdefault("logic", {})["path"] = plugin_path
    # The server has a shutdown watchdog: shutdown_future.wait_for(N) force-exits
    # the process after N seconds if no signal arrives. The default 30s is too
    # short for 16 hook tests + match-timer waits (8-18s each). Raise it so the
    # server survives the full test run; the original value is restored by
    # restore_config() in the finally block.
    config.setdefault("server", {})["shutdown_timeout_sec"] = 600
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(config, f, indent=2)

def truncate_log():
    with open(LOG_FILE, "w") as f:
        pass


def _wait_for_port(port=7777, timeout=25.0):
    """Wait until the server is actually listening.

    A fixed sleep is unreliable: on a loaded machine the server can take far
    longer to bind, and the first connect() then fails with ConnectionRefused
    (WinError 10061 on Windows).
    """
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.5):
                return True
        except OSError:
            time.sleep(0.3)
    return False


def start_server():
    proc = subprocess.Popen(
        [SERVER_BIN],
        cwd=SERVER_DIR,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    if not _wait_for_port():
        if proc.poll() is not None:
            print(f"[FATAL] server exited with code {proc.returncode}")
            return None, proc.returncode
        print("[FATAL] server did not listen on port 7777 in time")
        return None, -1
    if proc.poll() is not None:
        print(f"[FATAL] server exited immediately with code {proc.returncode}")
        return None, proc.returncode
    return proc, 0

def stop_server(proc):
    if proc is None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=5.0)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
    time.sleep(0.3)

def grep_log(pattern):
    """Search the server log for a regex pattern. Returns list of matches."""
    try:
        with open(LOG_FILE, "r", errors="replace") as f:
            text = f.read()
        return re.findall(pattern, text)
    except FileNotFoundError:
        return []

def wait_for_log(pattern, timeout=5.0, interval=0.3):
    """Poll the server log for a regex pattern until found or timeout.

    The async logger flushes to disk every 3 seconds (flush_interval_ms_=3000),
    so log lines may not be visible immediately after the operation that
    produced them. This helper polls the log file at short intervals until
    the pattern matches or the timeout expires.

    Returns the list of matches (empty if not found within timeout)."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        matches = grep_log(pattern)
        if matches:
            return matches
        time.sleep(interval)
    return grep_log(pattern)

# ---------------------------------------------------------------------------
# Plugin state helpers.
# ---------------------------------------------------------------------------

def set_slow_hook_ms(sock, ms=100):
    """Set g_slow_hook_ms via RPC. Returns the response string."""
    resp = do_rpc(sock, "test/slow_hook_ms", str(ms).encode("ascii"))
    return resp.decode("utf-8", errors="replace")

def reset_plugin_state(sock):
    """Reset g_slow_hook_ms=0 and g_slow_before_ms=0 via RPC."""
    try:
        do_rpc(sock, "test/slow_hook_ms", b"0 0", timeout=5.0)
    except Exception:
        pass

# ---------------------------------------------------------------------------
# Test result recording.
# ---------------------------------------------------------------------------

RESULTS = []

def record(test_id, status, detail):
    """Record a test result. status is 'PASS', 'FAIL', or 'DEFERRED'."""
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")

def timing_pattern(hook_name):
    """Build the HookTimer ERROR log pattern for a hook."""
    return r'hook ' + hook_name + r' \(player=\d+ msg=0x[0-9a-f]+\) took \d+us \(>50ms\)'

# ===========================================================================
# Tests: Room events (Sdk-08g ~ Sdk-08o)
# ===========================================================================

def test_sdk08g_onBeforeRoomCreate():
    """Sdk-08g: onBeforeRoomCreate — CreateRoom 0x0020 triggers the hook."""
    print("\n--- Sdk-08g: onBeforeRoomCreate ---")
    try:
        sock, pid = connect_and_login(player_idx=1)
        truncate_log()
        set_slow_hook_ms(sock, 100)
        err, room_id = send_create_room(sock, max_players=4)
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onBeforeRoomCreate"), timeout=5.0)
        if matches:
            record("Sdk-08g", "PASS", f"timing log found ({len(matches)} match(es)); create_err={err}")
        else:
            record("Sdk-08g", "FAIL", f"no timing log; create_err={err}")
    except Exception as e:
        record("Sdk-08g", "FAIL", f"exception: {e}")

def test_sdk08h_onRoomCreated():
    """Sdk-08h: onRoomCreated — CreateRoom 0x0020 triggers the hook."""
    print("\n--- Sdk-08h: onRoomCreated ---")
    try:
        sock, pid = connect_and_login(player_idx=2)
        truncate_log()
        set_slow_hook_ms(sock, 100)
        err, room_id = send_create_room(sock, max_players=4)
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onRoomCreated"), timeout=5.0)
        if matches:
            record("Sdk-08h", "PASS", f"timing log found ({len(matches)} match(es)); create_err={err}")
        else:
            record("Sdk-08h", "FAIL", f"no timing log; create_err={err}")
    except Exception as e:
        record("Sdk-08h", "FAIL", f"exception: {e}")

def test_sdk08i_onRoomDestroyed():
    """Sdk-08i: onRoomDestroyed — test/dismiss_room RPC triggers the hook."""
    print("\n--- Sdk-08i: onRoomDestroyed ---")
    try:
        sock, pid = connect_and_login(player_idx=3)
        err, room_id = send_create_room(sock, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock.close()
            record("Sdk-08i", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            return
        truncate_log()
        set_slow_hook_ms(sock, 100)
        do_dismiss_room(sock, room_id)
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onRoomDestroyed"), timeout=5.0)
        if matches:
            record("Sdk-08i", "PASS", f"timing log found ({len(matches)} match(es)); room_id={room_id}")
        else:
            record("Sdk-08i", "FAIL", f"no timing log; room_id={room_id}")
    except Exception as e:
        record("Sdk-08i", "FAIL", f"exception: {e}")

def test_sdk08j_onBeforePlayerEnterRoom():
    """Sdk-08j: onBeforePlayerEnterRoom — JoinRoom 0x0022 triggers the hook."""
    print("\n--- Sdk-08j: onBeforePlayerEnterRoom ---")
    try:
        sock1, pid1 = connect_and_login(player_idx=4)
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock1.close()
            record("Sdk-08j", "FAIL", f"create_room failed: err={err}")
            return
        sock2, pid2 = connect_and_login(player_idx=5)
        truncate_log()
        set_slow_hook_ms(sock1, 100)
        join_err = send_join_room(sock2, room_id)
        reset_plugin_state(sock1)
        sock1.close()
        sock2.close()
        matches = wait_for_log(timing_pattern("onBeforePlayerEnterRoom"), timeout=5.0)
        if matches:
            record("Sdk-08j", "PASS", f"timing log found ({len(matches)} match(es)); join_err={join_err}")
        else:
            record("Sdk-08j", "FAIL", f"no timing log; join_err={join_err}")
    except Exception as e:
        record("Sdk-08j", "FAIL", f"exception: {e}")

def test_sdk08k_onPlayerEnterRoom():
    """Sdk-08k: onPlayerEnterRoom — JoinRoom 0x0022 triggers the hook."""
    print("\n--- Sdk-08k: onPlayerEnterRoom ---")
    try:
        sock1, pid1 = connect_and_login(player_idx=6)
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock1.close()
            record("Sdk-08k", "FAIL", f"create_room failed: err={err}")
            return
        sock2, pid2 = connect_and_login(player_idx=7)
        truncate_log()
        set_slow_hook_ms(sock1, 100)
        join_err = send_join_room(sock2, room_id)
        reset_plugin_state(sock1)
        sock1.close()
        sock2.close()
        matches = wait_for_log(timing_pattern("onPlayerEnterRoom"), timeout=5.0)
        if matches:
            record("Sdk-08k", "PASS", f"timing log found ({len(matches)} match(es)); join_err={join_err}")
        else:
            record("Sdk-08k", "FAIL", f"no timing log; join_err={join_err}")
    except Exception as e:
        record("Sdk-08k", "FAIL", f"exception: {e}")

def test_sdk08l_onBeforePlayerLeaveRoom():
    """Sdk-08l: onBeforePlayerLeaveRoom — LeaveRoom 0x0026 triggers the hook."""
    print("\n--- Sdk-08l: onBeforePlayerLeaveRoom ---")
    try:
        sock, pid = connect_and_login(player_idx=8)
        err, room_id = send_create_room(sock, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock.close()
            record("Sdk-08l", "FAIL", f"create_room failed: err={err}")
            return
        truncate_log()
        set_slow_hook_ms(sock, 100)
        leave_err = send_leave_room(sock)
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onBeforePlayerLeaveRoom"), timeout=5.0)
        if matches:
            record("Sdk-08l", "PASS", f"timing log found ({len(matches)} match(es)); leave_err={leave_err}")
        else:
            record("Sdk-08l", "FAIL", f"no timing log; leave_err={leave_err}")
    except Exception as e:
        record("Sdk-08l", "FAIL", f"exception: {e}")

def test_sdk08m_onPlayerLeaveRoom():
    """Sdk-08m: onPlayerLeaveRoom — LeaveRoom 0x0026 triggers the hook."""
    print("\n--- Sdk-08m: onPlayerLeaveRoom ---")
    try:
        sock, pid = connect_and_login(player_idx=9)
        err, room_id = send_create_room(sock, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock.close()
            record("Sdk-08m", "FAIL", f"create_room failed: err={err}")
            return
        truncate_log()
        set_slow_hook_ms(sock, 100)
        leave_err = send_leave_room(sock)
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onPlayerLeaveRoom"), timeout=5.0)
        if matches:
            record("Sdk-08m", "PASS", f"timing log found ({len(matches)} match(es)); leave_err={leave_err}")
        else:
            record("Sdk-08m", "FAIL", f"no timing log; leave_err={leave_err}")
    except Exception as e:
        record("Sdk-08m", "FAIL", f"exception: {e}")

def test_sdk08n_onPlayerKicked():
    """Sdk-08n: onPlayerKicked — test/kick_player RPC triggers the hook."""
    print("\n--- Sdk-08n: onPlayerKicked ---")
    try:
        sock1, pid1 = connect_and_login(player_idx=10)
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock1.close()
            record("Sdk-08n", "FAIL", f"create_room failed: err={err}")
            return
        sock2, pid2 = connect_and_login(player_idx=11)
        join_err = send_join_room(sock2, room_id)
        if join_err != ERR_SUCCESS:
            sock1.close()
            sock2.close()
            record("Sdk-08n", "FAIL", f"join_room failed: err={join_err}")
            return
        truncate_log()
        set_slow_hook_ms(sock1, 100)
        kick_resp = do_kick_player(sock1, room_id, pid2, reason=1)
        reset_plugin_state(sock1)
        sock1.close()
        sock2.close()
        matches = wait_for_log(timing_pattern("onPlayerKicked"), timeout=5.0)
        if matches:
            record("Sdk-08n", "PASS", f"timing log found ({len(matches)} match(es)); kicked pid={pid2}")
        else:
            record("Sdk-08n", "FAIL", f"no timing log; kick_resp={kick_resp}")
    except Exception as e:
        record("Sdk-08n", "FAIL", f"exception: {e}")

def test_sdk08o_onRoomOwnerChanged():
    """Sdk-08o: onRoomOwnerChanged — owner leaves, ownership transfers."""
    print("\n--- Sdk-08o: onRoomOwnerChanged ---")
    try:
        sock1, pid1 = connect_and_login(player_idx=12)
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock1.close()
            record("Sdk-08o", "FAIL", f"create_room failed: err={err}")
            return
        sock2, pid2 = connect_and_login(player_idx=13)
        join_err = send_join_room(sock2, room_id)
        if join_err != ERR_SUCCESS:
            sock1.close()
            sock2.close()
            record("Sdk-08o", "FAIL", f"join_room failed: err={join_err}")
            return
        truncate_log()
        set_slow_hook_ms(sock1, 100)
        # Owner (pid1) leaves -> ownership transfers to pid2
        leave_err = send_leave_room(sock1)
        reset_plugin_state(sock1)
        sock1.close()
        sock2.close()
        matches = wait_for_log(timing_pattern("onRoomOwnerChanged"), timeout=5.0)
        if matches:
            record("Sdk-08o", "PASS", f"timing log found ({len(matches)} match(es)); owner left")
        else:
            record("Sdk-08o", "FAIL", f"no timing log; leave_err={leave_err}")
    except Exception as e:
        record("Sdk-08o", "FAIL", f"exception: {e}")

# ===========================================================================
# Tests: Ready/Game (Sdk-08p ~ Sdk-08s)
# ===========================================================================

def test_sdk08p_onPlayerReadyChanged():
    """Sdk-08p: onPlayerReadyChanged — SetReady 0x0028 triggers the hook."""
    print("\n--- Sdk-08p: onPlayerReadyChanged ---")
    try:
        sock, pid = connect_and_login(player_idx=14)
        err, room_id = send_create_room(sock, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock.close()
            record("Sdk-08p", "FAIL", f"create_room failed: err={err}")
            return
        truncate_log()
        set_slow_hook_ms(sock, 100)
        ready_err = send_set_ready(sock, ready=True)
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onPlayerReadyChanged"), timeout=5.0)
        if matches:
            record("Sdk-08p", "PASS", f"timing log found ({len(matches)} match(es)); ready_err={ready_err}")
        else:
            record("Sdk-08p", "FAIL", f"no timing log; ready_err={ready_err}")
    except Exception as e:
        record("Sdk-08p", "FAIL", f"exception: {e}")

def test_sdk08qrs_game_hooks():
    """Sdk-08q/r/s: onBeforeGameStart + onGameStart + onGameEnd.

    Triggered via a 2-player auto_start room: CreateRoom with auto_start=true
    and max_players=2, then a second player JoinRooms. When the room fills,
    Room::add_player auto-calls start_game() (room.cpp:109-110), which fires
    onBeforeGameStart and onGameStart. The test/end_game RPC then calls
    g_api->endGame() to fire onGameEnd. All three hooks apply_slow_hook()
    (100ms), so the HookTimer emits ERROR (>50ms) timing logs.

    A single combined test records all three results from one room lifecycle.
    """
    print("\n--- Sdk-08q/r/s: onBeforeGameStart + onGameStart + onGameEnd ---")
    sock1 = None
    sock2 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=23)
        sock2, pid2 = connect_and_login(player_idx=24)

        # Set the slow hook to 100ms so every hook exceeds the 50ms ERROR
        # threshold (section 3.1). Set before truncate so it applies to all
        # three hooks in this flow.
        set_slow_hook_ms(sock1, 100)
        truncate_log()

        # Player1 creates an auto_start room with max_players=2.
        err, room_id = send_create_room(sock1, category="autostart",
                                        max_players=2, auto_start=True)
        if err != ERR_SUCCESS or room_id == 0:
            record("Sdk-08q", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            record("Sdk-08r", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            record("Sdk-08s", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            return

        # Player2 joins -> room fills -> auto_start fires start_game() ->
        # onBeforeGameStart + onGameStart (both with 100ms slow-hook sleep).
        join_err = send_join_room(sock2, room_id)

        # start_game() runs on the room strand (posted async after JoinRoom
        # responds), so poll the log with a generous timeout. The async logger
        # flushes every 3s, so allow up to 10s for both timing logs.
        matches_q = wait_for_log(timing_pattern("onBeforeGameStart"), timeout=10.0)
        matches_r = wait_for_log(timing_pattern("onGameStart"), timeout=10.0)

        # Trigger onGameEnd via the test/end_game RPC (g_api->endGame).
        end_resp = do_end_game(sock1, room_id)
        matches_s = wait_for_log(timing_pattern("onGameEnd"), timeout=10.0)

        try:
            reset_plugin_state(sock1)
        except Exception:
            pass

        if matches_q:
            record("Sdk-08q", "PASS",
                   f"onBeforeGameStart timing log found ({len(matches_q)} match(es)); room_id={room_id}")
        else:
            record("Sdk-08q", "FAIL",
                   f"no onBeforeGameStart timing log; join_err={join_err} room_id={room_id}")

        if matches_r:
            record("Sdk-08r", "PASS",
                   f"onGameStart timing log found ({len(matches_r)} match(es)); room_id={room_id}")
        else:
            record("Sdk-08r", "FAIL",
                   f"no onGameStart timing log; join_err={join_err} room_id={room_id}")

        if matches_s:
            record("Sdk-08s", "PASS",
                   f"onGameEnd timing log found ({len(matches_s)} match(es)); room_id={room_id}")
        else:
            record("Sdk-08s", "FAIL",
                   f"no onGameEnd timing log; end_resp={end_resp} room_id={room_id}")
    except Exception as e:
        record("Sdk-08q", "FAIL", f"exception: {e}")
        record("Sdk-08r", "FAIL", f"exception: {e}")
        record("Sdk-08s", "FAIL", f"exception: {e}")
    finally:
        if sock1 is not None:
            try:
                sock1.close()
            except Exception:
                pass
        if sock2 is not None:
            try:
                sock2.close()
            except Exception:
                pass

# ===========================================================================
# Tests: Reconnect (Sdk-08u)
# ===========================================================================

def test_sdk08u_onPlayerReconnected():
    """Sdk-08u: onPlayerReconnected — Reconnect 0x0012 triggers the hook."""
    print("\n--- Sdk-08u: onPlayerReconnected ---")
    sock1 = None
    sock2 = None
    try:
        sock1, pid, access_token = connect_and_login_with_token(player_idx=15)
        if not access_token:
            sock1.close()
            record("Sdk-08u", "FAIL", "no access_token from login")
            return
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock1.close()
            record("Sdk-08u", "FAIL", f"create_room failed: err={err}")
            return
        # Set slow hook BEFORE reconnect (socket1 is logged in).
        set_slow_hook_ms(sock1, 100)
        truncate_log()
        # Close socket1 to simulate disconnect. The server will detect the
        # disconnect and preserve the seat for reconnect.
        try:
            sock1.close()
        except Exception:
            pass
        sock1 = None
        time.sleep(0.5)
        # Open a new connection and reconnect.
        sock2 = connect_tls()
        success, vcerr = do_version_check(sock2)
        if not success:
            sock2.close()
            record("Sdk-08u", "FAIL", f"version check failed: err={vcerr}")
            return
        rc_err, rc_pid = send_reconnect(sock2, access_token)
        try:
            reset_plugin_state(sock2)
        except Exception:
            pass
        sock2.close()
        sock2 = None
        matches = wait_for_log(timing_pattern("onPlayerReconnected"), timeout=5.0)
        if matches:
            record("Sdk-08u", "PASS", f"timing log found ({len(matches)} match(es)); rc_err={rc_err} pid={pid}")
        else:
            record("Sdk-08u", "FAIL", f"no timing log; rc_err={rc_err}")
    except Exception as e:
        record("Sdk-08u", "FAIL", f"exception: {e}")
    finally:
        if sock1 is not None:
            try:
                sock1.close()
            except Exception:
                pass
        if sock2 is not None:
            try:
                sock2.close()
            except Exception:
                pass

# ===========================================================================
# Tests: Match events (Sdk-08x ~ Sdk-08ab)
# ===========================================================================

def test_sdk08x_onMatchEnqueued():
    """Sdk-08x: onMatchEnqueued — MatchEnqueue 0x0060 triggers the hook."""
    print("\n--- Sdk-08x: onMatchEnqueued ---")
    try:
        sock, pid = connect_and_login(player_idx=16)
        truncate_log()
        set_slow_hook_ms(sock, 100)
        err = send_match_enqueue(sock, required_players=2, criteria="skill=100")
        # Cancel to clean up the match pool.
        try:
            send_match_cancel(sock)
        except Exception:
            pass
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onMatchEnqueued"), timeout=5.0)
        if matches:
            record("Sdk-08x", "PASS", f"timing log found ({len(matches)} match(es)); enqueue_err={err}")
        else:
            record("Sdk-08x", "FAIL", f"no timing log; enqueue_err={err}")
    except Exception as e:
        record("Sdk-08x", "FAIL", f"exception: {e}")

def test_sdk08y_onMatchRequest():
    """Sdk-08y: onMatchRequest — 2 players enqueue, match tick fires the hook."""
    print("\n--- Sdk-08y: onMatchRequest ---")
    try:
        sock1, pid1 = connect_and_login(player_idx=17)
        sock2, pid2 = connect_and_login(player_idx=18)
        truncate_log()
        set_slow_hook_ms(sock1, 100)
        err1 = send_match_enqueue(sock1, required_players=2, criteria="skill=100")
        err2 = send_match_enqueue(sock2, required_players=2, criteria="skill=100")
        # Wait for the match tick (interval_sec=1) to fire onMatchRequest.
        matches = wait_for_log(timing_pattern("onMatchRequest"), timeout=8.0)
        try:
            reset_plugin_state(sock1)
        except Exception:
            pass
        sock1.close()
        sock2.close()
        if matches:
            record("Sdk-08y", "PASS", f"timing log found ({len(matches)} match(es))")
        else:
            record("Sdk-08y", "FAIL", f"no timing log; enqueue_err1={err1} err2={err2}")
    except Exception as e:
        record("Sdk-08y", "FAIL", f"exception: {e}")

def test_sdk08z_onMatchCriteriaExpand():
    """Sdk-08z: onMatchCriteriaExpand — criteria expand timer (10s) fires the hook."""
    print("\n--- Sdk-08z: onMatchCriteriaExpand ---")
    try:
        sock, pid = connect_and_login(player_idx=19)
        truncate_log()
        set_slow_hook_ms(sock, 100)
        err = send_match_enqueue(sock, required_players=2, criteria="skill=100")
        # Wait for the criteria expand timer (criteria_expand_interval_sec=10).
        # The expand timer is a PERIODIC 10s timer armed at server start and
        # re-armed after each tick (not on enqueue). When a player enqueues,
        # the expand fires on the next periodic tick if >=10s has elapsed;
        # otherwise it is skipped and fires on the FOLLOWING tick. Worst case
        # the expand fires ~20s after enqueue (enqueue just before a tick).
        # Add 3s for the async log flush + 2s margin -> 25s timeout.
        matches = wait_for_log(timing_pattern("onMatchCriteriaExpand"), timeout=25.0)
        # Cancel to clean up the match pool.
        try:
            send_match_cancel(sock)
        except Exception:
            pass
        try:
            reset_plugin_state(sock)
        except Exception:
            pass
        sock.close()
        if matches:
            record("Sdk-08z", "PASS", f"timing log found ({len(matches)} match(es))")
        else:
            record("Sdk-08z", "FAIL", f"no timing log; enqueue_err={err}")
    except Exception as e:
        record("Sdk-08z", "FAIL", f"exception: {e}")

def test_sdk08aa_onMatchCanceled():
    """Sdk-08aa: onMatchCanceled — MatchCancel 0x0062 triggers the hook."""
    print("\n--- Sdk-08aa: onMatchCanceled ---")
    try:
        sock, pid = connect_and_login(player_idx=20)
        err = send_match_enqueue(sock, required_players=2, criteria="skill=100")
        if err != ERR_SUCCESS:
            sock.close()
            record("Sdk-08aa", "FAIL", f"match_enqueue failed: err={err}")
            return
        truncate_log()
        set_slow_hook_ms(sock, 100)
        cancel_err = send_match_cancel(sock)
        reset_plugin_state(sock)
        sock.close()
        matches = wait_for_log(timing_pattern("onMatchCanceled"), timeout=5.0)
        if matches:
            record("Sdk-08aa", "PASS", f"timing log found ({len(matches)} match(es)); cancel_err={cancel_err}")
        else:
            record("Sdk-08aa", "FAIL", f"no timing log; cancel_err={cancel_err}")
    except Exception as e:
        record("Sdk-08aa", "FAIL", f"exception: {e}")

def test_sdk08ab_onMatchSuccess():
    """Sdk-08ab: onMatchSuccess — 2 players enqueue, match forms, hook fires."""
    print("\n--- Sdk-08ab: onMatchSuccess ---")
    try:
        sock1, pid1 = connect_and_login(player_idx=21)
        sock2, pid2 = connect_and_login(player_idx=22)
        truncate_log()
        set_slow_hook_ms(sock1, 100)
        err1 = send_match_enqueue(sock1, required_players=2, criteria="skill=100")
        err2 = send_match_enqueue(sock2, required_players=2, criteria="skill=100")
        # Wait for the match tick to form a match (onMatchRequest -> onMatchSuccess).
        matches = wait_for_log(timing_pattern("onMatchSuccess"), timeout=8.0)
        try:
            reset_plugin_state(sock1)
        except Exception:
            pass
        sock1.close()
        sock2.close()
        if matches:
            record("Sdk-08ab", "PASS", f"timing log found ({len(matches)} match(es))")
        else:
            record("Sdk-08ab", "FAIL", f"no timing log; enqueue_err1={err1} err2={err2}")
    except Exception as e:
        record("Sdk-08ab", "FAIL", f"exception: {e}")

# ---------------------------------------------------------------------------
# Main.
# ---------------------------------------------------------------------------

def main():
    print("=" * 60)
    print("GalaxyFramework §6.4 Sdk-08 blackbox tests (g ~ ab)")
    print("=" * 60)

    save_config()
    write_config(plugin_path="plugins/test_plugin" + PLUGIN_SUFFIX)
    truncate_log()
    proc, exit_code = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (exit code {exit_code})")
        restore_config()
        sys.exit(1)

    try:
        # Room events
        test_sdk08g_onBeforeRoomCreate()
        test_sdk08h_onRoomCreated()
        test_sdk08i_onRoomDestroyed()
        test_sdk08j_onBeforePlayerEnterRoom()
        test_sdk08k_onPlayerEnterRoom()
        test_sdk08l_onBeforePlayerLeaveRoom()
        test_sdk08m_onPlayerLeaveRoom()
        test_sdk08n_onPlayerKicked()
        test_sdk08o_onRoomOwnerChanged()
        # Ready/Game
        test_sdk08p_onPlayerReadyChanged()
        test_sdk08qrs_game_hooks()
        # Reconnect
        test_sdk08u_onPlayerReconnected()
        # Match events
        test_sdk08x_onMatchEnqueued()
        test_sdk08y_onMatchRequest()
        test_sdk08z_onMatchCriteriaExpand()
        test_sdk08aa_onMatchCanceled()
        test_sdk08ab_onMatchSuccess()
    finally:
        stop_server(proc)

    restore_config()

    # ---- Summary ----
    print("\n" + "=" * 60)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    deferred = sum(1 for _, s, _ in RESULTS if s == "DEFERRED")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print(f"Summary: {passed} PASS, {deferred} DEFERRED, {failed} FAIL, {len(RESULTS)} total")
    for tid, status, detail in RESULTS:
        print(f"  {tid:10s} {status:8s} {detail}")
    print("=" * 60)

    sys.exit(0 if failed == 0 else 1)

if __name__ == "__main__":
    main()
