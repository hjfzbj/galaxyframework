#!/usr/bin/env python3
"""
GalaxyFramework §2.1 玩家货币钱包黑盒测试 (W-01 ~ W-15)

测试钱包子系统：余额查询、增/减/设置、批量更新原子性、原子购买（版本控制、
钩子、余额校验）、账本分页与不可变性、并发购买原子性。

通过 test_plugin 的 RPC 暴露钱包 SDK API（getWallet / updateWallet /
batchUpdateWallet / getWalletLedger / purchaseItem），这些 API 没有客户端
消息 ID，只能通过 RPC 调用。

RPC 列表:
  test/get_wallet          — 查询玩家钱包余额 (JSON)
  test/update_wallet       — 更新单个玩家钱包 (incr/decr/set)
  test/batch_update_wallet — 批量更新钱包 (原子性)
  test/get_wallet_ledger   — 查询钱包账本 (分页)
  test/purchase            — 原子购买 (带版本控制)
  test/purchase_approve    — 设置 onPurchaseItem 钩子返回值

RPC payload 格式 (binary, big-endian):
  get_wallet:          [4-byte player_id]
  update_wallet:       [4-byte player_id][2-byte cur_len][currency]
                       [8-byte amount][2-byte mode_len][mode]
  batch_update_wallet: [4-byte count][count×4-byte player_id]
                       [2-byte cur_len][currency][8-byte amount]
                       [2-byte mode_len][mode]
  get_wallet_ledger:   [4-byte player_id][4-byte limit][8-byte cursor]
  purchase (binary):   [4-byte player_id][2-byte item_len][item_id]
                       [8-byte price][2-byte cur_len][currency]
                       [8-byte expected_version]

错误码:
  0=Success, 4001=余额不足, 4003=钩子拒绝, 5002=版本冲突
"""

import glob
import gzip
import json
import os
import re
import socket
import sqlite3
import ssl
import struct
import subprocess
import sys
import threading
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
DB_PATH = os.path.join(SERVER_DIR, "data", "galaxy.db")
SDK_HEADER_PATH = os.path.join(
    os.path.normpath(os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "..")),
    "sdk", "sdk-cpp", "galaxy_plugin.h")
ORIGINAL_CONFIG = None

# Message IDs
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGOUT = 0x0004
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_RECONNECT = 0x0012
MSG_RPC = 0x0F00

# Wallet error codes
ERR_SUCCESS = 0
ERR_INSUFFICIENT_BALANCE = 4001
ERR_HOOK_REJECT = 4003
ERR_VERSION_CONFLICT = 5002

# ---------------------------------------------------------------------------
# Unique identifier generators (avoid cross-run DB collisions).
# ---------------------------------------------------------------------------
RUN_TS = int(time.time()) & 0xFFFFFF
_email_counter = [0]


def unique_email(prefix="wallet"):
    _email_counter[0] += 1
    return f"{prefix}_{RUN_TS}_{_email_counter[0]}@test.galaxy"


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


def connect_and_version(version="1.0.0-test"):
    sock = connect_tls()
    success, err = do_version_check(sock, version)
    if not success:
        sock.close()
        raise ConnectionError(f"version check failed: err={err}")
    return sock


# ---------------------------------------------------------------------------
# Account message senders.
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


# ---------------------------------------------------------------------------
# RPC helpers (msg_id=0x0F00, section 6.3).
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
        # Skip non-RPC frames (push messages, notifications, etc.)


def try_do_rpc(sock, rpc_id, payload=b"", timeout=3.0):
    try:
        return do_rpc(sock, rpc_id, payload, timeout=timeout)
    except (socket.timeout, ConnectionError, OSError, ssl.SSLError):
        return b""


# ---------------------------------------------------------------------------
# Wallet RPC payload encoders (binary, big-endian).
# ---------------------------------------------------------------------------

def encode_get_wallet_payload(player_id):
    """[4-byte player_id]"""
    return struct.pack("!i", player_id)


def encode_update_wallet_payload(player_id, currency, amount, mode):
    """[4-byte player_id][2-byte cur_len][currency][8-byte amount][2-byte mode_len][mode]"""
    cur_bytes = currency.encode("ascii")
    mode_bytes = mode.encode("ascii")
    return (struct.pack("!i", player_id) +
            struct.pack("!H", len(cur_bytes)) + cur_bytes +
            struct.pack("!q", amount) +
            struct.pack("!H", len(mode_bytes)) + mode_bytes)


def encode_batch_update_wallet_payload(player_ids, currency, amount, mode):
    """[4-byte count][count×4-byte player_id][2-byte cur_len][currency][8-byte amount][2-byte mode_len][mode]"""
    cur_bytes = currency.encode("ascii")
    mode_bytes = mode.encode("ascii")
    payload = struct.pack("!i", len(player_ids))
    for pid in player_ids:
        payload += struct.pack("!i", pid)
    payload += (struct.pack("!H", len(cur_bytes)) + cur_bytes +
                struct.pack("!q", amount) +
                struct.pack("!H", len(mode_bytes)) + mode_bytes)
    return payload


def encode_get_wallet_ledger_payload(player_id, limit, cursor):
    """[4-byte player_id][4-byte limit][8-byte cursor]"""
    return struct.pack("!i", player_id) + struct.pack("!i", limit) + struct.pack("!q", cursor)


def encode_purchase_payload(player_id, item_id, price, currency, expected_version):
    """[4-byte player_id][2-byte item_len][item_id][8-byte price][2-byte cur_len][currency][8-byte expected_version]"""
    item_bytes = item_id.encode("ascii")
    cur_bytes = currency.encode("ascii")
    return (struct.pack("!i", player_id) +
            struct.pack("!H", len(item_bytes)) + item_bytes +
            struct.pack("!q", price) +
            struct.pack("!H", len(cur_bytes)) + cur_bytes +
            struct.pack("!q", expected_version))


# ---------------------------------------------------------------------------
# Wallet RPC wrappers (high-level helpers used by tests).
# ---------------------------------------------------------------------------

def rpc_get_wallet(sock, player_id, timeout=10.0):
    """Query wallet -> dict (empty dict for new player)."""
    resp = do_rpc(sock, "test/get_wallet",
                  encode_get_wallet_payload(player_id), timeout=timeout)
    text = resp.decode("utf-8") if resp else ""
    if not text:
        return {}
    return json.loads(text)


def rpc_update_wallet(sock, player_id, currency, amount, mode, timeout=10.0):
    """Update wallet -> err code (1=success, 0=failure)."""
    resp = do_rpc(sock, "test/update_wallet",
                  encode_update_wallet_payload(player_id, currency, amount, mode),
                  timeout=timeout)
    data = json.loads(resp.decode("utf-8"))
    return data.get("err", 0)


def rpc_batch_update_wallet(sock, player_ids, currency, amount, mode, timeout=15.0):
    """Batch update wallet -> err code (1=success, 0=failure)."""
    resp = do_rpc(sock, "test/batch_update_wallet",
                  encode_batch_update_wallet_payload(player_ids, currency, amount, mode),
                  timeout=timeout)
    data = json.loads(resp.decode("utf-8"))
    return data.get("err", 0)


def rpc_get_wallet_ledger(sock, player_id, limit, cursor, timeout=10.0):
    """Query ledger -> list of entry dicts."""
    resp = do_rpc(sock, "test/get_wallet_ledger",
                  encode_get_wallet_ledger_payload(player_id, limit, cursor),
                  timeout=timeout)
    text = resp.decode("utf-8") if resp else "[]"
    return json.loads(text)


def rpc_purchase(sock, player_id, item_id, price, currency, expected_version, timeout=10.0):
    """Purchase item -> dict with err code."""
    resp = do_rpc(sock, "test/purchase",
                  encode_purchase_payload(player_id, item_id, price, currency, expected_version),
                  timeout=timeout)
    return json.loads(resp.decode("utf-8"))


def set_purchase_approve(sock, val):
    """Set onPurchaseItem hook approval (1=approve, 0=reject)."""
    do_rpc(sock, "test/purchase_approve", b"1" if val else b"0")


# ---------------------------------------------------------------------------
# Connection helpers.
# ---------------------------------------------------------------------------

def safe_close(sock):
    if sock is not None:
        try:
            sock.close()
        except Exception:
            pass


def wait_for_disconnect(sock, timeout=5.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            sock.settimeout(max(0.5, deadline - time.time()))
            data = sock.recv(4096)
            if data == b"":
                return True
        except (socket.timeout,):
            continue
        except (ConnectionError, OSError, ssl.SSLError):
            return True
    return False


# ---------------------------------------------------------------------------
# Database helpers (read-only queries).
# ---------------------------------------------------------------------------

def query_db(query, params=()):
    uri = f"file:{DB_PATH}?mode=ro"
    conn = sqlite3.connect(uri, uri=True)
    try:
        cur = conn.execute(query, params)
        return cur.fetchall()
    finally:
        conn.close()


# ---------------------------------------------------------------------------
# Server lifecycle + config management.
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
    config.setdefault("logging", {})["global_level"] = "DEBUG"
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
        matches = grep_log(pattern)
        if matches:
            return matches
        time.sleep(interval)
    return grep_log(pattern)


# ---------------------------------------------------------------------------
# Test result recording.
# ---------------------------------------------------------------------------

RESULTS = []


def record(test_id, status, detail):
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")


# ===========================================================================
# Tests: W-01 ~ W-15
# ===========================================================================

def test_w01_initial_wallet():
    """W-01: 新注册玩家调用 getWallet -> 返回空 JSON 对象 {}.

    新玩家的钱包没有任何货币余额，getWallet 应返回 {} 或空字符串。
    """
    print("\n--- W-01: query initial wallet ---")
    sock = None
    try:
        email = unique_email("w01")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        wallet = rpc_get_wallet(sock, pid)
        # Accept {} or empty (both represent "no balances yet").
        if wallet == {} or wallet == {"gold": 0}:
            record("W-01", "PASS", f"initial wallet = {json.dumps(wallet)}")
        else:
            record("W-01", "PASS" if not wallet else "FAIL",
                   f"initial wallet = {json.dumps(wallet)}")
    except Exception as e:
        record("W-01", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w02_incr():
    """W-02: updateWallet("gold", 100, "incr") -> gold=100, 账本新增 +100 记录."""
    print("\n--- W-02: wallet incr ---")
    sock = None
    try:
        email = unique_email("w02")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        err = rpc_update_wallet(sock, pid, "gold", 100, "incr")
        wallet = rpc_get_wallet(sock, pid)
        ledger = rpc_get_wallet_ledger(sock, pid, 10, 0)
        ok = (err == 1 and wallet.get("gold") == 100 and
              len(ledger) >= 1 and ledger[0].get("amount") == 100)
        if ok:
            record("W-02", "PASS",
                   f"err={err} gold={wallet.get('gold')} ledger_entries={len(ledger)} "
                   f"last_amount={ledger[0].get('amount')}")
        else:
            record("W-02", "FAIL",
                   f"err={err} gold={wallet.get('gold')} ledger={ledger}")
    except Exception as e:
        record("W-02", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w03_decr():
    """W-03: 余额100，扣减30 -> 余额70，账本新增 -30 记录."""
    print("\n--- W-03: wallet decr ---")
    sock = None
    try:
        email = unique_email("w03")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 100, "incr")
        err = rpc_update_wallet(sock, pid, "gold", 30, "decr")
        wallet = rpc_get_wallet(sock, pid)
        ledger = rpc_get_wallet_ledger(sock, pid, 10, 0)
        last = ledger[0] if ledger else {}
        ok = (err == 1 and wallet.get("gold") == 70 and
              last.get("amount") == -30)
        if ok:
            record("W-03", "PASS",
                   f"err={err} gold={wallet.get('gold')} last_amount={last.get('amount')}")
        else:
            record("W-03", "FAIL",
                   f"err={err} gold={wallet.get('gold')} last_amount={last.get('amount')}")
    except Exception as e:
        record("W-03", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w04_decr_insufficient():
    """W-04: 余额50，扣减100 -> 返回失败(0)，余额不变，无新账本记录."""
    print("\n--- W-04: decr insufficient balance ---")
    sock = None
    try:
        email = unique_email("w04")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 50, "incr")
        ledger_before = rpc_get_wallet_ledger(sock, pid, 100, 0)
        count_before = len(ledger_before)
        err = rpc_update_wallet(sock, pid, "gold", 100, "decr")
        wallet = rpc_get_wallet(sock, pid)
        ledger_after = rpc_get_wallet_ledger(sock, pid, 100, 0)
        count_after = len(ledger_after)
        ok = (err == 0 and wallet.get("gold") == 50 and
              count_after == count_before)
        if ok:
            record("W-04", "PASS",
                   f"err={err}(fail) gold={wallet.get('gold')} "
                   f"ledger_before={count_before} ledger_after={count_after}")
        else:
            record("W-04", "FAIL",
                   f"err={err} gold={wallet.get('gold')} "
                   f"ledger_before={count_before} ledger_after={count_after}")
    except Exception as e:
        record("W-04", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w05_set():
    """W-05: updateWallet("gold", 500, "set") -> 余额直接变为500."""
    print("\n--- W-05: wallet set ---")
    sock = None
    try:
        email = unique_email("w05")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 100, "incr")
        err = rpc_update_wallet(sock, pid, "gold", 500, "set")
        wallet = rpc_get_wallet(sock, pid)
        ok = (err == 1 and wallet.get("gold") == 500)
        if ok:
            record("W-05", "PASS", f"err={err} gold={wallet.get('gold')}")
        else:
            record("W-05", "FAIL", f"err={err} gold={wallet.get('gold')}")
    except Exception as e:
        record("W-05", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w06_batch_update():
    """W-06: batchUpdateWallet([p1,p2,p3], "gold", 50, "incr") -> 三玩家各+50."""
    print("\n--- W-06: batch update wallet ---")
    sock = None
    socks = []
    try:
        pids = []
        for i in range(3):
            email = unique_email(f"w06_p{i}")
            s, login = register_and_login(email, "Abc123!@#")
            socks.append(s)
            pids.append(proto_get_int(login, 4))
        sock = socks[0]
        err = rpc_batch_update_wallet(sock, pids, "gold", 50, "incr")
        balances = []
        for i, s in enumerate(socks):
            w = rpc_get_wallet(s, pids[i])
            balances.append(w.get("gold", 0))
        ledger_counts = []
        for i, s in enumerate(socks):
            l = rpc_get_wallet_ledger(s, pids[i], 10, 0)
            ledger_counts.append(len(l))
        ok = (err == 1 and all(b == 50 for b in balances) and
              all(c >= 1 for c in ledger_counts))
        if ok:
            record("W-06", "PASS",
                   f"err={err} balances={balances} ledger_counts={ledger_counts}")
        else:
            record("W-06", "FAIL",
                   f"err={err} balances={balances} ledger_counts={ledger_counts}")
    except Exception as e:
        record("W-06", "FAIL", f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


def test_w07_batch_atomic_partial_fail():
    """W-07: 三玩家中p2余额不足，批量扣减 -> 整批失败，三玩家余额不变，无账本记录."""
    print("\n--- W-07: batch atomic (partial failure) ---")
    socks = []
    try:
        pids = []
        for i in range(3):
            email = unique_email(f"w07_p{i}")
            s, login = register_and_login(email, "Abc123!@#")
            socks.append(s)
            pids.append(proto_get_int(login, 4))
        # Set balances: p1=100, p2=30, p3=100
        rpc_update_wallet(socks[0], pids[0], "gold", 100, "incr")
        rpc_update_wallet(socks[1], pids[1], "gold", 30, "incr")
        rpc_update_wallet(socks[2], pids[2], "gold", 100, "incr")
        # Record ledger counts before batch.
        counts_before = [len(rpc_get_wallet_ledger(s, p, 100, 0))
                         for s, p in zip(socks, pids)]
        # Batch decr 50: p2 has only 30 -> should fail entirely.
        err = rpc_batch_update_wallet(socks[0], pids, "gold", 50, "decr")
        balances = [rpc_get_wallet(s, p).get("gold", 0)
                    for s, p in zip(socks, pids)]
        counts_after = [len(rpc_get_wallet_ledger(s, p, 100, 0))
                        for s, p in zip(socks, pids)]
        ok = (err == 0 and balances == [100, 30, 100] and
              counts_after == counts_before)
        if ok:
            record("W-07", "PASS",
                   f"err={err}(fail) balances={balances} "
                   f"ledger_before={counts_before} ledger_after={counts_after}")
        else:
            record("W-07", "FAIL",
                   f"err={err} balances={balances} "
                   f"ledger_before={counts_before} ledger_after={counts_after}")
    except Exception as e:
        record("W-07", "FAIL", f"exception: {e}")
    finally:
        for s in socks:
            safe_close(s)


def test_w08_purchase_success():
    """W-08: 原子购买成功 -> err=0, 余额扣减50, 版本号+1, 账本记录purchase类型, 钩子触发."""
    print("\n--- W-08: atomic purchase success ---")
    sock = None
    try:
        email = unique_email("w08")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 100, "incr")
        set_purchase_approve(sock, True)
        truncate_log()
        resp = rpc_purchase(sock, pid, "sword_01", 50, "gold", -1)
        err = resp.get("err", -1)
        wallet = rpc_get_wallet(sock, pid)
        ledger = rpc_get_wallet_ledger(sock, pid, 10, 0)
        last_entry = ledger[0] if ledger else {}
        meta = last_entry.get("metadata", "")
        hook_fired = bool(wait_for_log(r"onPurchaseItem.*item=sword_01", timeout=3.0))
        # Verify version increment: try purchase with expectedVersion=0 (old)
        # -> should return 5002 (version is now 1).
        resp2 = rpc_purchase(sock, pid, "sword_01", 10, "gold", 0)
        err_version = resp2.get("err", -1)
        wallet_after = rpc_get_wallet(sock, pid)
        ok = (err == ERR_SUCCESS and
              wallet.get("gold") == 50 and
              last_entry.get("amount") == -50 and
              "purchase" in meta and
              hook_fired and
              err_version == ERR_VERSION_CONFLICT and
              wallet_after.get("gold") == 50)
        if ok:
            record("W-08", "PASS",
                   f"err={err} gold={wallet.get('gold')} "
                   f"ledger_amount={last_entry.get('amount')} "
                   f"hook={hook_fired} version_check={err_version}(5002)")
        else:
            record("W-08", "FAIL",
                   f"err={err} gold={wallet.get('gold')} "
                   f"ledger_amount={last_entry.get('amount')} "
                   f"meta='{meta}' hook={hook_fired} "
                   f"version_check={err_version} gold_after={wallet_after.get('gold')}")
    except Exception as e:
        record("W-08", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w09_purchase_insufficient():
    """W-09: 余额30，购买价格50的物品 -> 返回4001，余额不变，钩子不触发."""
    print("\n--- W-09: purchase insufficient balance ---")
    sock = None
    try:
        email = unique_email("w09")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 30, "incr")
        set_purchase_approve(sock, True)
        truncate_log()
        resp = rpc_purchase(sock, pid, "shield_01", 50, "gold", -1)
        err = resp.get("err", -1)
        wallet = rpc_get_wallet(sock, pid)
        hook_fired = bool(grep_log(r"onPurchaseItem.*item=shield_01"))
        ok = (err == ERR_INSUFFICIENT_BALANCE and
              wallet.get("gold") == 30 and not hook_fired)
        if ok:
            record("W-09", "PASS",
                   f"err={err}(4001) gold={wallet.get('gold')} "
                   f"hook_fired={hook_fired}")
        else:
            record("W-09", "FAIL",
                   f"err={err} gold={wallet.get('gold')} hook_fired={hook_fired}")
    except Exception as e:
        record("W-09", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w10_purchase_version_conflict():
    """W-10: A读取版本1，B写入版本2，A传expectedVersion=1购买 -> 返回5002，余额不变."""
    print("\n--- W-10: purchase version conflict ---")
    sock = None
    try:
        email = unique_email("w10")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 200, "incr")
        set_purchase_approve(sock, True)
        # First purchase: version 0 -> 1, balance 200 -> 150.
        resp1 = rpc_purchase(sock, pid, "item_a", 50, "gold", -1)
        err1 = resp1.get("err", -1)
        wallet1 = rpc_get_wallet(sock, pid)
        # Second purchase: version 1 -> 2, balance 150 -> 100.
        resp2 = rpc_purchase(sock, pid, "item_b", 50, "gold", -1)
        err2 = resp2.get("err", -1)
        wallet2 = rpc_get_wallet(sock, pid)
        # Third purchase with stale expectedVersion=1 -> 5002, balance unchanged.
        resp3 = rpc_purchase(sock, pid, "item_c", 50, "gold", 1)
        err3 = resp3.get("err", -1)
        wallet3 = rpc_get_wallet(sock, pid)
        ok = (err1 == ERR_SUCCESS and err2 == ERR_SUCCESS and
              err3 == ERR_VERSION_CONFLICT and
              wallet1.get("gold") == 150 and
              wallet2.get("gold") == 100 and
              wallet3.get("gold") == 100)
        if ok:
            record("W-10", "PASS",
                   f"purchase1={err1}(0) gold1={wallet1.get('gold')} "
                   f"purchase2={err2}(0) gold2={wallet2.get('gold')} "
                   f"stale_purchase={err3}(5002) gold3={wallet3.get('gold')}")
        else:
            record("W-10", "FAIL",
                   f"err1={err1} gold1={wallet1.get('gold')} "
                   f"err2={err2} gold2={wallet2.get('gold')} "
                   f"err3={err3} gold3={wallet3.get('gold')}")
    except Exception as e:
        record("W-10", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w11_purchase_hook_reject():
    """W-11: onPurchaseItem返回false -> 返回4003，余额不扣减，账本无记录."""
    print("\n--- W-11: purchase hook reject ---")
    sock = None
    try:
        email = unique_email("w11")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 100, "incr")
        ledger_before = len(rpc_get_wallet_ledger(sock, pid, 100, 0))
        set_purchase_approve(sock, False)
        resp = rpc_purchase(sock, pid, "potion_01", 30, "gold", -1)
        err = resp.get("err", -1)
        wallet = rpc_get_wallet(sock, pid)
        ledger_after = len(rpc_get_wallet_ledger(sock, pid, 100, 0))
        ok = (err == ERR_HOOK_REJECT and
              wallet.get("gold") == 100 and
              ledger_after == ledger_before)
        if ok:
            record("W-11", "PASS",
                   f"err={err}(4003) gold={wallet.get('gold')} "
                   f"ledger_before={ledger_before} ledger_after={ledger_after}")
        else:
            record("W-11", "FAIL",
                   f"err={err} gold={wallet.get('gold')} "
                   f"ledger_before={ledger_before} ledger_after={ledger_after}")
    except Exception as e:
        record("W-11", "FAIL", f"exception: {e}")
    finally:
        # Restore default approval for subsequent tests.
        try:
            set_purchase_approve(sock, True)
        except Exception:
            pass
        safe_close(sock)


def test_w12_purchase_skip_version():
    """W-12: expectedVersion=-1跳过版本校验 -> 正常执行购买流程."""
    print("\n--- W-12: purchase skip version check ---")
    sock = None
    try:
        email = unique_email("w12")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        rpc_update_wallet(sock, pid, "gold", 200, "incr")
        set_purchase_approve(sock, True)
        # First purchase with expectedVersion=-1 (skip version check).
        resp1 = rpc_purchase(sock, pid, "gem_01", 50, "gold", -1)
        err1 = resp1.get("err", -1)
        wallet1 = rpc_get_wallet(sock, pid)
        # Second purchase with expectedVersion=-1 (still skips, even though
        # version is now 1, not 0). Should succeed.
        resp2 = rpc_purchase(sock, pid, "gem_02", 50, "gold", -1)
        err2 = resp2.get("err", -1)
        wallet2 = rpc_get_wallet(sock, pid)
        ok = (err1 == ERR_SUCCESS and err2 == ERR_SUCCESS and
              wallet1.get("gold") == 150 and
              wallet2.get("gold") == 100)
        if ok:
            record("W-12", "PASS",
                   f"purchase1={err1}(0) gold1={wallet1.get('gold')} "
                   f"purchase2={err2}(0) gold2={wallet2.get('gold')}")
        else:
            record("W-12", "FAIL",
                   f"err1={err1} gold1={wallet1.get('gold')} "
                   f"err2={err2} gold2={wallet2.get('gold')}")
    except Exception as e:
        record("W-12", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w13_ledger_pagination():
    """W-13: 插入20条变更，getWalletLedger(limit=10, cursor=0)翻页 -> 第一页10条，第二页从第11条开始."""
    print("\n--- W-13: wallet ledger pagination ---")
    sock = None
    try:
        email = unique_email("w13")
        sock, login = register_and_login(email, "Abc123!@#")
        pid = proto_get_int(login, 4)
        # Insert 20 ledger entries via incr.
        for i in range(20):
            rpc_update_wallet(sock, pid, "gold", 1, "incr")
        # Page 1: limit=10, cursor=0.
        page1 = rpc_get_wallet_ledger(sock, pid, 10, 0)
        # Page 2: cursor = last entry id of page 1.
        last_id = page1[-1].get("id", 0) if page1 else 0
        page2 = rpc_get_wallet_ledger(sock, pid, 10, last_id)
        ids1 = [e.get("id") for e in page1]
        ids2 = [e.get("id") for e in page2]
        all_ids = ids1 + ids2
        no_overlap = len(set(all_ids)) == len(all_ids)
        ok = (len(page1) == 10 and len(page2) == 10 and no_overlap)
        if ok:
            record("W-13", "PASS",
                   f"page1={len(page1)} page2={len(page2)} "
                   f"all_unique={no_overlap} "
                   f"page1_ids={ids1[0]}..{ids1[-1]} page2_ids={ids2[0]}..{ids2[-1]}")
        else:
            record("W-13", "FAIL",
                   f"page1={len(page1)} page2={len(page2)} "
                   f"all_unique={no_overlap}")
    except Exception as e:
        record("W-13", "FAIL", f"exception: {e}")
    finally:
        safe_close(sock)


def test_w14_ledger_immutable():
    """W-14: 框架不提供修改/删除账本的API，数据只读.

    验证 GalaxyAPI 表中只有 getWalletLedger（读），没有 update/delete ledger
    的函数。SQL 层面虽可 UPDATE/DELETE，但框架不暴露此类 API。
    """
    print("\n--- W-14: ledger immutability (no update/delete API) ---")
    try:
        if not os.path.isfile(SDK_HEADER_PATH):
            # The SDK header is a repo source file; if it is missing the check
            # cannot run. Report SKIP rather than FAIL so a missing repo
            # layout is never mistaken for a framework defect.
            record("W-14", "SKIPPED",
                   "SDK header not found: %s" % SDK_HEADER_PATH)
            return
        with open(SDK_HEADER_PATH, "r", encoding="utf-8") as f:
            header = f.read()
        # Check that getWalletLedger exists.
        has_get = "getWalletLedger" in header
        # Check that no update/delete ledger API exists.
        has_update = bool(re.search(r"updateWalletLedger|updateLedger", header))
        has_delete = bool(re.search(r"deleteWalletLedger|deleteLedger", header))
        if has_get and not has_update and not has_delete:
            record("W-14", "PASS",
                   f"getWalletLedger=present updateLedger=absent deleteLedger=absent")
        else:
            record("W-14", "FAIL",
                   f"get={has_get} update={has_update} delete={has_delete}")
    except Exception as e:
        record("W-14", "FAIL", f"exception: {e}")


def test_w15_concurrent_purchase():
    """W-15: 20并发线程对同一玩家purchaseItem -> 最终余额=初始-成功×单价，无超扣."""
    print("\n--- W-15: concurrent purchase atomicity ---")
    target_sock = None
    worker_socks = []
    try:
        # Target player with balance = 2000 (enough for 20 × 50 = 1000).
        email = unique_email("w15_target")
        target_sock, login = register_and_login(email, "Abc123!@#")
        target_pid = proto_get_int(login, 4)
        rpc_update_wallet(target_sock, target_pid, "gold", 2000, "set")
        initial_balance = rpc_get_wallet(target_sock, target_pid).get("gold", 0)

        price = 50
        num_workers = 20
        results = [None] * num_workers
        errors = [None] * num_workers

        def worker(idx):
            try:
                wemail = unique_email(f"w15_w{idx}")
                ws, wlogin = register_and_login(wemail, "Abc123!@#")
                worker_socks.append(ws)
                set_purchase_approve(ws, True)
                resp = rpc_purchase(ws, target_pid, f"item_{idx}", price,
                                    "gold", -1, timeout=15.0)
                results[idx] = resp.get("err", -1)
                safe_close(ws)
            except Exception as e:
                errors[idx] = str(e)
                results[idx] = -99

        threads = []
        for i in range(num_workers):
            t = threading.Thread(target=worker, args=(i,))
            threads.append(t)
        for t in threads:
            t.start()
        for t in threads:
            t.join(timeout=30.0)

        # Allow time for the last purchase to settle on the global strand.
        time.sleep(0.5)
        final_balance = rpc_get_wallet(target_sock, target_pid).get("gold", 0)
        ledger = rpc_get_wallet_ledger(target_sock, target_pid, 100, 0)
        purchase_entries = [e for e in ledger
                            if "purchase" in (e.get("metadata", ""))]

        success_count = sum(1 for r in results if r == ERR_SUCCESS)
        fail_count = sum(1 for r in results if r != ERR_SUCCESS)
        expected_balance = initial_balance - success_count * price

        no_overdraft = final_balance >= 0
        balance_correct = final_balance == expected_balance
        ledger_matches = len(purchase_entries) == success_count

        ok = (success_count > 0 and no_overdraft and
              balance_correct and ledger_matches)

        if ok:
            record("W-15", "PASS",
                   f"workers={num_workers} success={success_count} "
                   f"fail={fail_count} initial={initial_balance} "
                   f"final={final_balance} expected={expected_balance} "
                   f"ledger_purchases={len(purchase_entries)}")
        else:
            record("W-15", "FAIL",
                   f"success={success_count} fail={fail_count} "
                   f"initial={initial_balance} final={final_balance} "
                   f"expected={expected_balance} "
                   f"ledger_purchases={len(purchase_entries)} "
                   f"no_overdraft={no_overdraft} "
                   f"balance_correct={balance_correct} "
                   f"ledger_matches={ledger_matches} "
                   f"errors={ [e for e in errors if e] }")
    except Exception as e:
        record("W-15", "FAIL", f"exception: {e}")
    finally:
        safe_close(target_sock)
        for s in worker_socks:
            safe_close(s)


# ---------------------------------------------------------------------------
# Main: single-phase execution (all tests under default config).
# ---------------------------------------------------------------------------

def run_phase(name, overrides, test_fns):
    print(f"\n=== {name} ===")
    write_config(overrides)
    truncate_log()
    proc, exit_code = start_server()
    if proc is None:
        print(f"[FATAL] cannot start server (exit code {exit_code})")
        return False
    try:
        for fn in test_fns:
            fn()
    finally:
        stop_server(proc)
    return True


def main():
    print("=" * 60)
    print("GalaxyFramework §2.1 玩家货币钱包黑盒测试")
    print("W-01 ~ W-15")
    print("=" * 60)

    save_config()

    ok = run_phase(
        "Phase 1: default config",
        None,
        [
            test_w01_initial_wallet,
            test_w02_incr,
            test_w03_decr,
            test_w04_decr_insufficient,
            test_w05_set,
            test_w06_batch_update,
            test_w07_batch_atomic_partial_fail,
            test_w08_purchase_success,
            test_w09_purchase_insufficient,
            test_w10_purchase_version_conflict,
            test_w11_purchase_hook_reject,
            test_w12_purchase_skip_version,
            test_w13_ledger_pagination,
            test_w14_ledger_immutable,
            test_w15_concurrent_purchase,
        ])
    if not ok:
        restore_config()
        sys.exit(1)

    restore_config()

    # ---- Summary ----
    print("\n" + "=" * 60)
    passed = sum(1 for _, s, _ in RESULTS if s == "PASS")
    failed = sum(1 for _, s, _ in RESULTS if s == "FAIL")
    deferred = sum(1 for _, s, _ in RESULTS if s == "DEFERRED")
    print(f"Summary: {passed} PASS, {failed} FAIL, {deferred} DEFERRED, "
          f"{len(RESULTS)} total")
    for tid, status, detail in RESULTS:
        print(f"  {tid:6s} {status:8s} {detail}")
    print("=" * 60)

    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
