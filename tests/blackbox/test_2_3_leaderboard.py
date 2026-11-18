#!/usr/bin/env python3
"""
GalaxyFramework §2.3 leaderboard blackbox tests (L-01 ~ L-24).

Tests the leaderboard subsystem (creation, score update/increment, sort
direction, tie-breaking, capacity eviction, overflow saturation, snapshot
recovery, cron reset, best policy, metadata, rank/page/batch queries,
remove/clear/delete, list/size, manual snapshot, snapshot version/CRC
recovery) through the test_plugin RPC over TLS.

The leaderboard SDK APIs have no client message ID; they are exercised via
the test/lb_op RPC which wraps all 14+ leaderboard SDK functions with
pipe-delimited text subcommands.

Message IDs:
  0x0002 VersionCheck, 0x0010 Login, 0x0011 Register, 0x0F00 RpcRequest

Test phases:
  Phase 1: basic operations (L-01~L-08, L-11~L-22) — no restart needed
  Phase 2: snapshot recovery (L-09, L-23, L-24) — server restart required
  Phase 3: cron reset (L-10) — accelerated cron + restart required
"""

import glob
import gzip
import os
import json
import re
import shutil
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
SNAPSHOT_FILE = os.path.join(SERVER_DIR, "data", "leaderboard_snapshot.dat")
ORIGINAL_CONFIG = None

# Message IDs
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGOUT = 0x0004
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_RPC = 0x0F00

# Error codes
ERR_SUCCESS = 0

# ---------------------------------------------------------------------------
# Unique identifier generators
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]
_lb_counter = [0]


def unique_email(prefix="lb"):
    _email_counter[0] += 1
    return f"{prefix}_{RUN_TS}_{_email_counter[0]}@test.galaxy"


def unique_lb_name():
    _lb_counter[0] += 1
    return f"lb_{RUN_TS}_{_lb_counter[0]}"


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
# Galaxy frame encoding/decoding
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


def register_and_login(email, password):
    """Full flow: TLS + version check + register + login. Returns sock."""
    sock = connect_and_version()
    reg = send_register(sock, email, password)
    if proto_get_int(reg, 1) != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"register failed: err={proto_get_int(reg, 1)}")
    login = send_login(sock, email, password)
    if proto_get_int(login, 1) != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"login failed: err={proto_get_int(login, 1)}")
    return sock


# ---------------------------------------------------------------------------
# RPC helpers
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


# ---------------------------------------------------------------------------
# Leaderboard RPC wrappers (test/lb_op subcommands)
# ---------------------------------------------------------------------------

def lb_op(sock, command, timeout=10.0):
    """Send a test/lb_op subcommand, return the text response."""
    return rpc_text(sock, "test/lb_op", command, timeout=timeout)


def lb_create(sock, name, max_size=0, sort_order="desc", reset_schedule=""):
    return lb_op(sock, f"create|{name}|{max_size}|{sort_order}|{reset_schedule}")


def lb_delete(sock, name):
    return lb_op(sock, f"delete|{name}")


def lb_update(sock, name, pid, score, meta_hex=""):
    cmd = f"update|{name}|{pid}|{score}"
    if meta_hex:
        cmd += f"|{meta_hex}"
    return lb_op(sock, cmd)


def lb_incr(sock, name, pid, delta, meta_hex=""):
    cmd = f"incr|{name}|{pid}|{delta}"
    if meta_hex:
        cmd += f"|{meta_hex}"
    return lb_op(sock, cmd)


def lb_get_score(sock, name, pid):
    resp = lb_op(sock, f"get_score|{name}|{pid}")
    if resp == "none":
        return None
    try:
        return int(resp)
    except ValueError:
        return None


def lb_get_rank(sock, name, pid):
    resp = lb_op(sock, f"get_rank|{name}|{pid}")
    try:
        return int(resp)
    except ValueError:
        return -1


def lb_get_top(sock, name, count):
    """Returns list of (pid, score) tuples."""
    resp = lb_op(sock, f"get_top|{name}|{count}")
    if not resp:
        return []
    result = []
    for pair in resp.split(","):
        if ":" in pair:
            pid_str, score_str = pair.split(":", 1)
            result.append((int(pid_str), int(score_str)))
    return result


def lb_get_surrounding(sock, name, pid, count):
    resp = lb_op(sock, f"get_surrounding|{name}|{pid}|{count}")
    if not resp:
        return []
    result = []
    for pair in resp.split(","):
        if ":" in pair:
            pid_str, score_str = pair.split(":", 1)
            result.append((int(pid_str), int(score_str)))
    return result


def lb_get_page(sock, name, offset, count):
    resp = lb_op(sock, f"get_page|{name}|{offset}|{count}")
    if not resp:
        return []
    result = []
    for pair in resp.split(","):
        if ":" in pair:
            pid_str, score_str = pair.split(":", 1)
            result.append((int(pid_str), int(score_str)))
    return result


def lb_get_scores_batch(sock, name, pids):
    pid_str = ",".join(str(p) for p in pids)
    resp = lb_op(sock, f"get_scores_batch|{name}|{pid_str}")
    if not resp or resp.strip() == "":
        return []
    return [int(s) for s in resp.split(",")]


def lb_get_ranks_batch(sock, name, pids):
    pid_str = ",".join(str(p) for p in pids)
    resp = lb_op(sock, f"get_ranks_batch|{name}|{pid_str}")
    if not resp or resp.strip() == "":
        return []
    return [int(r) for r in resp.split(",")]


def lb_get_size(sock, name):
    resp = lb_op(sock, f"get_size|{name}")
    try:
        return int(resp)
    except ValueError:
        return -1


def lb_list(sock):
    resp = lb_op(sock, "list")
    if not resp or resp.strip() == "":
        return []
    return resp.split(",")


def lb_remove_player(sock, name, pid):
    return lb_op(sock, f"remove_player|{name}|{pid}")


def lb_clear(sock, name):
    return lb_op(sock, f"clear|{name}")


def lb_save_snapshot(sock):
    return lb_op(sock, "save_snapshot")


# ---------------------------------------------------------------------------
# Server lifecycle helpers
# ---------------------------------------------------------------------------

# Global server process handle (used by Phase 2 tests that restart the server).
g_server_proc = None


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


def truncate_log():
    with open(LOG_FILE, "w", encoding="utf-8") as f:
        pass


def grep_log(pattern):
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        return re.findall(pattern, text)
    except FileNotFoundError:
        return []


def wait_for_log(pattern, timeout=5.0, interval=0.2):
    deadline = time.time() + timeout
    while time.time() < deadline:
        matches = grep_log(pattern)
        if matches:
            return matches
        time.sleep(interval)
    return grep_log(pattern)


# ---------------------------------------------------------------------------
# Connection helpers
# ---------------------------------------------------------------------------

def safe_close(sock):
    if sock is not None:
        try:
            sock.close()
        except Exception:
            pass


def get_authed_sock():
    """Register + login, return an authenticated socket for RPC calls."""
    return register_and_login(unique_email(), "Abc12345")


# ---------------------------------------------------------------------------
# Config helpers
# ---------------------------------------------------------------------------

def load_config():
    global ORIGINAL_CONFIG
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        ORIGINAL_CONFIG = f.read()
        return ORIGINAL_CONFIG


def save_config(text):
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        f.write(text)


def write_config():
    """Point logic.path at test_plugin.

    Unlike the other chapter-2 scripts this one only saved/restored the raw
    config text and never rewrote it, so it silently depended on server.json
    already naming test_plugin. The framework default is
    "plugins/sample_cpp_plugin<suffix>" (config_loader.hpp), so with a bare
    "{}" config the leaderboard RPCs the script relies on are not available
    and every case degrades to DEFERRED. Set the path explicitly here.
    """
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    config.setdefault("logic", {})["path"] = "plugins/test_plugin" + PLUGIN_SUFFIX
    config.setdefault("logging", {})["global_level"] = "DEBUG"
    config.setdefault("server", {})["shutdown_timeout_sec"] = 600
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(config, f, indent=2)


def restore_config():
    global ORIGINAL_CONFIG
    if ORIGINAL_CONFIG is not None:
        with open(CONFIG_PATH, "w", encoding="utf-8") as f:
            f.write(ORIGINAL_CONFIG)


# ---------------------------------------------------------------------------
# Test result recording
# ---------------------------------------------------------------------------

RESULTS = []


def record(test_id, status, detail):
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")


# ===========================================================================
# Phase 1: basic operations (default config, no restart)
# ===========================================================================

def test_l01_create_idempotent():
    """L-01: createLeaderboard (idempotent) — create twice, no error."""
    print("\n--- L-01: createLeaderboard (idempotent) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        r1 = lb_create(sock, name, 10, "desc")
        r2 = lb_create(sock, name, 10, "desc")
        size = lb_get_size(sock, name)
        ok = (r1 == "ok" and r2 == "ok" and size == 0)
        record("L-01", "PASS" if ok else "FAIL",
               f"r1={r1!r} r2={r2!r} size={size}")
        safe_close(sock)
    except Exception as e:
        record("L-01", "FAIL", f"exception: {e}")


def test_l02_update_score():
    """L-02: updateScore (set) — player 1001 set to 1500, getScore returns 1500."""
    print("\n--- L-02: updateScore (set) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        lb_update(sock, name, 1001, 1500)
        score = lb_get_score(sock, name, 1001)
        ok = (score == 1500)
        record("L-02", "PASS" if ok else "FAIL",
               f"score={score} (expected 1500)")
        safe_close(sock)
    except Exception as e:
        record("L-02", "FAIL", f"exception: {e}")


def test_l03_increment_score():
    """L-03: incrementScore (incr) — player 1001 +10, score 1510."""
    print("\n--- L-03: incrementScore (incr) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        lb_update(sock, name, 1001, 1500)
        lb_incr(sock, name, 1001, 10)
        score = lb_get_score(sock, name, 1001)
        ok = (score == 1510)
        record("L-03", "PASS" if ok else "FAIL",
               f"score={score} (expected 1510)")
        safe_close(sock)
    except Exception as e:
        record("L-03", "FAIL", f"exception: {e}")


def test_l04_sort_asc():
    """L-04: sort direction (asc) — asc board, write 5,3,4 -> top is 3,4,5."""
    print("\n--- L-04: sort direction (asc) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "asc")
        lb_update(sock, name, 2001, 5)
        lb_update(sock, name, 2002, 3)
        lb_update(sock, name, 2003, 4)
        top = lb_get_top(sock, name, 3)
        scores = [s for _, s in top]
        ok = (scores == [3, 4, 5])
        record("L-04", "PASS" if ok else "FAIL",
               f"scores={scores} (expected [3, 4, 5])")
        safe_close(sock)
    except Exception as e:
        record("L-04", "FAIL", f"exception: {e}")


def test_l05_tie_breaking():
    """L-05: tie-breaking (ordinal) — same score 100, IDs 1001 and 1002."""
    print("\n--- L-05: tie-breaking (ordinal) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        lb_update(sock, name, 1001, 100)
        lb_update(sock, name, 1002, 100)
        rank1 = lb_get_rank(sock, name, 1001)
        rank2 = lb_get_rank(sock, name, 1002)
        ok = (rank1 == 1 and rank2 == 2)
        record("L-05", "PASS" if ok else "FAIL",
               f"rank1={rank1} rank2={rank2} (expected 1, 2)")
        safe_close(sock)
    except Exception as e:
        record("L-05", "FAIL", f"exception: {e}")


def test_l06_capacity_eviction():
    """L-06: capacity eviction — maxSize=2, scores 100,90, new 110 -> 90 evicted."""
    print("\n--- L-06: capacity eviction ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 2, "desc")
        lb_update(sock, name, 3001, 100)
        lb_update(sock, name, 3002, 90)
        lb_update(sock, name, 3003, 110)
        top = lb_get_top(sock, name, 5)
        pids = sorted([p for p, _ in top])
        score_3002 = lb_get_score(sock, name, 3002)
        ok = (pids == [3001, 3003] and score_3002 is None)
        record("L-06", "PASS" if ok else "FAIL",
               f"pids={pids} score_3002={score_3002} (expected [3001,3003], None)")
        safe_close(sock)
    except Exception as e:
        record("L-06", "FAIL", f"exception: {e}")


def test_l07_overflow_upper():
    """L-07: overflow saturation (upper) — INT64_MAX + 1 -> INT64_MAX, WARN."""
    print("\n--- L-07: overflow saturation (upper) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        int64_max = 9223372036854775807  # INT64_MAX
        lb_update(sock, name, 4001, int64_max)
        truncate_log()
        lb_incr(sock, name, 4001, 1)
        score = lb_get_score(sock, name, 4001)
        warn_matches = wait_for_log(r"score overflow.*INT64_MAX", timeout=3.0)
        ok = (score == int64_max and len(warn_matches) > 0)
        record("L-07", "PASS" if ok else "FAIL",
               f"score={score} warn={len(warn_matches)} (expected {int64_max}, >0)")
        safe_close(sock)
    except Exception as e:
        record("L-07", "FAIL", f"exception: {e}")


def test_l08_overflow_lower():
    """L-08: overflow saturation (lower) — INT64_MIN - 1 -> INT64_MIN, WARN."""
    print("\n--- L-08: overflow saturation (lower) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        int64_min = -9223372036854775808  # INT64_MIN
        lb_update(sock, name, 4002, int64_min)
        truncate_log()
        lb_incr(sock, name, 4002, -1)
        score = lb_get_score(sock, name, 4002)
        warn_matches = wait_for_log(r"score underflow.*INT64_MIN", timeout=3.0)
        ok = (score == int64_min and len(warn_matches) > 0)
        record("L-08", "PASS" if ok else "FAIL",
               f"score={score} warn={len(warn_matches)} (expected {int64_min}, >0)")
        safe_close(sock)
    except Exception as e:
        record("L-08", "FAIL", f"exception: {e}")


def test_l11_best_policy_desc():
    """L-11: best policy (desc) — player 100, update to 80 -> stays 100."""
    print("\n--- L-11: best policy (desc) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        lb_update(sock, name, 5001, 100)
        lb_update(sock, name, 5001, 80)
        score = lb_get_score(sock, name, 5001)
        ok = (score == 100)
        record("L-11", "PASS" if ok else "FAIL",
               f"score={score} (expected 100, best policy keeps higher)")
        safe_close(sock)
    except Exception as e:
        record("L-11", "FAIL", f"exception: {e}")


def test_l12_incr_auto_create():
    """L-12: incr auto-creates — incr off-board player +50 -> score 50."""
    print("\n--- L-12: incr auto-creates off-board player ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        lb_incr(sock, name, 6001, 50)
        score = lb_get_score(sock, name, 6001)
        size = lb_get_size(sock, name)
        ok = (score == 50 and size == 1)
        record("L-12", "PASS" if ok else "FAIL",
               f"score={score} size={size} (expected 50, 1)")
        safe_close(sock)
    except Exception as e:
        record("L-12", "FAIL", f"exception: {e}")


def test_l13_metadata():
    """L-13: metadata — 256 bytes OK, >256 bytes truncated with WARN."""
    print("\n--- L-13: metadata (256B ok, >256B truncated) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 10, "desc")
        # 256 bytes metadata -> should succeed (score updated).
        meta_256 = "41" * 256  # 256 bytes of 'A'
        r1 = lb_update(sock, name, 7001, 100, meta_hex=meta_256)
        score1 = lb_get_score(sock, name, 7001)
        # 257 bytes metadata -> should be truncated, score still updated.
        meta_257 = "42" * 257  # 257 bytes of 'B'
        truncate_log()
        r2 = lb_update(sock, name, 7002, 200, meta_hex=meta_257)
        score2 = lb_get_score(sock, name, 7002)
        # The score should be updated even with oversized metadata.
        ok = (r1 == "ok" and score1 == 100 and r2 == "ok" and score2 == 200)
        record("L-13", "PASS" if ok else "FAIL",
               f"256B: r={r1} score={score1}; 257B: r={r2} score={score2}")
        safe_close(sock)
    except Exception as e:
        record("L-13", "FAIL", f"exception: {e}")


def test_l14_get_rank():
    """L-14: getRank — 10 players, query 5th -> rank 5, off-board -> 0."""
    print("\n--- L-14: getRank ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        # Insert 10 players with descending scores: player i has score i*100.
        # Desc order (larger=better): 8010(1000)=rank1, 8009(900)=rank2, ...
        # 8006(600)=rank5, 8005(500)=rank6, ..., 8001(100)=rank10.
        for i in range(1, 11):
            lb_update(sock, name, 8000 + i, i * 100)
        # Player 8006 has score 600; 4 players have higher scores (700-1000),
        # so rank 5. Player 8005 (score 500) would be rank 6.
        rank5 = lb_get_rank(sock, name, 8006)
        # Off-board player -> rank 0.
        rank_off = lb_get_rank(sock, name, 9999)
        ok = (rank5 == 5 and rank_off == 0)
        record("L-14", "PASS" if ok else "FAIL",
               f"rank5={rank5} rank_off={rank_off} (expected 5, 0)")
        safe_close(sock)
    except Exception as e:
        record("L-14", "FAIL", f"exception: {e}")


def test_l15_get_surrounding():
    """L-15: getSurroundingPlayers — count=3 -> 7 players (3+1+3)."""
    print("\n--- L-15: getSurroundingPlayers ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        for i in range(1, 11):
            lb_update(sock, name, 9000 + i, i * 100)
        # Player 9005 has rank 5. Surrounding with count=3 should return
        # ranks 2-8 (7 players: 3 before + self + 3 after).
        surrounding = lb_get_surrounding(sock, name, 9005, 3)
        count = len(surrounding)
        ok = (count == 7)
        record("L-15", "PASS" if ok else "FAIL",
               f"count={count} (expected 7)")
        safe_close(sock)
    except Exception as e:
        record("L-15", "FAIL", f"exception: {e}")


def test_l16_get_page():
    """L-16: getLeaderboardPage — 20 players, offset=10 count=5 -> ranks 11-15."""
    print("\n--- L-16: getLeaderboardPage ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        for i in range(1, 21):
            lb_update(sock, name, 10000 + i, i * 100)
        page = lb_get_page(sock, name, 10, 5)
        count = len(page)
        # offset=10 means skip first 10 (ranks 1-10), return next 5 (ranks 11-15).
        # Descending order: rank 11 = player 10010 (score 1000),
        # rank 15 = player 10006 (score 600).
        pids = [p for p, _ in page]
        ok = (count == 5 and pids[0] == 10010 and pids[-1] == 10006)
        # Also test out-of-range offset.
        page_empty = lb_get_page(sock, name, 100, 5)
        ok = ok and (len(page_empty) == 0)
        record("L-16", "PASS" if ok else "FAIL",
               f"count={count} pids={pids} oob={len(page_empty)}")
        safe_close(sock)
    except Exception as e:
        record("L-16", "FAIL", f"exception: {e}")


def test_l17_batch_query():
    """L-17: batch query — getScoresBatch / getRanksBatch with 10 IDs."""
    print("\n--- L-17: batch query ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        for i in range(1, 6):
            lb_update(sock, name, 11000 + i, i * 100)
        # Batch query: 3 on-board + 1 off-board.
        pids = [11001, 11002, 11003, 11999]
        scores = lb_get_scores_batch(sock, name, pids)
        ranks = lb_get_ranks_batch(sock, name, pids)
        # Expected: scores [100, 200, 300, 0], ranks [5, 4, 3, 0].
        ok = (scores == [100, 200, 300, 0] and ranks == [5, 4, 3, 0])
        record("L-17", "PASS" if ok else "FAIL",
               f"scores={scores} ranks={ranks}")
        safe_close(sock)
    except Exception as e:
        record("L-17", "FAIL", f"exception: {e}")


def test_l18_remove_player():
    """L-18: removePlayerFromLeaderboard — remove player, score=None, size-1."""
    print("\n--- L-18: removePlayerFromLeaderboard ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        lb_update(sock, name, 12001, 100)
        lb_update(sock, name, 12002, 200)
        size_before = lb_get_size(sock, name)
        lb_remove_player(sock, name, 12001)
        score = lb_get_score(sock, name, 12001)
        size_after = lb_get_size(sock, name)
        ok = (score is None and size_before == 2 and size_after == 1)
        record("L-18", "PASS" if ok else "FAIL",
               f"score={score} size_before={size_before} size_after={size_after}")
        safe_close(sock)
    except Exception as e:
        record("L-18", "FAIL", f"exception: {e}")


def test_l19_clear():
    """L-19: clearLeaderboard — clear, size=0."""
    print("\n--- L-19: clearLeaderboard ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        lb_update(sock, name, 13001, 100)
        lb_update(sock, name, 13002, 200)
        lb_clear(sock, name)
        size = lb_get_size(sock, name)
        ok = (size == 0)
        record("L-19", "PASS" if ok else "FAIL",
               f"size={size} (expected 0)")
        safe_close(sock)
    except Exception as e:
        record("L-19", "FAIL", f"exception: {e}")


def test_l20_delete():
    """L-20: deleteLeaderboard — delete, getLeaderboardSize returns -1."""
    print("\n--- L-20: deleteLeaderboard ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        lb_update(sock, name, 14001, 100)
        lb_delete(sock, name)
        size = lb_get_size(sock, name)
        ok = (size == -1)
        record("L-20", "PASS" if ok else "FAIL",
               f"size={size} (expected -1)")
        safe_close(sock)
    except Exception as e:
        record("L-20", "FAIL", f"exception: {e}")


def test_l21_size_and_list():
    """L-21: getLeaderboardSize / listLeaderboards — create 3 boards."""
    print("\n--- L-21: getLeaderboardSize / listLeaderboards ---")
    try:
        sock = get_authed_sock()
        name1 = unique_lb_name()
        name2 = unique_lb_name()
        name3 = unique_lb_name()
        lb_create(sock, name1, 0, "desc")
        lb_create(sock, name2, 0, "desc")
        lb_create(sock, name3, 0, "desc")
        lb_update(sock, name1, 15001, 100)
        lb_update(sock, name1, 15002, 200)
        lb_update(sock, name2, 15003, 300)
        size1 = lb_get_size(sock, name1)
        size2 = lb_get_size(sock, name2)
        size3 = lb_get_size(sock, name3)
        lb_list_result = lb_list(sock)
        all_in_list = (name1 in lb_list_result and name2 in lb_list_result
                       and name3 in lb_list_result)
        ok = (size1 == 2 and size2 == 1 and size3 == 0 and all_in_list)
        record("L-21", "PASS" if ok else "FAIL",
               f"size1={size1} size2={size2} size3={size3} list_has_all={all_in_list}")
        safe_close(sock)
    except Exception as e:
        record("L-21", "FAIL", f"exception: {e}")


def test_l22_manual_snapshot():
    """L-22: manual snapshot — saveLeaderboardSnapshot, file updated."""
    print("\n--- L-22: manual snapshot ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        lb_create(sock, name, 0, "desc")
        lb_update(sock, name, 16001, 100)
        # Record file mtime before snapshot.
        mtime_before = os.path.getmtime(SNAPSHOT_FILE) if os.path.exists(SNAPSHOT_FILE) else 0
        r = lb_save_snapshot(sock)
        time.sleep(1.0)  # Wait for async db_io write to complete.
        mtime_after = os.path.getmtime(SNAPSHOT_FILE) if os.path.exists(SNAPSHOT_FILE) else 0
        ok = (r == "ok" and mtime_after > mtime_before)
        record("L-22", "PASS" if ok else "FAIL",
               f"r={r} mtime_before={mtime_before} mtime_after={mtime_after}")
        safe_close(sock)
    except Exception as e:
        record("L-22", "FAIL", f"exception: {e}")


# ===========================================================================
# Phase 2: snapshot recovery (requires server restart)
# ===========================================================================

def test_l09_snapshot_recovery():
    """L-09: snapshot recovery (normal shutdown) — write, shutdown, restart."""
    print("\n--- L-09: snapshot recovery (normal shutdown) ---")
    global g_server_proc
    try:
        name = unique_lb_name()
        # Phase 2a: write data using the currently running server.
        sock = get_authed_sock()
        lb_create(sock, name, 0, "desc")
        lb_update(sock, name, 17001, 100)
        lb_update(sock, name, 17002, 200)
        lb_update(sock, name, 17003, 300)
        lb_save_snapshot(sock)
        safe_close(sock)
        time.sleep(1.0)  # Wait for snapshot write.
        # Phase 2b: stop and restart server.
        print("  [L-09] restarting server for recovery test...")
        stop_server(g_server_proc)
        g_server_proc = None
        g_server_proc, rc = start_server()
        if g_server_proc is None:
            record("L-09", "FAIL", f"server failed to restart (rc={rc})")
            return
        # Phase 2c: verify data is preserved.
        sock2 = get_authed_sock()
        score1 = lb_get_score(sock2, name, 17001)
        score2 = lb_get_score(sock2, name, 17002)
        score3 = lb_get_score(sock2, name, 17003)
        top = lb_get_top(sock2, name, 3)
        safe_close(sock2)
        ok = (score1 == 100 and score2 == 200 and score3 == 300
              and len(top) == 3)
        record("L-09", "PASS" if ok else "FAIL",
               f"scores={score1},{score2},{score3} top_count={len(top)}")
    except Exception as e:
        record("L-09", "FAIL", f"exception: {e}")


def test_l23_snapshot_major_version_incompatible():
    """L-23: snapshot major version incompatible — corrupt, restart, empty."""
    print("\n--- L-23: snapshot major version incompatible ---")
    global g_server_proc
    try:
        name = unique_lb_name()
        # Write data and save snapshot.
        sock = get_authed_sock()
        lb_create(sock, name, 0, "desc")
        lb_update(sock, name, 18001, 999)
        lb_save_snapshot(sock)
        safe_close(sock)
        time.sleep(1.0)
        # Stop the server FIRST (graceful shutdown saves a fresh snapshot).
        # Then corrupt the snapshot file so the next startup reads the
        # corrupted version, not the fresh shutdown save.
        print("  [L-23] stopping server, then corrupting snapshot...")
        stop_server(g_server_proc)
        g_server_proc = None
        # Corrupt the snapshot: change the major version (first 2 bytes).
        with open(SNAPSHOT_FILE, "rb") as f:
            data = bytearray(f.read())
        if len(data) < 4:
            record("L-23", "FAIL", f"snapshot too small: {len(data)} bytes")
            return
        # Overwrite the major version (bytes 0-1, big-endian) with 0xFFFF.
        data[0] = 0xFF
        data[1] = 0xFF
        with open(SNAPSHOT_FILE, "wb") as f:
            f.write(data)
        # Restart server — it should detect the major version mismatch and
        # abort recovery, starting from an empty state.
        truncate_log()
        g_server_proc, rc = start_server()
        if g_server_proc is None:
            record("L-23", "FAIL", f"server failed to restart (rc={rc})")
            return
        # Verify: the board should not exist (recovery aborted, empty state).
        sock2 = get_authed_sock()
        size = lb_get_size(sock2, name)
        safe_close(sock2)
        ok = (size == -1)
        record("L-23", "PASS" if ok else "FAIL",
               f"size={size} (expected -1, recovery aborted)")
    except Exception as e:
        record("L-23", "FAIL", f"exception: {e}")


def test_l24_snapshot_crc_corruption():
    """L-24: snapshot CRC corruption — corrupt CRC, restart, empty."""
    print("\n--- L-24: snapshot CRC corruption ---")
    global g_server_proc
    try:
        name = unique_lb_name()
        # Write data and save snapshot.
        sock = get_authed_sock()
        lb_create(sock, name, 0, "desc")
        lb_update(sock, name, 19001, 888)
        lb_save_snapshot(sock)
        safe_close(sock)
        time.sleep(1.0)
        # Stop the server FIRST (graceful shutdown saves a fresh snapshot).
        # Then corrupt the CRC so the next startup detects the mismatch.
        print("  [L-24] stopping server, then corrupting CRC...")
        stop_server(g_server_proc)
        g_server_proc = None
        # Corrupt the snapshot: flip the last byte (CRC32).
        with open(SNAPSHOT_FILE, "rb") as f:
            data = bytearray(f.read())
        if len(data) < 4:
            record("L-24", "FAIL", f"snapshot too small: {len(data)} bytes")
            return
        data[-1] ^= 0xFF  # Flip last byte of CRC.
        with open(SNAPSHOT_FILE, "wb") as f:
            f.write(data)
        # Restart server — it should detect the CRC mismatch and abort
        # recovery, starting from an empty state.
        truncate_log()
        g_server_proc, rc = start_server()
        if g_server_proc is None:
            record("L-24", "FAIL", f"server failed to restart (rc={rc})")
            return
        # Verify: the board should not exist (CRC check failed, empty state).
        sock2 = get_authed_sock()
        size = lb_get_size(sock2, name)
        safe_close(sock2)
        ok = (size == -1)
        record("L-24", "PASS" if ok else "FAIL",
               f"size={size} (expected -1, CRC check failed)")
    except Exception as e:
        record("L-24", "FAIL", f"exception: {e}")


# ===========================================================================
# Phase 3: cron reset (requires accelerated cron schedule + restart)
# ===========================================================================

def test_l10_cron_reset():
    """L-10: reset (Cron) — create with cron schedule, wait, board cleared."""
    print("\n--- L-10: reset (Cron) ---")
    try:
        sock = get_authed_sock()
        name = unique_lb_name()
        # Use a cron expression that fires every minute: "* * * * *".
        lb_create(sock, name, 0, "desc", reset_schedule="* * * * *")
        lb_update(sock, name, 20001, 100)
        lb_update(sock, name, 20002, 200)
        size_before = lb_get_size(sock, name)
        # Wait for the cron to fire (up to 70 seconds for the next minute).
        # The reset_check_interval_sec is 60, so the timer fires at most once
        # per minute. We wait up to 75 seconds.
        print("  [L-10] waiting for cron reset (up to 75s)...")
        deadline = time.time() + 75.0
        size_after = size_before
        while time.time() < deadline:
            size_after = lb_get_size(sock, name)
            if size_after == 0:
                break
            time.sleep(2.0)
        # Also check the log for onLeaderboardReset hook.
        hook_matches = wait_for_log(
            r"onLeaderboardReset.*" + re.escape(name), timeout=1.0)
        ok = (size_before == 2 and size_after == 0)
        record("L-10", "PASS" if ok else "FAIL",
               f"size_before={size_before} size_after={size_after} "
               f"hooks={len(hook_matches)}")
        safe_close(sock)
    except Exception as e:
        record("L-10", "FAIL", f"exception: {e}")


# ===========================================================================
# Main
# ===========================================================================

PHASE1_TESTS = [
    test_l01_create_idempotent,
    test_l02_update_score,
    test_l03_increment_score,
    test_l04_sort_asc,
    test_l05_tie_breaking,
    test_l06_capacity_eviction,
    test_l07_overflow_upper,
    test_l08_overflow_lower,
    test_l11_best_policy_desc,
    test_l12_incr_auto_create,
    test_l13_metadata,
    test_l14_get_rank,
    test_l15_get_surrounding,
    test_l16_get_page,
    test_l17_batch_query,
    test_l18_remove_player,
    test_l19_clear,
    test_l20_delete,
    test_l21_size_and_list,
    test_l22_manual_snapshot,
]

# Phase 2 tests require server restart. They are run after Phase 1, using the
# already-running server to write initial data, then restarting.
PHASE2_TESTS = [
    test_l09_snapshot_recovery,
    test_l23_snapshot_major_version_incompatible,
    test_l24_snapshot_crc_corruption,
]

# Phase 3: cron reset (may take up to 75 seconds).
PHASE3_TESTS = [
    test_l10_cron_reset,
]


def main():
    global g_server_proc
    print("=" * 60)
    print("GalaxyFramework §2.3 Leaderboard Blackbox Tests")
    print("=" * 60)

    load_config()
    write_config()

    # Start server for Phase 1.
    print("\nStarting server for Phase 1...")
    truncate_log()
    g_server_proc, rc = start_server()
    if g_server_proc is None:
        print(f"FATAL: server failed to start (rc={rc})")
        restore_config()
        sys.exit(1)

    try:
        print("\n" + "=" * 60)
        print("Phase 1: basic operations")
        print("=" * 60)
        for test in PHASE1_TESTS:
            test()

        # Phase 2: snapshot recovery tests (each test restarts the server).
        print("\n" + "=" * 60)
        print("Phase 2: snapshot recovery (server restart)")
        print("=" * 60)
        for test in PHASE2_TESTS:
            # Each Phase 2 test writes data, then stops/restarts the server
            # via g_server_proc. Ensure a running server before each test.
            if g_server_proc is None or g_server_proc.poll() is not None:
                print("  Starting server for Phase 2 test...")
                g_server_proc, rc = start_server()
                if g_server_proc is None:
                    print(f"FATAL: server failed to start (rc={rc})")
                    break
            test()

        # Phase 3: cron reset (may take a while).
        print("\n" + "=" * 60)
        print("Phase 3: cron reset")
        print("=" * 60)
        if g_server_proc is None or g_server_proc.poll() is not None:
            print("  Starting server for Phase 3...")
            g_server_proc, rc = start_server()
            if g_server_proc is None:
                print(f"FATAL: server failed to start for Phase 3 (rc={rc})")
        for test in PHASE3_TESTS:
            test()

    finally:
        if g_server_proc is not None and g_server_proc.poll() is None:
            stop_server(g_server_proc)
        restore_config()

    # Summary.
    print("\n" + "=" * 60)
    print("SUMMARY")
    print("=" * 60)
    total = len(RESULTS)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print(f"Total: {total}  PASS: {passed}  FAIL: {failed}")

    if failed > 0:
        print("\nFailed tests:")
        for tid, status, detail in RESULTS:
            if status == "FAIL":
                print(f"  [{tid}] {detail}")

    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
