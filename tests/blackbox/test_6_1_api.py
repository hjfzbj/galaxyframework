#!/usr/bin/env python3
"""
GalaxyFramework §6.1 IGalaxyService API blackbox tests (Api-01 ~ Api-17 subset).

Tests the tool/communication/player-data APIs exposed by IGalaxyService via
the test_plugin RPCs. Covers 13 cases:
  Api-01  generateUuid            (test/api_smoke)
  Api-02  base64 encode/decode     (test/api_smoke)
  Api-03  sha256                   (test/api_smoke)
  Api-04  getNextCronTime          (test/api_smoke)
  Api-05  isPlayerOnline/Time/Ip   (test/player_info)
  Api-06  cancelTimer/cancelCronJob(test/timer_cancel)
  Api-07  log DEBUG/INFO/WARN/ERROR(test/log_levels)
  Api-08  sendMessage              (test/send_message)
  Api-11  broadcastGlobal          (test/broadcast_global)
  Api-14  encodeMessage            (test/encode_message)
  Api-15  batchSavePlayers         (test/batch_save)
  Api-16  wouldLog                 (test/would_log, WARN level)
  Api-17  parseLevel               (test/parse_level)

Two server phases:
  Phase 1 (DEBUG level): Api-01~08, 11, 14, 15, 17 — DEBUG needed so Api-07's
        DEBUG log marker appears in the file.
  Phase 2 (WARN level):  Api-16 — the test plan requires global_level=WARN so
        wouldLog(DEBUG) returns false and wouldLog(WARN) returns true.

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

sendMessage / broadcastGlobal deliver raw bytes (no Galaxy frame), so client
sockets use recv_raw() to collect whatever arrives and search for the payload.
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
MSG_RPC = 0x0F00
MSG_LOGIN = 0x0010

# Error codes
ERR_SUCCESS = 0

# Known SHA-256 of "test" (standard test vector).
SHA256_TEST = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"

# UUID v4 format regex (8-4-4-4-12 hex digits).
UUID_RE = re.compile(r'^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$')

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

    sendMessage / broadcastGlobal deliver raw bytes (no Galaxy frame), so the
    test must collect whatever arrives on the socket and search for the
    expected payload pattern.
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
    sock.sendall(encode_frame(0x0002, vc_payload))
    msg_id, _, _, resp = recv_frame(sock)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)

def send_register(sock, email, password="Test1234!"):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(0x0011, payload))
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
    email = f"api_p{player_idx}_{ts}@test.galaxy"
    reg = send_register(sock, email)
    reg_err = proto_get_int(reg, 1)
    if reg_err not in (ERR_SUCCESS, 1003):
        sock.close()
        raise ConnectionError(f"register failed: err={reg_err}")
    login = send_login(sock, email)
    login_err = proto_get_int(login, 1)
    if login_err != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"login failed: err={login_err}")
    player_id = proto_get_int(login, 4)
    return sock, player_id

def send_create_room(sock, category="test", max_players=4, encrypted=False,
                     password="", label=""):
    """Send CreateRoom (0x0020). Returns (error_code, room_id)."""
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players) +
               encode_bool_field(3, encrypted) +
               encode_string_field(4, password) +
               encode_string_field(6, label))
    sock.sendall(encode_frame(0x0020, payload))
    msg_id, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)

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

def write_config(plugin_path=None, log_level=None):
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    if plugin_path is not None:
        config.setdefault("logic", {})["path"] = plugin_path
    if log_level is not None:
        config.setdefault("logging", {})["global_level"] = log_level
    # Raise the shutdown watchdog so the server survives the full test run.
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
    """Poll the server log for a regex pattern until found or timeout."""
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
    """Record a test result. status is 'PASS' or 'FAIL'."""
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")

# ===========================================================================
# Tests: Phase 1 (DEBUG log level)
# ===========================================================================

def test_api01_generate_uuid():
    """Api-01: generateUuid — returns a non-empty UUID v4 format string."""
    print("\n--- Api-01: generateUuid ---")
    try:
        sock, pid = connect_and_login(player_idx=1)
        resp = do_rpc(sock, "test/api_smoke")
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        uuid = data.get("uuid", "")
        if uuid and UUID_RE.match(uuid):
            record("Api-01", "PASS", f"uuid={uuid}")
        else:
            record("Api-01", "FAIL", f"invalid uuid: {uuid!r}")
    except Exception as e:
        record("Api-01", "FAIL", f"exception: {e}")

def test_api02_base64():
    """Api-02: base64Encode/Decode — round-trip of 'hello' succeeds."""
    print("\n--- Api-02: base64Encode/Decode ---")
    try:
        sock, pid = connect_and_login(player_idx=2)
        resp = do_rpc(sock, "test/api_smoke")
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        b64 = data.get("b64", "")
        decoded = data.get("decoded", "")
        if b64 and decoded == "hello":
            record("Api-02", "PASS", f"b64={b64} decoded={decoded}")
        else:
            record("Api-02", "FAIL", f"b64={b64!r} decoded={decoded!r}")
    except Exception as e:
        record("Api-02", "FAIL", f"exception: {e}")

def test_api03_sha256():
    """Api-03: sha256Hash — hash of 'test' matches standard test vector."""
    print("\n--- Api-03: sha256Hash ---")
    try:
        sock, pid = connect_and_login(player_idx=3)
        resp = do_rpc(sock, "test/api_smoke")
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        sha = data.get("sha256", "")
        if sha.lower() == SHA256_TEST:
            record("Api-03", "PASS", f"sha256={sha}")
        else:
            record("Api-03", "FAIL",
                   f"sha256={sha!r} expected={SHA256_TEST}")
    except Exception as e:
        record("Api-03", "FAIL", f"exception: {e}")

def test_api04_get_next_cron_time():
    """Api-04: getNextCronTime — returns a valid next cron firing time."""
    print("\n--- Api-04: getNextCronTime ---")
    try:
        sock, pid = connect_and_login(player_idx=4)
        resp = do_rpc(sock, "test/api_smoke")
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        cron = data.get("nextCron", -1)
        # "0 * * * *" from timestamp 0: fires at minute 0 of every hour.
        # The result should be >= 0 and a multiple of 3600000 (hour boundary).
        if cron >= 0 and cron % 3600000 == 0:
            record("Api-04", "PASS", f"nextCron={cron}")
        else:
            record("Api-04", "FAIL", f"nextCron={cron} (not a valid hour boundary)")
    except Exception as e:
        record("Api-04", "FAIL", f"exception: {e}")

def test_api05_player_info():
    """Api-05: isPlayerOnline/getServerTime/getPlayerIp/getPlayerRoomId."""
    print("\n--- Api-05: player info APIs ---")
    try:
        sock, pid = connect_and_login(player_idx=5)
        err, room_id = send_create_room(sock, max_players=4)
        if err != ERR_SUCCESS or room_id == 0:
            sock.close()
            record("Api-05", "FAIL", f"create_room failed: err={err}")
            return
        resp = do_rpc(sock, "test/player_info", str(pid).encode("ascii"))
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        online = data.get("online", 0)
        server_time = data.get("serverTime", 0)
        ip = data.get("ip", "")
        rid = data.get("roomId", -1)
        if (online == 1 and server_time > 0 and ip and rid == room_id):
            record("Api-05", "PASS",
                   f"online={online} time={server_time} ip={ip} room={rid}")
        else:
            record("Api-05", "FAIL",
                   f"online={online} time={server_time} ip={ip!r} room={rid} (expected room={room_id})")
    except Exception as e:
        record("Api-05", "FAIL", f"exception: {e}")

def test_api06_cancel_timer_cron():
    """Api-06: cancelTimer/cancelCronJob — cancelled timer/cron don't fire."""
    print("\n--- Api-06: cancelTimer/cancelCronJob ---")
    try:
        sock, pid = connect_and_login(player_idx=6)
        truncate_log()
        resp = do_rpc(sock, "test/timer_cancel")
        data = json.loads(resp.decode("utf-8"))
        timer_id = data.get("timerId", 0)
        cron_id = data.get("cronId", 0)
        # Wait for the 200ms timer to have fired if it wasn't cancelled.
        time.sleep(0.5)
        sock.close()
        timer_matches = grep_log(rf"onTimer tid={timer_id}\b")
        cron_matches = grep_log(rf"onCronJob jid={cron_id}\b")
        if not timer_matches and not cron_matches:
            record("Api-06", "PASS",
                   f"timerId={timer_id} cronId={cron_id} — neither fired")
        else:
            record("Api-06", "FAIL",
                   f"timerId={timer_id} fired={len(timer_matches)} "
                   f"cronId={cron_id} fired={len(cron_matches)}")
    except Exception as e:
        record("Api-06", "FAIL", f"exception: {e}")

def test_api07_log():
    """Api-07: log — DEBUG/INFO/WARN/ERROR entries appear in the log file."""
    print("\n--- Api-07: log levels ---")
    try:
        sock, pid = connect_and_login(player_idx=7)
        truncate_log()
        do_rpc(sock, "test/log_levels")
        sock.close()
        dbg = wait_for_log("Api-07 DEBUG log marker", timeout=5.0)
        inf = wait_for_log("Api-07 INFO log marker", timeout=5.0)
        wrn = wait_for_log("Api-07 WARN log marker", timeout=5.0)
        err = wait_for_log("Api-07 ERROR log marker", timeout=5.0)
        if dbg and inf and wrn and err:
            record("Api-07", "PASS",
                   f"DEBUG={len(dbg)} INFO={len(inf)} WARN={len(wrn)} ERROR={len(err)}")
        else:
            record("Api-07", "FAIL",
                   f"DEBUG={len(dbg)} INFO={len(inf)} WARN={len(wrn)} ERROR={len(err)}")
    except Exception as e:
        record("Api-07", "FAIL", f"exception: {e}")

def test_api08_send_message():
    """Api-08: sendMessage — target player receives the raw data."""
    print("\n--- Api-08: sendMessage ---")
    sock1 = sock2 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=8)
        sock2, pid2 = connect_and_login(player_idx=9)
        # Drain any pending data.
        try_recv_frame(sock1, timeout=0.5)
        try_recv_frame(sock2, timeout=0.5)
        # Player1 calls RPC to send a message to player2.
        msg = "api08msg"
        rpc_payload = f"{pid2} {msg}".encode("ascii")
        sock1.sendall(encode_frame(MSG_RPC,
                                   encode_rpc_payload("test/send_message",
                                                      rpc_payload)))
        # Player1: RPC response frame.
        raw1 = recv_raw(sock1, timeout=3.0)
        # Player2: raw message bytes.
        raw2 = recv_raw(sock2, timeout=3.0)
        if msg.encode() in raw2:
            record("Api-08", "PASS", f"player2 received data (pid={pid2})")
        else:
            record("Api-08", "FAIL",
                   f"raw2={raw2[:64]!r} (expected {msg!r})")
    except Exception as e:
        record("Api-08", "FAIL", f"exception: {e}")
    finally:
        for s in (sock1, sock2):
            if s is not None:
                try:
                    s.close()
                except Exception:
                    pass

def test_api11_broadcast_global():
    """Api-11: broadcastGlobal — all online players receive the data."""
    print("\n--- Api-11: broadcastGlobal ---")
    sock1 = sock2 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=10)
        sock2, pid2 = connect_and_login(player_idx=11)
        # Drain any pending data.
        try_recv_frame(sock1, timeout=0.5)
        try_recv_frame(sock2, timeout=0.5)
        # Player1 calls RPC to broadcast globally.
        msg = "api11msg"
        sock1.sendall(encode_frame(MSG_RPC,
                                   encode_rpc_payload("test/broadcast_global",
                                                      msg.encode("ascii"))))
        # Player1: raw bcast + RPC response.
        raw1 = recv_raw(sock1, timeout=3.0)
        # Player2: raw bcast.
        raw2 = recv_raw(sock2, timeout=3.0)
        p1_got = msg.encode() in raw1
        p2_got = msg.encode() in raw2
        if p1_got and p2_got:
            record("Api-11", "PASS", f"both players received broadcast")
        else:
            record("Api-11", "FAIL",
                   f"p1={p1_got} p2={p2_got}")
    except Exception as e:
        record("Api-11", "FAIL", f"exception: {e}")
    finally:
        for s in (sock1, sock2):
            if s is not None:
                try:
                    s.close()
                except Exception:
                    pass

def test_api14_encode_message():
    """Api-14: encodeMessage — encoded bytes decode back to same fields."""
    print("\n--- Api-14: encodeMessage ---")
    try:
        sock, pid = connect_and_login(player_idx=12)
        resp = do_rpc(sock, "test/encode_message")
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        handle_null = data.get("handleNull", 1)
        encode_ok = data.get("encodeOk", 0)
        encoded_hex = data.get("encoded", "")
        if handle_null != 0 or encode_ok != 1 or not encoded_hex:
            record("Api-14", "FAIL",
                   f"handleNull={handle_null} encodeOk={encode_ok} hex_len={len(encoded_hex)}")
            return
        encoded_bytes = bytes.fromhex(encoded_hex)
        fields = parse_protobuf(encoded_bytes)
        # VersionCheckRequest (msgId=0x0002): field 1 = string client_version.
        client_version = proto_get_str(fields, 1)
        if client_version == "api14_version":
            record("Api-14", "PASS",
                   f"round-trip OK client_version={client_version}")
        else:
            record("Api-14", "FAIL",
                   f"client_version={client_version!r}")
    except Exception as e:
        record("Api-14", "FAIL", f"exception: {e}")

def test_api15_batch_save_players():
    """Api-15: batchSavePlayers — batch save 3 players' data without error."""
    print("\n--- Api-15: batchSavePlayers ---")
    sock1 = sock2 = sock3 = None
    try:
        sock1, pid1 = connect_and_login(player_idx=13)
        sock2, pid2 = connect_and_login(player_idx=14)
        sock3, pid3 = connect_and_login(player_idx=15)
        rpc_payload = f"{pid1} {pid2} {pid3}".encode("ascii")
        resp = do_rpc(sock1, "test/batch_save", rpc_payload)
        data = json.loads(resp.decode("utf-8"))
        saved = data.get("saved", 0)
        if saved == 3:
            record("Api-15", "PASS", f"saved={saved} players")
        else:
            record("Api-15", "FAIL", f"saved={saved} (expected 3)")
    except Exception as e:
        record("Api-15", "FAIL", f"exception: {e}")
    finally:
        for s in (sock1, sock2, sock3):
            if s is not None:
                try:
                    s.close()
                except Exception:
                    pass

def test_api17_parse_level():
    """Api-17: parseLevel — 'INFO' parses to level 1; 'invalid' returns 0."""
    print("\n--- Api-17: parseLevel ---")
    try:
        sock, pid = connect_and_login(player_idx=16)
        resp = do_rpc(sock, "test/parse_level")
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        info_ok = data.get("infoOk", 0)
        info_level = data.get("infoLevel", -1)
        invalid_ok = data.get("invalidOk", 1)
        if info_ok == 1 and info_level == 1 and invalid_ok == 0:
            record("Api-17", "PASS",
                   f"infoOk={info_ok} infoLevel={info_level} invalidOk={invalid_ok}")
        else:
            record("Api-17", "FAIL",
                   f"infoOk={info_ok} infoLevel={info_level} invalidOk={invalid_ok}")
    except Exception as e:
        record("Api-17", "FAIL", f"exception: {e}")

# ===========================================================================
# Tests: Phase 2 (WARN log level)
# ===========================================================================

def test_api16_would_log():
    """Api-16: wouldLog — at WARN level, DEBUG=false, WARN/ERROR/FATAL=true."""
    print("\n--- Api-16: wouldLog ---")
    try:
        sock, pid = connect_and_login(player_idx=17)
        resp = do_rpc(sock, "test/would_log")
        sock.close()
        data = json.loads(resp.decode("utf-8"))
        debug = data.get("debug", 1)
        info = data.get("info", 1)
        warn = data.get("warn", 0)
        error = data.get("error", 0)
        fatal = data.get("fatal", 0)
        if (debug == 0 and info == 0 and
                warn == 1 and error == 1 and fatal == 1):
            record("Api-16", "PASS",
                   f"debug={debug} info={info} warn={warn} error={error} fatal={fatal}")
        else:
            record("Api-16", "FAIL",
                   f"debug={debug} info={info} warn={warn} error={error} fatal={fatal}")
    except Exception as e:
        record("Api-16", "FAIL", f"exception: {e}")

# ---------------------------------------------------------------------------
# Main.
# ---------------------------------------------------------------------------

def main():
    print("=" * 60)
    print("GalaxyFramework §6.1 IGalaxyService API blackbox tests")
    print("Api-01~08, Api-11, Api-14~17")
    print("=" * 60)

    save_config()

    # ---- Phase 1: DEBUG log level ----
    print("\n=== Phase 1: global_level=DEBUG ===")
    write_config(plugin_path="plugins/test_plugin" + PLUGIN_SUFFIX, log_level="DEBUG")
    truncate_log()
    proc, exit_code = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (exit code {exit_code})")
        restore_config()
        sys.exit(1)
    try:
        test_api01_generate_uuid()
        test_api02_base64()
        test_api03_sha256()
        test_api04_get_next_cron_time()
        test_api05_player_info()
        test_api06_cancel_timer_cron()
        test_api07_log()
        test_api08_send_message()
        test_api11_broadcast_global()
        test_api14_encode_message()
        test_api15_batch_save_players()
        test_api17_parse_level()
    finally:
        stop_server(proc)

    # ---- Phase 2: WARN log level (for Api-16 wouldLog false-case) ----
    print("\n=== Phase 2: global_level=WARN ===")
    write_config(plugin_path="plugins/test_plugin" + PLUGIN_SUFFIX, log_level="WARN")
    truncate_log()
    proc, exit_code = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (exit code {exit_code})")
        restore_config()
        sys.exit(1)
    try:
        test_api16_would_log()
    finally:
        stop_server(proc)

    restore_config()

    # ---- Summary ----
    print("\n" + "=" * 60)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print(f"Summary: {passed} PASS, {failed} FAIL, {len(RESULTS)} total")
    for tid, status, detail in RESULTS:
        print(f"  {tid:8s} {status:8s} {detail}")
    print("=" * 60)

    sys.exit(0 if failed == 0 else 1)

if __name__ == "__main__":
    main()
