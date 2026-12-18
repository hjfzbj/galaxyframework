#!/usr/bin/env python3
"""Targeted blackbox verification for docs/galaxyframework评审报告.md items.

Covers the review items whose fixes are observable over the wire / DB / log:

  RX-02a  problem 2: refresh rotation keeps Session::token_hash in sync so
          revokeSession(newHash) closes the bound connection; old tokens die.
  RX-02b  problem 2: expired refresh token closes the still-bound kBound
          connection (reply TokenExpired 1008, then disconnect).
  RX-03   problem 3: cron delay uses 64-bit milliseconds; a yearly cron whose
          next hit is > INT_MAX ms away is armed and does NOT fire early.
  RX-05a  problem 5: wallet int64 overflow / underflow rejected, balance and
          ledger unchanged.
  RX-05b  problem 5: leaderboard getSurrounding / getTop / getPage clamp
          negative / INT_MAX counts without overflow.
  RX-06   problem 6: invalid messages (unregistered RPC) do not refresh
          last_active / sliding token window; valid echo does.
  RX-07a  problem 7: onMatchCanceled hook calling cancelMatch(target) during
          the timeout sweep does not invalidate iterators; target cancelled.
  RX-07b  problem 7: onMatchCriteriaExpand hook cancelling its own player
          during the expand tick is safe (write-back skipped, no crash).
  RX-08   problem 8: concurrent JoinRoom on a 1-slot-left room returns exactly
          one success and one RoomFull (2002); no silent-success rollback.
  RX-09   problem 9: PUBLIC_WRITE permission object is updated in place for a
          non-owner (owner kept, permission forced to 3, version+1); stale
          expected_version fails; ambiguous PUBLIC_WRITE objects fail + WARN.
  RX-12   problem 12: getRanksBatch returns input-ordered ranks for shuffled
          and unknown player ids (desc + asc).
  RX-14   problem 14: sendNotificationBatch shares one frame / sender /
          createdAt for online recipients; >100 recipients persist in chunks
          with identical createdAt.
  RX-15   problem 15: writeStorageObject from a timer hook (system context)
          is rejected with WARN; kickPlayerFromRoom with mismatched roomId is
          rejected with WARN and does not kick.
  RX-17   problem 17: incrementScore applies negative delta on DESC board and
          preserves existing metadata (checked via snapshot bytes).

All runtime tests use the configured installation directory as cwd.
"""

import ctypes
import glob
import json
import os
import re
import signal
import socket
import sqlite3
import ssl
import struct
import subprocess
import sys
import threading
import time

HOST = "127.0.0.1"
TCP_PORT = 7777


def _normalize_dir(p):
    if not p:
        return p
    m = re.match(r'^/([A-Za-z])/(.*)$', p.replace("\\", "/"))
    if m and os.name == "nt":
        return "%s:/%s" % (m.group(1).upper(), m.group(2))
    return p


def _find_server_dir():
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
                found = cand
    return found


SERVER_DIR = _find_server_dir()
if SERVER_DIR is None or not os.path.isdir(SERVER_DIR):
    print("[FATAL] server runtime directory not found; set GALAXY_SERVER_DIR")
    sys.exit(2)


def _pick_server_bin(d):
    for n in ("galaxy_server.exe", "galaxy_server"):
        p = os.path.join(d, n)
        if os.path.isfile(p):
            return p
    return os.path.join(d, "galaxy_server.exe" if os.name == "nt"
                        else "galaxy_server")


def _pick_plugin_suffix(d):
    for s in (".dll", ".so", ".dylib"):
        if os.path.isfile(os.path.join(d, "plugins", "test_plugin" + s)):
            return s
    return ".dll" if os.name == "nt" else ".so"


SERVER_BIN = _pick_server_bin(SERVER_DIR)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
CONFIG_PATH = os.path.join(SERVER_DIR, "config", "server.json")
LOG_FILE = os.path.join(SERVER_DIR, "logs", "server.log")
DB_PATH = os.path.join(SERVER_DIR, "data", "galaxy.db")
SNAPSHOT_PATH = os.path.join(SERVER_DIR, "data", "leaderboard_snapshot.dat")

MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_REFRESH_TOKEN = 0x0013
MSG_RECONNECT = 0x0012
MSG_CREATE_ROOM = 0x0020
MSG_JOIN_ROOM = 0x0022
MSG_MATCH_ENQUEUE = 0x0060
MSG_MATCH_CANCEL = 0x0062
MSG_NOTIFICATION_PUSH = 0x0086
MSG_QUICK_JOIN = 0x0024
MSG_ROOM_LIST = 0x002A
MSG_ROOM_LIST_RESP = 0x002B
MSG_RPC = 0x0F00
MSG_ECHO = 0x1001

ERR_SUCCESS = 0
ERR_TOKEN_INVALID = 1007
ERR_TOKEN_EXPIRED = 1008
ERR_ROOM_FULL = 2002
ERR_RECONNECT_FAILED = 1012

RUN_TS = int(time.time()) & 0xFFFFFF
_EMAIL_C = [0]


def unique_id(prefix):
    _EMAIL_C[0] += 1
    return f"{prefix}_{RUN_TS}_{_EMAIL_C[0]}"


def unique_email(prefix):
    return unique_id(prefix) + "@test.galaxy"


# ---------------------------------------------------------------------------
# Protobuf helpers
# ---------------------------------------------------------------------------
def encode_varint(value):
    out = bytearray()
    while value > 0x7F:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value & 0x7F)
    return bytes(out)


def encode_string_field(field_num, value):
    data = value.encode("utf-8") if isinstance(value, str) else value
    return encode_varint((field_num << 3) | 2) + encode_varint(len(data)) + data


def encode_int32_field(field_num, value):
    if value < 0:
        return encode_varint((field_num << 3) | 0) + encode_varint(value & 0xFFFFFFFFFFFFFFFF)
    return encode_varint((field_num << 3) | 0) + encode_varint(value)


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


def proto_get_str(fields, num):
    v = fields.get(num)
    if v is None:
        return ""
    return v.decode("utf-8", errors="replace") if isinstance(v, bytes) else str(v)


# ---------------------------------------------------------------------------
# Frame / TLS
# ---------------------------------------------------------------------------
def encode_frame(msg_id, payload=b"", flags=0, ser_type=0):
    length = 2 + 1 + 1 + len(payload)
    return (struct.pack("!I", length) + struct.pack("!H", msg_id) +
            struct.pack("!B", flags) + struct.pack("!B", ser_type) + payload)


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
    body = recv_exact(sock, length)
    msg_id = struct.unpack("!H", body[0:2])[0]
    flags = body[2]
    ser_type = body[3]
    payload = body[4:]
    if flags & 0x01:
        import gzip
        payload = gzip.decompress(payload)
    return msg_id, flags, ser_type, payload


def connect_tls():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.create_connection((HOST, TCP_PORT), timeout=10.0)
    return ctx.wrap_socket(raw, server_hostname="localhost")


def connect_and_version():
    sock = connect_tls()
    sock.sendall(encode_frame(MSG_VERSION_CHECK,
                              encode_string_field(1, "1.0.0-test")))
    _, _, _, resp = recv_frame(sock)
    if proto_get_int(parse_protobuf(resp), 1) != 1:
        sock.close()
        raise ConnectionError("version check failed")
    return sock


def send_register(sock, email, password):
    sock.sendall(encode_frame(MSG_REGISTER,
                              encode_string_field(1, email) +
                              encode_string_field(2, password)))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)


def send_login(sock, email, password):
    sock.sendall(encode_frame(MSG_LOGIN,
                              encode_string_field(1, email) +
                              encode_string_field(2, password)))
    _, _, _, resp = recv_frame(sock, timeout=30.0)
    return parse_protobuf(resp)


def new_session(prefix):
    email = unique_email(prefix)
    pw = "Abc123!@#"
    sock = connect_and_version()
    reg = send_register(sock, email, pw)
    if proto_get_int(reg, 1) != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"register failed: {proto_get_int(reg, 1)}")
    login = send_login(sock, email, pw)
    if proto_get_int(login, 1) != ERR_SUCCESS:
        sock.close()
        raise ConnectionError(f"login failed: {proto_get_int(login, 1)}")
    return sock, proto_get_int(login, 4), proto_get_str(login, 2), proto_get_str(login, 3)


def encode_rpc_payload(rpc_id, payload=b""):
    b = rpc_id.encode("ascii")
    return struct.pack("!B", len(b)) + b + payload


def decode_rpc_payload(resp):
    if len(resp) < 1:
        return "", b""
    n = resp[0]
    return resp[1:1 + n].decode("ascii", errors="replace"), resp[1 + n:]


def do_rpc(sock, rpc_id, payload=b"", timeout=10.0):
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            _, rest = decode_rpc_payload(resp)
            return rest


def do_rpc_collect_pushes(sock, rpc_id, payload=b"", timeout=10.0):
    sock.sendall(encode_frame(MSG_RPC, encode_rpc_payload(rpc_id, payload)))
    deadline = time.time() + timeout
    pushes = []
    while True:
        remaining = max(0.5, deadline - time.time())
        msg_id, flags, _, resp = recv_frame(sock, timeout=remaining)
        if msg_id == MSG_RPC:
            _, rest = decode_rpc_payload(resp)
            return rest, pushes
        if msg_id == MSG_NOTIFICATION_PUSH:
            pushes.append(parse_protobuf(resp))


def recv_notification_push(sock, timeout=5.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            msg_id, flags, _, resp = recv_frame(
                sock, timeout=max(0.5, deadline - time.time()))
        except (socket.timeout, ConnectionError, OSError, ssl.SSLError):
            return None
        if msg_id == MSG_NOTIFICATION_PUSH:
            return parse_protobuf(resp)
    return None


def send_refresh(sock, refresh_token):
    sock.sendall(encode_frame(MSG_REFRESH_TOKEN,
                              encode_string_field(1, refresh_token)))
    _, _, _, resp = recv_frame(sock, timeout=8.0)
    return parse_protobuf(resp)


def send_reconnect(sock, access_token):
    sock.sendall(encode_frame(MSG_RECONNECT,
                              encode_string_field(1, access_token)))
    _, _, _, resp = recv_frame(sock, timeout=8.0)
    return parse_protobuf(resp)


def send_echo(sock, payload=b"echo"):
    sock.sendall(encode_frame(MSG_ECHO, payload))
    _, _, _, resp = recv_frame(sock, timeout=5.0)
    return resp


def send_match_enqueue(sock, required_players, criteria=""):
    payload = (encode_int32_field(1, required_players) +
               encode_string_field(2, criteria))
    sock.sendall(encode_frame(MSG_MATCH_ENQUEUE, payload))
    deadline = time.time() + 8.0
    while True:
        msg_id, _, _, resp = recv_frame(
            sock, timeout=max(0.5, deadline - time.time()))
        if msg_id == MSG_MATCH_ENQUEUE + 1:
            return proto_get_int(parse_protobuf(resp), 1)


def send_create_room(sock, category="rx", max_players=4, label=""):
    payload = (encode_string_field(1, category) +
               encode_int32_field(2, max_players))
    if label:
        payload += encode_string_field(6, label)
    sock.sendall(encode_frame(MSG_CREATE_ROOM, payload))
    deadline = time.time() + 10.0
    while True:
        msg_id, _, _, resp = recv_frame(
            sock, timeout=max(0.5, deadline - time.time()))
        if msg_id == MSG_CREATE_ROOM + 1:
            f = parse_protobuf(resp)
            return proto_get_int(f, 1), proto_get_int(f, 2)


def send_quick_join(sock, category):
    sock.sendall(encode_frame(MSG_QUICK_JOIN,
                              encode_string_field(1, category)))
    deadline = time.time() + 10.0
    while True:
        msg_id, _, _, resp = recv_frame(
            sock, timeout=max(0.5, deadline - time.time()))
        if msg_id == MSG_QUICK_JOIN + 1:
            f = parse_protobuf(resp)
            return proto_get_int(f, 1), proto_get_int(f, 2)


def _pb_multi(data):
    """Parse protobuf preserving every occurrence (for repeated fields)."""
    fields = {}
    off = 0
    while off < len(data):
        tag, off = decode_varint(data, off)
        num = tag >> 3
        wt = tag & 7
        if wt == 0:
            val, off = decode_varint(data, off)
            fields.setdefault(num, []).append(("i", val))
        elif wt == 2:
            ln, off = decode_varint(data, off)
            val = data[off:off + ln]
            off += ln
            fields.setdefault(num, []).append(("b", val))
        else:
            break
    return fields


def _pb_int_list(fields, num):
    out = []
    for kind, val in fields.get(num, []):
        if kind == "i":
            out.append(val)
        else:
            o = 0
            while o < len(val):
                v, o = decode_varint(val, o)
                out.append(v)
    return out


def _pb_str_list(fields, num):
    return [val.decode("utf-8", errors="replace")
            for kind, val in fields.get(num, []) if kind == "b"]


def send_room_list(sock, label="", limit=0, min_size=0, max_size=0):
    payload = (encode_string_field(1, label) +
               encode_int32_field(2, min_size) +
               encode_int32_field(3, max_size) +
               encode_int32_field(4, limit))
    sock.sendall(encode_frame(MSG_ROOM_LIST, payload))
    deadline = time.time() + 10.0
    while True:
        msg_id, _, _, resp = recv_frame(
            sock, timeout=max(0.5, deadline - time.time()))
        if msg_id == MSG_ROOM_LIST_RESP:
            f = _pb_multi(resp)
            return (_pb_int_list(f, 2), _pb_str_list(f, 9))


def encode_join_room(room_id):
    return encode_frame(MSG_JOIN_ROOM, encode_int32_field(1, room_id))


def recv_join_resp(sock):
    deadline = time.time() + 10.0
    while True:
        msg_id, _, _, resp = recv_frame(
            sock, timeout=max(0.5, deadline - time.time()))
        if msg_id == MSG_JOIN_ROOM + 1:
            return proto_get_int(parse_protobuf(resp), 1)


def wait_for_disconnect(sock, timeout=4.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            sock.settimeout(max(0.3, deadline - time.time()))
            data = sock.recv(4096)
            if data == b"":
                return True
        except socket.timeout:
            continue
        except (ConnectionError, OSError, ssl.SSLError):
            return True
    return False


def safe_close(sock):
    if sock is not None:
        try:
            sock.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# Config + server lifecycle
# ---------------------------------------------------------------------------
ORIGINAL_CONFIG = None


def save_config():
    global ORIGINAL_CONFIG
    with open(CONFIG_PATH, "r", encoding="utf-8") as f:
        ORIGINAL_CONFIG = f.read()


def restore_config():
    if ORIGINAL_CONFIG is not None:
        with open(CONFIG_PATH, "w", encoding="utf-8") as f:
            f.write(ORIGINAL_CONFIG)


def write_config(overrides=None):
    """Reset to original config + test defaults + dotted overrides."""
    config = json.loads(ORIGINAL_CONFIG) if ORIGINAL_CONFIG else {}
    config.setdefault("logic", {})["path"] = "plugins/test_plugin" + PLUGIN_SUFFIX
    config.setdefault("logging", {})["global_level"] = "INFO"
    config.setdefault("logging", {}).setdefault("console", {})["enabled"] = False
    config.setdefault("logging", {}).setdefault("file", {})["flush_interval_sec"] = 1
    config.setdefault("server", {})["shutdown_timeout_sec"] = 600
    if overrides:
        for path, value in overrides.items():
            parts = path.split(".")
            d = config
            for p in parts[:-1]:
                d = d.setdefault(p, {})
            d[parts[-1]] = value
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(config, f, indent=2)


def start_server():
    proc = subprocess.Popen(
        [SERVER_BIN], cwd=SERVER_DIR,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=(getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)
                       if os.name == "nt" else 0))
    deadline = time.time() + 15.0
    while time.time() < deadline:
        if proc.poll() is not None:
            print(f"[FATAL] server exited early code={proc.returncode}")
            return None
        try:
            s = connect_tls()
            s.close()
            return proc
        except Exception:
            time.sleep(0.25)
    print("[FATAL] server start timeout")
    return None


def stop_server(proc):
    if proc is None:
        return
    try:
        if os.name == "nt":
            try:
                ctypes.windll.kernel32.GenerateConsoleCtrlEvent(1, proc.pid)
            except Exception:
                pass
            try:
                proc.wait(timeout=15.0)
                return
            except Exception:
                pass
        proc.terminate()
        try:
            proc.wait(timeout=8.0)
        except Exception:
            proc.kill()
    except Exception:
        try:
            proc.kill()
        except Exception:
            pass
    time.sleep(0.2)


# ---------------------------------------------------------------------------
# Log helpers
# ---------------------------------------------------------------------------
def log_offset():
    try:
        return os.path.getsize(LOG_FILE)
    except OSError:
        return 0


def log_since(off):
    try:
        with open(LOG_FILE, "r", encoding="utf-8", errors="replace") as f:
            f.seek(off)
            return f.read()
    except OSError:
        return ""


def wait_log_since(off, pattern, timeout=5.0):
    deadline = time.time() + timeout
    rx = re.compile(pattern)
    while time.time() < deadline:
        text = log_since(off)
        if rx.search(text):
            return text
        time.sleep(0.2)
    return log_since(off)


# ---------------------------------------------------------------------------
# DB helpers
# ---------------------------------------------------------------------------
def query_storage_rows(coll):
    conn = sqlite3.connect(DB_PATH)
    try:
        rows = conn.execute(
            'SELECT key, owner_id, value, permission, version '
            'FROM storage_objects WHERE collection = ? ORDER BY "key", owner_id',
            (coll,)).fetchall()
    finally:
        conn.close()
    out = []
    for k, owner, val, perm, ver in rows:
        if isinstance(val, memoryview):
            val = val.tobytes()
        out.append((k, owner, val, perm, ver))
    return out


def query_storage_key(coll, key, owner_id):
    conn = sqlite3.connect(DB_PATH)
    try:
        row = conn.execute(
            'SELECT value, permission, version FROM storage_objects '
            'WHERE collection = ? AND "key" = ? AND owner_id = ?',
            (coll, key, owner_id)).fetchone()
    finally:
        conn.close()
    if row is None:
        return None
    val = row[0]
    if isinstance(val, memoryview):
        val = val.tobytes()
    return (val, row[1], row[2])


def query_notifications_multi(pids, code=None):
    conn = sqlite3.connect(DB_PATH)
    try:
        q = ("SELECT player_id, code, content, sender_id, created_at "
             "FROM notifications WHERE player_id IN (%s)" %
             ",".join("?" for _ in pids))
        args = list(pids)
        if code is not None:
            q += " AND code = ?"
            args.append(code)
        rows = conn.execute(q, args).fetchall()
    finally:
        conn.close()
    return rows


# ---------------------------------------------------------------------------
# Result tracking
# ---------------------------------------------------------------------------
RESULTS = []


def record(tid, ok, detail):
    RESULTS.append((tid, ok, detail))
    print(f"  [{tid}] {'PASS' if ok else 'FAIL'}: {detail}")


# ---------------------------------------------------------------------------
# RX-01: failed reconnect stays unauthenticated, old connection not kicked
# ---------------------------------------------------------------------------
def test_rx01():
    sock_a = sock_b = None
    try:
        sock_a, pid_a, at_a, _ = new_session("rx01")
        cerr, rid = send_create_room(sock_a, category="rx01", max_players=4)
        if cerr != ERR_SUCCESS:
            record("RX-01", False, f"create_room failed err={cerr}")
            return
        dim = do_rpc(sock_a, "test/dismiss_room", str(rid).encode()).decode()
        time.sleep(0.6)  # let the room-strand dissolve complete

        # Fresh connection tries reconnect with the still-valid access token.
        sock_b = connect_and_version()
        rc = proto_get_int(send_reconnect(sock_b, at_a), 1)

        # Old bound connection must NOT have been kicked (binding/kick happen
        # only after room-seat restore succeeds).
        old_alive = False
        try:
            old_alive = (send_echo(sock_a, b"old-bound") == b"old-bound")
        except Exception:
            old_alive = False

        # New connection remains in phase 2 (unauthenticated): a game-logic
        # message is a protocol violation and disconnects it (no echo reply).
        unauth_closed = False
        try:
            sock_b.sendall(encode_frame(MSG_ECHO, b"should-not-run"))
            unauth_closed = wait_for_disconnect(sock_b, 4.0)
        except Exception:
            unauth_closed = True

        # Failed reconnect must not leave the token rebound / extra session:
        # the old session is still the only active one for this player.
        sess_raw = do_rpc(sock_a, "test/get_active_sessions",
                          str(pid_a).encode())
        sessions = json.loads(sess_raw.decode("utf-8") or "[]")
        ok = (dim == "ok" and rc == ERR_RECONNECT_FAILED and old_alive and
              unauth_closed and len(sessions) == 1)
        record("RX-01", ok,
               f"dismiss={dim!r} reconnect_err={rc} "
               f"old_conn_alive={old_alive} new_conn_unauthenticated_closed="
               f"{unauth_closed} active_sessions={len(sessions)}")
    except Exception as e:
        record("RX-01", False, f"exception: {e}")
    finally:
        safe_close(sock_a)
        safe_close(sock_b)


# ---------------------------------------------------------------------------
# RX-13: getRoomList order/limit early-stop + label parse cache invalidation
# ---------------------------------------------------------------------------
def test_rx13():
    socks = []
    try:
        suite = unique_id("rx13")
        sock_a, pid_a, _, _ = new_session("rx13a")
        sock_b, pid_b, _, _ = new_session("rx13b")
        sock_c, pid_c, _, _ = new_session("rx13c")
        sock_d, _, _, _ = new_session("rx13d")
        socks = [sock_a, sock_b, sock_c, sock_d]
        base = f"suite={suite}"
        e1, r1 = send_create_room(sock_a, category="rx13", max_players=4,
                                  label=base + ";mode=alpha")
        e2, r2 = send_create_room(sock_b, category="rx13", max_players=4,
                                  label=base + ";mode=alpha")
        e3, r3 = send_create_room(sock_c, category="rx13", max_players=4,
                                  label=base + ";mode=beta")
        if e1 or e2 or e3:
            record("RX-13", False, f"create failed {e1}/{e2}/{e3}")
            return

        # Descending id order with label filter, limit=1 stops at newest match.
        ids_limit1, _ = send_room_list(sock_d, label=base + ";mode=alpha",
                                       limit=1)
        ids_alpha, _ = send_room_list(sock_d, label=base + ";mode=alpha",
                                      limit=50)
        ids_all2, _ = send_room_list(sock_d, label=base, limit=2)

        # Change r2's label (as owner); cache must detect raw-label mismatch
        # and re-parse, so alpha no longer contains r2 and gamma does.
        upd = do_rpc(sock_b, "test/set_room_label",
                     f"{r2} {base};mode=gamma".encode()).decode()
        time.sleep(0.4)
        ids_alpha2, _ = send_room_list(sock_d, label=base + ";mode=alpha",
                                       limit=50)
        ids_gamma, _ = send_room_list(sock_d, label=base + ";mode=gamma",
                                      limit=50)
        ids_all1, _ = send_room_list(sock_d, label=base, limit=1)

        ok = (ids_limit1 == [r2] and ids_alpha == [r2, r1] and
              ids_all2 == [r3, r2] and upd == "ok" and
              ids_alpha2 == [r1] and ids_gamma == [r2] and
              ids_all1 == [r3])
        record("RX-13", ok,
               f"r={r1},{r2},{r3} limit1={ids_limit1} alpha={ids_alpha} "
               f"all2={ids_all2} upd={upd!r} alpha_after={ids_alpha2} "
               f"gamma={ids_gamma} all1={ids_all1}")
    except Exception as e:
        record("RX-13", False, f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


# ---------------------------------------------------------------------------
# RX-20: quick_join scans highest id first; full newest room skipped
# ---------------------------------------------------------------------------
def test_rx20():
    socks = []
    try:
        cat = unique_id("rx20")
        s1, _, _, _ = new_session("rx20a")
        s2, _, _, _ = new_session("rx20b")
        s3, _, _, _ = new_session("rx20c")
        s4, _, _, _ = new_session("rx20d")
        s5, _, _, _ = new_session("rx20e")
        socks = [s1, s2, s3, s4, s5]
        e1, r1 = send_create_room(s1, category=cat, max_players=4)
        e2, r2 = send_create_room(s2, category=cat, max_players=4)
        e3, r3 = send_create_room(s3, category=cat, max_players=2)
        if e1 or e2 or e3:
            record("RX-20", False, f"create failed {e1}/{e2}/{e3}")
            return
        # Fill the newest room r3 so it is unusable.
        s4.sendall(encode_join_room(r3))
        join_err = recv_join_resp(s4)
        qj_err, qj_rid = send_quick_join(s5, cat)
        ok = (join_err == ERR_SUCCESS and qj_err == ERR_SUCCESS and
              qj_rid == r2)
        record("RX-20", ok,
               f"rooms={r1},{r2},{r3} fill_r3={join_err} "
               f"quick_err={qj_err} quick_room={qj_rid} (expect {r2})")
    except Exception as e:
        record("RX-20", False, f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


# ---------------------------------------------------------------------------
# RX-02a: refresh rotation + precise revoke
# ---------------------------------------------------------------------------
def test_rx02a():
    sock_a = sock_b = sock2 = sock3 = None
    try:
        sock_a, pid_a, at1, rt1 = new_session("rx02a")
        ref = send_refresh(sock_a, rt1)
        ref_err = proto_get_int(ref, 1)
        at2 = proto_get_str(ref, 2)
        rt2 = proto_get_str(ref, 3)
        # Still bound after refresh: valid echo works.
        echo_ok = False
        try:
            if send_echo(sock_a, b"post-refresh") == b"post-refresh":
                echo_ok = True
        except Exception:
            echo_ok = False

        sock_b, _, _, _ = new_session("rx02a_b")
        sess_raw = do_rpc(sock_b, "test/get_active_sessions",
                          str(pid_a).encode())
        sessions = json.loads(sess_raw.decode("utf-8") or "[]")
        token_hash = sessions[0]["tokenHash"] if sessions else ""
        revoke = do_rpc(sock_b, "test/revoke_session",
                        f"{pid_a}|{token_hash}".encode()).decode() if token_hash else ""
        closed = wait_for_disconnect(sock_a, 4.0)

        # New access token was revoked with the session; old AT invalid too.
        sock2 = connect_and_version()
        rc2 = proto_get_int(send_reconnect(sock2, at2), 1)
        sock3 = connect_and_version()
        rc3 = proto_get_int(send_reconnect(sock3, at1), 1)

        ok = (ref_err == ERR_SUCCESS and bool(at2) and bool(rt2) and echo_ok and
              len(sessions) == 1 and revoke == "ok" and closed and
              rc2 == ERR_TOKEN_INVALID and rc3 == ERR_TOKEN_INVALID)
        record("RX-02a", ok,
               f"refresh_err={ref_err} echo_ok={echo_ok} sessions={len(sessions)} "
               f"revoke={revoke!r} closed={closed} rc_new={rc2} rc_old={rc3}")
    except Exception as e:
        record("RX-02a", False, f"exception: {e}")
    finally:
        for s in (sock_a, sock_b, sock2, sock3):
            safe_close(s)


# ---------------------------------------------------------------------------
# RX-02b: expired refresh closes the still-bound connection
# ---------------------------------------------------------------------------
def test_rx02b():
    sock = sock2 = None
    try:
        sock, pid, at, rt = new_session("rx02b")
        time.sleep(2.8)  # > refresh_token_expire_sec (2)
        sock.sendall(encode_frame(MSG_REFRESH_TOKEN,
                                  encode_string_field(1, rt)))
        resp_err = None
        closed = False
        try:
            _, _, _, resp = recv_frame(sock, timeout=4.0)
            resp_err = proto_get_int(parse_protobuf(resp), 1)
            closed = wait_for_disconnect(sock, 4.0)
        except (ConnectionError, OSError, ssl.SSLError, socket.timeout):
            closed = wait_for_disconnect(sock, 2.0)
        sock2 = connect_and_version()
        rc = proto_get_int(send_reconnect(sock2, at), 1)
        ok = (resp_err == ERR_TOKEN_EXPIRED and closed and
              rc in (ERR_TOKEN_INVALID, ERR_TOKEN_EXPIRED))
        record("RX-02b", ok,
               f"refresh_err={resp_err} closed={closed} reconnect={rc}")
    except Exception as e:
        record("RX-02b", False, f"exception: {e}")
    finally:
        safe_close(sock)
        safe_close(sock2)


# ---------------------------------------------------------------------------
# RX-03: cron 64-bit delay not truncated
# ---------------------------------------------------------------------------
def test_rx03():
    sock = None
    try:
        sock, _, _, _ = new_session("rx03")
        # Pick a month >= ~4 months ahead so the next hit is > INT_MAX ms.
        now = time.localtime()
        month = ((now.tm_mon - 1 + 5) % 12) + 1
        cron = f"0 0 1 {month} *"
        off = log_offset()
        r = do_rpc(sock, "test/schedule_cron_custom", cron.encode()).decode().strip()
        jid = int(r) if r.isdigit() else -1
        time.sleep(2.2)
        text = log_since(off)
        early_fired = bool(re.search(r"onCronJob jid=", text))
        bad = do_rpc(sock, "test/schedule_cron_custom",
                     b"not a valid cron").decode().strip()
        # Invalid expression -> 0 job id and WARN in log.
        text2 = wait_log_since(off, r"(?i)cron", timeout=1.5)
        bad_warn = bool(re.search(r"(?i)(invalid cron|WARN).*", text2))
        ok = (jid > 0 and not early_fired and bad == "0")
        record("RX-03", ok,
               f"cron={cron!r} jid={jid} early_fired={early_fired} "
               f"invalid_jid={bad!r} warn={bad_warn}")
    except Exception as e:
        record("RX-03", False, f"exception: {e}")
    finally:
        safe_close(sock)


# ---------------------------------------------------------------------------
# Wallet helpers / RX-05a
# ---------------------------------------------------------------------------
def encode_update_wallet(pid, currency, amount, mode):
    cb = currency.encode()
    mb = mode.encode()
    return (struct.pack("!i", pid) + struct.pack("!H", len(cb)) + cb +
            struct.pack("!q", amount) + struct.pack("!H", len(mb)) + mb)


def rpc_update_wallet(sock, pid, currency, amount, mode):
    resp = do_rpc(sock, "test/update_wallet",
                  encode_update_wallet(pid, currency, amount, mode))
    return json.loads(resp.decode()).get("err", 0)


def rpc_get_wallet(sock, pid):
    resp = do_rpc(sock, "test/get_wallet", struct.pack("!i", pid))
    return json.loads(resp.decode() or "{}")


def rpc_get_ledger(sock, pid, limit=100, cursor=0):
    payload = struct.pack("!i", pid) + struct.pack("!i", limit) + struct.pack("!q", cursor)
    resp = do_rpc(sock, "test/get_wallet_ledger", payload)
    return json.loads(resp.decode() or "[]")


def test_rx05a():
    sock = None
    try:
        sock, pid, _, _ = new_session("rx05a")
        _, pid2, _, _ = new_session("rx05a_b")
        MAX = (1 << 63) - 1
        MIN = -(1 << 63)
        set_ok = rpc_update_wallet(sock, pid, "gold", MAX, "set")
        w = rpc_get_wallet(sock, pid)
        gold_max = w.get("gold")
        led_before = len(rpc_get_ledger(sock, pid))
        incr_ovf = rpc_update_wallet(sock, pid, "gold", 1, "incr")
        decr_neg_ovf = rpc_update_wallet(sock, pid, "gold", -1, "decr")
        set_ovf = rpc_update_wallet(sock, pid, "gold", MIN, "set")
        w_after = rpc_get_wallet(sock, pid)
        led_after = len(rpc_get_ledger(sock, pid))

        _, pid2, _, _ = new_session("rx05a_c")
        set_min = rpc_update_wallet(sock, pid2, "gold", MIN, "set")
        decr_min = rpc_update_wallet(sock, pid2, "gold", 1, "decr")
        incr_min_neg = rpc_update_wallet(sock, pid2, "gold", -1, "incr")
        w2 = rpc_get_wallet(sock, pid2)

        ok = (set_ok == 1 and gold_max == MAX and incr_ovf == 0 and
              decr_neg_ovf == 0 and set_ovf == 0 and
              w_after.get("gold") == MAX and led_before == led_after and
              set_min == 1 and decr_min == 0 and incr_min_neg == 0 and
              w2.get("gold") == MIN)
        record("RX-05a", ok,
               f"setMAX={set_ok} incr1={incr_ovf} decr-1={decr_neg_ovf} "
               f"setMIN_from_MAX={set_ovf} gold_after={w_after.get('gold')} "
               f"ledger={led_before}->{led_after} setMIN={set_min} "
               f"decr1_MIN={decr_min} incr-1_MIN={incr_min_neg} "
               f"gold2={w2.get('gold')}")
    except Exception as e:
        record("RX-05a", False, f"exception: {e}")
    finally:
        safe_close(sock)


# ---------------------------------------------------------------------------
# RX-05b: leaderboard boundary counts
# ---------------------------------------------------------------------------
def lb_op(sock, cmd):
    resp = do_rpc(sock, "test/lb_op", cmd.encode())
    return resp.decode("utf-8", errors="replace")


def parse_pairs(text):
    out = []
    for pair in text.strip().split(","):
        if ":" in pair:
            a, b = pair.split(":", 1)
            out.append((int(a), int(b)))
    return out


def test_rx05b():
    sock = None
    name = unique_id("rx05b")
    try:
        sock, _, _, _ = new_session("rx05b")
        lb_op(sock, f"create|{name}|0|desc|")
        for i in range(1, 6):
            lb_op(sock, f"update|{name}|{1000 + i}|{i * 100}")
        neg = parse_pairs(lb_op(sock, f"get_surrounding|{name}|1003|-5"))
        zero = parse_pairs(lb_op(sock, f"get_surrounding|{name}|1003|0"))
        huge = parse_pairs(lb_op(sock, f"get_surrounding|{name}|1003|2147483647"))
        top_neg = parse_pairs(lb_op(sock, f"get_top|{name}|-3"))
        top_huge = parse_pairs(lb_op(sock, f"get_top|{name}|2147483647"))
        page_huge = parse_pairs(lb_op(sock, f"get_page|{name}|0|2147483647"))
        ok = (len(neg) == 1 and neg[0][0] == 1003 and
              len(zero) == 1 and len(huge) == 5 and
              len(top_neg) == 0 and len(top_huge) == 5 and len(page_huge) == 5)
        record("RX-05b", ok,
               f"surr(-5)={len(neg)} surr(0)={len(zero)} surr(INT_MAX)={len(huge)} "
               f"top(-3)={len(top_neg)} top(INT_MAX)={len(top_huge)} "
               f"page(INT_MAX)={len(page_huge)}")
        lb_op(sock, f"delete|{name}")
    except Exception as e:
        record("RX-05b", False, f"exception: {e}")
    finally:
        safe_close(sock)


# ---------------------------------------------------------------------------
# RX-06: invalid messages must not slide the activity window
# ---------------------------------------------------------------------------
def test_rx06():
    sock_bad = sock_good = None
    sock_r1 = sock_r2 = None
    sock_unh = sock_r3 = None
    try:
        # Negative: send unregistered RPC every 0.8s for ~6.2s (> expire 4s).
        sock_bad, _, at_bad, _ = new_session("rx06bad")
        t_end = time.time() + 6.2
        bad_frame = encode_frame(
            MSG_RPC, encode_rpc_payload("test/definitely_not_registered", b"x"))
        while time.time() < t_end:
            # Unregistered RPC is discarded without a response (no recv wait).
            sock_bad.sendall(bad_frame)
            time.sleep(0.8)
        safe_close(sock_bad)
        sock_bad = None
        sock_r1 = connect_and_version()
        rc_bad = proto_get_int(send_reconnect(sock_r1, at_bad), 1)

        # Positive control: valid echo every 0.8s keeps the token alive.
        sock_good, _, at_good, _ = new_session("rx06good")
        t_end = time.time() + 6.2
        while time.time() < t_end:
            try:
                send_echo(sock_good, b"slide")
            except Exception:
                break
            time.sleep(0.8)
        sock_r2 = connect_and_version()
        rc_good = proto_get_int(send_reconnect(sock_r2, at_good), 1)

        # Negative (discarded/unhandled framework msg ids in the match and
        # chat ranges: 0x0061 MatchEnqueueResp, 0x0041 JoinChannelResp sent by
        # a client fall into the defensive `default` branches and must also
        # NOT refresh activity / slide the token window (problem 6).
        sock_unh, _, at_unh, _ = new_session("rx06unh")
        t_end = time.time() + 6.2
        unh_61 = encode_frame(0x0061, b"\x00")
        unh_41 = encode_frame(0x0041, b"\x00")
        while time.time() < t_end:
            sock_unh.sendall(unh_61)
            sock_unh.sendall(unh_41)
            time.sleep(0.8)
        safe_close(sock_unh)
        sock_unh = None
        sock_r3 = connect_and_version()
        rc_unh = proto_get_int(send_reconnect(sock_r3, at_unh), 1)

        ok = (rc_bad in (ERR_TOKEN_INVALID, ERR_TOKEN_EXPIRED) and
              rc_good == ERR_SUCCESS and
              rc_unh in (ERR_TOKEN_INVALID, ERR_TOKEN_EXPIRED))
        record("RX-06", ok,
               f"invalid->reconnect={rc_bad} (expect 1007/1008) "
               f"valid->reconnect={rc_good} (expect 0) "
               f"unhandled->reconnect={rc_unh} (expect 1007/1008)")
    except Exception as e:
        record("RX-06", False, f"exception: {e}")
    finally:
        for s in (sock_bad, sock_good, sock_r1, sock_r2, sock_unh, sock_r3):
            safe_close(s)


# ---------------------------------------------------------------------------
# RX-07a / RX-07b: match hooks mutating pool during sweeps
# ---------------------------------------------------------------------------
def test_rx07a():
    socks = []
    try:
        sa, pida, _, _ = new_session("rx07a_a")
        sb, pidb, _, _ = new_session("rx07a_b")
        sc, pidc, _, _ = new_session("rx07a_c")
        socks = [sa, sb, sc]
        do_rpc(sa, "test/match", b"mode 2")  # block matching
        do_rpc(sa, "test/set_match_cancel_hook", str(pidb).encode())
        send_match_enqueue(sa, 2, "ca")
        time.sleep(2.0)
        off = log_offset()
        send_match_enqueue(sb, 2, "cb")
        # A times out after ~3s; hook cancels B synchronously.
        text = wait_log_since(
            off, rf"onMatchCanceled pid={pidb} reason=1", timeout=6.0)
        a_timeout = re.search(rf"onMatchCanceled pid={pida} reason=3", text)
        b_cancel = re.search(rf"onMatchCanceled pid={pidb} reason=1", text)
        q = json.loads(do_rpc(sa, "test/match", b"queue_size").decode())
        ok = bool(a_timeout) and bool(b_cancel) and q.get("queue_size") == 0
        record("RX-07a", ok,
               f"a_timeout={bool(a_timeout)} b_cancel={bool(b_cancel)} "
               f"queue={q.get('queue_size')}")
    except Exception as e:
        record("RX-07a", False, f"exception: {e}")
    finally:
        for s in socks:
            try:
                do_rpc(s, "test/match", b"mode 0")
                do_rpc(s, "test/set_match_cancel_hook", b"0")
            except Exception:
                pass
            safe_close(s)


def test_rx07b():
    socks = []
    try:
        sa, pida, _, _ = new_session("rx07b_a")
        socks = [sa]
        do_rpc(sa, "test/match", b"mode 2")
        do_rpc(sa, "test/set_expand_cancel_hook", b"1")
        off = log_offset()
        send_match_enqueue(sa, 2, "crit")
        text = wait_log_since(
            off, rf"onMatchCanceled pid={pida} reason=1", timeout=5.0)
        expand_log = re.search(r"onMatchCriteriaExpand round=1", text)
        cancel_log = re.search(rf"onMatchCanceled pid={pida} reason=1", text)
        q = json.loads(do_rpc(sa, "test/match", b"queue_size").decode())
        alive = do_rpc(sa, "test/match", b"mode 0").startswith(b"{")
        ok = bool(expand_log) and bool(cancel_log) and q.get("queue_size") == 0 and alive
        record("RX-07b", ok,
               f"expand={bool(expand_log)} cancel={bool(cancel_log)} "
               f"queue={q.get('queue_size')} alive={alive}")
    except Exception as e:
        record("RX-07b", False, f"exception: {e}")
    finally:
        for s in socks:
            try:
                do_rpc(s, "test/match", b"mode 0")
                do_rpc(s, "test/set_expand_cancel_hook", b"0")
            except Exception:
                pass
            safe_close(s)


# ---------------------------------------------------------------------------
# RX-08: concurrent JoinRoom on a room with exactly one free slot
# ---------------------------------------------------------------------------
def test_rx08():
    last_detail = ""
    try:
        all_ok = True
        for round_i in range(3):
            socks = []
            sa = sb = sc = None
            try:
                sa, _, _, _ = new_session(f"rx08_{round_i}a")
                sb, _, _, _ = new_session(f"rx08_{round_i}b")
                sc, _, _, _ = new_session(f"rx08_{round_i}c")
                socks = [sa, sb, sc]
                err, rid = send_create_room(sa, category="rx08", max_players=2)
                if err != 0 or rid <= 0:
                    last_detail = f"round{round_i} create failed err={err}"
                    all_ok = False
                    continue
                time.sleep(0.3)  # let owner seat complete
                barrier = threading.Barrier(2, timeout=5)
                errs = [None, None]

                def worker(idx, sock):
                    try:
                        barrier.wait()
                        sock.sendall(encode_join_room(rid))
                        errs[idx] = recv_join_resp(sock)
                    except Exception as ex:
                        errs[idx] = f"exc:{ex}"

                t1 = threading.Thread(target=worker, args=(0, sb))
                t2 = threading.Thread(target=worker, args=(1, sc))
                t1.start()
                t2.start()
                t1.join(timeout=10)
                t2.join(timeout=10)
                sorted_errs = sorted(e for e in errs if isinstance(e, int))
                round_ok = (sorted_errs == [ERR_SUCCESS, ERR_ROOM_FULL])
                # Consistency: the room holds exactly 2 players (owner + joiner).
                count_txt = do_rpc(sa, "test/get_room_player_count",
                                   str(rid).encode()).decode().strip()
                round_ok = round_ok and (count_txt == "2")
                last_detail = (f"round{round_i} errs={errs} count={count_txt!r}")
                if not round_ok:
                    all_ok = False
                    break
            finally:
                for s in socks:
                    safe_close(s)
        record("RX-08", all_ok, last_detail)
    except Exception as e:
        record("RX-08", False, f"exception: {e}")


# ---------------------------------------------------------------------------
# RX-09: storage PUBLIC_WRITE semantics
# ---------------------------------------------------------------------------
def storage_rpc(sock, cmd):
    return do_rpc(sock, "test/storage", cmd.encode()).decode("utf-8", errors="replace")


def test_rx09():
    sa = sb = sc = None
    coll = unique_id("rx09")
    try:
        sa, pida, _, _ = new_session("rx09a")
        sb, pidb, _, _ = new_session("rx09b")
        sc, pidc, _, _ = new_session("rx09c")

        r1 = storage_rpc(sa, f"write|{coll}|k1|3|-1|7631")  # A: v1 perm3
        r2 = storage_rpc(sb, f"write|{coll}|k1|1|-1|7632")  # B updates in place
        row_after_b = query_storage_key(coll, "k1", pida)
        b_owner_row = query_storage_key(coll, "k1", pidb)
        r3 = storage_rpc(sb, f"write|{coll}|k1|1|0|7633")   # stale version -> fail
        r4 = storage_rpc(sb, f"write|{coll}|k1|1|1|7633")   # correct version -> ok
        row2 = query_storage_key(coll, "k1", pida)

        # Owner can change permission of own object.
        r5 = storage_rpc(sa, f"write|{coll}|kown|3|-1|61")
        r6 = storage_rpc(sa, f"write|{coll}|kown|2|-1|62")
        row_own = query_storage_key(coll, "kown", pida)

        # Ambiguous PUBLIC_WRITE: two different owners with perm=3 same key.
        r7 = storage_rpc(sa, f"write|{coll}|k2|3|-1|61")
        conn = sqlite3.connect(DB_PATH)
        try:
            now_ms = int(time.time() * 1000)
            conn.execute(
                'INSERT INTO storage_objects '
                '(collection, "key", owner_id, value, permission, version, created_at, updated_at) '
                'VALUES (?, ?, ?, ?, 3, 0, ?, ?)',
                (coll, "k2", pidb, b"b2", now_ms, now_ms))
            conn.commit()
        finally:
            conn.close()
        off = log_offset()
        r8 = storage_rpc(sc, f"write|{coll}|k2|3|-1|63")
        logtext = wait_log_since(off, r"ambiguous PUBLIC_WRITE", timeout=4.0)
        ambig_warn = "ambiguous PUBLIC_WRITE" in logtext
        rows_k2 = [r for r in query_storage_rows(coll) if r[0] == "k2"]
        r9 = storage_rpc(sc, f"write|{coll}|k3|3|-1|64")
        row_k3 = query_storage_key(coll, "k3", pidc)

        ok = (r1 == "ok" and r2 == "ok" and
              row_after_b == (b"v2", 3, 1) and b_owner_row is None and
              r3 == "fail" and r4 == "ok" and row2 == (b"v3", 3, 2) and
              r5 == "ok" and r6 == "ok" and row_own is not None and
              row_own[1] == 2 and row_own[2] == 1 and
              r7 == "ok" and r8 == "fail" and ambig_warn and
              len(rows_k2) == 2 and
              rows_k2[0][1] == pida and rows_k2[0][2] == b"a" and
              rows_k2[1][1] == pidb and rows_k2[1][2] == b"b2" and
              r9 == "ok" and row_k3 == (b"d", 3, 0))
        record("RX-09", ok,
               f"w1={r1} wB={r2} afterB={row_after_b} bRow={b_owner_row} "
               f"stale={r3} wB2={r4} afterB2={row2} owner={row_own} "
               f"ambig_w={r8} warn={ambig_warn} k2rows={rows_k2} "
               f"new={r9} k3={row_k3}")
    except Exception as e:
        record("RX-09", False, f"exception: {e}")
    finally:
        for s in (sa, sb, sc):
            safe_close(s)


# ---------------------------------------------------------------------------
# RX-12: getRanksBatch shuffled / unknown ids
# ---------------------------------------------------------------------------
def test_rx12():
    sock = None
    names = []
    try:
        sock, _, _, _ = new_session("rx12")
        name_desc = unique_id("rx12d")
        name_asc = unique_id("rx12a")
        names = [name_desc, name_asc]
        lb_op(sock, f"create|{name_desc}|0|desc|")
        lb_op(sock, f"create|{name_asc}|0|asc|")
        for i in range(1, 6):
            lb_op(sock, f"update|{name_desc}|{2000 + i}|{i * 100}")
            lb_op(sock, f"update|{name_asc}|{2000 + i}|{i * 100}")
        qids = "2003,99999,2001,2005,2003"
        desc = lb_op(sock, f"get_ranks_batch|{name_desc}|{qids}").strip()
        asc = lb_op(sock, f"get_ranks_batch|{name_asc}|{qids}").strip()
        ok = desc == "3,0,5,1,3" and asc == "3,0,1,5,3"
        record("RX-12", ok,
               f"desc={desc!r} (expect 3,0,5,1,3) asc={asc!r} (expect 3,0,1,5,3)")
    except Exception as e:
        record("RX-12", False, f"exception: {e}")
    finally:
        for n in names:
            try:
                if sock is not None:
                    lb_op(sock, f"delete|{n}")
            except Exception:
                pass
        safe_close(sock)


# ---------------------------------------------------------------------------
# RX-14: batch notification shared frame/createdAt + >100 chunked persist
# ---------------------------------------------------------------------------
def test_rx14():
    socks = []
    try:
        sa, pida, _, _ = new_session("rx14a")
        sb, pidb, _, _ = new_session("rx14b")
        sc, pidc, _, _ = new_session("rx14c")
        socks = [sa, sb, sc]
        code = 8001
        content = unique_id("batch14")
        payload = f"{pida},{pidb},{pidc} {code} 1|{content}".encode()

        # Drain any stale pushes first (none expected from these fresh sessions).
        resp, pushes_a = do_rpc_collect_pushes(
            sa, "test/send_notification_batch", payload)
        push_a = pushes_a[0] if pushes_a else recv_notification_push(sa, 4.0)
        push_b = recv_notification_push(sb, 4.0)
        push_c = recv_notification_push(sc, 4.0)

        rows = query_notifications_multi([pida, pidb, pidc], code)
        db_created = set(r[4] for r in rows)
        push_created = [proto_get_int(p, 4) for p in (push_a, push_b, push_c)
                        if p is not None]
        push_ok = (resp.decode() == "ok" and all(p is not None for p in (push_a, push_b, push_c)) and
                   all(proto_get_int(p, 1) == code for p in (push_a, push_b, push_c)) and
                   all(proto_get_str(p, 2) == content for p in (push_a, push_b, push_c)) and
                   all(proto_get_int(p, 3) == pida for p in (push_a, push_b, push_c)) and
                   all(proto_get_int(p, 5) == 1 for p in (push_a, push_b, push_c)) and
                   len(set(push_created)) == 1)
        db3_ok = (len(rows) == 3 and len(db_created) == 1 and
                  all(r[3] == pida for r in rows))
        same_ts = (len(push_created) == 3 and len(db_created) == 1 and
                   push_created[0] == next(iter(db_created)))

        # >100 recipients persisted in chunks with shared createdAt.
        base = 880000000 + (RUN_TS % 10000) * 1000
        big_pids = [base + i for i in range(130)]
        code2 = 9002
        content2 = unique_id("chunk14")
        payload2 = f"{','.join(str(p) for p in big_pids)} {code2} 1|{content2}".encode()
        resp2 = do_rpc(sa, "test/send_notification_batch", payload2).decode()
        count = 0
        distinct_ts = 0
        deadline = time.time() + 5.0
        while time.time() < deadline:
            rows2 = query_notifications_multi(big_pids, code2)
            count = len(rows2)
            distinct_ts = len(set(r[4] for r in rows2))
            if count == 130:
                break
            time.sleep(0.2)
        ok = (push_ok and db3_ok and same_ts and resp2 == "ok" and
              count == 130 and distinct_ts == 1)
        record("RX-14", ok,
               f"resp={resp!r} push_ok={push_ok} db3={len(rows)} "
               f"db_ts={db_created} push_ts={push_created} same_ts={same_ts} "
               f"big_resp={resp2!r} big_count={count} big_distinct_ts={distinct_ts}")
    except Exception as e:
        record("RX-14", False, f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


# ---------------------------------------------------------------------------
# RX-15: caller-context rejection (storage from timer; kick wrong room)
# ---------------------------------------------------------------------------
def test_rx15():
    sa = sb = None
    coll = unique_id("rx15")
    try:
        sa, pida, _, _ = new_session("rx15a")
        sb, pidb, _, _ = new_session("rx15b")
        off = log_offset()
        r = do_rpc(sa, "test/storage_on_timer",
                   f"{coll}|ktimer|6869".encode()).decode()
        text = wait_log_since(
            off, r"storage_on_timer result=fail", timeout=4.0)
        got_result = "storage_on_timer result=fail" in text
        got_warn = re.search(r"writeStorageObject: no caller context", text) is not None
        db_row = query_storage_rows(coll)

        # kickPlayerFromRoom with mismatched room id -> rejected, target stays.
        cerr, rid = send_create_room(sa, category="rx15", max_players=4)
        join_err = None
        if cerr == 0:
            sb.sendall(encode_join_room(rid))
            join_err = recv_join_resp(sb)
            time.sleep(0.3)
        off2 = log_offset()
        kick_rpc = do_rpc(sa, "test/kick_player",
                          f"{rid + 100000} {pidb} 1".encode()).decode()
        text2 = wait_log_since(off2, r"kickPlayerFromRoom: room=\d+ does not match",
                               timeout=3.0)
        warn_match = re.search(r"kickPlayerFromRoom: room=\d+ does not match", text2) is not None
        players_after_bad = do_rpc(sa, "test/get_room_players", str(rid).encode()).decode()
        still_in = str(pidb) in players_after_bad.split(",")

        ok = (r == "ok" and got_result and got_warn and len(db_row) == 0 and
              cerr == 0 and join_err == 0 and kick_rpc == "ok" and
              warn_match and still_in)
        record("RX-15", ok,
               f"storage_resp={r!r} result_log={got_result} warn={got_warn} "
               f"db_rows={len(db_row)} create={cerr} join={join_err} "
               f"kick_warn={warn_match} still_in={still_in}")
    except Exception as e:
        record("RX-15", False, f"exception: {e}")
    finally:
        safe_close(sa)
        safe_close(sb)


# ---------------------------------------------------------------------------
# RX-17: incrementScore negative delta + metadata preserved
# ---------------------------------------------------------------------------
def test_rx17():
    sock = None
    name = unique_id("rx17")
    try:
        sock, _, _, _ = new_session("rx17")
        lb_op(sock, f"create|{name}|0|desc|")
        meta = ("META-PRESERVE-" + unique_id("rx17")).encode()
        lb_op(sock, f"update|{name}|3001|100|{meta.hex()}")
        lb_op(sock, f"incr|{name}|3001|-30")
        score = lb_op(sock, f"get_score|{name}|3001").strip()
        # Trigger snapshot write; wait for the metadata bytes to appear.
        r = lb_op(sock, "save_snapshot").strip()
        found = False
        deadline = time.time() + 5.0
        while time.time() < deadline:
            try:
                with open(SNAPSHOT_PATH, "rb") as f:
                    blob = f.read()
                if meta in blob:
                    found = True
                    break
            except OSError:
                pass
            time.sleep(0.2)
        ok = score == "70" and r == "ok" and found
        record("RX-17", ok,
               f"score_after_incr={score} (expect 70) save={r} meta_in_snapshot={found}")
        lb_op(sock, f"delete|{name}")
    except Exception as e:
        record("RX-17", False, f"exception: {e}")
    finally:
        safe_close(sock)


# ---------------------------------------------------------------------------
# RX-10: purge_inactive frames the work instead of blocking the global strand
# ---------------------------------------------------------------------------
def _console_inject(h, text):
    """Write key events for `text` into a console input buffer (Windows)."""
    import ctypes.wintypes as wt
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    write_input = k32.WriteConsoleInputW
    write_input.argtypes = [wt.HANDLE, wt.LPVOID, wt.DWORD,
                            ctypes.POINTER(wt.DWORD)]
    write_input.restype = wt.BOOL

    class KEY_EVENT_RECORD(ctypes.Structure):
        _fields_ = [("bKeyDown", wt.BOOL), ("wRepeatCount", wt.WORD),
                    ("wVirtualKeyCode", wt.WORD),
                    ("wVirtualScanCode", wt.WORD),
                    ("UnicodeChar", wt.WCHAR),
                    ("dwControlKeyState", wt.DWORD)]

    class INPUT_RECORD(ctypes.Structure):
        _fields_ = [("EventType", wt.WORD), ("KeyEvent", KEY_EVENT_RECORD)]

    recs = []
    for ch in text:
        vk = 0x0D if ch == "\r" else (0x20 if ch == " " else ord(ch.upper()))
        r = INPUT_RECORD()
        r.EventType = 1
        r.KeyEvent.bKeyDown = True
        r.KeyEvent.wRepeatCount = 1
        r.KeyEvent.wVirtualKeyCode = vk
        r.KeyEvent.wVirtualScanCode = 0
        r.KeyEvent.UnicodeChar = ch
        r.KeyEvent.dwControlKeyState = 0
        recs.append(r)
    arr = (INPUT_RECORD * len(recs))(*recs)
    written = wt.DWORD(0)
    return bool(write_input(h, arr, len(recs), ctypes.byref(written)))


def test_rx10():
    """purge_inactive 30 --yes with 450 stale accounts: first frame <=400,
    later frames finish in background (steady_timer), DB cleaned."""
    if os.name != "nt":
        record("RX-10", False, "console injection helper is Windows-only")
        return
    import ctypes.wintypes as wt
    proc = None
    conn_handle = None
    prefix = unique_id("oldpurge")
    try:
        # Seed 450 stale accounts (no need to bcrypt-hash: never logged in).
        conn = sqlite3.connect(DB_PATH)
        now_ms = int(time.time() * 1000)
        old_ms = now_ms - 40 * 86400 * 1000
        try:
            # Clean leftovers from previous failed runs with the same suffix
            # so the expected purge count is deterministic.
            conn.execute(
                "DELETE FROM players WHERE account_id IN "
                "(SELECT id FROM accounts WHERE email LIKE ?)",
                (prefix + "_%",))
            conn.execute(
                "DELETE FROM accounts WHERE email LIKE ?", (prefix + "_%",))
            for i in range(450):
                cur = conn.execute(
                    "INSERT INTO accounts (email, password_hash, created_at) "
                    "VALUES (?,?,?)", (f"{prefix}_{i}@test.galaxy", "x", old_ms))
                conn.execute("INSERT INTO players (account_id) VALUES (?)",
                             (cur.lastrowid,))
            conn.commit()
        finally:
            conn.close()

        write_config(None)
        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.FreeConsole()
        proc = subprocess.Popen(
            [SERVER_BIN], cwd=SERVER_DIR,
            creationflags=0x00000010 | 0x00000200)  # NEW_CONSOLE|NEW_GROUP
        deadline = time.time() + 15.0
        up = False
        while time.time() < deadline:
            if proc.poll() is not None:
                break
            try:
                s = socket.create_connection((HOST, TCP_PORT), timeout=1.0)
                s.close()
                up = True
                break
            except Exception:
                time.sleep(0.2)
        if not up:
            record("RX-10", False, f"server did not start (rc={proc.poll()})")
            return
        off = log_offset()
        time.sleep(0.5)
        attached = k32.AttachConsole(proc.pid)
        k32.CreateFileW.restype = wt.HANDLE
        k32.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID,
                                    wt.DWORD, wt.DWORD, wt.HANDLE]
        conn_handle = k32.CreateFileW("CONIN$", 0xC0000000, 3, None, 3, 0, None)
        send_ok = (bool(attached) and conn_handle not in (None, -1) and
                   _console_inject(conn_handle, "purge_inactive 30 --yes\r"))
        text = wait_log_since(
            off, rf"purge_inactive: finished, 450 of 450", timeout=10.0)
        m_sched = re.search(r"purge_inactive: scheduled (\d+)", text)
        m_first = re.search(r"first frame queued (\d+)", text)
        m_fin = re.search(r"purge_inactive: finished, (\d+) of (\d+)", text)
        conn = sqlite3.connect(DB_PATH)
        try:
            remaining = conn.execute(
                "SELECT COUNT(*) FROM accounts WHERE email LIKE ?",
                (prefix + "%",)).fetchone()[0]
        finally:
            conn.close()
        ok = (send_ok and m_sched is not None and int(m_sched.group(1)) == 450 and
              m_first is not None and int(m_first.group(1)) == 400 and
              m_fin is not None and int(m_fin.group(1)) == 450 and
              int(m_fin.group(2)) == 450 and remaining == 0)
        record("RX-10", ok,
               f"inject={send_ok} scheduled={m_sched.group(1) if m_sched else None} "
               f"first_frame={m_first.group(1) if m_first else None} "
               f"finished={m_fin.groups() if m_fin else None} remaining={remaining}")
        # Graceful stop via console command.
        try:
            _console_inject(conn_handle, "shutdown\r")
            proc.wait(timeout=10.0)
        except Exception:
            pass
    except Exception as e:
        record("RX-10", False, f"exception: {e}")
    finally:
        if proc is not None and proc.poll() is None:
            try:
                proc.kill()
            except Exception:
                pass


# ---------------------------------------------------------------------------
# Runner
# ---------------------------------------------------------------------------
def run_phase(name, overrides, tests):
    print("\n" + "=" * 70)
    print(f"PHASE {name}: overrides={overrides}")
    print("=" * 70)
    write_config(overrides)
    proc = start_server()
    if proc is None:
        for fn in tests:
            fn.__name__
            record(fn.__name__, False, "server failed to start")
        return
    try:
        for fn in tests:
            print(f"\n--- {fn.__name__} ---")
            try:
                fn()
            except Exception as e:
                record(fn.__name__, False, f"uncaught: {e}")
    finally:
        stop_server(proc)


def main():
    print("GalaxyFramework review-fixes targeted blackbox tests")
    print(f"Server dir: {SERVER_DIR}")
    save_config()
    try:
        run_phase("A-storage-wallet-match-leaderboard-notify", {
            "matchmaker.interval_sec": 1,
            "matchmaker.timeout_sec": 3,
            "matchmaker.criteria_expand_interval_sec": 1,
            "matchmaker.criteria_expand_max_rounds": 5,
        }, [test_rx02a, test_rx03, test_rx05a, test_rx05b, test_rx07a,
            test_rx07b, test_rx08, test_rx09, test_rx12, test_rx14,
            test_rx15, test_rx17])
        run_phase("B-token-sliding-invalid-msg", {
            "security.access_token_expire_sec": 4,
        }, [test_rx06])
        run_phase("C-refresh-expired-close", {
            "security.access_token_expire_sec": 60,
            "security.refresh_token_expire_sec": 2,
        }, [test_rx02b])
        run_phase("E-reconnect-roomlist-quickjoin", None,
                  [test_rx01, test_rx13, test_rx20])
        print("\n" + "=" * 70)
        print("PHASE D-console-purge-inactive (self-managed console server)")
        print("=" * 70)
        test_rx10()
    finally:
        restore_config()

    print("\n" + "=" * 70)
    print("SUMMARY")
    print("=" * 70)
    pass_n = 0
    fail_n = 0
    for tid, ok, detail in RESULTS:
        print(f"  {tid}: {'PASS' if ok else 'FAIL'} — {detail}")
        pass_n += 1 if ok else 0
        fail_n += 0 if ok else 1
    print(f"\nTotal: {len(RESULTS)}  PASS: {pass_n}  FAIL: {fail_n}")
    return 0 if fail_n == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
