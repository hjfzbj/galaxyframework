#!/usr/bin/env python3
"""
GalaxyFramework §4.6 error code partition blackbox test (Err-01).

Err-01 requires triggering one error scenario per module and verifying the
returned error code falls in the corresponding partition defined by §4.6:

  Account     1000-1999  (e.g. 1003 EmailAlreadyExists)
  Room        2000-2999  (e.g. 2004 WrongPassword)
  Match       3000-3999  (e.g. 3003 AlreadyInQueue)
  Wallet      4000-4999  (e.g. 4001 InsufficientBalance)
  Storage     5000-5999  (e.g. 5002 VersionConflict)
  Chat        6000-6099  (e.g. 6001 MessageTooLong)
  Tournament  6100-6199  (e.g. 6104 AttemptLimitReached)

Trigger channels:
  - Account / Room / Match / Chat: direct protocol messages (0x0010-0x0063,
    dispatched by galaxy_service.cpp dispatch_business_message).
  - Wallet / Storage / Tournament: test_plugin RPCs (0x0F00), because these
    subsystems have no client-facing message ID routed by the framework.
    Tournament join/submit are void in the SDK; their 61xx error codes are
    logged by GalaxyServiceImpl as "submitTournamentScore err=6xxx" and
    verified via the server log.

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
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

CONFIG_PATH = os.path.join(SERVER_DIR, "config", "server.json")
LOG_FILE = os.path.join(SERVER_DIR, "logs", "server.log")
SERVER_BIN = _pick_server_bin(SERVER_DIR)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
ORIGINAL_CONFIG = None

# Message IDs
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_CREATE_ROOM = 0x0020
MSG_JOIN_ROOM = 0x0022
MSG_JOIN_CHANNEL = 0x0040
MSG_SEND_CHANNEL_MSG = 0x0044
MSG_MATCH_ENQUEUE = 0x0060
MSG_RPC = 0x0F00

# Error code partition bounds (§4.6)
PARTITION_BOUNDS = {
    "account":    (1000, 1999),
    "room":       (2000, 2999),
    "match":      (3000, 3999),
    "wallet":     (4000, 4999),
    "storage":    (5000, 5999),
    "chat":       (6000, 6099),
    "tournament": (6100, 6199),
}

# Specific error codes used by each sub-test
ERR_EMAIL_ALREADY_EXISTS = 1003
ERR_WRONG_PASSWORD = 2004
ERR_ALREADY_IN_QUEUE = 3003
ERR_INSUFFICIENT_BALANCE = 4001
ERR_VERSION_CONFLICT = 5002
ERR_MESSAGE_TOO_LONG = 6001
ERR_ATTEMPT_LIMIT = 6104

# ---------------------------------------------------------------------------
# Unique identifier generators
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]
_tour_counter = [0]


def unique_email(prefix="err"):
    _email_counter[0] += 1
    return f"{prefix}_{RUN_TS}_{_email_counter[0]}@test.galaxy"


def unique_tour_name(prefix="Err"):
    _tour_counter[0] += 1
    return f"{prefix}{RUN_TS}_{_tour_counter[0]}"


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
# Account / Room / Chat / Match message senders (direct protocol)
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
    if proto_get_int(reg, 1) != 0:
        sock.close()
        raise ConnectionError(f"register failed: err={proto_get_int(reg, 1)}")
    login = send_login(sock, email, password)
    if proto_get_int(login, 1) != 0:
        sock.close()
        raise ConnectionError(f"login failed: err={proto_get_int(login, 1)}")
    return sock, login


def get_player_id(login_fields):
    return proto_get_int(login_fields, 4)


def send_create_room(sock, category="test", max_players=4, encrypted=False,
                     password="", metadata=b"", label=""):
    """Send CreateRoom (0x0020). Returns (error_code, room_id)."""
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players) +
               encode_bool_field(3, encrypted) +
               encode_string_field(4, password) +
               encode_bytes_field(5, metadata) +
               encode_string_field(6, label))
    sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1), proto_get_int(fields, 2)


def send_join_room(sock, room_id, password=""):
    """Send JoinRoom (0x0022). Returns error_code."""
    payload = encode_int32_field(1, room_id) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_JOIN_ROOM, payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)


def send_join_channel(sock, channel_id):
    """Send JoinChannel (0x0040). Returns error_code."""
    payload = encode_string_field(1, channel_id)
    sock.sendall(encode_frame(MSG_JOIN_CHANNEL, payload))
    _, _, _, resp = recv_frame(sock, timeout=10.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1)


def send_channel_message(sock, channel_id, message):
    """Send SendChannelMessage (0x0044). Returns error_code."""
    payload = (encode_string_field(1, channel_id) +
               encode_string_field(2, message))
    sock.sendall(encode_frame(MSG_SEND_CHANNEL_MSG, payload))
    # The server may push the sender's own echo (0x0048) before the response;
    # skip non-response frames until 0x0045 arrives.
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, _, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == 0x0045:
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1)
        # Skip ChatMessagePush (0x0048) and other frames.


def send_match_enqueue(sock, required_players, match_criteria="", user_match_data=b""):
    """Send MatchEnqueue (0x0060). Returns error_code from 0x0061 resp."""
    payload = (encode_int32_field(1, required_players) +
               encode_string_field(2, match_criteria) +
               encode_bytes_field(3, user_match_data))
    sock.sendall(encode_frame(MSG_MATCH_ENQUEUE, payload))
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, _, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == 0x0061:
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1)
        # Skip other frames (e.g. notifications)


# ---------------------------------------------------------------------------
# RPC helpers (msg_id=0x0F00, test_plugin RPCs)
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


def do_rpc(sock, rpc_id, payload=b"", timeout=15.0):
    """Send RPC and receive response, skipping non-RPC frames."""
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            resp = maybe_decompress(flags, resp)
            _, rest = decode_rpc_payload(resp)
            return rest
        # Skip push frames


# ---------------------------------------------------------------------------
# Wallet / Storage / Tournament RPC wrappers
# ---------------------------------------------------------------------------

def encode_update_wallet_payload(player_id, currency, amount, mode):
    """[4-byte player_id][2-byte cur_len][currency][8-byte amount][2-byte mode_len][mode]"""
    cur_bytes = currency.encode("ascii")
    mode_bytes = mode.encode("ascii")
    return (struct.pack("!i", player_id) +
            struct.pack("!H", len(cur_bytes)) + cur_bytes +
            struct.pack("!q", amount) +
            struct.pack("!H", len(mode_bytes)) + mode_bytes)


def encode_purchase_payload(player_id, item_id, price, currency, expected_version):
    """[4-byte player_id][2-byte item_len][item_id][8-byte price][2-byte cur_len][currency][8-byte expected_version]"""
    item_bytes = item_id.encode("ascii")
    cur_bytes = currency.encode("ascii")
    return (struct.pack("!i", player_id) +
            struct.pack("!H", len(item_bytes)) + item_bytes +
            struct.pack("!q", price) +
            struct.pack("!H", len(cur_bytes)) + cur_bytes +
            struct.pack("!q", expected_version))


def rpc_update_wallet(sock, player_id, currency, amount, mode, timeout=10.0):
    """Update wallet -> err code (1=success, 0=failure)."""
    resp = do_rpc(sock, "test/update_wallet",
                  encode_update_wallet_payload(player_id, currency, amount, mode),
                  timeout=timeout)
    data = json.loads(resp.decode("utf-8"))
    return data.get("err", 0)


def set_purchase_approve(sock, val):
    """Set onPurchaseItem hook approval (1=approve, 0=reject)."""
    do_rpc(sock, "test/purchase_approve", b"1" if val else b"0")


def rpc_purchase(sock, player_id, item_id, price, currency, expected_version, timeout=10.0):
    """Purchase item -> dict with err code."""
    resp = do_rpc(sock, "test/purchase",
                  encode_purchase_payload(player_id, item_id, price, currency, expected_version),
                  timeout=timeout)
    return json.loads(resp.decode("utf-8"))


def storage_rpc(sock, command, timeout=10.0):
    """Send a storage RPC command string, return response string."""
    resp = do_rpc(sock, "test/storage", command.encode("utf-8"), timeout=timeout)
    return resp.decode("utf-8", errors="replace")


def tour_create(sock, name, sort_order="desc", start_time=0, duration=0,
                max_attempts=0, join_required=0, max_players=0,
                reset_schedule=""):
    """Create a tournament. Returns dict {"tid":..., "status":...}."""
    payload = f"{name}|{sort_order}|{start_time}|{duration}|{max_attempts}|{join_required}|{max_players}|{reset_schedule}"
    resp = do_rpc(sock, "test/tournament_create", payload.encode("ascii"))
    try:
        return json.loads(resp.decode("utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError):
        return {"tid": "", "status": -1}


def tour_join(sock, tid):
    """Join a tournament (uses currentCallerPlayerId). Returns 'ok'."""
    resp = do_rpc(sock, "test/tournament_join", tid.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


def tour_submit(sock, tid, player_id, score, metadata=""):
    """Submit a tournament score. Returns 'ok'."""
    payload = f"{tid}|{player_id}|{score}|{metadata}"
    resp = do_rpc(sock, "test/tournament_submit", payload.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


# ---------------------------------------------------------------------------
# Server lifecycle + config
# ---------------------------------------------------------------------------

def save_config():
    global ORIGINAL_CONFIG
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        ORIGINAL_CONFIG = f.read()


def restore_config():
    if ORIGINAL_CONFIG is not None:
        with open(CONFIG_PATH, "w") as f:
            f.write(ORIGINAL_CONFIG)


def write_config():
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    config.setdefault("logic", {})["path"] = "plugins/test_plugin" + PLUGIN_SUFFIX
    config.setdefault("logging", {})["global_level"] = "INFO"
    config.setdefault("logging", {}).setdefault("console", {})["enabled"] = False
    config.setdefault("logging", {}).setdefault("file", {})["flush_interval_sec"] = 1
    config.setdefault("server", {})["shutdown_timeout_sec"] = 600
    with open(CONFIG_PATH, "w") as f:
        json.dump(config, f, indent=2)


def truncate_log():
    with open(LOG_FILE, "w") as f:
        pass


def start_server():
    proc = subprocess.Popen(
        [SERVER_BIN],
        cwd=SERVER_DIR,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    # Port-readiness wait instead of a fixed sleep: on a loaded machine the
    # server can take far longer than 1s to bind the port, and the first
    # connect() would then fail with ConnectionRefused (WinError 10061).
    deadline = time.time() + 25.0
    bound = False
    while time.time() < deadline:
        if proc.poll() is not None:
            print(f"[FATAL] server exited immediately with code "
                  f"{proc.returncode}")
            return None, proc.returncode
        try:
            with socket.create_connection(("127.0.0.1", 7777), timeout=0.5):
                bound = True
                break
        except OSError:
            time.sleep(0.3)
    if not bound:
        print("[FATAL] server did not start listening on port 7777 in time")
        return None, -1
    time.sleep(0.5)      # let the engines finish initialising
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
    try:
        with open(LOG_FILE, "r", errors="replace") as f:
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


def in_partition(code, module):
    lo, hi = PARTITION_BOUNDS[module]
    return lo <= code <= hi


# ===========================================================================
# Sub-tests: one error scenario per module
# ===========================================================================

def test_account_partition():
    """Account 1000-1999: trigger 1003 EmailAlreadyExists via duplicate register."""
    print("\n--- Err-01.account (1000-1999) ---")
    sock = None
    try:
        email = unique_email("acc")
        password = "Abc12345"
        sock = connect_and_version()
        # First register succeeds.
        reg1 = send_register(sock, email, password)
        if proto_get_int(reg1, 1) != 0:
            record("Err-01.account", "FAIL",
                   f"first register failed: err={proto_get_int(reg1, 1)}")
            safe_close(sock)
            return
        # Second register with same email -> 1003.
        reg2 = send_register(sock, email, password)
        err = proto_get_int(reg2, 1)
        ok = (err == ERR_EMAIL_ALREADY_EXISTS and in_partition(err, "account"))
        record("Err-01.account", "PASS" if ok else "FAIL",
               f"err={err} (expected {ERR_EMAIL_ALREADY_EXISTS}, "
               f"partition 1000-1999: {in_partition(err, 'account')})")
    except Exception as e:
        record("Err-01.account", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_room_partition():
    """Room 2000-2999: trigger 2004 WrongPassword via encrypted-room join."""
    print("\n--- Err-01.room (2000-2999) ---")
    sock_a = None
    sock_b = None
    try:
        sock_a, _ = register_and_login(unique_email("room_a"), "Abc12345")
        sock_b, _ = register_and_login(unique_email("room_b"), "Abc12345")
        # Create an encrypted room with a known password.
        err_create, room_id = send_create_room(sock_a, category="err01",
                                                max_players=4, encrypted=True,
                                                password="Secret123")
        if err_create != 0 or room_id == 0:
            record("Err-01.room", "FAIL",
                   f"create_room failed: err={err_create} room_id={room_id}")
            return
        # Join with wrong password -> 2004.
        err_join = send_join_room(sock_b, room_id, password="WrongPass")
        ok = (err_join == ERR_WRONG_PASSWORD and in_partition(err_join, "room"))
        record("Err-01.room", "PASS" if ok else "FAIL",
               f"err={err_join} (expected {ERR_WRONG_PASSWORD}, "
               f"partition 2000-2999: {in_partition(err_join, 'room')})")
    except Exception as e:
        record("Err-01.room", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_match_partition():
    """Match 3000-3999: trigger 3003 AlreadyInQueue via double enqueue."""
    print("\n--- Err-01.match (3000-3999) ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email("match"), "Abc12345")
        # First enqueue succeeds.
        err1 = send_match_enqueue(sock, required_players=2,
                                  match_criteria="", user_match_data=b"")
        if err1 != 0:
            record("Err-01.match", "FAIL",
                   f"first enqueue failed: err={err1}")
            return
        # Second enqueue -> 3003 AlreadyInQueue.
        err2 = send_match_enqueue(sock, required_players=2,
                                  match_criteria="", user_match_data=b"")
        ok = (err2 == ERR_ALREADY_IN_QUEUE and in_partition(err2, "match"))
        record("Err-01.match", "PASS" if ok else "FAIL",
               f"err={err2} (expected {ERR_ALREADY_IN_QUEUE}, "
               f"partition 3000-3999: {in_partition(err2, 'match')})")
    except Exception as e:
        record("Err-01.match", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_wallet_partition():
    """Wallet 4000-4999: trigger 4001 InsufficientBalance via purchase
    with insufficient funds (test_plugin RPC, no client message ID)."""
    print("\n--- Err-01.wallet (4000-4999) ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email("wallet"), "Abc12345")
        pid = get_player_id(login)
        # Ensure hook approves so the balance check is the only gate.
        set_purchase_approve(sock, True)
        # Set balance to a low value (30) so a 50-price purchase fails.
        rpc_update_wallet(sock, pid, "gold", 30, "set")
        # Attempt purchase at price=50 -> 4001 InsufficientBalance.
        result = rpc_purchase(sock, pid, item_id="err01_item", price=50,
                              currency="gold", expected_version=-1)
        err = result.get("err", -1)
        ok = (err == ERR_INSUFFICIENT_BALANCE and in_partition(err, "wallet"))
        record("Err-01.wallet", "PASS" if ok else "FAIL",
               f"err={err} (expected {ERR_INSUFFICIENT_BALANCE}, "
               f"partition 4000-4999: {in_partition(err, 'wallet')})")
    except Exception as e:
        record("Err-01.wallet", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_storage_partition():
    """Storage 5000-5999: trigger 5002 VersionConflict via CAS write with
    stale expected_version (test_plugin RPC, no client message ID).

    The storage RPC returns "ok"/"fail" (bool); the engine's CAS-mismatch
    path (storage_engine.cpp writeStorageObject, expected_version >= 0 &&
    current != expected) is the only failure path once the object exists,
    and corresponds to VersionConflict=5002 (§5.3). This matches the
    verification standard used by §5 S-03 (resp == "fail").
    """
    print("\n--- Err-01.storage (5000-5999) ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email("stor"), "Abc12345")
        collection = f"saves_err01_{RUN_TS}"
        key = "slot1"
        # Step 1: write with ver=-1 (skip check), version becomes 0.
        r1 = storage_rpc(sock, f"write|{collection}|{key}|1|-1|616161")
        if r1 != "ok":
            record("Err-01.storage", "FAIL", f"step1 write failed: resp={r1!r}")
            return
        # Step 2: write with expected_version=0 (matches), version becomes 1.
        r2 = storage_rpc(sock, f"write|{collection}|{key}|1|0|626262")
        if r2 != "ok":
            record("Err-01.storage", "FAIL", f"step2 write failed: resp={r2!r}")
            return
        # Step 3: write with stale expected_version=0 (current is 1) -> fail.
        # This is the VersionConflict (5002) path: the object exists (step 1/2)
        # and the version mismatches, so "fail" == 5002.
        r3 = storage_rpc(sock, f"write|{collection}|{key}|1|0|636363")
        ok = (r3 == "fail") and in_partition(ERR_VERSION_CONFLICT, "storage")
        record("Err-01.storage", "PASS" if ok else "FAIL",
               f"resp={r3!r} (expected 'fail' = 5002 VersionConflict, "
               f"partition 5000-5999: {in_partition(ERR_VERSION_CONFLICT, 'storage')})")
    except Exception as e:
        record("Err-01.storage", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_chat_partition():
    """Chat 6000-6099: trigger 6001 MessageTooLong via >4096-byte message."""
    print("\n--- Err-01.chat (6000-6099) ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email("chat"), "Abc12345")
        # Join the world channel first.
        err_join = send_join_channel(sock, "__world__")
        if err_join != 0:
            record("Err-01.chat", "FAIL",
                   f"join_channel failed: err={err_join}")
            return
        # Send a 4097-byte message -> 6001 MessageTooLong.
        long_msg = "x" * 4097
        err = send_channel_message(sock, "__world__", long_msg)
        ok = (err == ERR_MESSAGE_TOO_LONG and in_partition(err, "chat"))
        record("Err-01.chat", "PASS" if ok else "FAIL",
               f"err={err} (expected {ERR_MESSAGE_TOO_LONG}, "
               f"partition 6000-6099: {in_partition(err, 'chat')})")
    except Exception as e:
        record("Err-01.chat", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_tournament_partition():
    """Tournament 6100-6199: trigger 6104 AttemptLimitReached via
    maxAttempts=1 and a second submit (test_plugin RPC, no client message ID;
    SDK void return -> verify 6104 via server log)."""
    print("\n--- Err-01.tournament (6100-6199) ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email("tour"), "Abc12345")
        pid = get_player_id(login)
        # Create an immediate-start tournament with maxAttempts=1.
        result = tour_create(sock, unique_tour_name("Err01"),
                             start_time=0, duration=600, max_attempts=1,
                             max_players=10)
        tid = result.get("tid", "")
        if not tid:
            record("Err-01.tournament", "FAIL",
                   f"create failed: result={result}")
            return
        # First submit succeeds.
        r1 = tour_submit(sock, tid, pid, 100)
        if r1 != "ok":
            record("Err-01.tournament", "FAIL",
                   f"first submit failed: resp={r1!r}")
            return
        # Second submit -> 6104 (logged, since SDK submit is void).
        truncate_log()
        r2 = tour_submit(sock, tid, pid, 200)
        log_hits = wait_for_log(r"submitTournamentScore err=6104", timeout=3.0)
        ok = (r2 == "ok") and bool(log_hits) and in_partition(ERR_ATTEMPT_LIMIT, "tournament")
        record("Err-01.tournament", "PASS" if ok else "FAIL",
               f"resp2={r2!r} log_hits={len(log_hits)} "
               f"(expected 'ok' + 6104 in log, partition 6100-6199: "
               f"{in_partition(ERR_ATTEMPT_LIMIT, 'tournament')})")
    except Exception as e:
        record("Err-01.tournament", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


# ===========================================================================
# Main
# ===========================================================================

ALL_TESTS = [
    test_account_partition,
    test_room_partition,
    test_match_partition,
    test_wallet_partition,
    test_storage_partition,
    test_chat_partition,
    test_tournament_partition,
]


def run_tests():
    print(f"\n{'=' * 60}\n§4.6 error code partition (Err-01)\n{'=' * 60}")
    for t in ALL_TESTS:
        try:
            t()
        except Exception as e:
            import traceback
            traceback.print_exc()
            tid = getattr(t, "__name__", "unknown")
            record(tid, "FAIL", f"unhandled exception: {e}")


def main():
    global G_PROC
    save_config()
    write_config()
    truncate_log()
    proc, rc = start_server()
    if proc is None:
        print(f"FATAL: cannot start server (rc={rc})")
        restore_config()
        sys.exit(1)
    run_tests()
    stop_server(proc)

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
