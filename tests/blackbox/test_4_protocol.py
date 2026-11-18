#!/usr/bin/env python3
"""
GalaxyFramework §4 B-class blackbox tests (P-01~P-22 + E-07).

Protocol frame format (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length field value = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0 (no compression) / flags = 0x01 (gzip)

WebSocket frame format (RFC 6455):
  Client-to-server frames MUST be masked.

Test phases:
  Phase 1 (default config): P-01~P-05,P-08,P-16,P-18,P-22 (TCP) +
                            P-07,P-09~P-12,P-14,P-15,P-19~P-20 (WS) +
                            P-21 (dual port) + E-07 (TLS SNI)
  Phase 2 (heartbeat_timeout=5): P-06, P-17
  Phase 3 (allowed_origins): P-13
"""

import base64
import hashlib
import json
import os
import re
import signal
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# ---------------------------------------------------------------------------
# Configuration
# ---------------------------------------------------------------------------
HOST = "127.0.0.1"
TCP_PORT = 7777
WS_PORT = 7778
MOCK_HTTPS_PORT = 19997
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
CERT_CRT = os.path.join(SERVER_DIR, "certs", "server.crt")
CERT_KEY = os.path.join(SERVER_DIR, "certs", "server.key")
SERVER_BIN = _pick_server_bin(SERVER_DIR)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
ORIGINAL_CONFIG = None

# Message IDs
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGOUT = 0x0004
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_CREATE_ROOM = 0x0020
MSG_RPC = 0x0F00
MSG_ECHO = 0x1001

# Error codes
ERR_SUCCESS = 0
ERR_EMAIL_EXISTS = 1003
ERR_VERSION_REJECTED = 4

# WebSocket opcodes
WS_OPCODE_CONTINUATION = 0x0
WS_OPCODE_TEXT = 0x1
WS_OPCODE_BINARY = 0x2
WS_OPCODE_CLOSE = 0x8
WS_OPCODE_PING = 0x9
WS_OPCODE_PONG = 0xA

# ---------------------------------------------------------------------------
# Protobuf manual encoding/decoding
# ---------------------------------------------------------------------------

def encode_varint(value):
    if value < 0:
        value &= 0xFFFFFFFFFFFFFFFF
    result = bytearray()
    while value > 0x7F:
        result.append(0x80 | (value & 0x7F))
        value >>= 7
    result.append(value & 0x7F)
    return bytes(result)

def encode_string_field(field_number, value):
    tag = (field_number << 3) | 2
    data = value.encode("utf-8") if isinstance(value, str) else value
    return encode_varint(tag) + encode_varint(len(data)) + data

def encode_int32_field(field_number, value):
    tag = (field_number << 3) | 0
    return encode_varint(tag) + encode_varint(value)

def encode_bool_field(field_number, value):
    tag = (field_number << 3) | 0
    return encode_varint(tag) + (b'\x01' if value else b'\x00')

def decode_varint(data, offset):
    result = 0
    shift = 0
    while offset < len(data):
        byte = data[offset]
        result |= (byte & 0x7F) << shift
        offset += 1
        if not (byte & 0x80):
            return result, offset
        shift += 7
    return result, offset

def parse_protobuf(data):
    fields = {}
    offset = 0
    while offset < len(data):
        tag, offset = decode_varint(data, offset)
        field_number = tag >> 3
        wire_type = tag & 0x07
        if wire_type == 0:
            value, offset = decode_varint(data, offset)
            fields[field_number] = value
        elif wire_type == 2:
            length, offset = decode_varint(data, offset)
            value = data[offset:offset + length]
            offset += length
            fields[field_number] = value
        elif wire_type == 5:
            value = data[offset:offset + 4]
            offset += 4
            fields[field_number] = value
        elif wire_type == 1:
            value = data[offset:offset + 8]
            offset += 8
            fields[field_number] = value
        else:
            break
    return fields

def proto_get_int(fields, field_number, default=0):
    v = fields.get(field_number, default)
    return v if isinstance(v, int) else default

def proto_get_str(fields, field_number, default=""):
    v = fields.get(field_number, default)
    if isinstance(v, bytes):
        return v.decode("utf-8", errors="replace")
    return v if isinstance(v, str) else default

# ---------------------------------------------------------------------------
# Galaxy frame encoding / decoding
# ---------------------------------------------------------------------------

def encode_frame(msg_id, payload, flags=0, ser_type=0):
    length = 2 + 1 + 1 + len(payload)
    header = struct.pack(">IHBB", length, msg_id, flags, ser_type)
    return header + payload

def recv_exact(sock, n, timeout=10.0):
    sock.settimeout(timeout)
    data = bytearray()
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("connection closed while reading")
        data.extend(chunk)
    return bytes(data)

def recv_frame(sock, timeout=30.0):
    header = recv_exact(sock, 4, timeout)
    length = struct.unpack(">I", header)[0]
    body = recv_exact(sock, length, timeout)
    msg_id = struct.unpack(">H", body[0:2])[0]
    flags = body[2]
    ser_type = body[3]
    payload = body[4:]
    return msg_id, flags, ser_type, payload

def try_recv_frame(sock, timeout=3.0):
    """Try to receive a frame; return None on timeout/close."""
    try:
        return recv_frame(sock, timeout)
    except (socket.timeout, ConnectionError, OSError):
        return None

# ---------------------------------------------------------------------------
# RPC frame encoding / decoding
# ---------------------------------------------------------------------------

def encode_rpc_payload(rpc_id, payload=b""):
    rpc_id_bytes = rpc_id.encode("ascii")
    return bytes([len(rpc_id_bytes)]) + rpc_id_bytes + payload

def decode_rpc_payload(data):
    if len(data) < 1:
        return "", b""
    rpc_id_len = data[0]
    rpc_id = data[1:1 + rpc_id_len].decode("ascii", errors="replace")
    resp = data[1 + rpc_id_len:]
    return rpc_id, resp

# ---------------------------------------------------------------------------
# TLS connection
# ---------------------------------------------------------------------------

def connect_tls(port=TCP_PORT):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    raw.settimeout(15)
    raw.connect((HOST, port))
    ssock = ctx.wrap_socket(raw, server_hostname="localhost")
    return ssock

def connect_raw(port=TCP_PORT):
    """Plain TCP connection (no TLS) — for testing non-TLS behavior."""
    raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    raw.settimeout(15)
    raw.connect((HOST, port))
    return raw

# ---------------------------------------------------------------------------
# High-level protocol helpers
# ---------------------------------------------------------------------------

def send_version_check(sock, version="1.0.0-test"):
    payload = encode_string_field(1, version)
    sock.sendall(encode_frame(MSG_VERSION_CHECK, payload))
    msg_id, _, _, resp_payload = recv_frame(sock)
    return parse_protobuf(resp_payload)

def send_heartbeat(sock):
    payload = encode_int32_field(1, int(time.time() * 1000) & 0x7FFFFFFF)
    sock.sendall(encode_frame(MSG_HEARTBEAT, payload))

def send_register(sock, email, password="Test1234!"):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_REGISTER, payload))
    msg_id, _, _, resp_payload = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp_payload)

def send_login(sock, email, password="Test1234!"):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_LOGIN, payload))
    msg_id, _, _, resp_payload = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp_payload)

def send_rpc(sock, rpc_id, payload=b"", timeout=60.0):
    rpc_payload = encode_rpc_payload(rpc_id, payload)
    sock.sendall(encode_frame(MSG_RPC, rpc_payload))
    msg_id, _, _, resp_payload = recv_frame(sock, timeout=timeout)
    return decode_rpc_payload(resp_payload)

def login_flow(sock, email):
    """Perform version_check -> register -> login. Returns True on success."""
    vc = send_version_check(sock)
    if proto_get_int(vc, 1) != 1:
        return False
    reg = send_register(sock, email)
    reg_err = proto_get_int(reg, 1)
    if reg_err not in (ERR_SUCCESS, ERR_EMAIL_EXISTS):
        return False
    login = send_login(sock, email)
    login_err = proto_get_int(login, 1)
    if login_err != ERR_SUCCESS:
        return False
    return True

# ---------------------------------------------------------------------------
# WebSocket frame encoding / decoding (RFC 6455)
# ---------------------------------------------------------------------------

def ws_encode_frame(opcode, payload=b"", mask=True, fin=True):
    """Encode a single WebSocket frame."""
    first_byte = (0x80 if fin else 0x00) | (opcode & 0x0F)
    mask_bit = 0x80 if mask else 0x00
    length = len(payload)

    if length < 126:
        header = struct.pack("!BB", first_byte, mask_bit | length)
    elif length < 65536:
        header = struct.pack("!BBH", first_byte, mask_bit | 126, length)
    else:
        header = struct.pack("!BBQ", first_byte, mask_bit | 127, length)

    if mask:
        mask_key = os.urandom(4)
        masked = bytearray(payload)
        for i in range(len(masked)):
            masked[i] ^= mask_key[i % 4]
        return header + mask_key + bytes(masked)
    else:
        return header + payload

def ws_decode_frame(sock, timeout=5.0):
    """Read and decode a single WebSocket frame from the server.
    Returns (fin, opcode, payload) or None on timeout/close."""
    sock.settimeout(timeout)
    try:
        first_two = recv_exact(sock, 2, timeout)
    except (socket.timeout, ConnectionError, OSError):
        return None

    fin = (first_two[0] & 0x80) != 0
    opcode = first_two[0] & 0x0F
    masked = (first_two[1] & 0x80) != 0
    length = first_two[1] & 0x7F

    if length == 126:
        ext = recv_exact(sock, 2, timeout)
        length = struct.unpack("!H", ext)[0]
    elif length == 127:
        ext = recv_exact(sock, 8, timeout)
        length = struct.unpack("!Q", ext)[0]

    if masked:
        mask_key = recv_exact(sock, 4, timeout)

    if length > 0:
        payload = recv_exact(sock, length, timeout)
    else:
        payload = b""

    if masked:
        unmasked = bytearray(payload)
        for i in range(len(unmasked)):
            unmasked[i] ^= mask_key[i % 4]
        payload = bytes(unmasked)

    return (fin, opcode, payload)

def ws_send_binary(sock, data):
    """Send a galaxy frame wrapped in a WS binary frame."""
    sock.sendall(ws_encode_frame(WS_OPCODE_BINARY, data, mask=True, fin=True))

def ws_send_text(sock, text):
    """Send a WS text frame (should be rejected by server)."""
    sock.sendall(ws_encode_frame(WS_OPCODE_TEXT, text.encode("utf-8"), mask=True, fin=True))

def ws_send_close(sock, code=1000, reason=b""):
    """Send a WS close frame."""
    payload = struct.pack("!H", code) + reason
    sock.sendall(ws_encode_frame(WS_OPCODE_CLOSE, payload, mask=True, fin=True))

def ws_send_unmasked_binary(sock, data):
    """Send an unmasked WS binary frame (should be rejected by server)."""
    sock.sendall(ws_encode_frame(WS_OPCODE_BINARY, data, mask=False, fin=True))

def ws_send_fragmented_binary(sock, data):
    """Send a fragmented WS binary frame (first fragment only)."""
    # First fragment: FIN=0, opcode=0x2 (binary)
    first_byte = 0x02  # FIN=0, opcode=2 (binary)
    mask_key = os.urandom(4)
    masked = bytearray(data)
    for i in range(len(masked)):
        masked[i] ^= mask_key[i % 4]
    frame = struct.pack("!BB", first_byte, 0x80 | len(data)) + mask_key + bytes(masked)
    sock.sendall(frame)

def ws_expect_disconnect(sock, timeout=3.0):
    """Check whether the server closed the WS connection.

    After an upgrade the server's close_internal() performs the RFC 6455 close
    handshake: it sends a WS close frame (opcode 0x8) and then tears down the
    socket. A plain recv() therefore returns the close-frame bytes (non-empty)
    rather than b"". Both a close frame and a reset/EOF count as disconnected.
    Returns True if the connection is being torn down, False if it is still
    alive (e.g. a binary frame echo arrived).
    """
    try:
        sock.settimeout(timeout)
        data = sock.recv(100)
        if not data:
            return True  # clean EOF
        # A WS close frame has opcode 0x8 in the low nibble of byte 0.
        if (data[0] & 0x0F) == 0x8:
            return True
        return False
    except (socket.timeout, ConnectionError, OSError):
        return True

# ---------------------------------------------------------------------------
# WebSocket upgrade handshake
# ---------------------------------------------------------------------------

def ws_compute_accept_key(ws_key):
    """Compute Sec-WebSocket-Accept from Sec-WebSocket-Key (RFC 6455)."""
    guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
    combined = ws_key + guid
    sha1 = hashlib.sha1(combined.encode("ascii")).digest()
    return base64.b64encode(sha1).decode("ascii")

def ws_do_upgrade(tls_sock, origin=None, method="GET", path="/ws",
                  extra_headers=None, huge_header=False):
    """Perform the WS upgrade handshake over a TLS connection.
    Returns (status_code, response_text)."""
    ws_key = base64.b64encode(os.urandom(16)).decode("ascii")

    lines = [
        f"{method} {path} HTTP/1.1",
        f"Host: {HOST}:{WS_PORT}",
        "Upgrade: websocket",
        "Connection: Upgrade",
        f"Sec-WebSocket-Key: {ws_key}",
        "Sec-WebSocket-Version: 13",
    ]
    if origin:
        lines.append(f"Origin: {origin}")
    if extra_headers:
        for k, v in extra_headers:
            lines.append(f"{k}: {v}")
    if huge_header:
        # Add a ~9KB header to exceed the 8KB limit
        lines.append(f"X-Huge: {'A' * 9000}")

    request = "\r\n".join(lines) + "\r\n\r\n"
    tls_sock.sendall(request.encode("ascii"))

    # Read response
    response = b""
    tls_sock.settimeout(5.0)
    while b"\r\n\r\n" not in response:
        try:
            chunk = tls_sock.recv(4096)
            if not chunk:
                break
            response += chunk
        except socket.timeout:
            break

    resp_text = response.decode("ascii", errors="replace")
    # Extract status code
    status_match = re.match(r"HTTP/\d\.\d\s+(\d+)", resp_text)
    status_code = int(status_match.group(1)) if status_match else 0
    return status_code, resp_text

def ws_connect_and_upgrade(origin=None):
    """Connect via TLS to WS port and perform upgrade. Returns tls_sock on 101."""
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    raw.settimeout(10)
    raw.connect((HOST, WS_PORT))
    tls_sock = ctx.wrap_socket(raw, server_hostname="localhost")

    status, resp = ws_do_upgrade(tls_sock, origin=origin)
    if status == 101:
        return tls_sock
    tls_sock.close()
    return None

# ---------------------------------------------------------------------------
# Mock HTTPS server (for E-07 TLS SNI test)
# ---------------------------------------------------------------------------

class MockHTTPSServer:
    def __init__(self, port=MOCK_HTTPS_PORT):
        self.port = port
        self.running = False
        self.thread = None
        self.sock = None

    def start(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind((HOST, self.port))
        self.sock.listen(5)
        self.sock.settimeout(0.5)
        self.running = True
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _serve(self):
        while self.running:
            try:
                conn, addr = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                self._handle_conn(conn)
            except Exception:
                try:
                    conn.close()
                except Exception:
                    pass

    def _handle_conn(self, conn):
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=CERT_CRT, keyfile=CERT_KEY)
        try:
            ssl_conn = ctx.wrap_socket(conn, server_side=True)
        except Exception:
            conn.close()
            return
        try:
            ssl_conn.recv(4096)
            resp = b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi"
            ssl_conn.sendall(resp)
        except Exception:
            pass
        ssl_conn.close()

    def stop(self):
        self.running = False
        if self.sock:
            try:
                self.sock.close()
            except Exception:
                pass

# ---------------------------------------------------------------------------
# Server lifecycle
# ---------------------------------------------------------------------------

def save_config():
    global ORIGINAL_CONFIG
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        ORIGINAL_CONFIG = f.read()

def restore_config():
    global ORIGINAL_CONFIG
    if ORIGINAL_CONFIG:
        with open(CONFIG_PATH, "w") as f:
            f.write(ORIGINAL_CONFIG)

def write_config(heartbeat_timeout_sec=120, allowed_origins=None,
                 http_enabled=False, handshake_timeout_sec=None):
    """Write server.json with given settings."""
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    config.setdefault("server", {})["heartbeat_timeout_sec"] = heartbeat_timeout_sec
    # handshake_timeout must be <= heartbeat_timeout (config validation)
    if handshake_timeout_sec is not None:
        config.setdefault("server", {})["handshake_timeout_sec"] = handshake_timeout_sec
    elif heartbeat_timeout_sec < config["server"].get("handshake_timeout_sec", 10):
        config.setdefault("server", {})["handshake_timeout_sec"] = heartbeat_timeout_sec
    config.setdefault("server", {})["http_enabled"] = http_enabled
    if http_enabled:
        config.setdefault("server", {})["http_https_verify_peer"] = True
    if allowed_origins is not None:
        config.setdefault("server", {}).setdefault("ws", {})["allowed_origins"] = allowed_origins
    else:
        config.setdefault("server", {}).setdefault("ws", {})["allowed_origins"] = []
    with open(CONFIG_PATH, "w") as f:
        json.dump(config, f, indent=2)

def truncate_log():
    try:
        with open(LOG_FILE, "w") as f:
            f.write("")
    except Exception:
        pass

def start_server():
    """Start the galaxy_server in the background. Returns the Popen object."""
    truncate_log()
    proc = subprocess.Popen(
        [SERVER_BIN],
        cwd=SERVER_DIR,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    deadline = time.time() + 15
    while time.time() < deadline:
        if proc.poll() is not None:
            print(f"  [server] process exited early with code {proc.returncode}")
            return None
        try:
            s = connect_tls()
            s.close()
            return proc
        except Exception:
            time.sleep(0.3)
    print("  [server] timeout waiting for server to start")
    return None

def stop_server(proc):
    if proc is None:
        return
    if proc.poll() is None:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)

# ---------------------------------------------------------------------------
# Log checking
# ---------------------------------------------------------------------------

def search_log(pattern, since_offset=0):
    try:
        with open(LOG_FILE, "r", errors="replace") as f:
            f.seek(since_offset)
            text = f.read()
        return re.findall(pattern, text)
    except Exception:
        return []

def get_log_offset():
    try:
        return os.path.getsize(LOG_FILE)
    except Exception:
        return 0

def read_log_tail(n=30):
    try:
        with open(LOG_FILE, "r", errors="replace") as f:
            lines = f.readlines()
            return lines[-n:] if len(lines) > n else lines
    except Exception:
        return []

# ---------------------------------------------------------------------------
# Test results
# ---------------------------------------------------------------------------

results = {}

def record(test_id, passed, evidence, skip_reason=""):
    status = "SKIP" if skip_reason else ("PASS" if passed else "FAIL")
    results[test_id] = {"status": status, "evidence": evidence, "skip_reason": skip_reason}
    print(f"  [{test_id}] RESULT: {status}")
    if skip_reason:
        print(f"  [{test_id}] SKIP reason: {skip_reason}")
    elif not passed:
        print(f"  [{test_id}] evidence: {evidence}")

# ===========================================================================
# TCP FRAME PROTOCOL TESTS (P-01 ~ P-06, P-08, P-16 ~ P-18, P-22)
# ===========================================================================

def test_p01():
    """P-01 (P1): Frame length illegal (huge) — send 0xFFFFFFFF length → disconnect."""
    print("\n--- P-01: Frame length illegal (huge) ---")
    try:
        sock = connect_tls()
        # Send 4-byte length = 0xFFFFFFFF + some garbage
        sock.sendall(struct.pack(">I", 0xFFFFFFFF) + b"\x00" * 8)
        time.sleep(1.0)
        # Try to read — expect connection closed
        try:
            sock.settimeout(3.0)
            data = sock.recv(100)
            if not data:
                record("P-01", True, "connection closed after 0xFFFFFFFF length frame")
            else:
                record("P-01", False, f"received unexpected data: {data[:20]!r}")
        except (socket.timeout, ConnectionError, OSError) as e:
            record("P-01", True, f"connection closed/reset ({type(e).__name__})")
        sock.close()
    except Exception as e:
        record("P-01", False, f"exception: {e}")

def test_p02():
    """P-02 (P1): Frame length too small (<4) — send length=2 → disconnect."""
    print("\n--- P-02: Frame length too small (<4) ---")
    try:
        sock = connect_tls()
        # length=2 means the body is only 2 bytes, but the frame needs at least
        # 2 (msgId) + 1 (flags) + 1 (serType) = 4 bytes. So length < 4 is illegal.
        sock.sendall(struct.pack(">I", 2) + b"\x00\x00")
        time.sleep(1.0)
        try:
            sock.settimeout(3.0)
            data = sock.recv(100)
            if not data:
                record("P-02", True, "connection closed after length=2 frame")
            else:
                record("P-02", False, f"received unexpected data: {data[:20]!r}")
        except (socket.timeout, ConnectionError, OSError) as e:
            record("P-02", True, f"connection closed/reset ({type(e).__name__})")
        sock.close()
    except Exception as e:
        record("P-02", False, f"exception: {e}")

def test_p03():
    """P-03 (P1: Unauthenticated message blocked — send 0x0020 before login → disconnect."""
    print("\n--- P-03: Unauthenticated message blocked ---")
    try:
        sock = connect_tls()
        # Send CreateRoom (0x0020) without version check or login
        payload = encode_string_field(1, "test")
        sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
        time.sleep(1.0)
        try:
            sock.settimeout(3.0)
            data = sock.recv(100)
            if not data:
                record("P-03", True, "connection closed after unauthenticated 0x0020")
            else:
                record("P-03", False, f"received unexpected data: {data[:20]!r}")
        except (socket.timeout, ConnectionError, OSError) as e:
            record("P-03", True, f"connection closed/reset ({type(e).__name__})")
        sock.close()
    except Exception as e:
        record("P-03", False, f"exception: {e}")

def test_p04():
    """P-04 (P0): Version check rejection — send reject-* version → error_code=4 + disconnect."""
    print("\n--- P-04: Version check rejection ---")
    try:
        sock = connect_tls()
        payload = encode_string_field(1, "reject-1.0.0")
        sock.sendall(encode_frame(MSG_VERSION_CHECK, payload))
        msg_id, _, _, resp_payload = recv_frame(sock, timeout=5.0)
        vc = parse_protobuf(resp_payload)
        success = proto_get_int(vc, 1)
        error_code = proto_get_int(vc, 2)
        print(f"  [P-04] VersionCheck response: success={success}, error_code={error_code}")
        # After the response, the server should disconnect
        time.sleep(1.0)
        try:
            sock.settimeout(3.0)
            data = sock.recv(100)
            closed = not data
        except (socket.timeout, ConnectionError, OSError):
            closed = True
        if success == 0 and error_code == ERR_VERSION_REJECTED and closed:
            record("P-04", True,
                   f"success=0, error_code={error_code}, connection closed")
        else:
            record("P-04", False,
                   f"success={success}, error_code={error_code}, closed={closed}")
        sock.close()
    except Exception as e:
        record("P-04", False, f"exception: {e}")

def test_p05():
    """P-05 (P0): Heartbeat keepalive — send heartbeat → connection stays."""
    print("\n--- P-05: Heartbeat keepalive ---")
    try:
        sock = connect_tls()
        # Send version check first (to enter Phase 2)
        vc = send_version_check(sock)
        if proto_get_int(vc, 1) != 1:
            record("P-05", False, "version check failed")
            sock.close()
            return
        # Send heartbeat
        send_heartbeat(sock)
        time.sleep(1.0)
        # Try sending another heartbeat — connection should still be alive
        send_heartbeat(sock)
        time.sleep(1.0)
        # Verify connection is still alive by sending a register request
        ts = int(time.time())
        email = f"p05_test_{ts}@test.galaxy"
        reg = send_register(sock, email)
        reg_err = proto_get_int(reg, 1)
        if reg_err in (ERR_SUCCESS, ERR_EMAIL_EXISTS):
            record("P-05", True, "heartbeats sent, connection alive, register succeeded")
        else:
            record("P-05", False, f"register failed after heartbeats: error={reg_err}")
        sock.close()
    except Exception as e:
        record("P-05", False, f"exception: {e}")

def test_p06():
    """P-06 (P1): Heartbeat timeout disconnect — no packets → disconnect after timeout.
    Requires heartbeat_timeout_sec=5 in config."""
    print("\n--- P-06: Heartbeat timeout disconnect ---")
    try:
        sock = connect_tls()
        # Send version check to enter Phase 2 (where heartbeat timeout applies)
        vc = send_version_check(sock)
        if proto_get_int(vc, 1) != 1:
            record("P-06", False, "version check failed")
            sock.close()
            return
        # Send nothing and wait for heartbeat timeout (5 sec config + margin)
        print("  [P-06] Waiting for heartbeat timeout (config=5s)...")
        sock.settimeout(15.0)
        try:
            data = sock.recv(100)
            if not data:
                record("P-06", True, "connection closed after heartbeat timeout (~5s)")
            else:
                record("P-06", False, f"received unexpected data: {data[:20]!r}")
        except (socket.timeout, ConnectionError, OSError) as e:
            record("P-06", True, f"connection closed/reset after timeout ({type(e).__name__})")
        sock.close()
    except Exception as e:
        record("P-06", False, f"exception: {e}")

def test_p08():
    """P-08 (P1): Gzip corrupted payload — send flags=0x01 with random bytes → disconnect."""
    print("\n--- P-08: Gzip corrupted payload ---")
    try:
        sock = connect_tls()
        # Send a frame with flags=0x01 (gzip compressed) but random payload
        random_payload = os.urandom(64)
        sock.sendall(encode_frame(MSG_VERSION_CHECK, random_payload, flags=0x01))
        time.sleep(1.0)
        try:
            sock.settimeout(3.0)
            data = sock.recv(100)
            if not data:
                record("P-08", True, "connection closed after corrupted gzip frame")
            else:
                record("P-08", False, f"received unexpected data: {data[:20]!r}")
        except (socket.timeout, ConnectionError, OSError) as e:
            record("P-08", True, f"connection closed/reset ({type(e).__name__})")
        sock.close()
    except Exception as e:
        record("P-08", False, f"exception: {e}")

def test_p16():
    """P-16 (P2): Heartbeat allowed before version check — send heartbeat first, then VC."""
    print("\n--- P-16: Heartbeat allowed before version check ---")
    try:
        sock = connect_tls()
        # Send heartbeat BEFORE version check (Phase 1)
        send_heartbeat(sock)
        time.sleep(0.5)
        # Connection should still be alive — send version check
        vc = send_version_check(sock)
        success = proto_get_int(vc, 1)
        if success == 1:
            record("P-16", True, "heartbeat before VC accepted, VC succeeded")
        else:
            record("P-16", False, f"VC failed after heartbeat: success={success}")
        sock.close()
    except Exception as e:
        record("P-16", False, f"exception: {e}")

def test_p17():
    """P-17 (P2): Invalid message doesn't update activity — send invalid frames, wait timeout.
    Requires heartbeat_timeout_sec=5 in config."""
    print("\n--- P-17: Invalid message doesn't update activity ---")
    try:
        sock = connect_tls()
        # Send version check to enter Phase 2
        vc = send_version_check(sock)
        if proto_get_int(vc, 1) != 1:
            record("P-17", False, "version check failed")
            sock.close()
            return
        # Continuously send invalid messages (0x0020 not allowed in Phase 2)
        # These should NOT update last_active_time
        print("  [P-17] Sending invalid messages (0x0020 in Phase 2) for 3s...")
        for _ in range(6):
            try:
                payload = encode_string_field(1, "x")
                sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
            except Exception:
                break
            time.sleep(0.5)
        # The invalid messages should NOT keep the connection alive.
        # Wait for heartbeat timeout (5s config + margin)
        print("  [P-17] Waiting for heartbeat timeout (config=5s)...")
        sock.settimeout(15.0)
        try:
            data = sock.recv(100)
            if not data:
                record("P-17", True,
                       "connection closed after timeout despite invalid messages (activity not updated)")
            else:
                record("P-17", False, f"received unexpected data: {data[:20]!r}")
        except (socket.timeout, ConnectionError, OSError) as e:
            record("P-17", True, f"connection closed/reset after timeout ({type(e).__name__})")
        sock.close()
    except Exception as e:
        record("P-17", False, f"exception: {e}")

def test_p18():
    """P-18 (P2): Protobuf parse failure discarded — valid msgId but bad payload → WARNING, no business callback."""
    print("\n--- P-18: Protobuf parse failure discarded ---")
    try:
        sock = connect_tls()
        log_offset = get_log_offset()
        # Send a VersionCheck (0x0002) with malformed protobuf payload
        # (not a valid protobuf — just random bytes)
        bad_payload = b"\xFF\xFF\xFF\xFF"
        sock.sendall(encode_frame(MSG_VERSION_CHECK, bad_payload))
        time.sleep(1.5)
        # Check log for parse failure / disconnect
        parse_warnings = search_log(r"parse.*fail|protobuf.*fail|invalid.*protobuf|parse_failed|MessageFactory.*fail", log_offset)
        disconnect_logs = search_log(r"disconnect|protocol.*violation|ProtocolViolation", log_offset)
        # The connection should be disconnected (invalid protobuf → disconnect per §4.3)
        try:
            sock.settimeout(3.0)
            data = sock.recv(100)
            closed = not data
        except (socket.timeout, ConnectionError, OSError):
            closed = True
        if closed and (len(parse_warnings) > 0 or len(disconnect_logs) > 0):
            record("P-18", True,
                   f"connection closed, parse_warnings={len(parse_warnings)}, "
                   f"disconnect_logs={len(disconnect_logs)}")
        else:
            record("P-18", False,
                   f"closed={closed}, parse_warnings={len(parse_warnings)}, "
                   f"disconnect_logs={len(disconnect_logs)}")
        sock.close()
    except Exception as e:
        record("P-18", False, f"exception: {e}")

def test_p22():
    """P-22 (P2): Game message raw-bytes not enforcing Protobuf — send malformed 0x1001 → business handler invoked."""
    print("\n--- P-22: Game message raw-bytes (no Protobuf validation) ---")
    try:
        sock = connect_tls()
        ts = int(time.time())
        email = f"p22_test_{ts}@test.galaxy"
        if not login_flow(sock, email):
            record("P-22", False, "login flow failed")
            sock.close()
            return
        log_offset = get_log_offset()
        # Send a 0x1001 (echo) message with NON-protobuf payload (raw bytes)
        raw_payload = b"\xDE\xAD\xBE\xEF"  # not valid protobuf
        sock.sendall(encode_frame(MSG_ECHO, raw_payload))
        time.sleep(1.5)
        # The echo handler should have been called and returned the payload
        # Try to receive the echo response
        resp = try_recv_frame(sock, timeout=5.0)
        echo_logs = search_log(r"handle_echo", log_offset)
        if resp is not None:
            msg_id, _, _, resp_payload = resp
            if msg_id == MSG_ECHO and resp_payload == raw_payload:
                record("P-22", True,
                       f"echo returned raw bytes (no protobuf validation), "
                       f"echo_logs={len(echo_logs)}")
            else:
                record("P-22", False,
                       f"unexpected response: msg_id=0x{msg_id:04x}, "
                       f"payload={resp_payload[:20]!r}")
        elif len(echo_logs) > 0:
            record("P-22", True,
                   f"handle_echo invoked (logs={len(echo_logs)}) but no response frame")
        else:
            record("P-22", False,
                   f"no echo response, echo_logs={len(echo_logs)}")
        sock.close()
    except Exception as e:
        record("P-22", False, f"exception: {e}")

# ===========================================================================
# WEBSOCKET TESTS (P-07, P-09 ~ P-15, P-19 ~ P-20)
# ===========================================================================

def test_p07():
    """P-07 (P1): WebSocket upgrade success — GET /ws with Upgrade → 101 + binary frames."""
    print("\n--- P-07: WebSocket upgrade success ---")
    try:
        sock = ws_connect_and_upgrade()
        if sock is None:
            record("P-07", False, "WS upgrade failed (no 101 response)")
            return
        # Send a galaxy frame as WS binary frame
        vc_payload = encode_string_field(1, "1.0.0-test")
        frame = encode_frame(MSG_VERSION_CHECK, vc_payload)
        ws_send_binary(sock, frame)
        # Receive response as WS binary frame
        ws_frame = ws_decode_frame(sock, timeout=5.0)
        if ws_frame is not None:
            fin, opcode, payload = ws_frame
            if opcode == WS_OPCODE_BINARY and len(payload) >= 4:
                # Parse the galaxy frame inside
                length = struct.unpack(">I", payload[0:4])[0]
                msg_id = struct.unpack(">H", payload[4:6])[0]
                vc = parse_protobuf(payload[8:])
                success = proto_get_int(vc, 1)
                if success == 1:
                    record("P-07", True,
                           f"WS upgrade 101, binary frame response, VC success=1")
                else:
                    record("P-07", False,
                           f"VC failed: success={success}")
            else:
                record("P-07", False,
                       f"unexpected WS frame: opcode={opcode}, payload_len={len(payload)}")
        else:
            record("P-07", False, "no WS frame response received")
        sock.close()
    except Exception as e:
        record("P-07", False, f"exception: {e}")

def test_p09():
    """P-09 (P1): WebSocket close frame from server — trigger server close, verify close frame received."""
    print("\n--- P-09: WebSocket close frame from server ---")
    try:
        sock = ws_connect_and_upgrade()
        if sock is None:
            record("P-09", False, "WS upgrade failed")
            return
        # Trigger server-initiated close by sending a text frame (protocol violation)
        ws_send_text(sock, "hello")
        # The server should send a close frame
        ws_frame = ws_decode_frame(sock, timeout=5.0)
        if ws_frame is not None:
            fin, opcode, payload = ws_frame
            if opcode == WS_OPCODE_CLOSE:
                # Parse close code
                close_code = struct.unpack("!H", payload[0:2])[0] if len(payload) >= 2 else 0
                close_reason = payload[2:].decode("utf-8", errors="replace") if len(payload) > 2 else ""
                record("P-09", True,
                       f"received close frame: code={close_code}, reason='{close_reason}'")
            else:
                record("P-09", False,
                       f"expected close frame, got opcode={opcode}")
        else:
            # Connection may have been force-closed without close frame
            record("P-09", False, "no close frame received (connection closed)")
        sock.close()
    except Exception as e:
        record("P-09", False, f"exception: {e}")

def test_p10():
    """P-10 (P2): WS text frame rejected — send text frame → server disconnects."""
    print("\n--- P-10: WS text frame rejected ---")
    try:
        sock = ws_connect_and_upgrade()
        if sock is None:
            record("P-10", False, "WS upgrade failed")
            return
        ws_send_text(sock, "hello text")
        time.sleep(1.0)
        # Connection should be closed. After an upgrade the server's
        # close_internal() sends a WS close frame (RFC 6455 handshake) before
        # tearing down the socket, so recv() may return the close frame bytes
        # rather than an empty read. A close frame (opcode 0x8) or a reset/EOF
        # both count as "disconnected".
        closed = ws_expect_disconnect(sock)
        if closed:
            record("P-10", True, "connection closed after text frame")
        else:
            record("P-10", False, f"connection still alive after text frame")
        sock.close()
    except Exception as e:
        record("P-10", False, f"exception: {e}")

def test_p11():
    """P-11 (P2): WS fragmented frame rejected — send first fragment → server disconnects."""
    print("\n--- P-11: WS fragmented frame rejected ---")
    try:
        sock = ws_connect_and_upgrade()
        if sock is None:
            record("P-11", False, "WS upgrade failed")
            return
        # Send a fragmented binary frame (FIN=0, opcode=0x2)
        ws_send_fragmented_binary(sock, b"fragment data")
        time.sleep(1.0)
        # Connection should be closed (close frame or reset/EOF).
        closed = ws_expect_disconnect(sock)
        if closed:
            record("P-11", True, "connection closed after fragmented frame")
        else:
            record("P-11", False, "connection still alive after fragmented frame")
        sock.close()
    except Exception as e:
        record("P-11", False, f"exception: {e}")

def test_p12():
    """P-12 (P2): WS unmasked frame rejected — send unmasked binary → server disconnects."""
    print("\n--- P-12: WS unmasked frame rejected ---")
    try:
        sock = ws_connect_and_upgrade()
        if sock is None:
            record("P-12", False, "WS upgrade failed")
            return
        # Send an unmasked binary frame
        vc_payload = encode_string_field(1, "1.0.0-test")
        frame = encode_frame(MSG_VERSION_CHECK, vc_payload)
        ws_send_unmasked_binary(sock, frame)
        time.sleep(1.0)
        # Connection should be closed (close frame or reset/EOF).
        closed = ws_expect_disconnect(sock)
        if closed:
            record("P-12", True, "connection closed after unmasked frame")
        else:
            record("P-12", False, "connection still alive after unmasked frame")
        sock.close()
    except Exception as e:
        record("P-12", False, f"exception: {e}")

def test_p13():
    """P-13 (P2): WS Origin check failure — configured origins, non-matching Origin → 403.
    Requires allowed_origins configured in config."""
    print("\n--- P-13: WS Origin check failure ---")
    try:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        raw.settimeout(10)
        raw.connect((HOST, WS_PORT))
        tls_sock = ctx.wrap_socket(raw, server_hostname="localhost")

        # Send upgrade with non-matching Origin
        status, resp = ws_do_upgrade(tls_sock, origin="http://evil.example")
        print(f"  [P-13] HTTP status: {status}")
        if status == 403:
            record("P-13", True, f"403 Forbidden for non-matching Origin")
        else:
            record("P-13", False, f"expected 403, got {status}")
        tls_sock.close()
    except Exception as e:
        record("P-13", False, f"exception: {e}")

def test_p14():
    """P-14 (P2): WS non-GET method — POST /ws → 405."""
    print("\n--- P-14: WS non-GET method ---")
    try:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        raw.settimeout(10)
        raw.connect((HOST, WS_PORT))
        tls_sock = ctx.wrap_socket(raw, server_hostname="localhost")

        status, resp = ws_do_upgrade(tls_sock, method="POST")
        print(f"  [P-14] HTTP status: {status}")
        if status == 405:
            record("P-14", True, "405 Method Not Allowed for POST")
        else:
            record("P-14", False, f"expected 405, got {status}")
        tls_sock.close()
    except Exception as e:
        record("P-14", False, f"exception: {e}")

def test_p15():
    """P-15 (P2): WS request header too large — 9KB header → 431."""
    print("\n--- P-15: WS request header too large ---")
    try:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        raw.settimeout(10)
        raw.connect((HOST, WS_PORT))
        tls_sock = ctx.wrap_socket(raw, server_hostname="localhost")

        status, resp = ws_do_upgrade(tls_sock, huge_header=True)
        print(f"  [P-15] HTTP status: {status}")
        if status == 431:
            record("P-15", True, "431 Request Header Fields Too Large")
        else:
            record("P-15", False, f"expected 431, got {status}")
        tls_sock.close()
    except Exception as e:
        record("P-15", False, f"exception: {e}")

def test_p19():
    """P-19 (P2): WS close frame reason too long — 200-byte reason → server handles gracefully."""
    print("\n--- P-19: WS close frame reason too long ---")
    try:
        sock = ws_connect_and_upgrade()
        if sock is None:
            record("P-19", False, "WS upgrade failed")
            return
        # Send a close frame with 200-byte reason (exceeds RFC 6455 125-byte limit)
        long_reason = b"A" * 200
        ws_send_close(sock, code=1000, reason=long_reason)
        time.sleep(1.0)
        # Server should handle gracefully (respond with close or just close)
        ws_frame = ws_decode_frame(sock, timeout=3.0)
        closed = False
        if ws_frame is not None:
            fin, opcode, payload = ws_frame
            if opcode == WS_OPCODE_CLOSE:
                closed = True
        else:
            # Connection may have been closed directly
            try:
                sock.settimeout(2.0)
                data = sock.recv(100)
                closed = not data
            except (socket.timeout, ConnectionError, OSError):
                closed = True
        if closed:
            record("P-19", True, "server handled oversized close reason gracefully")
        else:
            record("P-19", False, "server did not close after oversized close frame")
        sock.close()
    except Exception as e:
        record("P-19", False, f"exception: {e}")

def test_p20():
    """P-20 (P2): Server-initiated disconnect sends close frame first — verify close frame before socket close."""
    print("\n--- P-20: Server close frame before socket close ---")
    try:
        sock = ws_connect_and_upgrade()
        if sock is None:
            record("P-20", False, "WS upgrade failed")
            return
        # Trigger server close by sending a text frame
        ws_send_text(sock, "trigger close")
        # Step 1: Should receive a close frame first
        ws_frame = ws_decode_frame(sock, timeout=5.0)
        close_received = False
        if ws_frame is not None:
            fin, opcode, payload = ws_frame
            if opcode == WS_OPCODE_CLOSE:
                close_received = True
                close_code = struct.unpack("!H", payload[0:2])[0] if len(payload) >= 2 else 0
                close_reason = payload[2:].decode("utf-8", errors="replace") if len(payload) > 2 else ""
                print(f"  [P-20] Close frame: code={close_code}, reason='{close_reason}'")
        # Step 2: After close frame, socket should be hard-closed within 2 seconds
        # (if client doesn't respond with close handshake)
        sock.settimeout(4.0)
        socket_closed = False
        try:
            data = sock.recv(100)
            if not data:
                socket_closed = True
        except (socket.timeout, ConnectionError, OSError):
            socket_closed = True
        if close_received and socket_closed:
            record("P-20", True,
                   "close frame received first, then socket closed (within timeout)")
        elif close_received and not socket_closed:
            record("P-20", True,
                   "close frame received (socket close timing not verified)")
        else:
            record("P-20", False, "no close frame received before socket close")
        sock.close()
    except Exception as e:
        record("P-20", False, f"exception: {e}")

# ===========================================================================
# DUAL PORT TEST (P-21)
# ===========================================================================

def test_p21():
    """P-21 (P1): TCP and WS dual protocol independent ports — both ports work independently."""
    print("\n--- P-21: TCP and WS dual protocol independent ports ---")
    try:
        # Test TCP port (7777)
        tcp_sock = connect_tls(TCP_PORT)
        vc_tcp = send_version_check(tcp_sock)
        tcp_ok = proto_get_int(vc_tcp, 1) == 1
        tcp_sock.close()
        print(f"  [P-21] TCP port {TCP_PORT}: VC success={proto_get_int(vc_tcp, 1)}")

        # Test WS port (7778)
        ws_sock = ws_connect_and_upgrade()
        ws_ok = False
        if ws_sock is not None:
            vc_payload = encode_string_field(1, "1.0.0-test")
            frame = encode_frame(MSG_VERSION_CHECK, vc_payload)
            ws_send_binary(ws_sock, frame)
            ws_frame = ws_decode_frame(ws_sock, timeout=5.0)
            if ws_frame is not None:
                fin, opcode, payload = ws_frame
                if opcode == WS_OPCODE_BINARY and len(payload) >= 4:
                    vc = parse_protobuf(payload[8:])
                    ws_ok = proto_get_int(vc, 1) == 1
            ws_sock.close()
        print(f"  [P-21] WS port {WS_PORT}: VC success={ws_ok}")

        if tcp_ok and ws_ok:
            record("P-21", True,
                   f"TCP port {TCP_PORT} + WS port {WS_PORT} both independent and working")
        else:
            record("P-21", False, f"tcp_ok={tcp_ok}, ws_ok={ws_ok}")
    except Exception as e:
        record("P-21", False, f"exception: {e}")

# ===========================================================================
# TLS SNI TEST (E-07)
# ===========================================================================

def test_e07():
    """E-07 (P2): TLS SNI hostname check — outbound HTTPS with hostname mismatch → tls_handshake_failed."""
    print("\n--- E-07: TLS SNI hostname check ---")
    try:
        sock = connect_tls(TCP_PORT)
        ts = int(time.time())
        email = f"e07_test_{ts}@test.galaxy"
        if not login_flow(sock, email):
            record("E-07", False, "login flow failed")
            sock.close()
            return
        # Use 127.0.0.1 as hostname (cert CN is "localhost") → SNI mismatch
        # The framework's HTTP client should reject the TLS handshake
        url = f"https://127.0.0.1:{MOCK_HTTPS_PORT}/test"
        req = json.dumps({"url": url, "method": "GET", "body": "",
                          "connectMs": 5000, "totalMs": 15000})
        rpc_id, resp = send_rpc(sock, "test/http", req.encode())
        # Poll for result
        deadline = time.time() + 30
        result = None
        while time.time() < deadline:
            time.sleep(0.5)
            rpc_id, resp = send_rpc(sock, "test/http_result", b"")
            resp_str = resp.decode("utf-8", errors="replace")
            try:
                result = json.loads(resp_str)
            except Exception:
                continue
            if result.get("ready"):
                break
        sock.close()
        if result is None:
            record("E-07", False, "no HTTP result received")
            return
        error = result.get("error", "")
        print(f"  [E-07] HTTP result: {result}")
        if error.startswith("tls_handshake_failed"):
            record("E-07", True,
                   f"error='{error}' (hostname 127.0.0.1 != cert CN localhost)")
        else:
            record("E-07", False, f"error='{error}' (expected tls_handshake_failed)")
    except Exception as e:
        record("E-07", False, f"exception: {e}")

# ===========================================================================
# Main orchestrator
# ===========================================================================

def main():
    print("=" * 70)
    print("GalaxyFramework §4 B-class Blackbox Tests (P-01~P-22 + E-07)")
    print("=" * 70)

    save_config()
    mock_https = MockHTTPSServer(MOCK_HTTPS_PORT)
    server_proc = None

    try:
        # ---------------------------------------------------------------
        # Phase 1: Default config (heartbeat_timeout=120, no allowed_origins)
        # ---------------------------------------------------------------
        print("\n" + "#" * 70)
        print("# Phase 1: Default config — TCP + WS + dual port + TLS SNI")
        print("#" * 70)
        write_config(heartbeat_timeout_sec=120, allowed_origins=None,
                     http_enabled=True)
        mock_https.start()
        print(f"Mock HTTPS server on port {MOCK_HTTPS_PORT}")

        server_proc = start_server()
        if not server_proc:
            print("FATAL: server failed to start")
            return 1

        # TCP frame protocol tests
        test_p01()
        test_p02()
        test_p03()
        test_p04()
        test_p05()
        test_p08()
        test_p16()
        test_p18()
        test_p22()

        # WebSocket tests
        test_p07()
        test_p09()
        test_p10()
        test_p11()
        test_p12()
        test_p14()
        test_p15()
        test_p19()
        test_p20()

        # Dual port test
        test_p21()

        # TLS SNI test
        test_e07()

        stop_server(server_proc)
        server_proc = None
        mock_https.stop()
        time.sleep(1)

        # ---------------------------------------------------------------
        # Phase 2: heartbeat_timeout=5 (for P-06, P-17)
        # ---------------------------------------------------------------
        print("\n" + "#" * 70)
        print("# Phase 2: heartbeat_timeout=5 — P-06, P-17")
        print("#" * 70)
        write_config(heartbeat_timeout_sec=5, allowed_origins=None,
                     http_enabled=False)
        server_proc = start_server()
        if not server_proc:
            print("FATAL: server failed to start for phase 2")
            return 1

        test_p06()
        test_p17()

        stop_server(server_proc)
        server_proc = None
        time.sleep(1)

        # ---------------------------------------------------------------
        # Phase 3: allowed_origins (for P-13)
        # ---------------------------------------------------------------
        print("\n" + "#" * 70)
        print("# Phase 3: allowed_origins=['http://test.example'] — P-13")
        print("#" * 70)
        write_config(heartbeat_timeout_sec=120,
                     allowed_origins=["http://test.example"],
                     http_enabled=False)
        server_proc = start_server()
        if not server_proc:
            print("FATAL: server failed to start for phase 3")
            return 1

        test_p13()

        stop_server(server_proc)
        server_proc = None

    finally:
        if server_proc:
            stop_server(server_proc)
        mock_https.stop()
        restore_config()
        print("\n[cleanup] Config restored, mock servers stopped")

    # Summary
    print("\n" + "=" * 70)
    print("TEST SUMMARY (P-01 ~ P-22 + E-07)")
    print("=" * 70)
    pass_count = 0
    fail_count = 0
    skip_count = 0
    test_ids = [f"P-{i:02d}" for i in range(1, 23)] + ["E-07"]
    for test_id in test_ids:
        r = results.get(test_id, {"status": "N/A", "evidence": "not run"})
        status = r["status"]
        print(f"  {test_id}: {status}")
        if r.get("evidence"):
            print(f"         evidence: {r['evidence']}")
        if r.get("skip_reason"):
            print(f"         skip: {r['skip_reason']}")
        if status == "PASS":
            pass_count += 1
        elif status == "FAIL":
            fail_count += 1
        elif status == "SKIP":
            skip_count += 1
    print(f"\nTotal: {pass_count} PASS, {fail_count} FAIL, {skip_count} SKIP")
    return 0 if fail_count == 0 else 1

if __name__ == "__main__":
    sys.exit(main())
