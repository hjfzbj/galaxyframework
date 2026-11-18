#!/usr/bin/env python3
"""
GalaxyFramework §6.3 B-class blackbox tests.

Tests the message registration mechanism (§6.3) and RPC system via black-box
protocol interaction: TLS connect, version check, register, login, then send
business messages (0x1001 echo) and RPC requests (0x0F00).

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

RPC payload (msgId=0x0F00):
  [1-byte rpcId length][rpcId ASCII][binary payload]

Test phases:
  Phase 1 (test_plugin.so): B-01~B-05, B-07~B-08, Rpc-01~Rpc-05
  Phase 2 (bad_plugin.so):  B-06 (server startup failure)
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
MSG_ECHO = 0x1001           # registered business message (echo handler)
MSG_UNREGISTERED = 0x1002   # unregistered business message (B-08)

# Error codes
ERR_SUCCESS = 0
ERR_EMAIL_EXISTS = 1003
ERR_MSG_INTERCEPTED = 3     # before-hook intercept (§6.3)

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

def connect_and_login(player_idx=1, version="1.0.0-test"):
    """Full handshake: TLS + version check + register + login.
    Returns (socket, player_id)."""
    sock = connect_tls()
    success, err = do_version_check(sock, version)
    if not success:
        sock.close()
        raise ConnectionError(f"version check failed: err={err}")
    ts = int(time.time() * 1000) & 0xFFFF
    email = f"s63_p{player_idx}_{ts}@test.galaxy"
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

def count_log_errors():
    try:
        with open(LOG_FILE, "r", errors="replace") as f:
            return len(re.findall(r'\bERROR\b', f.read()))
    except FileNotFoundError:
        return 0

def count_log_warns():
    try:
        with open(LOG_FILE, "r", errors="replace") as f:
            return len(re.findall(r'\bWARN(ING)?\b', f.read()))
    except FileNotFoundError:
        return 0

# ---------------------------------------------------------------------------
# Plugin state helpers.
# ---------------------------------------------------------------------------

def reset_plugin_state(sock):
    """Reset g_before_hook_mode=0 and g_slow_before_ms=0 via RPC."""
    try:
        do_rpc(sock, "test/before_hook", b"0", timeout=5.0)
    except Exception:
        pass
    try:
        do_rpc(sock, "test/slow_hook_ms", b"0 0", timeout=5.0)
    except Exception:
        pass

def send_echo(sock, data=b"hello", timeout=10.0):
    """Send an echo business message (0x1001). Returns (msg_id, payload)."""
    sock.sendall(encode_frame(MSG_ECHO, data))
    msg_id, _, _, payload = recv_frame(sock, timeout=timeout)
    return msg_id, payload

# ---------------------------------------------------------------------------
# Test result recording.
# ---------------------------------------------------------------------------

RESULTS = []

def record(test_id, passed, detail):
    status = "PASS" if passed else "FAIL"
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")

# ---------------------------------------------------------------------------
# Tests: B-01 ~ B-05 (Before/After message hooks).
# ---------------------------------------------------------------------------

def test_b01_modify():
    """B-01: Before hook modifies payload 'old' -> 'new'. Echo returns 'new'."""
    print("\n--- B-01: before-hook modify ---")
    try:
        sock, pid = connect_and_login(player_idx=1)
        # Set before-hook mode=1 (modify to "new")
        resp = do_rpc(sock, "test/before_hook", b"1")
        mode_resp = resp.decode("utf-8", errors="replace")
        # Send echo with "old"
        msg_id, payload = send_echo(sock, b"old")
        # Reset mode
        reset_plugin_state(sock)
        sock.close()
        if payload == b"new":
            record("B-01", True, f"before-hook modified 'old'->'new' (mode_resp={mode_resp})")
        else:
            record("B-01", False, f"expected b'new', got {payload!r}")
    except Exception as e:
        record("B-01", False, f"exception: {e}")

def test_b02_intercept():
    """B-02: Before hook returns empty -> error code 3 (4-byte BE)."""
    print("\n--- B-02: before-hook intercept ---")
    try:
        sock, pid = connect_and_login(player_idx=2)
        # Set before-hook mode=2 (intercept)
        do_rpc(sock, "test/before_hook", b"2")
        # Send echo — should get 4-byte BE error code 3
        msg_id, payload = send_echo(sock, b"hello")
        # Reset mode (RPC bypasses before-hook)
        reset_plugin_state(sock)
        sock.close()
        if msg_id == MSG_ECHO and len(payload) == 4:
            err_code = struct.unpack("!I", payload)[0]
            if err_code == ERR_MSG_INTERCEPTED:
                record("B-02", True, "intercepted, error code 3 returned")
            else:
                record("B-02", False, f"expected error 3, got {err_code}")
        else:
            record("B-02", False, f"expected 4-byte payload, got msg_id=0x{msg_id:04x} payload={payload!r}")
    except Exception as e:
        record("B-02", False, f"exception: {e}")

def test_b03_after_async():
    """B-03: After hook is async — response sent first, log appears later."""
    print("\n--- B-03: after-hook async ---")
    try:
        sock, pid = connect_and_login(player_idx=3)
        truncate_log()
        # Send echo and receive response (response sent BEFORE after hook fires)
        msg_id, payload = send_echo(sock, b"b03_async")
        response_received = (msg_id == MSG_ECHO and payload == b"b03_async")
        sock.close()
        # The after-hook is posted to the global strand (async). The async
        # logger flushes every 3s, so poll for the onAfterMessage log.
        matches = wait_for_log(r'\[test_plugin\] onAfterMessage', timeout=5.0)
        if response_received and matches:
            record("B-03", True, "response received, onAfterMessage logged (async)")
        else:
            record("B-03", False,
                   f"response_received={response_received}, after_matches={len(matches)}")
    except Exception as e:
        record("B-03", False, f"exception: {e}")

def test_b04_before_warn():
    """B-04: Before hook sleep 6ms -> WARNING log '>5ms'."""
    print("\n--- B-04: before-hook sleep 6ms (WARN) ---")
    try:
        sock, pid = connect_and_login(player_idx=4)
        truncate_log()
        # Set before-hook sleep to 6ms (hook_ms=0, before_ms=6)
        do_rpc(sock, "test/slow_hook_ms", b"0 6")
        # Send echo to trigger onBeforeMessage
        msg_id, payload = send_echo(sock, b"b04_slow", timeout=10.0)
        reset_plugin_state(sock)
        sock.close()
        # onBeforeMessage uses the custom-threshold invoke_hook overload
        # (section 6.3: 5ms WARN / 10ms ERROR), NOT the section 3.1 defaults
        # (10ms WARN / 50ms ERROR).
        #
        # Format: "hook onBeforeMessage (player=<pid> msg=0x<hex>) took <N>us (>Xms)"
        #
        # Windows timer granularity: the default resolution is ~15.625ms, so
        # sleep_for(6ms) typically sleeps ~15ms. The elapsed time therefore
        # lands in the ERROR branch and the line reads "(>10ms)" instead of
        # the WARN "(>5ms)" seen on Linux. BOTH prove the custom thresholds
        # are in effect: with the DEFAULT thresholds the same ~15ms would be
        # a WARN "(>10ms)" (50ms ERROR boundary), and a ~6ms sleep would log
        # nothing at all. So we accept either, and explicitly reject a
        # "(>50ms)" line which would mean the default overload was used.
        line_rx = (r'\[(WARN|ERROR)\][^\n]*hook onBeforeMessage \(player=\d+ '
                   r'msg=0x[0-9a-f]+\) took (\d+)us \(>(\d+)ms\)')
        matches = wait_for_log(line_rx, timeout=8.0)
        if matches:
            level, elapsed, thr = matches[0][0], matches[0][1], matches[0][2]
            # Distinguishing custom (5/10) from default (10/50) thresholds:
            #   elapsed in (5,10] ms  -> custom: WARN  (>5ms)  | default: silent
            #   elapsed in (10,50] ms -> custom: ERROR (>10ms) | default: WARN (>10ms)
            #   elapsed > 50 ms       -> custom: ERROR (>10ms) | default: ERROR (>50ms)
            # So "WARN (>10ms)" is the fingerprint of the DEFAULT overload and
            # must be rejected; "ERROR (>10ms)" proves the custom one.
            if thr == "5" and level == "WARN":
                ok, why = True, "5-10ms window -> custom WARN at >5ms"
            elif thr == "10" and level == "ERROR":
                ok, why = True, (">10ms -> custom ERROR at >10ms "
                                 "[Windows coarse timer: the ~15.6ms default "
                                 "resolution makes sleep_for(6ms) overshoot, "
                                 "so it lands here instead of the >5ms WARN]")
            elif thr == "10" and level == "WARN":
                ok, why = False, ("WARN at >10ms = section 3.1 DEFAULT "
                                  "thresholds; the section 6.3 custom "
                                  "overload is NOT in effect")
            else:
                ok, why = False, (">50ms threshold = section 3.1 DEFAULT "
                                  "thresholds; custom overload NOT in effect")
            record("B-04", ok,
                   f"before-hook timing: level={level} elapsed={elapsed}us "
                   f"threshold=>{thr}ms -- {why}")
        else:
            any_timing = grep_log(r'hook onBeforeMessage.*took \d+us')
            record("B-04", False,
                   f"no before-hook timing log with a >5ms/>10ms threshold; "
                   f"any_timing={len(any_timing)}")
    except Exception as e:
        record("B-04", False, f"exception: {e}")

def test_b05_before_error():
    """B-05: Before hook sleep 12ms -> ERROR log '>10ms'. Counter NOT incremented (12ms<50ms)."""
    print("\n--- B-05: before-hook sleep 12ms (ERROR, no counter) ---")
    try:
        sock, pid = connect_and_login(player_idx=5)
        truncate_log()
        # Set before-hook sleep to 12ms (hook_ms=0, before_ms=12)
        do_rpc(sock, "test/slow_hook_ms", b"0 12")
        # Send echo to trigger onBeforeMessage
        msg_id, payload = send_echo(sock, b"b05_slow", timeout=10.0)
        reset_plugin_state(sock)
        sock.close()
        # onBeforeMessage custom-threshold: >10ms ERROR.
        # Format (DOC-002 fix): "hook onBeforeMessage (player=<pid> msg=0x<hex>) took <elapsed>us (>10ms)"
        # slow_hook_counter only increments at >50ms (kHookErrorUs), so 12ms does NOT increment it.
        # The async logger flushes every 3s; poll for the ERROR log.
        matches = wait_for_log(r'hook onBeforeMessage \(player=\d+ msg=0x[0-9a-f]+\) took \d+us \(>10ms\)', timeout=5.0)
        if matches:
            record("B-05", True,
                   f"ERROR log found ({len(matches)} match(es)); 12ms<50ms so counter not incremented")
        else:
            any_timing = grep_log(r'hook onBeforeMessage.*took \d+us')
            record("B-05", False,
                   f"no '>10ms' ERROR; any_timing={len(any_timing)}")
    except Exception as e:
        record("B-05", False, f"exception: {e}")

# ---------------------------------------------------------------------------
# Tests: B-06 ~ B-08 (Message registration).
# ---------------------------------------------------------------------------

def test_b06_bad_plugin(proc_info):
    """B-06: Register handler for 0x0050 (framework range) -> startup FATAL."""
    print("\n--- B-06: bad plugin (framework-range handler) ---")
    # proc_info is (proc, exit_code) from start_server with bad_plugin.so
    proc, exit_code = proc_info
    try:
        if proc is not None:
            # Server started (shouldn't happen with bad plugin)
            stop_server(proc)
            record("B-06", False, "server started unexpectedly (expected failure)")
            return
        # Server exited immediately — check exit code and FATAL log
        fatal_matches = grep_log(r'business handler registration rejected')
        if exit_code != 0 and fatal_matches:
            record("B-06", True,
                   f"server exited (code={exit_code}), FATAL log found")
        else:
            record("B-06", False,
                   f"exit_code={exit_code}, fatal_matches={len(fatal_matches)}")
    except Exception as e:
        record("B-06", False, f"exception: {e}")

def test_b07_dup_handler():
    """B-07: Duplicate handler registration for 0x1001 -> WARN, handler still works."""
    print("\n--- B-07: duplicate handler registration ---")
    try:
        # The duplicate registration happens at server startup (galaxy_plugin_init).
        # The async logger flushes every 3s, so poll for the WARN.
        matches = wait_for_log(r'duplicate business handler for msg_id=0x1001', timeout=5.0)
        # Also verify the echo handler still works (overwritten, same function)
        sock, pid = connect_and_login(player_idx=7)
        msg_id, payload = send_echo(sock, b"b07_echo")
        sock.close()
        if matches and msg_id == MSG_ECHO and payload == b"b07_echo":
            record("B-07", True, "WARN logged, echo handler works")
        else:
            record("B-07", False,
                   f"warn_matches={len(matches)}, echo msg_id=0x{msg_id:04x} payload={payload!r}")
    except Exception as e:
        record("B-07", False, f"exception: {e}")

def test_b08_unregistered():
    """B-08: Send unregistered message 0x1002 -> discarded, WARN logged."""
    print("\n--- B-08: unregistered message 0x1002 ---")
    try:
        sock, pid = connect_and_login(player_idx=8)
        truncate_log()
        # Send unregistered message 0x1002
        sock.sendall(encode_frame(MSG_UNREGISTERED, b"b08_test"))
        # Expect no response (discarded)
        result = try_recv_frame(sock, timeout=2.0)
        sock.close()
        # The async logger flushes every 3s; poll for the WARN.
        warn_matches = wait_for_log(r'no handler registered for msg 0x1002', timeout=5.0)
        if result is None and warn_matches:
            record("B-08", True, "message discarded, WARN logged")
        else:
            record("B-08", False,
                   f"result={'timeout' if result is None else 'got response'}, "
                   f"warn_matches={len(warn_matches)}")
    except Exception as e:
        record("B-08", False, f"exception: {e}")

# ---------------------------------------------------------------------------
# Tests: Rpc-01 ~ Rpc-05 (RPC system).
# ---------------------------------------------------------------------------

def test_rpc01_basic():
    """Rpc-01: Send RPC test/malloc -> onRpcRequest fires, returns 64 bytes of 0xAB."""
    print("\n--- Rpc-01: basic RPC ---")
    try:
        sock, pid = connect_and_login(player_idx=9)
        resp = do_rpc(sock, "test/malloc", b"", timeout=10.0)
        sock.close()
        # test/malloc returns 64 bytes filled with 0xAB
        if len(resp) == 64 and all(b == 0xAB for b in resp):
            record("Rpc-01", True, f"RPC responded with 64 bytes of 0xAB")
        else:
            record("Rpc-01", False,
                   f"expected 64 bytes of 0xAB, got len={len(resp)} data={resp[:16]!r}...")
    except Exception as e:
        record("Rpc-01", False, f"exception: {e}")

def test_rpc02_long_id():
    """Rpc-02: rpcId of 65 bytes -> framework rejects (no response)."""
    print("\n--- Rpc-02: rpcId too long (65 bytes) ---")
    try:
        sock, pid = connect_and_login(player_idx=10)
        truncate_log()
        # 65-byte rpcId (exceeds 64-byte max)
        long_id = "a" * 65
        resp = try_do_rpc(sock, long_id, b"", timeout=2.0)
        sock.close()
        # The async logger flushes every 3s; poll for the WARN.
        warn_matches = wait_for_log(r'invalid rpcId length 65', timeout=5.0)
        if resp is None and warn_matches:
            record("Rpc-02", True, "65-byte rpcId rejected, WARN logged")
        else:
            record("Rpc-02", False,
                   f"resp={'timeout' if resp is None else 'got response'}, "
                   f"warn_matches={len(warn_matches)}")
    except Exception as e:
        record("Rpc-02", False, f"exception: {e}")

def test_rpc03_big_response():
    """Rpc-03: RPC returns 1.1MB response -> framework discards (no response, ERROR)."""
    print("\n--- Rpc-03: big RPC response (1.1MB) ---")
    try:
        sock, pid = connect_and_login(player_idx=11)
        truncate_log()
        # Request 1.1MB response
        resp = try_do_rpc(sock, "test/big_response", b"1100000", timeout=3.0)
        sock.close()
        # The async logger flushes every 3s; poll for the ERROR.
        error_matches = wait_for_log(r"RPC response for rpcId 'test/big_response' exceeds 1MB", timeout=5.0)
        if resp is None and error_matches:
            record("Rpc-03", True, "1.1MB response discarded, ERROR logged")
        else:
            resp_len = len(resp) if resp is not None else 0
            record("Rpc-03", False,
                   f"resp={'timeout' if resp is None else f'got {resp_len} bytes'}, "
                   f"error_matches={len(error_matches)}")
    except Exception as e:
        record("Rpc-03", False, f"exception: {e}")

def test_rpc04_unregistered():
    """Rpc-04: Call unregistered rpcId -> discarded, WARN logged."""
    print("\n--- Rpc-04: unregistered rpcId ---")
    try:
        sock, pid = connect_and_login(player_idx=12)
        truncate_log()
        resp = try_do_rpc(sock, "test/nonexistent_rpc", b"", timeout=2.0)
        sock.close()
        # The async logger flushes every 3s; poll for the WARN.
        warn_matches = wait_for_log(r"RPC request with unregistered rpcId 'test/nonexistent_rpc'", timeout=5.0)
        if resp is None and warn_matches:
            record("Rpc-04", True, "unregistered rpcId discarded, WARN logged")
        else:
            record("Rpc-04", False,
                   f"resp={'timeout' if resp is None else 'got response'}, "
                   f"warn_matches={len(warn_matches)}")
    except Exception as e:
        record("Rpc-04", False, f"exception: {e}")

def test_rpc05_dup_rpc():
    """Rpc-05: Duplicate RPC registration -> WARN, RPC still works."""
    print("\n--- Rpc-05: duplicate RPC registration ---")
    try:
        # The duplicate registration happens at startup.
        # The async logger flushes every 3s, so poll for the WARN.
        matches = wait_for_log(r"duplicate RPC registration for rpcId 'test/dup_rpc'", timeout=5.0)
        # Verify the RPC still responds
        sock, pid = connect_and_login(player_idx=13)
        resp = do_rpc(sock, "test/dup_rpc", b"", timeout=10.0)
        sock.close()
        resp_str = resp.decode("utf-8", errors="replace")
        if matches and resp_str == "ok":
            record("Rpc-05", True, "WARN logged, dup_rpc responds 'ok'")
        else:
            record("Rpc-05", False,
                   f"warn_matches={len(matches)}, resp='{resp_str}'")
    except Exception as e:
        record("Rpc-05", False, f"exception: {e}")

# ---------------------------------------------------------------------------
# Main.
# ---------------------------------------------------------------------------

def main():
    print("=" * 60)
    print("GalaxyFramework §6.3 B-class blackbox tests")
    print("=" * 60)

    save_config()

    # ---- Phase 1: test_plugin.so (default config) ----
    print("\n=== Phase 1: B-01~B-05, B-07~B-08, Rpc-01~Rpc-05 (test_plugin.so) ===")
    write_config(plugin_path="plugins/test_plugin" + PLUGIN_SUFFIX)
    truncate_log()
    proc, exit_code = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (exit code {exit_code})")
        restore_config()
        sys.exit(1)

    try:
        # B-07 and Rpc-05 check startup logs — run first while log is clean
        test_b07_dup_handler()
        test_rpc05_dup_rpc()
        # Before/After hook tests
        test_b01_modify()
        test_b02_intercept()
        test_b03_after_async()
        test_b04_before_warn()
        test_b05_before_error()
        # Message registration
        test_b08_unregistered()
        # RPC system
        test_rpc01_basic()
        test_rpc02_long_id()
        test_rpc03_big_response()
        test_rpc04_unregistered()
    finally:
        stop_server(proc)

    # ---- Phase 2: bad_plugin.so (B-06) ----
    print("\n=== Phase 2: B-06 (bad_plugin.so) ===")
    write_config(plugin_path="plugins/bad_plugin" + PLUGIN_SUFFIX)
    truncate_log()
    proc, exit_code = start_server()
    test_b06_bad_plugin((proc, exit_code))
    if proc is not None:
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
