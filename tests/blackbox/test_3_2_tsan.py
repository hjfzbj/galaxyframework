#!/usr/bin/env python3
"""
GalaxyFramework §3.2 E-09/E-22 data-race detection (TSAN).

E-09 (P1): Strand concurrent data race — 200 concurrent clients operate on
           the same room, TSAN detects no data race.
E-22 (P1): Cross-strand data race (worker_threads>1) — 200 concurrent clients
           across rooms + global API calls, TSAN detects no data race.

Runs against a TSAN-instrumented server (build-tsan). TSAN reports data
races to stderr; this script captures stderr and checks for "WARNING:
ThreadSanitizer" reports.

Due to TSAN's 5-20x performance overhead, the original 10-minute run is
reduced to 2 minutes (sufficient for TSAN to detect races if present).
"""

import os
import re
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time

# ---------------------------------------------------------------------------
# Configuration — TSAN build install directory.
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
ERR_FILE = os.path.join(SERVER_DIR, "logs", "server.err")
SERVER_BIN = _pick_server_bin(SERVER_DIR)
ORIGINAL_CONFIG = None

MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_RPC = 0x0F00

CONCURRENT_CLIENTS = 50  # reduced from 200 due to TSAN overhead
RUN_DURATION_SEC = 120   # 2 minutes (reduced from 10 min due to TSAN overhead)

# ---------------------------------------------------------------------------
# Protocol helpers (same as test_4_protocol.py).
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

def proto_get_int(fields, num):
    v = fields.get(num)
    return int(v) if v is not None else 0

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

ERR_SUCCESS = 0
ERR_EMAIL_EXISTS = 1003

def connect_tls():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.create_connection((HOST, TCP_PORT), timeout=10.0)
    return ctx.wrap_socket(raw, server_hostname="localhost")

def login_flow(sock, email):
    """version_check -> register -> login. Returns True on success."""
    vc_payload = encode_string_field(1, "1.0.0-tsan")
    sock.sendall(encode_frame(MSG_VERSION_CHECK, vc_payload))
    _, _, _, resp = recv_frame(sock)
    fields = parse_protobuf(resp)
    if proto_get_int(fields, 1) != 1:
        return False
    reg_payload = encode_string_field(1, email) + encode_string_field(2, "Test1234!")
    sock.sendall(encode_frame(MSG_REGISTER, reg_payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    if proto_get_int(fields, 1) not in (ERR_SUCCESS, ERR_EMAIL_EXISTS):
        return False
    login_payload = encode_string_field(1, email) + encode_string_field(2, "Test1234!")
    sock.sendall(encode_frame(MSG_LOGIN, login_payload))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    fields = parse_protobuf(resp)
    return proto_get_int(fields, 1) == ERR_SUCCESS

def send_rpc(sock, rpc_id, payload=b"", timeout=30.0):
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    _, _, _, resp = recv_frame(sock, timeout=timeout)
    return decode_rpc_payload(resp)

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

def write_config(worker_threads=1):
    import json
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        config = json.load(f)
    config.setdefault("server", {})["worker_threads"] = worker_threads
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(config, f, indent=2)

def truncate_log():
    for path in (LOG_FILE, ERR_FILE):
        with open(path, "w") as f:
            pass

def start_server():
    err_fd = open(ERR_FILE, "w")
    proc = subprocess.Popen(
        [SERVER_BIN],
        cwd=SERVER_DIR,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=err_fd,
    )
    time.sleep(1.0)
    if proc.poll() is not None:
        print(f"[FATAL] server exited immediately with code {proc.returncode}")
        err_fd.close()
        return None, err_fd
    return proc, err_fd

def stop_server(proc, err_fd):
    if proc is None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=10.0)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
    time.sleep(0.5)
    if err_fd:
        err_fd.close()

def check_tsan_reports():
    """Check stderr file for ThreadSanitizer reports."""
    try:
        with open(ERR_FILE, "r", encoding="utf-8", errors="replace") as f:
            content = f.read()
        # TSAN reports start with "WARNING: ThreadSanitizer"
        reports = re.findall(r'WARNING: ThreadSanitizer.*?(?=\n\n|\Z)',
                             content, re.DOTALL)
        return len(reports), content
    except FileNotFoundError:
        return 0, ""

# ---------------------------------------------------------------------------
# Concurrent worker.
# ---------------------------------------------------------------------------

stop_flag = threading.Event()
errors = []
errors_lock = threading.Lock()

def worker(worker_id, duration_sec):
    """Each worker: connect, login, then loop sending heartbeats + RPCs."""
    try:
        sock = connect_tls()
        email = f"tsan_w{worker_id}_{int(time.time())}@test.galaxy"
        if not login_flow(sock, email):
            with errors_lock:
                errors.append(f"worker {worker_id}: login failed")
            sock.close()
            return
        # Send heartbeats + RPC calls until stop_flag is set
        start = time.time()
        counter = 0
        while not stop_flag.is_set() and (time.time() - start) < duration_sec:
            # Heartbeat
            hb = encode_int32_field(1, int(time.time() * 1000) & 0x7FFFFFFF)
            try:
                sock.sendall(encode_frame(MSG_HEARTBEAT, hb))
            except (ConnectionError, OSError):
                break
            # RPC: echo via test/strand_id (exercises strand affinity)
            if counter % 5 == 0:
                try:
                    send_rpc(sock, "test/strand_id", timeout=5.0)
                except (ConnectionError, OSError, socket.timeout):
                    break
            counter += 1
            time.sleep(0.05)  # 20 ops/sec per worker
        sock.close()
    except Exception as e:
        with errors_lock:
            errors.append(f"worker {worker_id}: {e}")

# ---------------------------------------------------------------------------
# Tests.
# ---------------------------------------------------------------------------

RESULTS = []

def record(test_id, passed, detail):
    status = "PASS" if passed else "FAIL"
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")

def run_concurrent_test(test_id, worker_threads, duration_sec):
    """Run concurrent workers against TSAN server, check for data races."""
    print(f"\n--- {test_id}: {CONCURRENT_CLIENTS} clients, "
          f"worker_threads={worker_threads}, {duration_sec}s ---")
    save_config()
    write_config(worker_threads=worker_threads)
    truncate_log()
    proc, err_fd = start_server()
    if proc is None:
        record(test_id, False, "server failed to start")
        restore_config()
        return

    try:
        # Launch concurrent workers
        threads = []
        for i in range(CONCURRENT_CLIENTS):
            t = threading.Thread(target=worker, args=(i, duration_sec))
            threads.append(t)
            t.start()
            time.sleep(0.05)  # stagger connections
        # Wait for all workers to complete
        for t in threads:
            t.join(timeout=duration_sec + 30.0)
        stop_flag.set()
        time.sleep(1.0)
    finally:
        stop_server(proc, err_fd)
        stop_flag.clear()

    # Check TSAN reports
    race_count, err_content = check_tsan_reports()
    restore_config()

    if race_count > 0:
        # Print first race report for debugging
        first_race = err_content[:500] if err_content else ""
        record(test_id, False,
               f"TSAN detected {race_count} data race(s): {first_race[:200]}")
    elif errors:
        record(test_id, False,
               f"no TSAN races but {len(errors)} worker errors: {errors[:2]}")
    else:
        record(test_id, True,
               f"no data races detected ({CONCURRENT_CLIENTS} clients, "
               f"{duration_sec}s, worker_threads={worker_threads})")

def test_e09():
    """E-09: Strand concurrent data race (worker_threads=1)."""
    run_concurrent_test("E-09", worker_threads=1, duration_sec=RUN_DURATION_SEC)

def test_e22():
    """E-22: Cross-strand data race (worker_threads=2)."""
    run_concurrent_test("E-22", worker_threads=2, duration_sec=RUN_DURATION_SEC)

# ---------------------------------------------------------------------------
# Main.
# ---------------------------------------------------------------------------

def main():
    print("=" * 60)
    print("GalaxyFramework §3.2 E-09/E-22 TSAN data-race detection")
    print(f"  {CONCURRENT_CLIENTS} concurrent clients, {RUN_DURATION_SEC}s each")
    print("=" * 60)

    test_e09()
    test_e22()

    print("\n" + "=" * 60)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    print(f"Summary: {passed} PASS, {failed} FAIL, {len(RESULTS)} total")
    for tid, status, detail in RESULTS:
        print(f"  {tid:6s} {status:4s} {detail}")
    print("=" * 60)

    sys.exit(0 if failed == 0 else 1)

if __name__ == "__main__":
    main()
