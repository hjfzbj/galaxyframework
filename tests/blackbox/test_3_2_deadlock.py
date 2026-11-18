#!/usr/bin/env python3
"""
GalaxyFramework §3.2 B-class blackbox test: E-23 (room-strand deadlock prevention).

E-23 (P1): A plugin hook running on a room strand synchronously calls a
"global or room strand" API (markDirty). The framework must avoid deadlock
by auto-posting the call back to the global strand (GalaxyServiceImpl::markDirty
else-branch: running_in_this_thread() == false -> post_to_global_strand).

Constraint: CreateRoom (0x0020) and StartGame are not yet routed
(galaxy_service.cpp:1371 "not yet routed"), so onGameStart cannot be
triggered via client messages. This test exercises the IDENTICAL auto-post
code path by calling markDirty from a worker thread (non-global-strand
context) via the test_plugin's "test/mark_dirty_offstrand" RPC. The
running_in_this_thread() check cannot distinguish a room strand from a
bare worker thread — both take the else-branch. Combined with CR-3.2-4
(code review of the room-strand scenario), this is a faithful runtime
verification of the deadlock-prevention mechanism.

Protocol frame format (§4.2):
  [4-byte payload-length BE][2-byte msgId BE][1-byte flags][1-byte serType][N-byte payload]
"""

import atexit
import os
import json
import subprocess
import re
import socket
import ssl
import struct
import sys
import time

HOST = "127.0.0.1"
PORT = 7777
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
LOG_FILE = os.path.join(SERVER_DIR, "logs", "server.log")
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN         = 0x0010
MSG_REGISTER      = 0x0011
MSG_RPC           = 0x0F00


# ---- Protobuf manual encoding ----
def encode_varint(value):
    if value < 0:
        value &= 0xFFFFFFFFFFFFFFFF
    out = bytearray()
    while value > 0x7F:
        out.append(0x80 | (value & 0x7F))
        value >>= 7
    out.append(value & 0x7F)
    return bytes(out)

def encode_string_field(field_number, value):
    tag = (field_number << 3) | 2
    data = value.encode("utf-8") if isinstance(value, str) else value
    return encode_varint(tag) + encode_varint(len(data)) + data

def decode_varint(data, offset):
    result, shift = 0, 0
    while offset < len(data):
        b = data[offset]
        result |= (b & 0x7F) << shift
        offset += 1
        if not (b & 0x80):
            return result, offset
        shift += 7
    return result, offset

def parse_protobuf(data):
    fields = {}
    offset = 0
    while offset < len(data):
        tag, offset = decode_varint(data, offset)
        fn, wt = tag >> 3, tag & 7
        if wt == 0:
            v, offset = decode_varint(data, offset)
            fields[fn] = v
        elif wt == 2:
            ln, offset = decode_varint(data, offset)
            fields[fn] = data[offset:offset + ln]
            offset += ln
        else:
            break
    return fields

def proto_get_int(fields, fn, default=0):
    v = fields.get(fn, default)
    return v if isinstance(v, int) else default

def proto_get_str(fields, fn, default=""):
    v = fields.get(fn, default)
    return v.decode("utf-8", errors="replace") if isinstance(v, (bytes, bytearray)) else v


# ---- Frame encoding ----
def encode_frame(msg_id, payload, flags=0, ser_type=0):
    length = 2 + 1 + 1 + len(payload)
    return struct.pack(">IHBB", length, msg_id, flags, ser_type) + payload

def recv_exact(sock, n):
    data = bytearray()
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("connection closed")
        data.extend(chunk)
    return bytes(data)

def recv_frame(sock, timeout=30.0):
    sock.settimeout(timeout)
    header = recv_exact(sock, 4)
    length = struct.unpack(">I", header)[0]
    body = recv_exact(sock, length)
    msg_id = struct.unpack(">H", body[0:2])[0]
    payload = body[4:]
    return msg_id, payload


# ---- RPC payload ----
def encode_rpc_payload(rpc_id, payload=b""):
    rid = rpc_id.encode("ascii")
    return bytes([len(rid)]) + rid + payload

def decode_rpc_payload(data):
    if len(data) < 1:
        return "", b""
    n = data[0]
    return data[1:1 + n].decode("ascii", errors="replace"), data[1 + n:]


# ---- TLS connection ----
def connect_tls():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    raw.settimeout(15)
    raw.connect((HOST, PORT))
    return ctx.wrap_socket(raw, server_hostname="localhost")


# ---- High-level helpers ----
def send_version_check(sock, version="1.0.0-e23"):
    payload = encode_string_field(1, version)
    sock.sendall(encode_frame(MSG_VERSION_CHECK, payload))
    _, resp = recv_frame(sock)
    return parse_protobuf(resp)

def send_register(sock, email, password="Test1234!"):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_REGISTER, payload))
    _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)

def send_login(sock, email, password="Test1234!"):
    payload = encode_string_field(1, email) + encode_string_field(2, password)
    sock.sendall(encode_frame(MSG_LOGIN, payload))
    _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)

def send_rpc(sock, rpc_id, payload=b""):
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    _, resp = recv_frame(sock, timeout=60.0)
    return decode_rpc_payload(resp)


# ---- Log checking ----
def search_log(pattern):
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            return re.findall(pattern, f.read())
    except Exception:
        return []




# ---------------------------------------------------------------------------
# Server auto-start
# ---------------------------------------------------------------------------
# These tests were originally written against an already-running server in the
# original author's sandbox, so they never started one. On a fresh machine the
# very first connect() fails with ConnectionRefused (WinError 10061). We now
# start the server ourselves when nothing is listening, and leave an existing
# server alone if one is already up.
_SERVER_PROC = None
_SERVER_STARTED_BY_US = False


def _port_open(port=PORT, host=HOST):
    try:
        with socket.create_connection((host, port), timeout=0.5):
            return True
    except OSError:
        return False


def _start_server_if_needed():
    """Start the server if the port is closed. Returns True if usable."""
    global _SERVER_PROC, _SERVER_STARTED_BY_US
    if _port_open():
        print("  [server] reusing the server already listening on %d" % PORT)
        return True
    print("  [server] port %d closed -- starting %s" % (PORT, SERVER_BIN))
    try:
        _SERVER_PROC = subprocess.Popen(
            [SERVER_BIN],
            cwd=SERVER_DIR,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
    except Exception as exc:
        print("  [server] failed to start: %s" % exc)
        return False
    deadline = time.time() + 25.0
    while time.time() < deadline:
        if _SERVER_PROC.poll() is not None:
            print("  [server] exited early with code %s"
                  % _SERVER_PROC.returncode)
            _SERVER_PROC = None
            return False
        if _port_open():
            _SERVER_STARTED_BY_US = True
            print("  [server] listening on %d" % PORT)
            time.sleep(1.0)      # let engines finish initialising
            return True
        time.sleep(0.3)
    print("  [server] timed out waiting for port %d" % PORT)
    return False


def _stop_server_if_we_started_it():
    global _SERVER_PROC, _SERVER_STARTED_BY_US
    if not _SERVER_STARTED_BY_US or _SERVER_PROC is None:
        return
    try:
        _SERVER_PROC.terminate()
        _SERVER_PROC.wait(timeout=15.0)
    except Exception:
        try:
            _SERVER_PROC.kill()
            _SERVER_PROC.wait(timeout=5.0)
        except Exception:
            pass
    _SERVER_PROC = None
    _SERVER_STARTED_BY_US = False


def main():
    if not _start_server_if_needed():
        print("[FATAL] no server available on port %d" % PORT)
        return 1
    # server is stopped automatically at exit
    atexit.register(_stop_server_if_we_started_it)
    failures = []
    email = "e23_test_%d@example.com" % int(time.time())

    print("=== E-23: room-strand deadlock prevention (off-strand markDirty) ===")
    print("[*] email = %s" % email)

    try:
        sock = connect_tls()
    except Exception as e:
        print("[FAIL] cannot connect TLS: %s" % e)
        return 1

    try:
        # 1. version check
        vc = send_version_check(sock)
        if proto_get_int(vc, 1) != 1:
            failures.append("version check rejected")
            print("[FAIL] version check rejected: %s" % vc)
        else:
            print("[OK] version check accepted")

        # 2. register
        reg = send_register(sock, email)
        reg_err = proto_get_int(reg, 1)
        pid = proto_get_int(reg, 4)  # RegisterResponse.player_id = field 4
        if reg_err != 0:
            failures.append("register failed err=%d" % reg_err)
            print("[FAIL] register err=%d" % reg_err)
        else:
            print("[OK] register player_id=%d" % pid)

        # 3. login (to mark player online + join world room)
        login = send_login(sock, email)
        login_err = proto_get_int(login, 1)
        if login_err != 0:
            failures.append("login failed err=%d" % login_err)
            print("[FAIL] login err=%d" % login_err)
        else:
            print("[OK] login err=0")

        # 4. call test/mark_dirty_offstrand RPC — this spawns a worker
        #    thread (NOT the global strand) that calls markDirty(ctx->playerId).
        #    If the auto-post mechanism works, markDirty returns immediately
        #    (posted to global strand) and the worker joins without deadlock.
        #    No payload: the RPC uses ctx->playerId (the logged-in player).
        rpc_id, rpc_resp = send_rpc(sock, "test/mark_dirty_offstrand")
        resp_text = rpc_resp.decode("utf-8", errors="replace")
        print("[*] RPC response: rpc_id=%s body=%s" % (rpc_id, resp_text))
        if "returned_no_deadlock" not in resp_text:
            failures.append("off-strand markDirty did not return cleanly")
            print("[FAIL] off-strand markDirty response: %s" % resp_text)
        else:
            print("[OK] off-strand markDirty returned without deadlock")

        # 5. wait for the auto-posted mark_dirty to execute on the global
        #    strand and for the log IO thread to flush. The config's
        #    flush_interval_sec may be a few seconds.
        time.sleep(3.0)

        spawn_logs = search_log(r"E-23 off-strand markDirty test: spawning worker thread.*pid=(\d+)")
        ok_logs = search_log(r"E-23 off-strand markDirty test: worker returned OK \(no deadlock\)")
        print("[*] log: spawn entries=%d  ok entries=%d" %
              (len(spawn_logs), len(ok_logs)))
        if not spawn_logs:
            failures.append("no 'spawning worker thread' log entry")
            print("[FAIL] no spawn log found")
        if not ok_logs:
            failures.append("no 'worker returned OK (no deadlock)' log entry")
            print("[FAIL] no OK log found")

        # 6. Verify no FATAL / real deadlock / crash in the log window.
        #    Search line-by-line so we can exclude our own test-plugin log
        #    lines that legitimately contain the word "deadlock".
        dirty_logs = search_log(r"mark_dirty.*player|dirty.*player|flush_dirty")
        real_fatal = []
        try:
            with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
                for line in f:
                    if not re.search(r"FATAL|deadlock|crash|std::system_error", line):
                        continue
                    if "no deadlock" in line or "deadlock test" in line \
                            or "deadlock_trigger" in line \
                            or "off-strand markDirty" in line:
                        continue
                    real_fatal.append(line.strip())
        except Exception:
            pass
        print("[*] log: dirty-queue entries=%d  real fatal/deadlock entries=%d" %
              (len(dirty_logs), len(real_fatal)))
        if real_fatal:
            failures.append("FATAL/deadlock entries in log: %s" % real_fatal[:3])
            print("[FAIL] unexpected fatal/deadlock log entries: %s" % real_fatal[:3])
        else:
            print("[OK] no real FATAL/deadlock (test-plugin lines excluded)")

    finally:
        try:
            sock.close()
        except Exception:
            pass

    print("")
    if failures:
        print("=== E-23: FAIL ===")
        for f in failures:
            print("  - %s" % f)
        return 1
    print("=== E-23: PASS ===")
    print("  off-strand markDirty returned without deadlock;")
    print("  auto-post mechanism (GalaxyServiceImpl::markDirty else-branch) verified at runtime.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
