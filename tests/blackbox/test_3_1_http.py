#!/usr/bin/env python3
"""
GalaxyFramework §3.1 H-01~H-11 HTTP client blackbox tests.

Protocol frame format (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
  length field value = 2 + 1 + 1 + N (excludes its own 4 bytes)
  serType = 0 (Protobuf), flags = 0

Test phases:
  Phase 1 (H-02): http_enabled=false
  Phase 2 (H-01,H-03,H-04,H-06,H-08,H-09,H-10,H-11): http_enabled=true, defaults
  Phase 3 (H-05): http_enabled=true, http_max_response_size=1MB
  Phase 4 (H-07): http_enabled=true, http_max_concurrent=2
"""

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
PORT = 7777
MOCK_HTTP_PORT = 19999
MOCK_HTTPS_PORT = 19998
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
    repo = os.path.dirname(os.path.dirname(here))     # tests/blackbox -> repo root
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
                # Prefer a build whose name matches BUILD_FLAVOUR when set.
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
          "(install-*/{triplet}/).")
    print("Set GALAXY_SERVER_DIR, e.g.:")
    print("  export GALAXY_SERVER_DIR=/c/dev/GalaxyFramework/"
          "install-release/windows-x64-mingw")
    print("  # or a native Windows path: "
          "D:/trae_project/GalaxyFramework/install-release/windows-x64-mingw")
    sys.exit(2)

SERVER_BIN    = _pick_server_bin(SERVER_DIR)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
CONFIG_PATH = os.path.join(SERVER_DIR, "config", "server.json")
LOG_FILE = os.path.join(SERVER_DIR, "logs", "server.log")
CERT_CRT = os.path.join(SERVER_DIR, "certs", "server.crt")
CERT_KEY = os.path.join(SERVER_DIR, "certs", "server.key")
SERVER_BIN = _pick_server_bin(SERVER_DIR)
ORIGINAL_CONFIG = None  # saved for restore

# Message IDs
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_RPC = 0x0F00

# Error codes
ERR_SUCCESS = 0
ERR_EMAIL_EXISTS = 1003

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

# ---------------------------------------------------------------------------
# Frame encoding / decoding
# ---------------------------------------------------------------------------

def encode_frame(msg_id, payload, flags=0, ser_type=0):
    length = 2 + 1 + 1 + len(payload)
    header = struct.pack(">IHBB", length, msg_id, flags, ser_type)
    return header + payload

def recv_exact(sock, n):
    data = bytearray()
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("connection closed while reading")
        data.extend(chunk)
    return bytes(data)

def recv_frame(sock, timeout=30.0):
    sock.settimeout(timeout)
    header = recv_exact(sock, 4)
    length = struct.unpack(">I", header)[0]
    body = recv_exact(sock, length)
    msg_id = struct.unpack(">H", body[0:2])[0]
    flags = body[2]
    ser_type = body[3]
    payload = body[4:]
    return msg_id, flags, ser_type, payload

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

def connect_tls():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    raw.settimeout(15)
    raw.connect((HOST, PORT))
    ssock = ctx.wrap_socket(raw, server_hostname="localhost")
    return ssock

# ---------------------------------------------------------------------------
# High-level protocol helpers
# ---------------------------------------------------------------------------

def send_version_check(sock, version="1.0.0-test"):
    payload = encode_string_field(1, version)
    sock.sendall(encode_frame(MSG_VERSION_CHECK, payload))
    msg_id, _, _, resp_payload = recv_frame(sock)
    return parse_protobuf(resp_payload)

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

def send_rpc(sock, rpc_id, payload=b""):
    rpc_payload = encode_rpc_payload(rpc_id, payload)
    sock.sendall(encode_frame(MSG_RPC, rpc_payload))
    msg_id, _, _, resp_payload = recv_frame(sock, timeout=60.0)
    return decode_rpc_payload(resp_payload)

def login_flow(sock, email):
    """Perform version_check -> register -> login. Returns True on success."""
    vc = send_version_check(sock)
    if proto_get_int(vc, 1) != 1:
        print(f"  [flow] VersionCheck failed: success={proto_get_int(vc, 1)}")
        return False
    reg = send_register(sock, email)
    reg_err = proto_get_int(reg, 1)
    if reg_err not in (ERR_SUCCESS, ERR_EMAIL_EXISTS):
        print(f"  [flow] Register failed: error_code={reg_err}")
        return False
    login = send_login(sock, email)
    login_err = proto_get_int(login, 1)
    if login_err != ERR_SUCCESS:
        print(f"  [flow] Login failed: error_code={login_err}")
        return False
    return True

def do_http_request(sock, url, method="GET", body="", connectMs=3000,
                    totalMs=10000, headerName="", headerValue=""):
    """Send test/http RPC, then poll test/http_result until ready."""
    req = {"url": url, "method": method, "body": body,
           "connectMs": connectMs, "totalMs": totalMs}
    if headerName:
        req["headerName"] = headerName
        req["headerValue"] = headerValue
    payload = json.dumps(req)
    rpc_id, resp = send_rpc(sock, "test/http", payload.encode())
    # Poll for result
    deadline = time.time() + max(30, (totalMs / 1000) + 15)
    while time.time() < deadline:
        time.sleep(0.5)
        rpc_id, resp = send_rpc(sock, "test/http_result", b"")
        resp_str = resp.decode("utf-8", errors="replace")
        try:
            result = json.loads(resp_str)
        except Exception:
            continue
        if result.get("ready"):
            return result
    return {"ready": False, "error": "poll_timeout", "statusCode": 0, "bodyLen": 0}

# ---------------------------------------------------------------------------
# Mock HTTP server (plain HTTP)
# ---------------------------------------------------------------------------

class MockState:
    """Thread-safe shared state for the mock HTTP server."""
    def __init__(self):
        self.lock = threading.Lock()
        self.requests = []

    def record(self, method, path, headers, body):
        with self.lock:
            self.requests.append({
                "method": method, "path": path,
                "headers": dict(headers), "body": body,
            })

    def get_last(self):
        with self.lock:
            return self.requests[-1] if self.requests else None

    def count(self):
        with self.lock:
            return len(self.requests)

    def clear(self):
        with self.lock:
            self.requests.clear()

    def get_all(self):
        with self.lock:
            return list(self.requests)

mock_state = MockState()

class MockHTTPHandler(BaseHTTPRequestHandler):
    """Mock HTTP handler with path-based routing for different test scenarios."""

    def log_message(self, format, *args):
        pass

    def _record_request(self):
        content_length = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(content_length) if content_length > 0 else b""
        headers = {k: v for k, v in self.headers.items()}
        mock_state.record(self.command, self.path, headers, body)
        return body

    def _handle(self):
        body = self._record_request()
        path = self.path

        if path.startswith("/get"):
            resp = b"hello"
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(resp)))
            self.end_headers()
            self.wfile.write(resp)
        elif path.startswith("/large"):
            chunk = b"A" * (2 * 1024 * 1024)  # 2MB actual body
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(20 * 1024 * 1024))
            self.end_headers()
            try:
                self.wfile.write(chunk)
                self.wfile.flush()
            except Exception:
                pass
        elif path.startswith("/slow"):
            time.sleep(3.0)
            resp = b"slow_response"
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(resp)))
            self.end_headers()
            self.wfile.write(resp)
        elif path.startswith("/never"):
            time.sleep(60.0)
            self.send_response(200)
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path.startswith("/method") or path.startswith("/header"):
            resp_data = json.dumps({
                "method": self.command,
                "path": self.path,
                "headers": {k: v for k, v in self.headers.items()},
            }).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(resp_data)))
            self.end_headers()
            self.wfile.write(resp_data)
        else:
            self.send_response(200)
            self.send_header("Content-Length", "2")
            self.end_headers()
            self.wfile.write(b"ok")

    def do_GET(self):
        self._handle()

    def do_POST(self):
        self._handle()

    def do_PUT(self):
        self._handle()

    def do_DELETE(self):
        self._handle()

class MockHTTPServer:
    """Wrapper to start/stop the mock HTTP server in a background thread."""
    def __init__(self, port=MOCK_HTTP_PORT):
        self.port = port
        self.httpd = None
        self.thread = None

    def start(self):
        self.httpd = ThreadingHTTPServer((HOST, self.port), MockHTTPHandler)
        self.httpd.daemon_threads = True
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    def stop(self):
        if self.httpd:
            self.httpd.shutdown()
            self.httpd.server_close()

# ---------------------------------------------------------------------------
# Mock HTTPS server (self-signed cert for H-03/H-08)
# ---------------------------------------------------------------------------

class MockHTTPSServer:
    """Minimal HTTPS server presenting the self-signed cert.
    The TLS handshake is expected to fail on the client side (verify_peer=true
    or hostname mismatch). The server just needs to present the certificate."""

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
            # Handle in-line (handshake expected to fail quickly)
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
        except ssl.SSLError:
            conn.close()
            return
        except Exception:
            conn.close()
            return
        try:
            data = ssl_conn.recv(4096)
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
        with open(CONFIG_PATH, "w", encoding="utf-8") as f:
            f.write(ORIGINAL_CONFIG)

def write_config(http_enabled=True, http_max_concurrent=100,
                 http_max_response_size=16777216, http_https_verify_peer=True,
                 shutdown_timeout_sec=3600):
    """Write server.json with the given HTTP settings, preserving other fields."""
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    config.setdefault("server", {})["http_enabled"] = http_enabled
    config.setdefault("server", {})["http_max_concurrent"] = http_max_concurrent
    config.setdefault("server", {})["http_max_response_size"] = http_max_response_size
    config.setdefault("server", {})["http_https_verify_peer"] = http_https_verify_peer
    config.setdefault("server", {})["shutdown_timeout_sec"] = shutdown_timeout_sec
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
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
    """Stop the server gracefully via SIGTERM."""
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
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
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
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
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

# ---------------------------------------------------------------------------
# Test functions
# ---------------------------------------------------------------------------

def test_h02():
    """H-02 (P1): HTTP disabled — http_enabled=false -> error='http_disabled'."""
    print("\n" + "=" * 70)
    print("H-02 (P1): HTTP disabled — http_enabled=false -> error='http_disabled'")
    print("=" * 70)
    ts = int(time.time())
    email = f"h02_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        print(f"  [H-02] TLS connected")
        if not login_flow(sock, email):
            record("H-02", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-02] Login OK")
        url = f"http://localhost:{MOCK_HTTP_PORT}/get"
        result = do_http_request(sock, url, method="GET", connectMs=3000, totalMs=10000)
        print(f"  [H-02] http_result: {result}")
        sock.close()
        error = result.get("error", "")
        if error == "http_disabled":
            record("H-02", True, f"error='{error}' (expected http_disabled)")
        else:
            record("H-02", False, f"error='{error}' (expected http_disabled)")
    except Exception as e:
        print(f"  [H-02] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-02", False, f"exception: {e}")

def test_h01():
    """H-01 (P1): HTTP GET request — Mock Server returns 200 -> statusCode=200."""
    print("\n" + "=" * 70)
    print("H-01 (P1): HTTP GET request — Mock Server returns 200 -> statusCode=200")
    print("=" * 70)
    ts = int(time.time())
    email = f"h01_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-01", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-01] Login OK")
        mock_state.clear()
        url = f"http://localhost:{MOCK_HTTP_PORT}/get"
        result = do_http_request(sock, url, method="GET", connectMs=3000, totalMs=10000)
        print(f"  [H-01] http_result: {result}")
        sock.close()
        status_code = result.get("statusCode", 0)
        mock_rec = mock_state.get_last()
        mock_method = mock_rec.get("method", "") if mock_rec else ""
        print(f"  [H-01] Mock server recorded: method={mock_method}, count={mock_state.count()}")
        if status_code == 200 and mock_method == "GET":
            record("H-01", True, f"statusCode={status_code}, mock received GET")
        else:
            record("H-01", False, f"statusCode={status_code}, mock_method={mock_method}")
    except Exception as e:
        print(f"  [H-01] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-01", False, f"exception: {e}")

def test_h04():
    """H-04 (P1): Connect timeout — connectTimeoutMs=1000 -> 'connect_timeout'."""
    print("\n" + "=" * 70)
    print("H-04 (P1): Connect timeout — connectTimeoutMs=1000 -> error='connect_timeout'")
    print("=" * 70)
    ts = int(time.time())
    email = f"h04_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-04", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-04] Login OK")
        log_offset = get_log_offset()
        # Use non-routable IP (TEST-NET-1, RFC 5737) to trigger true connect timeout.
        url = "http://192.0.2.1:80/test"
        result = do_http_request(sock, url, method="GET", connectMs=1000, totalMs=5000)
        print(f"  [H-04] http_result: {result}")
        sock.close()
        error = result.get("error", "")
        if error == "connect_timeout":
            record("H-04", True, f"error='{error}' (connect timer fired after 1000ms)")
        elif error.startswith("connect_failed"):
            record("H-04", False,
                   f"error='{error}' (expected connect_timeout; host 192.0.2.1 "
                   f"immediately unreachable in this environment)")
        else:
            record("H-04", False, f"error='{error}' (expected connect_timeout)")
    except Exception as e:
        print(f"  [H-04] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-04", False, f"exception: {e}")

def test_h05():
    """H-05 (P1): Response too large — 20MB response, 1MB limit -> 'response_too_large'."""
    print("\n" + "=" * 70)
    print("H-05 (P1): Response too large — 20MB response, 1MB limit -> 'response_too_large'")
    print("=" * 70)
    ts = int(time.time())
    email = f"h05_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-05", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-05] Login OK")
        mock_state.clear()
        url = f"http://localhost:{MOCK_HTTP_PORT}/large"
        result = do_http_request(sock, url, method="GET", connectMs=3000, totalMs=15000)
        print(f"  [H-05] http_result: {result}")
        sock.close()
        error = result.get("error", "")
        if error == "response_too_large":
            record("H-05", True, f"error='{error}' (20MB response, 1MB limit enforced)")
        else:
            record("H-05", False, f"error='{error}' (expected response_too_large)")
    except Exception as e:
        print(f"  [H-05] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-05", False, f"exception: {e}")

def test_h06():
    """H-06 (P2): Total timeout — slow server, totalTimeoutMs=1000 -> 'timeout'."""
    print("\n" + "=" * 70)
    print("H-06 (P2): Total timeout — slow server, totalTimeoutMs=1000 -> 'timeout'")
    print("=" * 70)
    ts = int(time.time())
    email = f"h06_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-06", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-06] Login OK")
        url = f"http://localhost:{MOCK_HTTP_PORT}/slow"
        result = do_http_request(sock, url, method="GET", connectMs=5000, totalMs=1000)
        print(f"  [H-06] http_result: {result}")
        sock.close()
        error = result.get("error", "")
        if error == "timeout":
            record("H-06", True, f"error='{error}' (total timer fired after 1000ms)")
        else:
            record("H-06", False, f"error='{error}' (expected timeout)")
    except Exception as e:
        print(f"  [H-06] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-06", False, f"exception: {e}")

def test_h09():
    """H-09 (P2): Invalid URL port — port=0 or 70000 -> 'invalid_url'."""
    print("\n" + "=" * 70)
    print("H-09 (P2): Invalid URL port — port=0 or 70000 -> 'invalid_url'")
    print("=" * 70)
    ts = int(time.time())
    email = f"h09_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-09", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-09] Login OK")
        url1 = "http://localhost:0/test"
        result1 = do_http_request(sock, url1, method="GET", connectMs=1000, totalMs=3000)
        print(f"  [H-09] port=0 result: {result1}")
        url2 = "http://localhost:70000/test"
        result2 = do_http_request(sock, url2, method="GET", connectMs=1000, totalMs=3000)
        print(f"  [H-09] port=70000 result: {result2}")
        sock.close()
        err1 = result1.get("error", "")
        err2 = result2.get("error", "")
        if err1 == "invalid_url" and err2 == "invalid_url":
            record("H-09", True, f"port=0 -> '{err1}', port=70000 -> '{err2}'")
        else:
            record("H-09", False,
                   f"port=0 -> '{err1}', port=70000 -> '{err2}' (expected both invalid_url)")
    except Exception as e:
        print(f"  [H-09] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-09", False, f"exception: {e}")

def test_h10():
    """H-10 (P2): POST/PUT/DELETE methods — verify mock server receives each method."""
    print("\n" + "=" * 70)
    print("H-10 (P2): POST/PUT/DELETE methods — mock server records each method")
    print("=" * 70)
    ts = int(time.time())
    email = f"h10_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-10", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-10] Login OK")
        methods_ok = {}
        for method in ["POST", "PUT", "DELETE"]:
            mock_state.clear()
            url = f"http://localhost:{MOCK_HTTP_PORT}/method"
            body = f"body_{method}"
            result = do_http_request(sock, url, method=method, body=body,
                                     connectMs=3000, totalMs=10000)
            status_code = result.get("statusCode", 0)
            mock_rec = mock_state.get_last()
            mock_method = mock_rec.get("method", "") if mock_rec else ""
            mock_body = mock_rec.get("body", b"") if mock_rec else b""
            if isinstance(mock_body, bytes):
                mock_body = mock_body.decode("utf-8", errors="replace")
            print(f"  [H-10] {method}: statusCode={status_code}, "
                  f"mock_method={mock_method}, mock_body={mock_body}")
            methods_ok[method] = (status_code == 200 and mock_method == method
                                  and mock_body == f"body_{method}")
        sock.close()
        if all(methods_ok.values()):
            record("H-10", True, f"POST/PUT/DELETE all verified: {methods_ok}")
        else:
            record("H-10", False, f"method verification: {methods_ok}")
    except Exception as e:
        print(f"  [H-10] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-10", False, f"exception: {e}")

def test_h11():
    """H-11 (P2): Header passthrough — custom header received by mock server."""
    print("\n" + "=" * 70)
    print("H-11 (P2): Header passthrough — custom header received by mock server")
    print("=" * 70)
    ts = int(time.time())
    email = f"h11_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-11", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-11] Login OK")
        mock_state.clear()
        url = f"http://localhost:{MOCK_HTTP_PORT}/header"
        header_name = "X-Test-Header"
        header_value = "test-value-12345"
        result = do_http_request(sock, url, method="GET", connectMs=3000, totalMs=10000,
                                 headerName=header_name, headerValue=header_value)
        print(f"  [H-11] http_result: {result}")
        status_code = result.get("statusCode", 0)
        mock_rec = mock_state.get_last()
        mock_headers = mock_rec.get("headers", {}) if mock_rec else {}
        print(f"  [H-11] Mock headers: {mock_headers}")
        sock.close()
        received_value = None
        for k, v in mock_headers.items():
            if k.lower() == header_name.lower():
                received_value = v
                break
        if status_code == 200 and received_value == header_value:
            record("H-11", True,
                   f"statusCode={status_code}, header '{header_name}'='{received_value}' received")
        else:
            record("H-11", False,
                   f"statusCode={status_code}, received_value='{received_value}' "
                   f"(expected '{header_value}')")
    except Exception as e:
        print(f"  [H-11] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-11", False, f"exception: {e}")

def test_h03():
    """H-03 (P1): HTTPS cert verification failure — verify_peer=true, self-signed."""
    print("\n" + "=" * 70)
    print("H-03 (P1): HTTPS cert verification failure — verify_peer=true, self-signed")
    print("=" * 70)
    ts = int(time.time())
    email = f"h03_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-03", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-03] Login OK")
        log_offset = get_log_offset()
        url = f"https://localhost:{MOCK_HTTPS_PORT}/test"
        result = do_http_request(sock, url, method="GET", connectMs=5000, totalMs=15000)
        print(f"  [H-03] http_result: {result}")
        sock.close()
        error = result.get("error", "")
        if error.startswith("tls_handshake_failed"):
            record("H-03", True,
                   f"error='{error}' (self-signed cert rejected by verify_peer=true)")
        else:
            record("H-03", False, f"error='{error}' (expected tls_handshake_failed)")
    except Exception as e:
        print(f"  [H-03] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-03", False, f"exception: {e}")

def test_h08():
    """H-08 (P2): SNI hostname mismatch — CN=localhost, request 127.0.0.1."""
    print("\n" + "=" * 70)
    print("H-08 (P2): SNI hostname mismatch — CN=localhost, request 127.0.0.1")
    print("=" * 70)
    ts = int(time.time())
    email = f"h08_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-08", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-08] Login OK")
        log_offset = get_log_offset()
        url = f"https://127.0.0.1:{MOCK_HTTPS_PORT}/test"
        result = do_http_request(sock, url, method="GET", connectMs=5000, totalMs=15000)
        print(f"  [H-08] http_result: {result}")
        sock.close()
        error = result.get("error", "")
        if error.startswith("tls_handshake_failed"):
            record("H-08", True,
                   f"error='{error}' (hostname 127.0.0.1 != cert CN localhost)")
        else:
            record("H-08", False, f"error='{error}' (expected tls_handshake_failed)")
    except Exception as e:
        print(f"  [H-08] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-08", False, f"exception: {e}")

def test_h07():
    """H-07 (P2): Concurrency limit — http_max_concurrent=2, 20 requests -> too_many_requests."""
    print("\n" + "=" * 70)
    print("H-07 (P2): Concurrency limit — http_max_concurrent=2, 20 concurrent requests")
    print("=" * 70)
    ts = int(time.time())
    email = f"h07_test_{ts}@test.galaxy"
    try:
        sock = connect_tls()
        if not login_flow(sock, email):
            record("H-07", False, "login flow failed")
            sock.close()
            return
        print(f"  [H-07] Login OK")
        log_offset = get_log_offset()
        url = f"http://localhost:{MOCK_HTTP_PORT}/never"
        req_json = json.dumps({"url": url, "method": "GET", "body": "",
                               "connectMs": 3000, "totalMs": 70000})
        initiated_count = 0
        for i in range(20):
            try:
                rpc_id, resp = send_rpc(sock, "test/http", req_json.encode())
                resp_str = resp.decode("utf-8", errors="replace")
                if "initiated" in resp_str:
                    initiated_count += 1
            except Exception as e:
                print(f"  [H-07] RPC {i} exception: {e}")
                break
        print(f"  [H-07] Sent {initiated_count} RPCs (all should return 'initiated')")
        time.sleep(3.0)
        sock.close()
        reject_logs = search_log(r'concurrency limit reached', log_offset)
        tmr_callbacks = search_log(r'error="too_many_requests"', log_offset)
        print(f"  [H-07] Log: 'concurrency limit reached' entries={len(reject_logs)}, "
              f"'too_many_requests' callbacks={len(tmr_callbacks)}")
        if len(reject_logs) > 0 and len(tmr_callbacks) > 0:
            record("H-07", True,
                   f"{len(reject_logs)} reject log(s), {len(tmr_callbacks)} too_many_requests callback(s)")
        else:
            tmr_any = search_log(r'too_many_requests', log_offset)
            print(f"  [H-07] Any 'too_many_requests' in log: {len(tmr_any)}")
            if len(tmr_any) > 0:
                record("H-07", True,
                       f"Found {len(tmr_any)} 'too_many_requests' log entries")
            else:
                record("H-07", False,
                       f"No 'too_many_requests' in log (reject_logs={len(reject_logs)}, "
                       f"tmr_callbacks={len(tmr_callbacks)})")
    except Exception as e:
        print(f"  [H-07] EXCEPTION: {e}")
        import traceback
        traceback.print_exc()
        record("H-07", False, f"exception: {e}")

# ---------------------------------------------------------------------------
# Main orchestrator
# ---------------------------------------------------------------------------

def main():
    print("=" * 70)
    print("GalaxyFramework §3.1 H-01~H-11 HTTP Client Blackbox Tests")
    print("=" * 70)

    save_config()

    mock_http = MockHTTPServer(MOCK_HTTP_PORT)
    mock_https = MockHTTPSServer(MOCK_HTTPS_PORT)
    mock_http.start()
    mock_https.start()
    print(f"Mock HTTP server on port {MOCK_HTTP_PORT}")
    print(f"Mock HTTPS server on port {MOCK_HTTPS_PORT} (self-signed cert)")

    server_proc = None
    try:
        # Phase 1: H-02 (http_enabled=false)
        print("\n" + "#" * 70)
        print("# Phase 1: H-02 (http_enabled=false)")
        print("#" * 70)
        write_config(http_enabled=False)
        server_proc = start_server()
        if server_proc:
            test_h02()
            stop_server(server_proc)
            server_proc = None
        time.sleep(1)

        # Phase 2: defaults (verify_peer=true, max_concurrent=100, max_response=16MB)
        print("\n" + "#" * 70)
        print("# Phase 2: H-01,H-03,H-04,H-06,H-08,H-09,H-10,H-11 (defaults)")
        print("#" * 70)
        write_config(http_enabled=True, http_max_concurrent=100,
                     http_max_response_size=16777216, http_https_verify_peer=True)
        server_proc = start_server()
        if server_proc:
            test_h01()
            test_h03()
            test_h04()
            test_h06()
            test_h08()
            test_h09()
            test_h10()
            test_h11()
            stop_server(server_proc)
            server_proc = None
        time.sleep(1)

        # Phase 3: H-05 (http_max_response_size=1MB)
        print("\n" + "#" * 70)
        print("# Phase 3: H-05 (http_max_response_size=1MB)")
        print("#" * 70)
        write_config(http_enabled=True, http_max_concurrent=100,
                     http_max_response_size=1048576, http_https_verify_peer=True)
        server_proc = start_server()
        if server_proc:
            test_h05()
            stop_server(server_proc)
            server_proc = None
        time.sleep(1)

        # Phase 4: H-07 (http_max_concurrent=2)
        print("\n" + "#" * 70)
        print("# Phase 4: H-07 (http_max_concurrent=2)")
        print("#" * 70)
        write_config(http_enabled=True, http_max_concurrent=2,
                     http_max_response_size=16777216, http_https_verify_peer=True)
        server_proc = start_server()
        if server_proc:
            test_h07()
            stop_server(server_proc)
            server_proc = None

    finally:
        if server_proc:
            stop_server(server_proc)
        mock_http.stop()
        mock_https.stop()
        restore_config()
        print("\n[cleanup] Config restored, mock servers stopped")

    # Summary
    print("\n" + "=" * 70)
    print("TEST SUMMARY (H-01 ~ H-11)")
    print("=" * 70)
    pass_count = 0
    fail_count = 0
    skip_count = 0
    for test_id in ["H-01", "H-02", "H-03", "H-04", "H-05", "H-06",
                    "H-07", "H-08", "H-09", "H-10", "H-11"]:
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
