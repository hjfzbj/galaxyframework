#!/usr/bin/env python3
"""
GalaxyFramework §2.6 ops management blackbox tests (O-01 ~ O-14).

Tests the console command subsystem (stats, ban, unban, reload, shutdown,
pause/resume_match, list_players, list_rooms, kick, mem_stats, input length
limit, shutdown-time guard) by writing commands to the server process stdin
and reading the printf output from stdout.

Console commands output via std::printf (server_bootstrap.cpp
handle_console_command). The server uses setvbuf(stdout, NULL, _IOLBF, 0)
in main() for line buffering (stdbuf -oL is incompatible with ASAN).
logging.console.enabled=false so stdout carries only the printf output
(no logger console sink interference).

Protocol frame (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]

Message IDs (§2.1 / §2.2 / §2.5 dependencies):
  0x0010 Login / 0x0011 Register
  0x0020 CreateRoom (room creation for O-07/O-11)
  0x0060 MatchEnqueue (O-08 pause/resume)
  0x0F00 RPC (test/match for O-08 match mode control)

Error codes (§2.1 / protocol_constants.hpp):
  1006 AccountBanned
"""

import glob
import gzip
import json
import os
import re
import socket
import sqlite3
import ssl
import ctypes
import queue
import struct
import subprocess
import sys
import threading
import time
from ctypes import wintypes as wt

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
SNAPSHOT_PATH = os.path.join(SERVER_DIR, "data", "leaderboard_snapshot.dat")
ORIGINAL_CONFIG = None

# Message IDs
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGOUT = 0x0004
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_CREATE_ROOM = 0x0020
MSG_MATCH_ENQUEUE = 0x0060
MSG_RPC = 0x0F00

# Error codes (§2.1 / protocol_constants.hpp: AccountBanned=1006)
ERR_SUCCESS = 0
ERR_ACCOUNT_BANNED = 1006

# ---------------------------------------------------------------------------
# Unique identifier generators
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]


def unique_email(prefix="ops"):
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
# Room + match senders (dependencies for O-07/O-08/O-11)
# ---------------------------------------------------------------------------

def send_create_room(sock, category="test", max_players=4, auto_start=False):
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players))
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


def send_match_enqueue(sock, required_players, match_criteria=""):
    payload = (encode_int32_field(1, required_players) +
               encode_string_field(2, match_criteria))
    sock.sendall(encode_frame(MSG_MATCH_ENQUEUE, payload))
    deadline = time.time() + 10.0
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_MATCH_ENQUEUE + 1:  # 0x0061
            resp = maybe_decompress(flags, resp)
            fields = parse_protobuf(resp)
            return proto_get_int(fields, 1)
        # Skip pushes


# ---------------------------------------------------------------------------
# RPC helpers (test_plugin)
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


def rpc_match_mode(sock, mode):
    return rpc_text(sock, "test/match", f"mode {mode}")


# ---------------------------------------------------------------------------
# Console I/O (§2.6: stdin write + stdout read)
# ---------------------------------------------------------------------------

def _win_console_write(text):
    """Inject keyboard events into this console's input buffer.

    Windows: the server's console thread polls the KEYBOARD with
    _kbhit()/_getch() (platform.cpp read_console_line_nonblocking), so a
    pipe on stdin is useless -- bytes written to a pipe are never seen.
    The child inherits this console, so WriteConsoleInputW on our own
    stdin handle makes the events visible to the child's _kbhit().

    Returns True on success, False if stdin is not a real console
    (redirected from a file / running under an IDE), in which case the
    caller must fall back to manual verification.
    """
    import ctypes
    from ctypes import wintypes

    class KEY_EVENT_RECORD(ctypes.Structure):
        _fields_ = [("bKeyDown", ctypes.c_int32),       # BOOL is 4 bytes
                    ("wRepeatCount", ctypes.c_uint16),
                    ("wVirtualKeyCode", ctypes.c_uint16),
                    ("wVirtualScanCode", ctypes.c_uint16),
                    ("uChar", ctypes.c_uint16),         # WCHAR UnicodeChar
                    ("dwControlKeyState", ctypes.c_uint32)]

    class _Event(ctypes.Union):
        _fields_ = [("KeyEvent", KEY_EVENT_RECORD)]

    class INPUT_RECORD(ctypes.Structure):
        _fields_ = [("EventType", ctypes.c_uint16), ("Event", _Event)]

    KEY_EVENT = 0x0001
    STD_INPUT_HANDLE = -10
    k32 = ctypes.windll.kernel32
    # Declare signatures explicitly: without restype the handle is returned
    # as a 32-bit int and values above 2**31 get truncated, which would make
    # a perfectly valid console handle look like INVALID_HANDLE_VALUE.
    k32.GetStdHandle.argtypes = [ctypes.c_uint32]
    k32.GetStdHandle.restype = ctypes.c_void_p
    k32.WriteConsoleInputW.argtypes = [ctypes.c_void_p, ctypes.POINTER(INPUT_RECORD),
                                       ctypes.c_uint32, ctypes.POINTER(wintypes.DWORD)]
    k32.WriteConsoleInputW.restype = ctypes.c_int32
    h_in = k32.GetStdHandle(STD_INPUT_HANDLE)
    # NULL or INVALID_HANDLE_VALUE (-1) -> no console attached.
    if not h_in or h_in == ctypes.c_void_p(-1).value:
        return False

    recs = []
    for ch in text:
        for down in (1, 0):          # keydown then keyup
            r = INPUT_RECORD()
            r.EventType = KEY_EVENT
            r.Event.KeyEvent.bKeyDown = down
            r.Event.KeyEvent.wRepeatCount = 1
            r.Event.KeyEvent.wVirtualKeyCode = 0
            r.Event.KeyEvent.wVirtualScanCode = 0
            r.Event.KeyEvent.uChar = ord(ch)
            r.Event.KeyEvent.dwControlKeyState = 0
            recs.append(r)
    arr = (INPUT_RECORD * len(recs))(*recs)
    written = wintypes.DWORD(0)
    ok = k32.WriteConsoleInputW(h_in, arr, len(recs), ctypes.byref(written))
    return bool(ok) and int(written.value) == len(recs)


def send_console(proc, cmd):
    """Write a console command line to the server.

    POSIX: the console thread reads the stdin pipe.
    Windows: stdin is a pipe the server never reads, so inject real
    keyboard events into the shared console instead.
    """
    if isinstance(proc, ConPtyProc):
        # The pseudo console turns these bytes into real key events, so the
        # server's _kbhit()/_getch() see them. Terminate with CR only: the
        # console handler ends the line on '\r' and would keep a trailing
        # '\n' as the first character of the NEXT command.
        proc.console_write(cmd + "\r")
        return
    if os.name == "nt":
        if not _win_console_write(cmd + "\r"):   # CR terminates the line
            raise RuntimeError(
                "cannot inject console input: stdin is not a console "
                "(run this script from cmd/PowerShell, not redirected)")
        return
    proc.stdin.write((cmd + "\n").encode())
    proc.stdin.flush()


_ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[a-zA-Z]|\x1b[()][A-Z0-9]|\x1b[=>]")


def _clean_ansi(text):
    """Strip VT/ANSI sequences that a pseudo console may wrap output in.

    Through ConPTY the child's stdout is a terminal, so the host formats
    the screen buffer as VT sequences. Plain printf output arrives as-is,
    but any cursor/color escape would break the substring checks below.
    """
    return _ANSI_RE.sub("", text)


def _stdout_pump(proc, q):
    """Background thread: push every stdout line into `q` as it arrives.

    Reading in a thread (instead of select()) works on Windows, where
    select.select only accepts sockets -- passing a pipe fd raises
    OSError [WinError 10038] "an operation was attempted on something
    that is not a socket".
    """
    try:
        for raw in iter(proc.stdout.readline, b""):
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            q.put(_clean_ansi(line))
    except Exception:
        pass
    finally:
        try:
            q.put(None)          # EOF marker
        except Exception:
            pass


def read_console_output(proc, timeout=2.0):
    """Drain whatever stdout lines arrived within `timeout`.

    Keeps reading until the output goes quiet for QUIET_SEC, so multi-line
    command output (stats, list_players) is captured as a whole.
    """
    q = G_STDOUT_QUEUE
    if q is None:
        return []
    QUIET_SEC = 0.4
    lines = []
    deadline = time.time() + timeout
    quiet_until = time.time() + QUIET_SEC
    while True:
        now = time.time()
        if now >= deadline and now >= quiet_until:
            break
        try:
            item = q.get(timeout=0.1)
        except Exception:
            continue
        if item is None:         # process exited
            break
        lines.append(item)
        quiet_until = time.time() + QUIET_SEC
    return lines


def send_and_read(proc, cmd, wait=0.4, read_timeout=1.5):
    """Send a console command and read its stdout output.

    wait: time to let the console thread poll stdin (100ms interval) and
          process the command before we start reading.
    read_timeout: how long to keep reading stdout for trailing lines.
    """
    send_console(proc, cmd)
    time.sleep(wait)
    return read_console_output(proc, timeout=read_timeout)


# ---------------------------------------------------------------------------
# Log / SQLite utilities
# ---------------------------------------------------------------------------

def grep_log(pattern):
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        return re.findall(pattern, text)
    except FileNotFoundError:
        return []


def grep_log_since(pattern, since_lines=0):
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
    except FileNotFoundError:
        return [], 0
    relevant = lines[since_lines:]
    text = "".join(relevant)
    return re.findall(pattern, text), len(lines)


def log_line_count():
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            return sum(1 for _ in f)
    except FileNotFoundError:
        return 0


def query_banned_until(pid):
    """Query the banned_until column for a player from SQLite."""
    try:
        conn = sqlite3.connect(DB_PATH)
        cursor = conn.execute(
            "SELECT banned_until FROM accounts WHERE id = "
            "(SELECT account_id FROM players WHERE id = ?)", (pid,))
        row = cursor.fetchone()
        conn.close()
        return row[0] if row else None
    except sqlite3.Error:
        return None


# ---------------------------------------------------------------------------
# Utilities
# ---------------------------------------------------------------------------

def safe_close(sock):
    if sock is not None:
        try:
            sock.close()
        except Exception:
            pass


def is_disconnected(sock, drain_timeout=1.5):
    """Check if a socket has been disconnected by the server.

    Drains any notification frames the server may send before closing (e.g.
    a 'kicked' notification), then checks for EOF. Returns True if the
    connection is closed, False if it is still alive.

    socket.timeout is a subclass of OSError in Python 3.10+, so we catch
    it separately to distinguish 'no more data' (still alive) from a real
    connection error (disconnected).
    """
    sock.settimeout(0.5)
    try:
        while True:
            data = sock.recv(4096)
            if not data:
                return True  # EOF — connection closed by server
            # Data received (likely a notification frame) — keep draining
    except socket.timeout:
        return False  # no more data, but connection still open
    except (ConnectionError, ssl.SSLError, OSError):
        return True  # connection error — disconnected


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
    # INFO level (O-05 will switch to DEBUG via reload). Console sink OFF so
    # stdout carries only the printf output from handle_console_command.
    config.setdefault("logging", {})["global_level"] = "INFO"
    config.setdefault("logging", {}).setdefault("console", {})["enabled"] = False
    config.setdefault("logging", {}).setdefault("file", {})["flush_interval_sec"] = 1
    config.setdefault("server", {})["shutdown_timeout_sec"] = 30
    # Match config: 1s tick (O-08 fast match), 30s timeout (no expiry during
    # the pause test).
    config.setdefault("matchmaker", {})["interval_sec"] = 1
    config.setdefault("matchmaker", {})["timeout_sec"] = 30
    config.setdefault("matchmaker", {})["default_required_players"] = 2
    config.setdefault("matchmaker", {})["criteria_expand_interval_sec"] = 10
    config.setdefault("chat", {})["max_dm_channels_per_player"] = 100
    config.setdefault("chat", {})["cleanup_interval_sec"] = 3600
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

    A fixed sleep after startup races plugin load / DB open / TLS init; when
    it loses, the first test gets WinError 10061 (connection refused) --
    an environment race, not a framework defect.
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
    print("[WARN] port %d not accepting connections after %ss (%s)"
          % (port, timeout, last_err))
    return False


def port_in_use(port, host=HOST):
    try:
        with socket.create_connection((host, port), timeout=0.5):
            return True
    except OSError:
        return False


def start_server():
    """Start the server with stdin/stdout pipes for console I/O.

    The server binary uses setvbuf(stdout, NULL, _IOLBF, 0) in main() for
    line-buffered stdout (pipes default to full buffering; stdbuf -oL is
    incompatible with ASAN). logging.console.enabled is false in the test
    config, so stdout carries only the printf output from
    handle_console_command — no logger console sink interference.
    """
    if port_in_use(TCP_PORT):
        print("[WARN] port %d already in use before we started -- another "
              "galaxy_server may still be running (e.g. left over from a "
              "failed ConPTY startup). Close it, otherwise the tests will "
              "talk to the wrong process." % TCP_PORT)
    if os.name == "nt":
        # Preferred on Windows: pseudo console (unbuffered stdout we can
        # still read). Fall back to an inherited real console + keyboard
        # injection when ConPTY is unavailable.
        proc = start_conpty(SERVER_BIN, SERVER_DIR)
        if proc is None:
            print("[INFO] ConPTY 不可用，回退到继承控制台: %s"
                  % ("; ".join(_CONPTY_ERROR) or "未知原因"))
    else:
        proc = None
    if proc is None:
        proc = subprocess.Popen(
            [SERVER_BIN],
            cwd=SERVER_DIR,
            **_start_kwargs(),
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
        )
    # Start draining stdout BEFORE waiting, so early output is not lost.
    global G_STDOUT_QUEUE
    G_STDOUT_QUEUE = queue.Queue()
    threading.Thread(target=_stdout_pump, args=(proc, G_STDOUT_QUEUE),
                     daemon=True).start()
    time.sleep(1.0)
    if proc.poll() is not None:
        print(f"[FATAL] server exited immediately with code {proc.returncode}")
        return None, proc.returncode
    # Don't hand the process back until it is really listening.
    wait_for_port(TCP_PORT)
    return proc, 0


# ---------------------------------------------------------------------------
# Windows pseudo-console (ConPTY)
# ---------------------------------------------------------------------------
# The server calls setvbuf(stdout, NULL, _IOLBF, 0) in main(). On MSVCRT
# _IOLBF degrades to _IOFBF for pipes and files, so with stdout=PIPE nothing
# is written until the 4KB buffer fills or the process exits -- which is why
# every console command appeared to produce no output on Windows (the same
# code works on Linux, where _IOLBF really is line buffering).
#
# A pseudo console makes the child's stdout a character device, so stdio
# behaves exactly as on a real console (unbuffered) while we still read it
# through a pipe. It also gives the child a genuine console input buffer, so
# _kbhit()/_getch() in platform.cpp see what we write.
#
# Requires Windows 10 1809+; if unavailable we fall back to the inherited-
# console + WriteConsoleInputW path below.

_CONPTY_ERROR = []
_PROC_THREAD_ATTRIBUTE_PSEUDO_CONSOLE = 0x00020016
_EXTENDED_STARTUPINFO_PRESENT = 0x00080000
_WAIT_OBJECT_0 = 0x00000000
_INFINITE = 0xFFFFFFFF


class _COORD(ctypes.Structure):
    _fields_ = [("X", ctypes.c_short), ("Y", ctypes.c_short)]


class _STARTUPINFOW(ctypes.Structure):
    _fields_ = [
        ("cb", wt.DWORD),
        ("lpReserved", wt.LPWSTR),
        ("lpDesktop", wt.LPWSTR),
        ("lpTitle", wt.LPWSTR),
        ("dwX", wt.DWORD), ("dwY", wt.DWORD),
        ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD),
        ("dwXCountChars", wt.DWORD), ("dwYCountChars", wt.DWORD),
        ("dwFillAttribute", wt.DWORD), ("dwFlags", wt.DWORD),
        ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD),
        ("lpReserved2", ctypes.POINTER(ctypes.c_byte)),
        ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE),
        ("hStdError", wt.HANDLE),
    ]


class _STARTUPINFOEXW(ctypes.Structure):
    _fields_ = [("StartupInfo", _STARTUPINFOW),
                ("lpAttributeList", ctypes.c_void_p)]


class _PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE),
                ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]


class ConPtyProc(object):
    """Popen-like wrapper: child attached to a pseudo console.

    Exposes the subset Popen attributes this script uses: pid, returncode,
    poll(), wait(), kill(), stdin, stdout.
    """

    def __init__(self):
        self.pid = 0
        self.returncode = None
        self.stdin = None
        self.stdout = None
        self._k = None
        self._hpc = wt.HANDLE()
        self._h_proc = wt.HANDLE()
        self._h_thread = wt.HANDLE()
        self._h_in_w = wt.HANDLE()
        self._h_out_r = wt.HANDLE()
        self._attr_buf = None
        self._handles = []

    def _close(self):
        k = self._k
        if k is None:
            return
        if self._attr_buf is not None:
            try:
                k.DeleteProcThreadAttributeList(self._attr_buf)
            except Exception:
                pass
        if self._hpc:
            try:
                k.ClosePseudoConsole(self._hpc)   # also lets the child exit
            except Exception:
                pass
            self._hpc = wt.HANDLE()
        for h in self._handles:
            try:
                k.CloseHandle(h)
            except Exception:
                pass
        self._handles = []
        if self._h_proc:
            try:
                k.CloseHandle(self._h_proc)
            except Exception:
                pass
            self._h_proc = wt.HANDLE()

    def poll(self):
        if self.returncode is not None:
            return self.returncode
        res = self._k.WaitForSingleObject(self._h_proc, 0)
        if res != _WAIT_OBJECT_0:
            return None
        code = wt.DWORD()
        self._k.GetExitCodeProcess(self._h_proc, ctypes.byref(code))
        self.returncode = int(code.value)
        return self.returncode

    def wait(self, timeout=None):
        ms = _INFINITE if timeout is None else int(timeout * 1000)
        res = self._k.WaitForSingleObject(self._h_proc, ms)
        if res != _WAIT_OBJECT_0:
            raise OSError("wait timed out")
        code = wt.DWORD()
        self._k.GetExitCodeProcess(self._h_proc, ctypes.byref(code))
        self.returncode = int(code.value)
        return self.returncode

    def kill(self):
        try:
            self._k.TerminateProcess(self._h_proc, 1)
        except Exception:
            pass

    terminate = kill

    def console_write(self, text):
        if self.stdin is None:
            return False
        try:
            self.stdin.write(text.encode())
            self.stdin.flush()
            return True
        except Exception:
            return False


def start_conpty(exe, cwd):
    """Start `exe` attached to a fresh pseudo console.

    Returns a ConPtyProc, or None if ConPTY is unavailable/fails (caller
    should fall back).
    """
    del _CONPTY_ERROR[:]
    obj = None
    try:
        import msvcrt
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        if not hasattr(k, "CreatePseudoConsole"):
            _CONPTY_ERROR.append("kernel32 无 CreatePseudoConsole（需 Windows 10 1809+）")
            return None

        k.CreatePipe.argtypes = [ctypes.POINTER(wt.HANDLE),
                                 ctypes.POINTER(wt.HANDLE),
                                 ctypes.c_void_p, wt.DWORD]
        k.CreatePipe.restype = wt.BOOL
        k.CreatePseudoConsole.argtypes = [_COORD, wt.HANDLE, wt.HANDLE,
                                          wt.DWORD, ctypes.POINTER(wt.HANDLE)]
        k.CreatePseudoConsole.restype = ctypes.c_long
        k.ClosePseudoConsole.argtypes = [wt.HANDLE]
        k.ClosePseudoConsole.restype = None
        k.InitializeProcThreadAttributeList.argtypes = [
            ctypes.c_void_p, wt.DWORD, wt.DWORD, ctypes.POINTER(ctypes.c_size_t)]
        k.InitializeProcThreadAttributeList.restype = wt.BOOL
        # 7 parameters -- lpPreviousValue (arg 6) is easy to miss:
        #   (list, flags, attribute, value, size, previous, retSize)
        k.UpdateProcThreadAttribute.argtypes = [
            ctypes.c_void_p, wt.DWORD, ctypes.c_void_p, ctypes.c_void_p,
            ctypes.c_size_t, ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t)]
        k.UpdateProcThreadAttribute.restype = wt.BOOL
        k.GetLastError.argtypes = []
        k.GetLastError.restype = wt.DWORD
        k.DeleteProcThreadAttributeList.argtypes = [ctypes.c_void_p]
        k.CreateProcessW.argtypes = [
            wt.LPCWSTR, wt.LPWSTR, ctypes.c_void_p, ctypes.c_void_p, wt.BOOL,
            wt.DWORD, ctypes.c_void_p, wt.LPCWSTR,
            ctypes.POINTER(_STARTUPINFOEXW), ctypes.POINTER(_PROCESS_INFORMATION)]
        k.CreateProcessW.restype = wt.BOOL
        k.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
        k.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
        k.TerminateProcess.argtypes = [wt.HANDLE, ctypes.c_uint]
        k.CloseHandle.argtypes = [wt.HANDLE]

        obj = ConPtyProc()
        obj._k = k

        h_in_r = wt.HANDLE()
        h_in_w = wt.HANDLE()
        h_out_r = wt.HANDLE()
        h_out_w = wt.HANDLE()
        if not k.CreatePipe(ctypes.byref(h_in_r), ctypes.byref(h_in_w), None, 0):
            _CONPTY_ERROR.append("CreatePipe(in) 失败: %s" % k.GetLastError())
            return None
        if not k.CreatePipe(ctypes.byref(h_out_r), ctypes.byref(h_out_w), None, 0):
            _CONPTY_ERROR.append("CreatePipe(out) 失败: %s" % k.GetLastError())
            return None

        size = _COORD(120, 80)
        hr = k.CreatePseudoConsole(size, h_in_r, h_out_w, 0,
                                   ctypes.byref(obj._hpc))
        if hr != 0:
            _CONPTY_ERROR.append("CreatePseudoConsole 失败: hr=0x%08X" % (hr & 0xFFFFFFFF))
            return None
        # The console owns these ends now.
        k.CloseHandle(h_in_r)
        k.CloseHandle(h_out_w)

        attr_size = ctypes.c_size_t(0)
        k.InitializeProcThreadAttributeList(None, 1, 0, ctypes.byref(attr_size))
        if attr_size.value == 0:
            _CONPTY_ERROR.append("InitializeProcThreadAttributeList 探测大小失败")
            obj._close()
            return None
        buf = ctypes.create_string_buffer(attr_size.value)
        if not k.InitializeProcThreadAttributeList(buf, 1, 0,
                                                   ctypes.byref(attr_size)):
            _CONPTY_ERROR.append("InitializeProcThreadAttributeList 失败: %s" % k.GetLastError())
            obj._close()
            return None
        obj._attr_buf = buf
        hpc_ref = ctypes.byref(obj._hpc)
        if not k.UpdateProcThreadAttribute(
                buf, 0,
                ctypes.c_void_p(_PROC_THREAD_ATTRIBUTE_PSEUDO_CONSOLE),
                ctypes.cast(hpc_ref, ctypes.c_void_p),
                ctypes.sizeof(wt.HANDLE), None, None):
            _CONPTY_ERROR.append("UpdateProcThreadAttribute 失败: %s" % k.GetLastError())
            obj._close()
            return None

        si = _STARTUPINFOEXW()
        si.StartupInfo.cb = ctypes.sizeof(_STARTUPINFOEXW)
        si.lpAttributeList = ctypes.cast(buf, ctypes.c_void_p)
        pi = _PROCESS_INFORMATION()
        # lpCommandLine must be writable memory, not a literal.
        cmdline = ctypes.create_unicode_buffer('"%s"' % exe)
        ok = k.CreateProcessW(None, cmdline, None, None, False,
                              _EXTENDED_STARTUPINFO_PRESENT, None,
                              str(cwd),     # lpCurrentDirectory
                              ctypes.byref(si), ctypes.byref(pi))
        if not ok:
            _CONPTY_ERROR.append("CreateProcessW 失败: %s" % k.GetLastError())
            obj._close()
            return None

        obj._h_proc = pi.hProcess
        obj._h_thread = pi.hThread
        obj._h_in_w = h_in_w
        obj._h_out_r = h_out_r
        obj._handles = [h_in_w, h_out_r, pi.hThread]
        obj.pid = int(pi.dwProcessId)

        # msvcrt.open_osfhandle() takes a plain int -- passing the HANDLE
        # (a c_void_p) raises TypeError("an integer is required"). This was
        # the bug that made ConPTY look unavailable: CreateProcessW had
        # already succeeded, so the child was left running (and holding
        # port 7777) while we silently fell back.
        # stdin raw: bytes must reach the console immediately.
        obj.stdin = os.fdopen(
            msvcrt.open_osfhandle(int(h_in_w.value), 0), "wb", 0)
        # stdout buffered: BufferedReader.readline() is far more efficient
        # than RawIOBase.readline() (which reads a byte at a time).
        obj.stdout = os.fdopen(
            msvcrt.open_osfhandle(int(h_out_r.value), 0), "rb")
        return obj
    except Exception as exc:
        _CONPTY_ERROR.append("异常: %r" % (exc,))
        if obj is not None:
            # The child may already be running (CreateProcessW succeeded
            # before the failure). Kill it and release everything, or it
            # lingers holding port 7777 and breaks the fallback startup.
            try:
                obj.kill()
            except Exception:
                pass
            obj._close()
        return None


def _start_kwargs():
    """Extra Popen kwargs for the host platform.

    Windows: the server's console thread polls the KEYBOARD via _kbhit()
    (platform.cpp read_console_line_nonblocking). _kbhit() resolves
    STD_INPUT_HANDLE, so stdin MUST be left inherited (the real console):
    pointing it at a pipe makes the console thread see nothing, and
    DEVNULL replaces the console handle with NUL so _kbhit() is permanently
    0 -- either way every command is silently ignored. We therefore pass no
    stdin kwarg and let the child inherit this console; commands are then
    injected with WriteConsoleInputW (see _win_console_write).
    CREATE_NEW_PROCESS_GROUP lets CTRL_BREAK_EVENT be addressed to the
    child alone for the graceful stop.
    POSIX: the console thread reads the stdin pipe, so the `shutdown`
    command works and gives the cleanest graceful stop.
    """
    if os.name == "nt":
        return {"creationflags": getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)}
    return {"stdin": subprocess.PIPE}


def stop_server(proc):
    """Stop the server gracefully so the shutdown sequence (player saves,
    leaderboard snapshot) actually runs. A hard kill would skip it."""
    if proc is None:
        return
    try:
        if isinstance(proc, ConPtyProc):
            # Ask it to shut itself down: the shutdown command runs the full
            # graceful sequence (player saves + leaderboard snapshot).
            try:
                proc.console_write("shutdown\r")
                proc.wait(timeout=20.0)
                time.sleep(0.3)
                return
            except Exception:
                pass
        elif os.name == "nt":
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
            import traceback
            traceback.print_exc()
            # record with test_id extracted from function name if not already
            tid = getattr(t, "__name__", "unknown").upper().replace("TEST_", "")
            record(tid, "FAIL", f"unhandled exception: {e}")


# ---------------------------------------------------------------------------
# Global server handle (set by main, used by test functions)
# ---------------------------------------------------------------------------
G_PROC = None
G_STDOUT_QUEUE = None


# ===========================================================================
# Phase 1 tests: O-01 ~ O-06, O-08, O-10 ~ O-14
# (no shutdown; share one server instance)
# ===========================================================================

def test_o01_stats():
    """O-01: console 'stats' outputs online/rooms/match/rss."""
    print("\n--- O-01: stats ---")
    try:
        # Register one player to have a non-zero online count.
        sock, _ = register_and_login(unique_email(), "Abc12345")
        time.sleep(0.3)
        out = send_and_read(G_PROC, "stats")
        text = "\n".join(out)
        ok = ("Online sessions" in text and
              "Active rooms" in text and
              "Match queue" in text and
              "RSS" in text and
              "TCP=" in text and
              "WS=" in text)
        record("O-01", "PASS" if ok else "FAIL",
               f"lines={len(out)} has_fields={ok}")
    except Exception as e:
        record("O-01", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_o02_ban_timed():
    """O-02: console 'ban <pid> 60' -> kicked + login fails within 60s."""
    print("\n--- O-02: ban timed ---")
    sock = None
    try:
        email = unique_email()
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        out = send_and_read(G_PROC, f"ban {pid} 60")
        # Connection should be closed by the server (kicked).
        time.sleep(0.5)
        disconnected = is_disconnected(sock)
        sock = None
        # Attempt re-login — should fail (AccountBanned).
        sock2 = connect_and_version()
        login_resp = send_login(sock2, email, "Abc12345")
        err = proto_get_int(login_resp, 1)
        banned_ok = (err == ERR_ACCOUNT_BANNED)
        safe_close(sock2)
        ok = disconnected and banned_ok
        record("O-02", "PASS" if ok else "FAIL",
               f"disconnected={disconnected} login_err={err} "
               f"(expected err={ERR_ACCOUNT_BANNED})")
    except Exception as e:
        record("O-02", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_o03_ban_permanent():
    """O-03: console 'ban <pid> 0' -> permanent ban, banned_until=-1 in DB."""
    print("\n--- O-03: ban permanent ---")
    sock = None
    try:
        email = unique_email()
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        send_and_read(G_PROC, f"ban {pid} 0")
        time.sleep(0.5)
        safe_close(sock)
        sock = None
        # Verify DB: banned_until should be -1 (permanent).
        banned_until = query_banned_until(pid)
        # Attempt re-login — should fail.
        sock2 = connect_and_version()
        login_resp = send_login(sock2, email, "Abc12345")
        err = proto_get_int(login_resp, 1)
        safe_close(sock2)
        ok = (banned_until == -1 and err == ERR_ACCOUNT_BANNED)
        record("O-03", "PASS" if ok else "FAIL",
               f"banned_until={banned_until} (expected -1) login_err={err} "
               f"(expected {ERR_ACCOUNT_BANNED})")
    except Exception as e:
        record("O-03", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_o04_unban():
    """O-04: console 'unban <pid>' -> player can login again."""
    print("\n--- O-04: unban ---")
    sock = None
    try:
        email = unique_email()
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Ban then unban.
        send_and_read(G_PROC, f"ban {pid} 30")
        time.sleep(0.3)
        send_and_read(G_PROC, f"unban {pid}")
        time.sleep(0.3)
        safe_close(sock)
        sock = None
        # Login should succeed now.
        sock2 = connect_and_version()
        login_resp = send_login(sock2, email, "Abc12345")
        err = proto_get_int(login_resp, 1)
        safe_close(sock2)
        ok = (err == ERR_SUCCESS)
        record("O-04", "PASS" if ok else "FAIL",
               f"login_err={err} (expected {ERR_SUCCESS})")
    except Exception as e:
        record("O-04", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_o05_reload_log_level():
    """O-05: reload hot-updates log level to DEBUG."""
    print("\n--- O-05: reload log level ---")
    try:
        before = log_line_count()
        # Modify config: switch global_level to DEBUG.
        write_config({"logging.global_level": "DEBUG"})
        out = send_and_read(G_PROC, "reload")
        time.sleep(0.5)
        # Trigger an operation that may produce DEBUG log lines (e.g. a
        # heartbeat or session activity). A new connection + version check
        # exercises session.cpp which has LOG_DEBUG calls.
        sock = connect_and_version()
        time.sleep(1.0)
        safe_close(sock)
        # Check log for DEBUG-level lines since reload.
        debug_logs, _ = grep_log_since(r"\[DEBUG\]", before)
        reloaded = grep_log(r"config reloaded: log level=DEBUG")
        ok = (len(reloaded) >= 1 and len(debug_logs) >= 1)
        record("O-05", "PASS" if ok else "FAIL",
               f"reloaded={len(reloaded)} debug_logs={len(debug_logs)} "
               f"(expected both >=1)")
        # Restore config to INFO for subsequent tests.
        write_config({"logging.global_level": "INFO"})
        send_and_read(G_PROC, "reload")
    except Exception as e:
        record("O-05", "FAIL", f"exception: {e}")
        # Ensure config restored even on failure.
        try:
            write_config({"logging.global_level": "INFO"})
            send_and_read(G_PROC, "reload")
        except Exception:
            pass


def test_o06_reload_ignore_restart_items():
    """O-06: reload silently ignores restart-required items (WARNING logged)."""
    print("\n--- O-06: reload ignore restart items ---")
    try:
        before = log_line_count()
        # Modify config: change the TCP port (restart-required item).
        write_config({"server.tcp.port": 9999})
        out = send_and_read(G_PROC, "reload")
        time.sleep(0.5)
        # Verify WARNING log about restart-required items.
        warn_logs, _ = grep_log_since(r"restart-required items", before)
        # Verify the actual port did NOT change: we can still connect on 7777.
        sock = connect_and_version()
        safe_close(sock)
        ok = (len(warn_logs) >= 1)
        record("O-06", "PASS" if ok else "FAIL",
               f"warn_logs={len(warn_logs)} (expected >=1) port_unchanged=True")
        # Restore config.
        write_config({"server.tcp.port": TCP_PORT})
        send_and_read(G_PROC, "reload")
    except Exception as e:
        record("O-06", "FAIL", f"exception: {e}")
        try:
            write_config({"server.tcp.port": TCP_PORT})
            send_and_read(G_PROC, "reload")
        except Exception:
            pass


def test_o08_pause_resume_match():
    """O-08: pause_match -> no matching; resume_match -> match succeeds."""
    print("\n--- O-08: pause/resume match ---")
    sock_a = sock_b = None
    try:
        sock_a, login_a = register_and_login(unique_email(), "Abc12345")
        pid_a = get_player_id(login_a)
        sock_b, login_b = register_and_login(unique_email(), "Abc12345")
        pid_b = get_player_id(login_b)
        # Default match mode (0) -> normal matching.
        rpc_match_mode(sock_a, 0)
        # Pause matching.
        send_and_read(G_PROC, "pause_match")
        time.sleep(0.3)
        before = log_line_count()
        # Enqueue both players.
        err_a = send_match_enqueue(sock_a, required_players=2)
        err_b = send_match_enqueue(sock_b, required_players=2)
        # Wait 4 seconds — with interval=1s, a match would normally fire
        # within 1s. 4s of no match proves the pause is effective.
        time.sleep(4.0)
        success_paused, _ = grep_log_since(
            r"\[test_plugin\] onMatchSuccess", before)
        # Resume matching.
        send_and_read(G_PROC, "resume_match")
        # Wait 3 seconds for the next tick to fire and match.
        time.sleep(3.0)
        success_resumed, _ = grep_log_since(
            r"\[test_plugin\] onMatchSuccess", before)
        ok = (err_a == ERR_SUCCESS and err_b == ERR_SUCCESS and
              len(success_paused) == 0 and len(success_resumed) >= 1)
        record("O-08", "PASS" if ok else "FAIL",
               f"err_a={err_a} err_b={err_b} "
               f"success_paused={len(success_paused)} "
               f"success_resumed={len(success_resumed)} "
               f"(expected paused=0,resumed>=1)")
    except Exception as e:
        record("O-08", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


def test_o10_list_players_pagination():
    """O-10: list_players pagination (page param parsed, per-page cap 100).

    Registers 5 players, verifies list_players page 1 returns at least the
    5 newly registered players and page 2 returns 0 (since <100 online).
    The per-page cap of 100 is confirmed by CR-2.6 code review
    (kPerPage = 100 in server_bootstrap.cpp).
    """
    print("\n--- O-10: list_players pagination ---")
    socks = []
    try:
        for i in range(5):
            s, _ = register_and_login(unique_email(), "Abc12345")
            socks.append(s)
        time.sleep(0.3)
        out1 = send_and_read(G_PROC, "list_players 1")
        out2 = send_and_read(G_PROC, "list_players 2")
        # Count pid= lines in each page.
        pids1 = [l for l in out1 if "pid=" in l]
        pids2 = [l for l in out2 if "pid=" in l]
        header1 = [l for l in out1 if "Online Players" in l]
        # Page 1 should have at least the 5 we registered (may include
        # players from earlier tests still online). Page 2 must be empty.
        ok = (len(pids1) >= 5 and len(pids2) == 0 and len(header1) >= 1)
        record("O-10", "PASS" if ok else "FAIL",
               f"page1={len(pids1)} page2={len(pids2)} "
               f"(expected page1>=5,page2=0)")
    except Exception as e:
        record("O-10", "FAIL", f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


def test_o11_list_rooms():
    """O-11: list_rooms outputs room info after creating rooms."""
    print("\n--- O-11: list_rooms ---")
    sock = None
    try:
        sock, _ = register_and_login(unique_email(), "Abc12345")
        rc, room_id = send_create_room(sock, category="opsroom", max_players=4)
        time.sleep(0.3)
        out = send_and_read(G_PROC, "list_rooms")
        text = "\n".join(out)
        has_header = "Active Rooms" in text
        has_room = ("room=" in text and "cat=" in text and
                    "players=" in text)
        ok = (rc == ERR_SUCCESS and has_header and has_room)
        record("O-11", "PASS" if ok else "FAIL",
               f"rc={rc} header={has_header} room_line={has_room}")
    except Exception as e:
        record("O-11", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_o12_kick():
    """O-12: console 'kick <pid>' -> player connection dropped."""
    print("\n--- O-12: kick ---")
    sock = None
    try:
        sock, login = register_and_login(unique_email(), "Abc12345")
        pid = get_player_id(login)
        out = send_and_read(G_PROC, f"kick {pid}")
        time.sleep(0.5)
        disconnected = is_disconnected(sock)
        ok = disconnected
        record("O-12", "PASS" if ok else "FAIL",
               f"disconnected={disconnected} (expected True)")
    except Exception as e:
        record("O-12", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_o13_mem_stats():
    """O-13: console 'mem_stats' outputs RSS + leaderboard snapshot size."""
    print("\n--- O-13: mem_stats ---")
    try:
        out = send_and_read(G_PROC, "mem_stats")
        text = "\n".join(out)
        ok = ("RSS" in text and "Leaderboard snapshot size" in text)
        record("O-13", "PASS" if ok else "FAIL",
               f"lines={len(out)} has_fields={ok}")
    except Exception as e:
        record("O-13", "FAIL", f"exception: {e}")


def test_o14_input_length_limit():
    """O-14: console input > 1KB is dropped (WARN log)."""
    print("\n--- O-14: input length limit ---")
    try:
        before = log_line_count()
        # Send a command line exceeding 1024 bytes.
        long_cmd = "stats " + ("x" * 1100)
        send_console(G_PROC, long_cmd)
        time.sleep(0.8)
        # The console thread should log a WARN about the dropped input.
        warn_logs, _ = grep_log_since(
            r"input exceeded.*bytes.*dropped", before)
        ok = (len(warn_logs) >= 1)
        record("O-14", "PASS" if ok else "FAIL",
               f"warn_logs={len(warn_logs)} (expected >=1)")
    except Exception as e:
        record("O-14", "FAIL", f"exception: {e}")


# ===========================================================================
# Phase 2 tests: O-09 (shutdown guard) + O-07 (graceful shutdown)
# (separate server instance — involves actual process shutdown)
# ===========================================================================

def test_o09_shutdown_guard():
    """O-09: after 'shutdown', subsequent commands are rejected.

    Sends 'shutdown' then immediately 'stats' and 'kick'. The server should
    print 'Server is shutting down, command ignored' for the post-shutdown
    commands. The shutdown process itself is allowed to complete (O-07
    verifies the exit code).

    The player is kept connected so the shutdown drain timer (200ms) gives
    the global strand time to process the post-shutdown commands before the
    io_context pool is stopped.
    """
    print("\n--- O-09: shutdown guard ---")
    proc = None
    sock = None
    try:
        # Start a dedicated server for this test.
        write_config()
        truncate_log()
        proc, rc = start_server()
        if proc is None:
            record("O-09", "FAIL", f"cannot start server (rc={rc})")
            return
        # Register a player and KEEP connected so the shutdown uses the
        # drain timer (200ms), giving the global strand time to process
        # post-shutdown commands before io_context stops.
        email = unique_email()
        sock, login = register_and_login(email, "Abc12345")
        pid = get_player_id(login)
        # Send shutdown + post-shutdown commands back-to-back so the
        # console thread picks them all up within one or two poll cycles
        # (100ms interval) and posts them to the global strand in order.
        # The global strand processes 'shutdown' first (sets shutting_down,
        # starts drain timer), then 'stats'/'kick' (rejected by guard).
        # The drain timer (200ms) fires AFTER all queued commands are
        # processed, so the rejection output is produced before exit.
        def safe_send(cmd):
            try:
                send_console(proc, cmd)
                return True
            except (BrokenPipeError, OSError):
                return False
        safe_send("shutdown")
        safe_send("stats")
        safe_send(f"kick {pid}")
        # Wait for all commands to be processed + output flushed.
        time.sleep(1.0)
        all_lines = read_console_output(proc, timeout=2.0)
        all_out = "\n".join(all_lines)
        # Verify shutdown initiated + subsequent commands rejected.
        shutdown_msg = "Initiating graceful shutdown" in all_out
        rejected = "Server is shutting down" in all_out
        ok = shutdown_msg and rejected
        record("O-09", "PASS" if ok else "FAIL",
               f"shutdown_msg={shutdown_msg} rejected={rejected}")
        # Close the sock before waiting for exit.
        safe_close(sock)
        sock = None
        # Wait for the process to exit (O-07 also checks this).
        try:
            proc.wait(timeout=15.0)
            exit_code = proc.returncode
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            exit_code = -1
        # O-07: graceful shutdown — exit code 0 + data persistence.
        print("\n--- O-07: graceful shutdown ---")
        snapshot_ok = os.path.exists(SNAPSHOT_PATH)
        # Restart server to verify player data persisted.
        proc2, rc2 = start_server()
        login_ok = False
        if proc2 is not None:
            try:
                # The player registered above should still exist (data persisted).
                sock2 = connect_and_version()
                login_resp = send_login(sock2, email, "Abc12345")
                login_ok = (proto_get_int(login_resp, 1) == ERR_SUCCESS)
                safe_close(sock2)
            except Exception:
                login_ok = False
            stop_server(proc2)
        ok_o07 = (exit_code == 0 and snapshot_ok and login_ok)
        record("O-07", "PASS" if ok_o07 else "FAIL",
               f"exit_code={exit_code} snapshot={snapshot_ok} "
               f"data_persisted={login_ok}")
    except Exception as e:
        record("O-09", "FAIL", f"exception: {e}")
        record("O-07", "FAIL", f"exception during O-09: {e}")
    finally:
        safe_close(sock)
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait()


# ===========================================================================
# Main
# ===========================================================================

PHASE1_TESTS = [
    test_o01_stats,
    test_o02_ban_timed,
    test_o03_ban_permanent,
    test_o04_unban,
    test_o05_reload_log_level,
    test_o06_reload_ignore_restart_items,
    test_o08_pause_resume_match,
    test_o10_list_players_pagination,
    test_o11_list_rooms,
    test_o12_kick,
    test_o13_mem_stats,
    test_o14_input_length_limit,
]

PHASE2_TESTS = [
    test_o09_shutdown_guard,  # also runs O-07
]


def _console_probe(proc, tries=2):
    """Return (ok, received_lines, startup_lines, why).

    Tries CR then CRLF.

    Note: startup output is expected to be EMPTY -- the test config sets
    logging.console.enabled=false, and handle_console_command reports via
    std::printf only (no LOG_*). So "0 lines at startup" proves nothing
    about attachment; only a response to an actual command does.
    """
    received = []

    def drain():
        out = read_console_output(proc, timeout=2.0)
        received.extend(out)
        return out

    drain()                      # whatever the server printed at startup
    startup = len(received)
    last = "never sent"
    for term in ("\r", "\r\n"):
        for _ in range(tries):
            try:
                send_console(proc, "stats" + term)
                last = "'stats' + %r" % term
            except Exception as exc:
                return False, received, startup, "send failed: %s" % exc
            if drain():
                return True, received, startup, "ok with %r" % term
            time.sleep(0.5)
    return False, received, startup, "no output after %s" % last


def _skip_all_console_tests(proc):
    """Mark every console case SKIPPED with actionable guidance."""
    print("\n" + "!" * 60)
    print("SKIPPED: the server cannot read console input from this process.")
    print("!" * 60)
    print("Windows: the server polls the KEYBOARD (_kbhit), and console")
    print("input injection needs a real console. This happens when the")
    print("script's stdin is redirected (nohup, IDE run, output piped).")
    print("Fix: run from an interactive cmd / PowerShell window, e.g.")
    print("     python test_2_6_ops.py")
    print("If it still fails, verify §2.6 by hand: see")
    print("《第2章_黑盒测试指南.md》 §5.1 (GM 手工验证) — same procedure.")
    print("!" * 60 + "\n")
    def _tid(fn):
        # test_o01_stats -> O-01
        m = re.match(r"test_([a-z])(\d+)_", fn.__name__)
        return "%s-%s" % (m.group(1).upper(), m.group(2)) if m else fn.__name__

    for fn in PHASE1_TESTS + PHASE2_TESTS:
        record(_tid(fn), "SKIPPED", "console input unavailable (environment)")
    # O-07 is reported by test_o09_shutdown_guard, not run separately.
    record("O-07", "SKIPPED", "console input unavailable (environment)")


def main():
    global G_PROC
    print("=" * 60)
    print("GalaxyFramework §2.6 Ops Management Blackbox Tests")
    print("=" * 60)

    save_config()

    # Phase 1: stats/ban/unban/reload/pause_match/list_players/list_rooms/
    # kick/mem_stats/input_limit — shared server instance (no shutdown).
    write_config()
    truncate_log()
    proc, rc = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (rc={rc})")
        restore_config()
        return 1
    G_PROC = proc
    console_ok = False
    try:
        # Probe once: if the server cannot see our console input, every
        # console case below would fail for an environmental reason, not a
        # framework defect. Report SKIPPED instead of 14 bogus FAILs.
        console_ok, _probe_out, _startup_lines, _probe_why = _console_probe(proc)
        if not console_ok:
            print("[INFO] console probe: %s" % _probe_why)
            print("[INFO] (startup stdout is normally empty: console logging"
                  " is off and commands print via printf only)")
            print("[INFO] console transport: %s"
                  % ("ConPTY (pseudo console)" if isinstance(proc, ConPtyProc)
                     else "inherited console + keyboard injection"))
        if console_ok:
            run_phase(PHASE1_TESTS, "Phase 1: ops commands (no shutdown)")
        else:
            _skip_all_console_tests(proc)
    finally:
        stop_server(G_PROC)
        G_PROC = None

    # Phase 2: shutdown guard (O-09) + graceful shutdown (O-07) — dedicated
    # server instance that actually shuts down. Also console-driven, so it
    # must not run when console input is unavailable (it would just fail
    # for the same environmental reason and duplicate the SKIPPED entries).
    if console_ok:
        run_phase(PHASE2_TESTS, "Phase 2: shutdown guard + graceful shutdown")

    restore_config()

    # Summary
    print("\n" + "=" * 60)
    print("SUMMARY")
    print("=" * 60)
    total = len(RESULTS)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    skipped = sum(1 for _, s, _ in RESULTS if s == "SKIPPED")
    print(f"Total: {total}  PASS: {passed}  FAIL: {failed}  SKIPPED: {skipped}")
    if failed:
        print("\nFailed tests:")
        for tid, status, detail in RESULTS:
            if status == "FAIL":
                print(f"  [{tid}] {detail}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
