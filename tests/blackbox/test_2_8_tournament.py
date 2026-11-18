#!/usr/bin/env python3
"""
GalaxyFramework §2.8 tournament system blackbox tests (T-01 ~ T-13).

Tests the tournament subsystem (createTournament, joinTournament,
submitTournamentScore, cancelTournament, getTournamentInfo, getTournamentList,
state machine transitions, associated leaderboard) by sending test_plugin RPCs
(0x0F00) that invoke the IGalaxyService tournament APIs.

The tournament SDK APIs have no client-facing message ID routed by the framework
(0x00A0-0x00AB are defined but not dispatched), so all tests go through
test_plugin RPCs. joinTournament / submitTournamentScore are void in the SDK;
rejection error codes (6101-6105) are logged by GalaxyServiceImpl as
"joinTournament err=6xxx" / "submitTournamentScore err=6xxx" and verified via
the server log.

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]

Message IDs:
  0x0002 VersionCheck
  0x0010 Login / 0x0011 Register
  0x0F00 RPC (test_plugin tournament RPCs)

Tournament error codes (§4.6):
  0    Success
  6101 TournamentNotFound
  6102 TournamentNotActive
  6103 TournamentFull
  6104 AttemptLimitReached
  6105 TournamentNotJoined

Tournament states:
  0=SCHEDULED, 1=ACTIVE, 2=ENDED, 3=CANCELED
"""

import glob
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
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_RPC = 0x0F00

# Error codes
ERR_SUCCESS = 0

# Tournament error codes (§4.6)
ERR_TOURNAMENT_NOT_FOUND = 6101
ERR_TOURNAMENT_NOT_ACTIVE = 6102
ERR_TOURNAMENT_FULL = 6103
ERR_ATTEMPT_LIMIT = 6104
ERR_NOT_JOINED = 6105

# Tournament states
STATE_SCHEDULED = 0
STATE_ACTIVE = 1
STATE_ENDED = 2
STATE_CANCELED = 3

# UUID v4 format regex
UUID_RE = re.compile(r'^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$')

# ---------------------------------------------------------------------------
# Unique identifier generators
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]
_tour_counter = [0]


def unique_email(prefix="tour"):
    _email_counter[0] += 1
    return f"{prefix}_{RUN_TS}_{_email_counter[0]}@test.galaxy"


def unique_tour_name(prefix="T"):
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
# RPC helpers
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
    """Send RPC and receive response."""
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            resp = maybe_decompress(flags, resp)
            _, rest = decode_rpc_payload(resp)
            return rest
        # Skip other frames


# ---------------------------------------------------------------------------
# Tournament RPC wrappers
# ---------------------------------------------------------------------------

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


def tour_cancel(sock, tid):
    """Cancel a tournament. Returns 'ok'."""
    resp = do_rpc(sock, "test/tournament_cancel", tid.encode("ascii"))
    return resp.decode("ascii", errors="replace") if resp else ""


def tour_info(sock, tid):
    """Get tournament info. Returns dict or {"tid":""} if not found."""
    resp = do_rpc(sock, "test/tournament_info", tid.encode("ascii"))
    try:
        return json.loads(resp.decode("utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError):
        return {"tid": ""}


def tour_list(sock, status=-1):
    """List tournaments by status. Returns list of dicts."""
    resp = do_rpc(sock, "test/tournament_list", str(status).encode("ascii"))
    try:
        return json.loads(resp.decode("utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError):
        return []


def lb_get_rank(sock, name, player_id):
    """Get player rank on a leaderboard via test/lb_op. Returns int (0=unranked)."""
    payload = f"get_rank|{name}|{player_id}"
    resp = do_rpc(sock, "test/lb_op", payload.encode("ascii"))
    text = resp.decode("ascii", errors="replace") if resp else ""
    try:
        return int(text.strip())
    except ValueError:
        return 0


def lb_get_score(sock, name, player_id):
    """Get player score on a leaderboard via test/lb_op. Returns int or None."""
    payload = f"get_score|{name}|{player_id}"
    resp = do_rpc(sock, "test/lb_op", payload.encode("ascii"))
    text = resp.decode("ascii", errors="replace") if resp else ""
    text = text.strip()
    if text == "none" or not text:
        return None
    try:
        return int(text)
    except ValueError:
        return None


def lb_list(sock):
    """List all leaderboards via test/lb_op. Returns list of names."""
    resp = do_rpc(sock, "test/lb_op", b"list")
    text = resp.decode("ascii", errors="replace") if resp else ""
    text = text.strip()
    return [n for n in text.split(",") if n] if text else []


def lb_get_size(sock, name):
    """Get leaderboard size via test/lb_op. Returns int (-1=not found)."""
    payload = f"get_size|{name}"
    resp = do_rpc(sock, "test/lb_op", payload.encode("ascii"))
    text = resp.decode("ascii", errors="replace") if resp else ""
    try:
        return int(text.strip())
    except ValueError:
        return -1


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


def write_config():
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    # The shipped server.json may be a bare "{}": every field has a
    # default, so create the sections instead of assuming they exist.
    config.setdefault("logic", {})["path"] = "plugins/test_plugin" + PLUGIN_SUFFIX
    config.setdefault("logging", {})["global_level"] = "INFO"
    config.setdefault("logging", {}).setdefault("console", {})["enabled"] = False
    config.setdefault("logging", {}).setdefault("file", {})["flush_interval_sec"] = 1
    config.setdefault("server", {})["shutdown_timeout_sec"] = 600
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
# Tests: T-01 ~ T-13
# ===========================================================================

def test_t01_create_immediate():
    """T-01: create tournament (immediate start).

    createTournament startTime=0 -> non-empty tournamentId (UUID v4),
    status ACTIVE.
    """
    print("\n--- T-01: create tournament (immediate) ---")
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        result = tour_create(sock, unique_tour_name("T01"), start_time=0, duration=60)
        tid = result.get("tid", "")
        status = result.get("status", -1)
        ok = (bool(tid) and UUID_RE.match(tid) is not None and status == STATE_ACTIVE)
        record("T-01", "PASS" if ok else "FAIL",
               f"tid={tid[:8]}... status={status}")
        safe_close(sock)
    except Exception as e:
        record("T-01", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t02_create_scheduled():
    """T-02: create tournament (scheduled start).

    startTime = future time -> status SCHEDULED, then auto-transition to ACTIVE
    after the start time.
    """
    print("\n--- T-02: create tournament (scheduled) ---")
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        future_start = int(time.time()) + 2  # 2 seconds in the future
        result = tour_create(sock, unique_tour_name("T02"), start_time=future_start, duration=60)
        tid = result.get("tid", "")
        status_initial = result.get("status", -1)
        # Wait for auto-transition to ACTIVE (start_timer fires at future_start).
        time.sleep(3.0)
        info = tour_info(sock, tid)
        status_after = info.get("status", -1)
        ok = (bool(tid) and status_initial == STATE_SCHEDULED
              and status_after == STATE_ACTIVE)
        record("T-02", "PASS" if ok else "FAIL",
               f"tid={tid[:8]}... initial={status_initial} after={status_after}")
        safe_close(sock)
    except Exception as e:
        record("T-02", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t03_submit_score():
    """T-03: submit score.

    submitTournamentScore(tid, player, 100) -> associated leaderboard updated,
    getTournamentInfo reflects the tournament (rank queryable via leaderboard).
    """
    print("\n--- T-03: submit score ---")
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        result = tour_create(sock, unique_tour_name("T03"), start_time=0, duration=60)
        tid = result.get("tid", "")
        resp = tour_submit(sock, tid, pid, 100)
        # Verify associated leaderboard has the score.
        lb_name = f"tournament:{tid}"
        score = lb_get_score(sock, lb_name, pid)
        rank = lb_get_rank(sock, lb_name, pid)
        ok = (resp == "ok" and score == 100 and rank > 0)
        record("T-03", "PASS" if ok else "FAIL",
               f"resp={resp!r} tid={tid[:8]}... score={score} rank={rank}")
        safe_close(sock)
    except Exception as e:
        record("T-03", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t04_attempt_limit():
    """T-04: attempt limit.

    maxAttempts=1, submit twice -> second submission rejected with 6104.
    """
    print("\n--- T-04: attempt limit ---")
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        result = tour_create(sock, unique_tour_name("T04"), start_time=0,
                             duration=60, max_attempts=1)
        tid = result.get("tid", "")
        resp1 = tour_submit(sock, tid, pid, 100)
        time.sleep(0.3)
        # Mark log position before second submit to isolate the err log.
        truncate_marker = len(open(LOG_FILE, "r", encoding="utf-8", errors="replace").read())
        resp2 = tour_submit(sock, tid, pid, 200)
        # Wait for the err=6104 log line.
        err_logs = wait_for_log(r"submitTournamentScore err=6104", timeout=3.0)
        # Verify second score was NOT applied (leaderboard still has 100).
        score = lb_get_score(sock, f"tournament:{tid}", pid)
        ok = (resp1 == "ok" and resp2 == "ok" and err_logs and score == 100)
        record("T-04", "PASS" if ok else "FAIL",
               f"resp1={resp1!r} resp2={resp2!r} err_logs={len(err_logs)} score={score}")
        safe_close(sock)
    except Exception as e:
        record("T-04", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t05_join_required_reject():
    """T-05: joinRequired rejection.

    joinRequired=true, submit without joining -> 6105 TournamentNotJoined.
    """
    print("\n--- T-05: joinRequired rejection ---")
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        result = tour_create(sock, unique_tour_name("T05"), start_time=0,
                             duration=60, join_required=1)
        tid = result.get("tid", "")
        resp = tour_submit(sock, tid, pid, 100)
        err_logs = wait_for_log(r"submitTournamentScore err=6105", timeout=3.0)
        # Verify score was NOT applied.
        score = lb_get_score(sock, f"tournament:{tid}", pid)
        ok = (resp == "ok" and err_logs and score is None)
        record("T-05", "PASS" if ok else "FAIL",
               f"resp={resp!r} err_logs={len(err_logs)} score={score}")
        safe_close(sock)
    except Exception as e:
        record("T-05", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t06_join_then_submit():
    """T-06: normal join then submit.

    joinRequired=true, join first then submit -> success, joined set includes
    the player (currentPlayers increments).
    """
    print("\n--- T-06: join then submit ---")
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        result = tour_create(sock, unique_tour_name("T06"), start_time=0,
                             duration=60, join_required=1)
        tid = result.get("tid", "")
        join_resp = tour_join(sock, tid)
        info_before = tour_info(sock, tid)
        submit_resp = tour_submit(sock, tid, pid, 100)
        score = lb_get_score(sock, f"tournament:{tid}", pid)
        ok = (join_resp == "ok" and submit_resp == "ok"
              and info_before.get("currentPlayers", 0) >= 1
              and score == 100)
        record("T-06", "PASS" if ok else "FAIL",
               f"join={join_resp!r} submit={submit_resp!r} "
               f"currentPlayers={info_before.get('currentPlayers', 0)} score={score}")
        safe_close(sock)
    except Exception as e:
        record("T-06", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t07_max_players():
    """T-07: maxPlayers cap.

    maxPlayers=2, third player join -> 6103 TournamentFull.
    """
    print("\n--- T-07: maxPlayers cap ---")
    sock1 = sock2 = sock3 = None
    try:
        sock1, login1 = register_and_login(unique_email("t7a"), "Abc12345")
        sock2, login2 = register_and_login(unique_email("t7b"), "Abc12345")
        sock3, login3 = register_and_login(unique_email("t7c"), "Abc12345")
        result = tour_create(sock1, unique_tour_name("T07"), start_time=0,
                             duration=60, join_required=1, max_players=2)
        tid = result.get("tid", "")
        # Player 1 and 2 join (should succeed).
        tour_join(sock1, tid)
        tour_join(sock2, tid)
        # Player 3 join -> should be rejected with 6103.
        tour_join(sock3, tid)
        err_logs = wait_for_log(r"joinTournament err=6103", timeout=3.0)
        info = tour_info(sock1, tid)
        ok = (err_logs and info.get("currentPlayers", 0) == 2)
        record("T-07", "PASS" if ok else "FAIL",
               f"err_logs={len(err_logs)} currentPlayers={info.get('currentPlayers', 0)}")
        safe_close(sock1)
        safe_close(sock2)
        safe_close(sock3)
    except Exception as e:
        record("T-07", "FAIL", f"exception: {e}")
        safe_close(sock1)
        safe_close(sock2)
        safe_close(sock3)


def test_t08_auto_end():
    """T-08: auto end.

    Wait for duration -> status ENDED, onTournamentEnded triggered.
    """
    print("\n--- T-08: auto end ---")
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        result = tour_create(sock, unique_tour_name("T08"), start_time=0, duration=2)
        tid = result.get("tid", "")
        # Wait for end_timer to fire (duration=2s + buffer).
        time.sleep(3.5)
        info = tour_info(sock, tid)
        # Verify onTournamentEnded hook fired for this tournament.
        ended_logs = wait_for_log(
            rf'onTournamentEnded.*{re.escape(tid)}|{re.escape(tid)}.*onTournamentEnded',
            timeout=2.0)
        # Fallback: check for the tournament -> ENDED log line.
        if not ended_logs:
            ended_logs = grep_log(rf'tournament {re.escape(tid)} -> ENDED')
        ok = (info.get("status", -1) == STATE_ENDED and bool(ended_logs))
        record("T-08", "PASS" if ok else "FAIL",
               f"tid={tid[:8]}... status={info.get('status', -1)} "
               f"ended_logs={len(ended_logs)}")
        safe_close(sock)
    except Exception as e:
        record("T-08", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t09_cancel():
    """T-09: cancel tournament.

    cancelTournament(tid) -> status CANCELED, onTournamentEnded NOT triggered.
    """
    print("\n--- T-09: cancel tournament ---")
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        # Long duration to ensure end_timer hasn't fired before cancel.
        result = tour_create(sock, unique_tour_name("T09"), start_time=0, duration=60)
        tid = result.get("tid", "")
        # Record log length before cancel to check no onTournamentEnded after.
        log_before = len(open(LOG_FILE, "r", encoding="utf-8", errors="replace").read())
        resp = tour_cancel(sock, tid)
        time.sleep(1.0)
        info = tour_info(sock, tid)
        # Check no onTournamentEnded for this tid after cancel.
        log_after = open(LOG_FILE, "r", encoding="utf-8", errors="replace").read()
        ended_after = bool(re.search(
            rf'onTournamentEnded.*{re.escape(tid)}|{re.escape(tid)}.*onTournamentEnded',
            log_after[log_before:]))
        canceled_log = bool(re.search(
            rf'tournament {re.escape(tid)} canceled', log_after))
        ok = (resp == "ok" and info.get("status", -1) == STATE_CANCELED
              and not ended_after and canceled_log)
        record("T-09", "PASS" if ok else "FAIL",
               f"resp={resp!r} status={info.get('status', -1)} "
               f"ended_after={ended_after} canceled_log={canceled_log}")
        safe_close(sock)
    except Exception as e:
        record("T-09", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t10_list_by_status():
    """T-10: list by status filter.

    Create ACTIVE / ENDED / CANCELED each, query by status -> correct filter.
    """
    print("\n--- T-10: list by status ---")
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        # ACTIVE
        r_active = tour_create(sock, unique_tour_name("T10a"), start_time=0, duration=60)
        tid_active = r_active.get("tid", "")
        # ENDED (duration=1s, wait for end)
        r_end = tour_create(sock, unique_tour_name("T10e"), start_time=0, duration=1)
        tid_end = r_end.get("tid", "")
        time.sleep(2.5)
        # CANCELED
        r_cancel = tour_create(sock, unique_tour_name("T10c"), start_time=0, duration=60)
        tid_cancel = r_cancel.get("tid", "")
        tour_cancel(sock, tid_cancel)
        time.sleep(0.5)
        # Query by each status.
        list_active = tour_list(sock, STATE_ACTIVE)
        list_ended = tour_list(sock, STATE_ENDED)
        list_canceled = tour_list(sock, STATE_CANCELED)
        tids_active = {t.get("tid", "") for t in list_active}
        tids_ended = {t.get("tid", "") for t in list_ended}
        tids_canceled = {t.get("tid", "") for t in list_canceled}
        ok = (tid_active in tids_active and tid_active not in tids_ended
              and tid_active not in tids_canceled
              and tid_end in tids_ended and tid_end not in tids_active
              and tid_cancel in tids_canceled and tid_cancel not in tids_active)
        record("T-10", "PASS" if ok else "FAIL",
               f"active_in={tid_active in tids_active} "
               f"ended_in={tid_end in tids_ended} "
               f"canceled_in={tid_cancel in tids_canceled}")
        safe_close(sock)
    except Exception as e:
        record("T-10", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t11_periodic_reset():
    """T-11: periodic reset.

    resetSchedule='* * * * *' (every minute), submit a score, wait for the next
    minute boundary -> associated leaderboard cleared.
    """
    print("\n--- T-11: periodic reset ---")
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        result = tour_create(sock, unique_tour_name("T11"), start_time=0,
                             duration=600, reset_schedule="* * * * *")
        tid = result.get("tid", "")
        lb_name = f"tournament:{tid}"
        # Submit a score.
        tour_submit(sock, tid, pid, 100)
        score_before = lb_get_score(sock, lb_name, pid)
        # Wait for the cron reset to fire. Cron fires at the next whole-minute
        # boundary; compute the wait and add a 2s buffer.
        now = time.time()
        next_minute = (int(now) // 60 + 1) * 60
        wait_sec = max(1.0, next_minute - now + 2.0)
        # Cap the wait at 65s (should be at most ~62s).
        wait_sec = min(wait_sec, 65.0)
        time.sleep(wait_sec)
        # Check reset log fired for this tournament.
        reset_logs = grep_log(rf'tournament {re.escape(tid)} leaderboard reset fired')
        score_after = lb_get_score(sock, lb_name, pid)
        ok = (score_before == 100 and reset_logs
              and (score_after is None or score_after == 0))
        record("T-11", "PASS" if ok else "FAIL",
               f"score_before={score_before} score_after={score_after} "
               f"reset_logs={len(reset_logs)} wait={wait_sec:.1f}s")
        safe_close(sock)
    except Exception as e:
        record("T-11", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t12_associated_leaderboard():
    """T-12: associated leaderboard naming.

    Create a tournament -> leaderboard list contains 'tournament:<tournamentId>'.
    """
    print("\n--- T-12: associated leaderboard naming ---")
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        result = tour_create(sock, unique_tour_name("T12"), start_time=0, duration=60)
        tid = result.get("tid", "")
        expected_name = f"tournament:{tid}"
        names = lb_list(sock)
        ok = (bool(tid) and expected_name in names)
        record("T-12", "PASS" if ok else "FAIL",
               f"tid={tid[:8]}... expected={expected_name} found={expected_name in names}")
        safe_close(sock)
    except Exception as e:
        record("T-12", "FAIL", f"exception: {e}")
        safe_close(sock)


def test_t13_non_active_submit():
    """T-13: submit in non-ACTIVE state.

    Submit in SCHEDULED / ENDED / CANCELED -> 6102 TournamentNotActive.
    """
    print("\n--- T-13: non-ACTIVE submit ---")
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        results = {}

        # SCHEDULED: startTime in the future.
        r_sched = tour_create(sock, unique_tour_name("T13s"),
                              start_time=int(time.time()) + 300, duration=60)
        tid_sched = r_sched.get("tid", "")
        truncate_log()
        tour_submit(sock, tid_sched, pid, 100)
        err_sched = bool(wait_for_log(r"submitTournamentScore err=6102", timeout=3.0))
        results["SCHEDULED"] = err_sched

        # ENDED: duration=1s, wait for end.
        r_end = tour_create(sock, unique_tour_name("T13e"), start_time=0, duration=1)
        tid_end = r_end.get("tid", "")
        time.sleep(2.5)
        truncate_log()
        tour_submit(sock, tid_end, pid, 100)
        err_end = bool(wait_for_log(r"submitTournamentScore err=6102", timeout=3.0))
        results["ENDED"] = err_end

        # CANCELED: create then cancel.
        r_cancel = tour_create(sock, unique_tour_name("T13c"), start_time=0, duration=60)
        tid_cancel = r_cancel.get("tid", "")
        tour_cancel(sock, tid_cancel)
        time.sleep(0.3)
        truncate_log()
        tour_submit(sock, tid_cancel, pid, 100)
        err_cancel = bool(wait_for_log(r"submitTournamentScore err=6102", timeout=3.0))
        results["CANCELED"] = err_cancel

        ok = all(results.values())
        record("T-13", "PASS" if ok else "FAIL",
               f"SCHEDULED={results['SCHEDULED']} ENDED={results['ENDED']} "
               f"CANCELED={results['CANCELED']}")
        safe_close(sock)
    except Exception as e:
        record("T-13", "FAIL", f"exception: {e}")
        safe_close(sock)


# ===========================================================================
# Main
# ===========================================================================

# Order: fast tests first, slow (timer/cron) tests last.
ALL_TESTS = [
    test_t01_create_immediate,
    test_t12_associated_leaderboard,
    test_t03_submit_score,
    test_t04_attempt_limit,
    test_t05_join_required_reject,
    test_t06_join_then_submit,
    test_t07_max_players,
    test_t09_cancel,
    test_t02_create_scheduled,
    test_t08_auto_end,
    test_t10_list_by_status,
    test_t13_non_active_submit,
    test_t11_periodic_reset,
]


def run_tests():
    print(f"\n{'=' * 60}\n§2.8 tournament system\n{'=' * 60}")
    for t in ALL_TESTS:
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


G_PROC = None

if __name__ == "__main__":
    main()
