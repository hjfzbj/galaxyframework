#!/usr/bin/env python3
"""
GalaxyFramework §6.1 Api blackbox tests (Api-09, Api-10, Api-12, Api-13).

Tests the IGalaxyService room-broadcast and room-query APIs that were
previously blocked by BLOCK-001 (Room messages 0x0020-0x002B were not routed).
Now that room messages are routed end-to-end, these APIs can be exercised via
client messages + test_plugin RPCs.

Since IGalaxyService methods can only be called from inside the plugin (game
logic), each API is exposed through a dedicated test RPC in test_plugin.so:
  - test/broadcast_room_exclude  -> broadcastRoomExclude (Api-09)
  - test/broadcast_room_list     -> broadcastRoomList    (Api-10)
  - test/is_player_in_room       -> isPlayerConnectedInRoom (Api-12)
  - test/set_room_label          -> setRoomLabel         (Api-13)
  - test/get_room_label          -> getRoomLabel         (Api-13)

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

Broadcast delivery note: broadcastRoom sends the raw data bytes via
Session::send without wrapping them in a Galaxy frame. Clients therefore
receive the broadcast payload as raw TCP bytes, not as a parseable frame.
The tests use recv_raw() to collect whatever bytes arrive and check for the
expected payload pattern.

Test cases (4 total):
  Api-09: broadcastRoom(roomId, excludePlayerId, data) — exclude one player.
  Api-10: broadcastRoom(roomId, playerIds, data)       — explicit list.
  Api-12: isPlayerConnectedInRoom(roomId, playerId)    — membership check.
  Api-13: getRoomLabel / setRoomLabel                  — label round-trip.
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
MSG_RPC = 0x0F00

# Room messages (0x0020-0x002B)
MSG_CREATE_ROOM = 0x0020
MSG_CREATE_ROOM_RESP = 0x0021
MSG_JOIN_ROOM = 0x0022
MSG_JOIN_ROOM_RESP = 0x0023
MSG_LEAVE_ROOM = 0x0026
MSG_LEAVE_ROOM_RESP = 0x0027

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

def recv_raw(sock, timeout=2.0, drain_timeout=0.3):
    """Read all available raw bytes within a timeout window.

    broadcastRoom delivers raw bytes (no Galaxy frame), so the test must
    collect whatever arrives on the socket and search for the expected
    payload pattern. The first read blocks up to ``timeout`` seconds for
    data to arrive; subsequent reads use ``drain_timeout`` to collect any
    trailing bytes before returning.
    """
    sock.settimeout(timeout)
    chunks = []
    try:
        while True:
            chunk = sock.recv(4096)
            if not chunk:
                break
            chunks.append(chunk)
            sock.settimeout(drain_timeout)
    except (socket.timeout, OSError):
        pass
    return b"".join(chunks)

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

def connect_and_login(player_idx=1, version="1.0.0-test"):
    """Full handshake: TLS + version check + register + login.
    Returns (socket, player_id)."""
    sock = connect_tls()
    success, err = do_version_check(sock, version)
    if not success:
        sock.close()
        raise ConnectionError(f"version check failed: err={err}")
    ts = int(time.time() * 1000000) & 0xFFFFFF
    email = f"s61_p{player_idx}_{ts}@test.galaxy"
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

# ---------------------------------------------------------------------------
# Room message helpers.
# ---------------------------------------------------------------------------

def send_create_room(sock, category="test", max_players=4, encrypted=False,
                     password="", label=""):
    """Send CreateRoom (0x0020). Returns (error_code, room_id)."""
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players) +
               encode_bool_field(3, encrypted) +
               encode_string_field(4, password) +
               encode_string_field(6, label))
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
    # short for the full test run. Raise it so the server survives; the
    # original value is restored by restore_config() in the finally block.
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
# Test RPC wrappers.
# ---------------------------------------------------------------------------

def do_broadcast_room_exclude(sock, room_id, exclude_pid, data_str):
    """Call test/broadcast_room_exclude RPC. Returns response string."""
    payload = f"{room_id} {exclude_pid} {data_str}".encode("ascii")
    return do_rpc(sock, "test/broadcast_room_exclude", payload)

def do_broadcast_room_list(sock, room_id, pid_list, data_str):
    """Call test/broadcast_room_list RPC. pid_list is a list of ints.
    Returns response string."""
    pid_str = ",".join(str(p) for p in pid_list)
    payload = f"{room_id} {pid_str} {data_str}".encode("ascii")
    return do_rpc(sock, "test/broadcast_room_list", payload)

def do_is_player_in_room(sock, room_id, pid):
    """Call test/is_player_in_room RPC. Returns '1' or '0'."""
    payload = f"{room_id} {pid}".encode("ascii")
    return do_rpc(sock, "test/is_player_in_room", payload)

def do_set_room_label(sock, room_id, label):
    """Call test/set_room_label RPC. Returns 'ok'."""
    payload = f"{room_id} {label}".encode("ascii")
    return do_rpc(sock, "test/set_room_label", payload)

def do_get_room_label(sock, room_id):
    """Call test/get_room_label RPC. Returns the label string."""
    payload = f"{room_id}".encode("ascii")
    return do_rpc(sock, "test/get_room_label", payload)

# ---------------------------------------------------------------------------
# Test result recording.
# ---------------------------------------------------------------------------

RESULTS = []

def record(test_id, status, detail):
    """Record a test result. status is 'PASS' or 'FAIL'."""
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")

# ===========================================================================
# Tests
# ===========================================================================

def test_api09_broadcast_room_exclude():
    """Api-09: broadcastRoom(roomId, excludePlayerId, data).

    Broadcast "hello" to a room excluding player2. Player1 and player3
    should receive the raw bytes; player2 should receive nothing.
    """
    print("\n--- Api-09: broadcastRoomExclude ---")
    sock1 = sock2 = sock3 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=1)
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            record("Api-09", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            return
        sock2, pid2 = connect_and_login(player_idx=2)
        sock3, pid3 = connect_and_login(player_idx=3)
        j2 = send_join_room(sock2, room_id)
        j3 = send_join_room(sock3, room_id)
        if j2 != ERR_SUCCESS or j3 != ERR_SUCCESS:
            record("Api-09", "FAIL", f"join_room failed: j2={j2} j3={j3}")
            return

        # Drain any pending data on all sockets before the broadcast.
        for s in (sock1, sock2, sock3):
            try_recv_frame(s, timeout=0.5)

        # Player1 calls the RPC to broadcast "hello" excluding player2.
        # The RPC handler calls broadcastRoomExclude synchronously, so the
        # raw "hello" bytes are sent to player1 and player3 BEFORE the RPC
        # response frame is sent to player1. On player1's socket the order
        # is: [raw "hello"][RPC response frame]. We therefore use recv_raw
        # on all three sockets.
        bcast_data = "api09hello"
        rpc_payload = f"{room_id} {pid2} {bcast_data}".encode("ascii")
        sock1.sendall(encode_frame(MSG_RPC,
                                   encode_rpc_payload("test/broadcast_room_exclude",
                                                      rpc_payload)))

        # Player1: receives raw bcast_data + RPC response frame.
        raw1 = recv_raw(sock1, timeout=3.0)
        # Player2: excluded, should receive nothing.
        raw2 = recv_raw(sock2, timeout=2.0)
        # Player3: receives raw bcast_data.
        raw3 = recv_raw(sock3, timeout=2.0)

        p1_got = bcast_data.encode() in raw1
        p2_got = bcast_data.encode() in raw2
        p3_got = bcast_data.encode() in raw3

        if p1_got and not p2_got and p3_got:
            record("Api-09", "PASS",
                   f"p1=recv p2=excluded p3=recv (room={room_id})")
        else:
            record("Api-09", "FAIL",
                   f"p1={p1_got} p2={p2_got} p3={p3_got} "
                   f"raw1={raw1[:32]!r} raw2={raw2[:32]!r} raw3={raw3[:32]!r}")
    except Exception as e:
        record("Api-09", "FAIL", f"exception: {e}")
    finally:
        for s in (sock1, sock2, sock3):
            if s is not None:
                try:
                    s.close()
                except Exception:
                    pass


def test_api10_broadcast_room_list():
    """Api-10: broadcastRoom(roomId, playerIds, data).

    Broadcast "hello" to an explicit list [player2, player3]. Player1
    (the caller, not in the list) should NOT receive the broadcast;
    player2 and player3 should receive it.
    """
    print("\n--- Api-10: broadcastRoomList ---")
    sock1 = sock2 = sock3 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=4)
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            record("Api-10", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            return
        sock2, pid2 = connect_and_login(player_idx=5)
        sock3, pid3 = connect_and_login(player_idx=6)
        j2 = send_join_room(sock2, room_id)
        j3 = send_join_room(sock3, room_id)
        if j2 != ERR_SUCCESS or j3 != ERR_SUCCESS:
            record("Api-10", "FAIL", f"join_room failed: j2={j2} j3={j3}")
            return

        # Drain any pending data on all sockets before the broadcast.
        for s in (sock1, sock2, sock3):
            try_recv_frame(s, timeout=0.5)

        # Player1 calls the RPC to broadcast "hello" to [pid2, pid3].
        # Player1 is NOT in the list, so it only receives the RPC response
        # frame (no raw broadcast data). Player2 and player3 receive the
        # raw broadcast bytes.
        bcast_data = "api10hello"
        pid_str = f"{pid2},{pid3}"
        rpc_payload = f"{room_id} {pid_str} {bcast_data}".encode("ascii")
        sock1.sendall(encode_frame(MSG_RPC,
                                   encode_rpc_payload("test/broadcast_room_list",
                                                      rpc_payload)))

        # Player1: only the RPC response frame (no raw broadcast).
        raw1 = recv_raw(sock1, timeout=3.0)
        # Player2: receives raw bcast_data.
        raw2 = recv_raw(sock2, timeout=2.0)
        # Player3: receives raw bcast_data.
        raw3 = recv_raw(sock3, timeout=2.0)

        p1_got = bcast_data.encode() in raw1
        p2_got = bcast_data.encode() in raw2
        p3_got = bcast_data.encode() in raw3

        if not p1_got and p2_got and p3_got:
            record("Api-10", "PASS",
                   f"p1=excluded p2=recv p3=recv (room={room_id})")
        else:
            record("Api-10", "FAIL",
                   f"p1={p1_got} p2={p2_got} p3={p3_got} "
                   f"raw1={raw1[:32]!r} raw2={raw2[:32]!r} raw3={raw3[:32]!r}")
    except Exception as e:
        record("Api-10", "FAIL", f"exception: {e}")
    finally:
        for s in (sock1, sock2, sock3):
            if s is not None:
                try:
                    s.close()
                except Exception:
                    pass


def test_api12_is_player_connected_in_room():
    """Api-12: isPlayerConnectedInRoom(roomId, playerId).

    Check that a player is reported as connected in a room, then after
    leaving the room is reported as not connected.
    """
    print("\n--- Api-12: isPlayerConnectedInRoom ---")
    sock1 = sock2 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=7)
        err, room_id = send_create_room(sock1, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            record("Api-12", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            return
        sock2, pid2 = connect_and_login(player_idx=8)
        j_err = send_join_room(sock2, room_id)
        if j_err != ERR_SUCCESS:
            record("Api-12", "FAIL", f"join_room failed: err={j_err}")
            return

        # Player2 is in the room -> expect "1".
        resp_before = do_is_player_in_room(sock1, room_id, pid2)
        resp_before_str = resp_before.decode("utf-8", errors="replace")

        # Player2 leaves the room.
        leave_err = send_leave_room(sock2)

        # Player2 is no longer in the room -> expect "0".
        resp_after = do_is_player_in_room(sock1, room_id, pid2)
        resp_after_str = resp_after.decode("utf-8", errors="replace")

        if resp_before_str == "1" and resp_after_str == "0" and leave_err == ERR_SUCCESS:
            record("Api-12", "PASS",
                   f"before=1 after=0 (room={room_id} pid={pid2})")
        else:
            record("Api-12", "FAIL",
                   f"before='{resp_before_str}' after='{resp_after_str}' "
                   f"leave_err={leave_err}")
    except Exception as e:
        record("Api-12", "FAIL", f"exception: {e}")
    finally:
        for s in (sock1, sock2):
            if s is not None:
                try:
                    s.close()
                except Exception:
                    pass


def test_api13_room_label():
    """Api-13: getRoomLabel / setRoomLabel.

    Create a room with a label, verify getRoomLabel returns it, set a new
    label, and verify getRoomLabel returns the updated value.
    """
    print("\n--- Api-13: getRoomLabel / setRoomLabel ---")
    sock1 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=9)
        err, room_id = send_create_room(sock1, max_players=4, label="testlabel")
        if err != ERR_SUCCESS or room_id == 0:
            record("Api-13", "FAIL", f"create_room failed: err={err} room_id={room_id}")
            return

        # Verify the initial label set at creation time.
        resp1 = do_get_room_label(sock1, room_id)
        label1 = resp1.decode("utf-8", errors="replace")

        # Set a new label.
        set_resp = do_set_room_label(sock1, room_id, "newlabel")
        set_resp_str = set_resp.decode("utf-8", errors="replace")

        # Verify the updated label.
        resp2 = do_get_room_label(sock1, room_id)
        label2 = resp2.decode("utf-8", errors="replace")

        if label1 == "testlabel" and set_resp_str == "ok" and label2 == "newlabel":
            record("Api-13", "PASS",
                   f"init='testlabel' after_set='newlabel' (room={room_id})")
        else:
            record("Api-13", "FAIL",
                   f"label1='{label1}' set_resp='{set_resp_str}' "
                   f"label2='{label2}'")
    except Exception as e:
        record("Api-13", "FAIL", f"exception: {e}")
    finally:
        if sock1 is not None:
            try:
                sock1.close()
            except Exception:
                pass

# ---------------------------------------------------------------------------
# Main.
# ---------------------------------------------------------------------------

def main():
    print("=" * 60)
    print("GalaxyFramework §6.1 Api blackbox tests (Api-09, 10, 12, 13)")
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
        test_api09_broadcast_room_exclude()
        test_api10_broadcast_room_list()
        test_api12_is_player_connected_in_room()
        test_api13_room_label()
    finally:
        stop_server(proc)

    restore_config()

    # ---- Summary ----
    print("\n" + "=" * 60)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print(f"Summary: {passed} PASS, {failed} FAIL, {len(RESULTS)} total")
    for tid, status, detail in RESULTS:
        print(f"  {tid:8s} {status:4s} {detail}")
    print("=" * 60)

    sys.exit(0 if failed == 0 else 1)

if __name__ == "__main__":
    main()
