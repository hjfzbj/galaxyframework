#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S2 阶段 · 账号系统与玩家资料 黑盒测试（方案书 5.5）

覆盖：
  A. 注册/登录回归 + 注册响应无 token + **注册后未登录发 0x1000+ 被相位白名单断开**
  B. 0x1000 创建昵称：长度边界 / 非中文 / 空串 / 成功 / 重复 / 已有昵称
  C. 0x1000 敏感词（10003 + rule 编号，不回显原词）
  D. 0x1002 查询资料：自己 / 他人 / 不存在
  E. 0x1004 改昵称：成功 / 旧名释放 / 冷却 / 无昵称
  F. 空 payload 与 req_id 红线
  G. 聊天二道防线（0x0044/0x0045/0x0048，敏感词打码不丢弃）
  H. 敏感词热加载（改文件后 60s 内生效，**昵称 + 聊天两条路径**）
  I. 注册表跨重启持久化
  J. 重入幂等代理验证（重连多次，资料不翻倍）
  K. 改密走框架 0x0016（成功=断开、失败=有响应、**未登录发 0x0016 被断开**）
  G2. protozero 编解码契约黑盒复验（未知字段跳过 / wire 损坏 / string 超上限）
  R. 并发同名昵称竞态（恰好一个成功，注册表无双占）

用法（推荐：脚本自管服务器生命周期）：
  python tests/test_s2_nickname.py --server-bin <galaxy_server路径> --cwd <运行时目录>

若已手动启动服务器（只跑协议用例）：
  python tests/test_s2_nickname.py --no-manage

说明：自管模式下脚本会备份并临时改写 <cwd>/config/sanguosha.json 与
      <cwd>/config/filter_words.txt，结束后自动恢复（异常也会恢复）。
"""
import argparse
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

# ---------------------------------------------------------------------------
# Protobuf 最小编解码（只依赖标准库）
# ---------------------------------------------------------------------------
def pb_varint(value):
    out = bytearray()
    while True:
        b = value & 0x7F
        value >>= 7
        if value:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


def pb_string_field(field_no, text):
    raw = text.encode("utf-8")
    return pb_varint((field_no << 3) | 2) + pb_varint(len(raw)) + raw


def pb_uint_field(field_no, value):
    return pb_varint((field_no << 3) | 0) + pb_varint(value)


def pb_int64_field(field_no, value):
    if value < 0:
        value += 1 << 64
    return pb_varint((field_no << 3) | 0) + pb_varint(value)


def pb_parse(data):
    """解析为 {field_no: int|bytes}（重复字段只保留最后一个）。"""
    fields = {}
    i, n = 0, len(data)
    while i < n:
        key, shift = 0, 0
        while i < n:
            b = data[i]; i += 1
            key |= (b & 0x7F) << shift
            shift += 7
            if not (b & 0x80):
                break
        field_no, wire = key >> 3, key & 0x07
        if wire == 0:
            val, shift = 0, 0
            while i < n:
                b = data[i]; i += 1
                val |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
            fields[field_no] = val
        elif wire == 2:
            length, shift = 0, 0
            while i < n:
                b = data[i]; i += 1
                length |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
            fields[field_no] = data[i:i + length]
            i += length
        elif wire == 5:
            fields[field_no] = data[i:i + 4]; i += 4
        elif wire == 1:
            fields[field_no] = data[i:i + 8]; i += 8
        else:
            break
    return fields


def pb_get_int(fields, no, default=0):
    v = fields.get(no)
    if isinstance(v, int):
        return v
    if isinstance(v, (bytes, bytearray)) and len(v) <= 8:
        return int.from_bytes(v, "little")
    return default


def pb_get_sint(fields, no, default=0, bits=32):
    """读**有符号**整型字段（proto3 的 int32 / int64），并做符号还原。

    ⚠️ 为什么不能直接用 pb_get_int 读 int32 负值：
       protobuf 对 int32 的负值会**先符号扩展到 64 位**再按 varint 编码
       （zigzag 只用于 sint32/sint64，int32/int64 **不是** zigzag）。
       于是 `rule = -1` 在 wire 上是一个 10 字节 varint，解码出的无符号值是
       18446744073709551615（= 2^64-1）。直接拿它和 -1 比较**必然失败**，
       打印出来也是一个巨大的正数，极易被误判成"服务端返回了垃圾值"。
       本函数按位宽还原补码：bits=32 → 取低 32 位后 >=2^31 则减 2^32。

    bits：32 用于 int32 字段（如 `rule`）；64 用于 int64 字段
       （如 `score` / `cooldown_end`）。字段不存在时返回 default。
    """
    v = fields.get(no)
    if not isinstance(v, int):
        if isinstance(v, (bytes, bytearray)) and len(v) <= 8:
            v = int.from_bytes(v, "little")
        else:
            return default
    if bits == 32:
        v &= 0xFFFFFFFF
        if v >= (1 << 31):
            v -= (1 << 32)
    else:
        if v >= (1 << 63):
            v -= (1 << 64)
    return v


def pb_get_str(fields, no, default=""):
    v = fields.get(no)
    return v.decode("utf-8", errors="replace") if isinstance(v, (bytes, bytearray)) else default


# ---------------------------------------------------------------------------
# Galaxy wire 帧
# ---------------------------------------------------------------------------
K_FLAG_GZIP = 0x01


def encode_frame(msg_id, payload=b"", flags=0, ser_type=0):
    length = 2 + 1 + 1 + len(payload)
    return (struct.pack("!I", length) + struct.pack("!H", msg_id) +
            struct.pack("!B", flags) + struct.pack("!B", ser_type) + payload)


def recv_exact(sock, n):
    data = bytearray()
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("connection closed by peer")
        data.extend(chunk)
    return bytes(data)


def recv_frame(sock, timeout=10.0):
    sock.settimeout(timeout)
    header = recv_exact(sock, 4)
    length = struct.unpack("!I", header)[0]
    if length < 4:
        raise ValueError("frame length too short: %d" % length)
    body = recv_exact(sock, length)
    msg_id = struct.unpack("!H", body[0:2])[0]
    flags, ser_type = body[2], body[3]
    payload = body[4:]
    if flags & K_FLAG_GZIP:
        import gzip
        payload = gzip.decompress(payload)
    return msg_id, flags, ser_type, payload


# ---------------------------------------------------------------------------
# 结果收集
# ---------------------------------------------------------------------------
class Report(object):
    def __init__(self):
        self.items = []
        self.skipped = []

    def add(self, name, ok, detail):
        self.items.append((name, bool(ok), detail))
        print("[%s] %s\n      %s" % ("PASS" if ok else "FAIL", name, detail))

    def skip(self, name, detail):
        """不计入总数：条件不满足时明确跳过（如非自管模式拿不到运行时目录）。"""
        self.skipped.append(name)
        print("[SKIP] %s\n      %s" % (name, detail))

    @property
    def passed(self):
        return sum(1 for _, ok, _ in self.items if ok)

    @property
    def total(self):
        return len(self.items)

    def ok(self):
        return self.passed == self.total


class Server(object):
    """启动/停止 galaxy_server，并把 stdout+stderr 收集到内存供日志断言。

    ★为什么必须收集日志：方案书 5.5 有"服务端不回包 + 记 ERROR"这类判据，
      只断言"没收到响应"无法区分"判失败不回包"与"服务器压根没收到"。
      本类与 S0/S1 脚本的 Server 同构（线程泵读 stdout）。
    """

    def __init__(self, server_bin, cwd, host, port):
        self.server_bin = server_bin
        self.cwd = cwd
        self.host = host
        self.port = port
        self.proc = None
        self.log_lines = []
        self._thread = None

    def _pump(self):
        try:
            for line in iter(self.proc.stdout.readline, b""):
                self.log_lines.append(line.decode("utf-8", "replace").rstrip())
        except Exception:
            pass

    def start(self, timeout=30.0):
        self.log_lines = []
        self.proc = subprocess.Popen(
            [self.server_bin], cwd=self.cwd,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            creationflags=(subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0),
        )
        self._thread = threading.Thread(target=self._pump, daemon=True)
        self._thread.start()
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError("server exited early (code=%s):\n%s"
                                   % (self.proc.returncode, self.tail_log(30)))
            try:
                s = socket.create_connection((self.host, self.port), timeout=1)
                s.close()
                return
            except OSError:
                time.sleep(0.3)
        raise RuntimeError("server did not become ready within %.0fs" % timeout)

    def stop(self):
        if self.proc is None:
            return
        try:
            self.proc.terminate()
            self.proc.wait(timeout=10)
        except Exception:
            try:
                self.proc.kill()
                self.proc.wait(timeout=5)
            except Exception:
                pass
        self.proc = None

    def log_text(self):
        return "\n".join(self.log_lines)

    def tail_log(self, n=20):
        return "\n".join(self.log_lines[-n:])

    def has_log(self, needle):
        return needle in self.log_text()

    def wait_log(self, needle, timeout=5.0):
        """日志是异步泵入的，断言前先等它出现，避免时序抖动误判。"""
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.log_text():
                return True
            time.sleep(0.2)
        return False


def wait_port_free(port, host="127.0.0.1", timeout=15.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            s = socket.create_connection((host, port), timeout=0.5)
            s.close()
            time.sleep(0.3)
        except OSError:
            return True
    return False


def write_text(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def write_json(path, cfg):
    with open(path, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)


# ---------------------------------------------------------------------------
# 消息号与错误码
# ---------------------------------------------------------------------------
MSG_VERSION_CHECK = 0x0002
MSG_LOGOUT = 0x0004
MSG_CHANGE_PASSWORD = 0x0016
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_JOIN_CHANNEL = 0x0040
MSG_SEND_CHANNEL_MESSAGE = 0x0044
MSG_SEND_CHANNEL_MESSAGE_RESP = 0x0045
MSG_CHAT_MESSAGE_PUSH = 0x0048

MSG_CREATE_NICKNAME = 0x1000
MSG_QUERY_PROFILE = 0x1002
MSG_CHANGE_NICKNAME = 0x1004

ERR_OK = 0
ERR_MSG_INTERCEPTED = 3
ERR_NICKNAME_INVALID = 10003
ERR_NICKNAME_TAKEN = 10004
ERR_NICKNAME_COOLDOWN = 10005
ERR_NICKNAME_EXISTS = 10006
ERR_NICKNAME_NONE = 10007
ERR_PROFILE_NOT_FOUND = 10009

WORLD_CHANNEL = "__world__"


def connect(host, port, tls=False):
    s = socket.create_connection((host, port), timeout=10)
    if tls:
        import ssl
        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        s = ctx.wrap_socket(s)
    return s


def do_version_check(sock, version, timeout=10.0):
    """发 0x0002。框架无论放行还是拒绝都会回一帧，故必须读掉。"""
    sock.sendall(encode_frame(MSG_VERSION_CHECK, pb_string_field(1, version)))
    msg_id, _, _, resp = recv_frame(sock, timeout)
    if msg_id != MSG_VERSION_CHECK:
        return False, {"_error": "msgId=0x%04X" % msg_id}
    f = pb_parse(resp)
    return bool(pb_get_int(f, 1, 0)), f


def expect_disconnect(sock, msg_id, payload, timeout=3.0):
    """发一帧，期望**被断开且无任何响应**。返回 (disconnected, detail)。

    ★用途：区分"主动断开"的不同成因。框架有多条路径都以 close() 收场，
      若不逐条单独构造，就无法分辨是"操作成功"还是"被协议层拒绝"。
      判据：recv_frame 抛超时/连接错误 = 无响应；读到 EOF = 连接已关闭。
    """
    sock.settimeout(timeout)
    try:
        sock.sendall(encode_frame(msg_id, payload))
    except OSError as e:
        return True, "发送即失败（连接已关）：%s" % e
    try:
        mid, _, _, _ = recv_frame(sock, timeout)
        return False, "意外收到响应 msgId=0x%04X" % mid
    except Exception:
        return True, "无响应/连接关闭（符合预期）"


def register_login(host, port, email, password, tls=False, timeout=10.0):
    """完整流程：连接 → 版本校验 → 注册 → 登录。返回 (sock, player_id, register_fields)。"""
    sock = connect(host, port, tls)
    ok, _ = do_version_check(sock, "1.0.0", timeout)
    if not ok:
        sock.close()
        raise RuntimeError("version check rejected")

    sock.sendall(encode_frame(MSG_REGISTER,
                              pb_string_field(1, email) + pb_string_field(2, password)))
    mid, _, _, resp = recv_frame(sock, timeout)
    if mid != MSG_REGISTER:
        sock.close()
        raise RuntimeError("register: unexpected msgId=0x%04X" % mid)
    reg = pb_parse(resp)

    sock.sendall(encode_frame(MSG_LOGIN,
                              pb_string_field(1, email) + pb_string_field(2, password)))
    mid, _, _, resp = recv_frame(sock, timeout)
    if mid != MSG_LOGIN:
        sock.close()
        raise RuntimeError("login: unexpected msgId=0x%04X" % mid)
    lg = pb_parse(resp)
    # ★proto3：error_code=0 是默认值、不产生字节，故必须用缺省 0 读取。
    if pb_get_int(lg, 1, 0) != 0:
        sock.close()
        raise RuntimeError("login failed: error_code=%d" % pb_get_int(lg, 1, 0))
    pid = pb_get_int(lg, 4, 0)
    return sock, pid, reg


def req_rsp(sock, msg_id, payload, timeout=10.0):
    """发一帧并读一帧，返回 (msg_id, fields)。"""
    sock.sendall(encode_frame(msg_id, payload))
    mid, _, _, resp = recv_frame(sock, timeout)
    return mid, pb_parse(resp)


# ---------------------------------------------------------------------------
# 昵称生成（每次运行都不同，避免与历史注册表冲突）
# ---------------------------------------------------------------------------
_POOL = "赵钱孙李周吴郑王冯陈褚卫蒋沈韩杨朱秦尤许何吕施张孔曹严华金魏陶姜" \
        "戚谢邹喻柏水窦章云苏潘葛奚范彭郎鲁韦昌马苗凤花方俞任袁柳酆鲍史唐"


def make_name(idx):
    """生成 3 个汉字的昵称；同一 idx 在同一秒内稳定，跨运行基本不重复。"""
    n = len(_POOL)
    x = (int(time.time() * 1000) % 1000003) + idx * 7919
    c1 = _POOL[x % n]
    c2 = _POOL[(x // n) % n]
    c3 = _POOL[(x // (n * n)) % n]
    return c1 + c2 + c3


# ---------------------------------------------------------------------------
# 场景
# ---------------------------------------------------------------------------
def scenario_register(rep, host, port, tls):
    print("\n=== 场景 A：注册/登录回归 + 注册响应无 token ===")
    email = "s2a%d@test.com" % (int(time.time() * 1000) % 1000000)
    password = "Passw0rd1"
    try:
        sock, pid, reg = register_login(host, port, email, password, tls)
    except Exception as e:
        rep.add("A/注册+登录", False, str(e))
        return None
    rep.add("A/注册+登录成功", pid > 0, "player_id=%d" % pid)

    # RegisterResponse 只回填 error_code + player_id，不返回 token
    tok = pb_get_str(reg, 3, "")
    has_tok_field = 3 in reg or 4 in reg
    rep.add("A/注册响应无 token（access_token/refresh_token 恒为空串）",
            (not has_tok_field) or tok == "",
            "有 token 字段=%s, 值='%s'" % (has_tok_field, tok))

    # 业务消息可用（0x1000 区已开放）
    mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                     pb_uint_field(1, 1) + pb_string_field(2, make_name(901)))
    rep.add("A/登录后 0x1000+ 业务消息可用", mid == MSG_CREATE_NICKNAME,
            "msgId=0x%04X code=%d" % (mid, pb_get_int(f, 2, -1)))

    # ★方案书 5.5「注册响应无 token」的**唯一可观测后果**（此前漏测）：
    #   "注册不返回 token / 不绑定会话"若只断言 proto 里有没有 token 字段，
    #   看的是**声明**；真正的**行为**是——注册后会话仍在 Phase2（未 Bound），
    #   此时发 0x1000+ 会被相位白名单断开（kProtocolViolation）。
    #   框架源码：src/net/session.cpp:132-146 —— Phase2 只放行 0x0010–0x001F。
    # 另开一条连接做相位验证（**不要**关掉上面的 sock——后续场景 B 还要用它）
    sock2 = connect(host, port, tls)
    try:
        do_version_check(sock2, "1.0.0")
        # 用**新邮箱**，确保走的是"注册成功"路径（复用已存在的 mailbox 会失败，
        # 虽仍在 Phase2，但语义就不是"注册成功后"了）。
        mail2 = "s2a2%d@test.com" % (int(time.time() * 1000) % 1000000)
        sock2.sendall(encode_frame(MSG_REGISTER,
                                   pb_string_field(1, mail2) + pb_string_field(2, password)))
        recv_frame(sock2, 10.0)          # 读掉注册响应（不登录）
        disc, detail = expect_disconnect(sock2, MSG_CREATE_NICKNAME,
                                         pb_uint_field(1, 1) + pb_string_field(2, make_name(902)))
        rep.add("A/注册后未登录发 0x1000+ → 被相位白名单断开", disc, detail)
    except Exception as e:
        rep.add("A/注册后未登录发 0x1000+ → 被相位白名单断开", False, str(e))
    finally:
        try:
            sock2.close()
        except Exception:
            pass

    return sock, pid, email, password


def scenario_create_bounds(rep, sock):
    print("\n=== 场景 B：0x1000 昵称格式边界 ===")
    cases = [
        ("1 个汉字（过短）", "张", ERR_NICKNAME_INVALID),
        ("2 个汉字（边界，通过）", "张三", ERR_OK),
        ("3 个汉字（通过）", "张三丰", ERR_OK),
        ("4 个汉字（边界，通过）", "张三丰备", ERR_OK),
        ("5 个汉字（过长）", "张三丰备王", ERR_NICKNAME_INVALID),
        ("空串", "", ERR_NICKNAME_INVALID),
        ("纯字母", "abc", ERR_NICKNAME_INVALID),
        ("纯数字", "12345", ERR_NICKNAME_INVALID),
        ("含空格", "张 三", ERR_NICKNAME_INVALID),
        ("含 emoji", "张\U0001F600", ERR_NICKNAME_INVALID),
        ("中英混合", "张a三", ERR_NICKNAME_INVALID),
        ("中文+数字", "张三3", ERR_NICKNAME_INVALID),
        ("NFC 变体（组合标记）", "é", ERR_NICKNAME_INVALID),
    ]
    rid = 100
    for label, name, expect in cases:
        rid += 1
        mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                         pb_uint_field(1, rid) + pb_string_field(2, name))
        code = pb_get_int(f, 2, -1)
        if mid != MSG_CREATE_NICKNAME:
            rep.add("B/%s" % label, False, "msgId=0x%04X" % mid)
            continue
        # 通过一次后就"已有昵称"，后续成功用例会变成 10006，
        # 故对期望成功的用例，接受 0 或 10006。
        if expect == ERR_OK:
            ok = code in (ERR_OK, ERR_NICKNAME_EXISTS)
            detail = "code=%d（0 或 10006 均视为格式通过）" % code
        else:
            ok = (code == expect)
            # rule 是 int32，-1 在 wire 上是 64 位补码，必须按有符号读否则显示成
            # 18446744073709551615（见 pb_get_sint 的说明）
            detail = "code=%d（期望 %d）rule=%d" % (code, expect, pb_get_sint(f, 4, -999))
        rep.add("B/%s" % label, ok, detail)


def scenario_create_flow(rep, host, port, tls):
    print("\n=== 场景 C：0x1000 成功 / 重复 / 已有昵称 ===")
    email = "s2c%d@test.com" % (int(time.time() * 1000) % 1000000)
    password = "Passw0rd1"
    try:
        sock, pid, _ = register_login(host, port, email, password, tls)
    except Exception as e:
        rep.add("C/注册+登录", False, str(e))
        return None
    name = make_name(501)

    mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                     pb_uint_field(1, 1) + pb_string_field(2, name))
    code = pb_get_int(f, 2, -1)
    rep.add("C/创建昵称成功", code == ERR_OK,
            "code=%d nickname='%s' req_id=%d" % (code, pb_get_str(f, 3), pb_get_int(f, 1, -1)))
    rep.add("C/req_id 回显=1", pb_get_int(f, 1, -1) == 1, "req_id=%d" % pb_get_int(f, 1, -1))

    # 再次创建 → 10006 已有昵称
    mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                     pb_uint_field(1, 2) + pb_string_field(2, make_name(502)))
    rep.add("C/已有昵称再创建 → 10006", pb_get_int(f, 2, -1) == ERR_NICKNAME_EXISTS,
            "code=%d" % pb_get_int(f, 2, -1))

    # 另一个账号占用同名 → 10004
    email2 = "s2c2%d@test.com" % (int(time.time() * 1000) % 1000000)
    try:
        sock2, pid2, _ = register_login(host, port, email2, password, tls)
        mid, f = req_rsp(sock2, MSG_CREATE_NICKNAME,
                         pb_uint_field(1, 1) + pb_string_field(2, name))
        rep.add("C/他人占用同名 → 10004", pb_get_int(f, 2, -1) == ERR_NICKNAME_TAKEN,
                "code=%d" % pb_get_int(f, 2, -1))
        sock2.close()
    except Exception as e:
        rep.add("C/他人占用同名 → 10004", False, str(e))

    return sock, pid, name, email, password


def chat_send_and_collect(sock, text, timeout=10.0):
    """发一条聊天消息，返回 (resp_fields, [push_texts])。

    ★帧序关键：发送一条消息后，框架会回**两帧**——
        ① 0x0048 ChatMessagePush（handler 内先广播，含发送者自己的回声）
        ② 0x0045 SendChannelMessageResp（handler 返回后由 service 发出）
      实测顺序是 **push 在 resp 之前**。早期脚本假定"一发一收"，
      第一次 recv_frame 读到的是 push，第二次读到的却成了 resp，
      导致"期望 0x0045 实际 0x0048"的错位。
      故改为：循环收帧直到拿到 0x0045，沿途收集所有 0x0048。
    """
    sock.sendall(encode_frame(MSG_SEND_CHANNEL_MESSAGE,
                              pb_string_field(1, WORLD_CHANNEL) +
                              pb_string_field(2, text)))
    resp_f = None
    pushes = []
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            mid_, _, _, payload = recv_frame(sock, 3.0)
        except Exception:
            break
        if mid_ == MSG_SEND_CHANNEL_MESSAGE_RESP:
            resp_f = pb_parse(payload)
            break
        if mid_ == MSG_CHAT_MESSAGE_PUSH:
            pushes.append(pb_get_str(pb_parse(payload), 3))
    return resp_f, pushes


def scenario_filter(rep, sock, words_file):
    print("\n=== 场景 D：敏感词（10003 + rule 编号，不回显原词）===")
    # 词表由主流程写入：0=傻瓜 1=笨*蛋 2=垃圾
    # ★探测昵称必须**先能通过格式校验**（2–4 个纯中文），否则会先被长度
    #   判否（rule=-1），根本走不到敏感词分支，也就测不到 rule 编号。
    #   "你笨哈哈哈蛋啊" 有 7 个字，会先判 TooLong；改用 3 字的"笨哈蛋"。
    cases = [
        ("固定词命中（rule=0）", "你傻瓜啊", 0),
        ("通配命中（rule=1）", "你笨蛋啊", 1),
        ("通配跨字符命中（rule=1）", "笨哈蛋", 1),
    ]
    rid = 200
    for label, name, expect_rule in cases:
        rid += 1
        mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                         pb_uint_field(1, rid) + pb_string_field(2, name))
        code = pb_get_int(f, 2, -1)
        # ★proto3 默认值坑（第三次）：命中 rule=0 时该字段取类型默认值 0，
        #   **不产生字节**，故必须用缺省 0 读取；用 -999 当哨兵会读成 -999。
        #   （格式错误时 rule=-1，非默认值，会正常编码，两种情形不会混淆。）
        rule = pb_get_sint(f, 4, 0)
        rep.add("D/%s" % label, code == ERR_NICKNAME_INVALID and rule == expect_rule,
                "code=%d rule=%d（期望 code=10003 rule=%d）" % (code, rule, expect_rule))

    # 不回显原词：响应里不能出现原词
    mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                     pb_uint_field(1, 250) + pb_string_field(2, "傻瓜"))
    raw = pb_get_str(f, 3, "")
    rep.add("D/命中时不回显原词", "傻瓜" not in raw,
            "rsp.nickname='%s'" % raw)

    # 热加载：追加一个新词，等 60s 定时器生效
    # ★探测词必须满足两点：
    #   ① 能通过格式校验（2–4 个纯中文）——因为校验顺序是"输入优先"，
    #      用 6 字词会先被长度判否（rule=-1），永远等不到敏感词命中；
    #   ② 不能被已有规则（傻瓜 / 笨*蛋 / 垃圾）命中——否则旧规则就返回了，
    #      无法证明"新规则生效"。故选一个与旧词表无交集的新词。
    print("      （等待敏感词热加载，最长 75s…）")
    probe = "屏蔽"
    try:
        with open(words_file, "a", encoding="utf-8") as fh:
            fh.write(probe + "\n")
        # 新规则追加在原有 3 条之后，故编号应 >= 3；用 >= 3 而非 >= 0 判定，
        # 可避免"字段缺省被读成 0"造成的误判（proto3 默认值不编码）。
        new_rule_no = None
        deadline = time.time() + 75
        while time.time() < deadline:
            time.sleep(5)
            mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                             pb_uint_field(1, 260) + pb_string_field(2, probe))
            code = pb_get_int(f, 2, -1)
            rule = pb_get_sint(f, 4, 0)
            if code == ERR_NICKNAME_INVALID and rule >= 3:
                new_rule_no = rule
                break
        rep.add("D/敏感词表 60s 内热加载生效", new_rule_no is not None,
                "新规则编号=%s（期望 >=3）" % (new_rule_no if new_rule_no is not None else "未生效（超时）"))
    except Exception as e:
        rep.add("D/敏感词表 60s 内热加载生效", False, str(e))
        return

    # ★聊天路径复验（方案书 5.5：热加载后"昵称与聊天**两条路径**生效"）。
    #   两条路径共用同一个 g_filter 对象，但此前脚本只验了昵称路径；
    #   聊天是世界频道，有 5s 冷却，故需等冷却后再发。
    time.sleep(6)
    try:
        rf, pushes = chat_send_and_collect(sock, "这条含" + probe + "的消息应被打码")
        if not pushes:
            rep.add("D/热加载后聊天路径同样生效", False, "未收到 0x0048 推送")
        else:
            text = pushes[-1]
            rep.add("D/热加载后聊天路径同样生效（新词被打码）",
                    probe not in text and "*" in text,
                    "0x0048 message='%s'（期望含 * 且不含 '%s'）" % (text, probe))
    except Exception as e:
        rep.add("D/热加载后聊天路径同样生效", False, str(e))


def scenario_query(rep, sock, pid, my_name, host, port, tls):
    print("\n=== 场景 E：0x1002 查询资料 ===")
    # 查自己
    mid, f = req_rsp(sock, MSG_QUERY_PROFILE,
                     pb_uint_field(1, 1) + pb_int64_field(2, 0))
    code = pb_get_int(f, 2, -1)
    rep.add("E/查自己成功", code == ERR_OK,
            "code=%d nickname='%s' player_id=%d score=%d"
            % (code, pb_get_str(f, 4), pb_get_int(f, 3, 0), pb_get_int(f, 5, 0)))
    rep.add("E/查自己返回昵称一致", pb_get_str(f, 4) == my_name,
            "'%s' vs '%s'" % (pb_get_str(f, 4), my_name))
    # 冷却字段：改过名才有；此处创建昵称不设冷却，故为 0。
    # ★proto3：值为 0（类型默认值）时**不产生字节**，字段根本不存在，
    #   故必须用缺省 0 读取——用 -1 当哨兵会把"成功返回 0"误读成 -1。
    cooldown = pb_get_int(f, 7, 0)
    rep.add("E/查自己返回冷却字段（创建昵称后为 0）",
            cooldown == 0, "cooldown_end=%d（缺省 0）" % cooldown)
    # score 同理：0 分时不编码，缺省读 0
    score = pb_get_int(f, 5, 0)
    rep.add("E/查自己 score 字段（0 分时为默认值，缺省读 0）",
            score == 0, "score=%d" % score)

    # 查不存在的目标 → 10009
    mid, f = req_rsp(sock, MSG_QUERY_PROFILE,
                     pb_uint_field(1, 2) + pb_int64_field(2, 99999999))
    rep.add("E/查不存在目标 → 10009", pb_get_int(f, 2, -1) == ERR_PROFILE_NOT_FOUND,
            "code=%d" % pb_get_int(f, 2, -1))


def scenario_change(rep, sock, pid, old_name, host, port, tls):
    print("\n=== 场景 F：0x1004 改昵称 ===")
    new_name = make_name(601)
    mid, f = req_rsp(sock, MSG_CHANGE_NICKNAME,
                     pb_uint_field(1, 1) + pb_string_field(2, new_name))
    code = pb_get_int(f, 2, -1)
    rep.add("F/改昵称成功", code == ERR_OK,
            "code=%d nickname='%s'" % (code, pb_get_str(f, 3)))

    # 旧名被释放：另一个账号可以占用
    email = "s2f%d@test.com" % (int(time.time() * 1000) % 1000000)
    try:
        sock2, pid2, _ = register_login(host, port, email, "Passw0rd1", tls)
        mid, f = req_rsp(sock2, MSG_CREATE_NICKNAME,
                         pb_uint_field(1, 1) + pb_string_field(2, old_name))
        rep.add("F/改名后旧名可被他人注册", pb_get_int(f, 2, -1) == ERR_OK,
                "code=%d" % pb_get_int(f, 2, -1))
        sock2.close()
    except Exception as e:
        rep.add("F/改名后旧名可被他人注册", False, str(e))

    # 冷却期内再次改名 → 10005 + cooldown_end
    another = make_name(602)
    mid, f = req_rsp(sock, MSG_CHANGE_NICKNAME,
                     pb_uint_field(1, 2) + pb_string_field(2, another))
    code = pb_get_int(f, 2, -1)
    rep.add("F/冷却期内再改名 → 10005", code == ERR_NICKNAME_COOLDOWN,
            "code=%d cooldown_end=%d" % (code, pb_get_int(f, 5, -1)))
    rep.add("F/冷却响应带 cooldown_end（>0）", pb_get_int(f, 5, -1) > 0,
            "cooldown_end=%d" % pb_get_int(f, 5, -1))

    # 无昵称的账号直接改 → 10007
    email3 = "s2f3%d@test.com" % (int(time.time() * 1000) % 1000000)
    try:
        sock3, pid3, _ = register_login(host, port, email3, "Passw0rd1", tls)
        mid, f = req_rsp(sock3, MSG_CHANGE_NICKNAME,
                         pb_uint_field(1, 1) + pb_string_field(2, make_name(603)))
        rep.add("F/无昵称直接改名 → 10007", pb_get_int(f, 2, -1) == ERR_NICKNAME_NONE,
                "code=%d" % pb_get_int(f, 2, -1))
        sock3.close()
    except Exception as e:
        rep.add("F/无昵称直接改名 → 10007", False, str(e))

    # ★返回改名后的昵称：后续场景 J 必须用**最新昵称**比对。
    #   （早期脚本用 C 组的原始昵称，而 F 组已改名，导致断言必然不符。）
    return new_name


def scenario_empty_payload(rep, sock):
    print("\n=== 场景 G：空 payload 与 req_id 红线 ===")
    # 空 payload → 框架回错误码 3（4 字节大端）
    sock.sendall(encode_frame(MSG_CREATE_NICKNAME, b""))
    mid, _, _, resp = recv_frame(sock, 10.0)
    if mid == MSG_CREATE_NICKNAME and len(resp) == 4:
        code = struct.unpack("!I", resp)[0]
        rep.add("G/空 payload → 错误码 3（被拦截）", code == ERR_MSG_INTERCEPTED,
                "error_code=%d" % code)
    else:
        rep.add("G/空 payload → 错误码 3（被拦截）", False,
                "msgId=0x%04X len=%d" % (mid, len(resp)))

    # req_id=0 但 payload 非空 → 不被拦截（字段名在，payload 非空）
    mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                     pb_uint_field(1, 0) + pb_string_field(2, "非法名字x"))
    rep.add("G/req_id=0 但 payload 非空 → 不被拦截（能进 handler）",
            mid == MSG_CREATE_NICKNAME and pb_get_int(f, 2, -1) != ERR_MSG_INTERCEPTED,
            "code=%d（非 3 即未被拦截）" % pb_get_int(f, 2, -1))


def scenario_codec_contract(rep, sock, srv=None):
    """方案书 5.5「protozero 编解码单元/契约用例」的黑盒复验。

    ★为什么这些能在黑盒层测：判定依据是**服务端对畸形输入的外部表现**
      （正常响应 / 不回包 / 业务错误码），不需要链接任何内部函数。
      原先只有"0 字节 → 错误码 3"与"req_id=0 不被拦截"两项被覆盖，
      本函数补齐方案书点名的另外三项。
    """
    print("\n=== 场景 G2：protozero 编解码契约（黑盒复验）===")

    # ① 未知字段跳过（向前/向后兼容）：多发一个未定义字段（field 99），
    #    服务端应照常处理已知字段并回包，不报错、不断连。
    payload = (pb_uint_field(1, 701) + pb_string_field(2, make_name(701))
               + pb_uint_field(99, 12345))     # 未定义字段
    mid, f = req_rsp(sock, MSG_CREATE_NICKNAME, payload)
    rep.add("G2/未知字段被跳过（照常响应，不被拦截）",
            mid == MSG_CREATE_NICKNAME and pb_get_int(f, 2, -1) != ERR_MSG_INTERCEPTED,
            "msgId=0x%04X code=%d req_id=%d（非 3 即未被拦截）"
            % (mid, pb_get_int(f, 2, -1), pb_get_int(f, 1, -1)))
    rep.add("G2/未知字段请求 req_id 正常回显", pb_get_int(f, 1, -1) == 701,
            "req_id=%d（期望 701）" % pb_get_int(f, 1, -1))

    # ② wire 损坏 → 判失败且不回包（handler 返回空 buffer 并记 ERROR）
    #    构造一个"字段号合法但长度越界"的坏包：tag=2(len-delimited) + 长度 200
    #    但只给 3 字节 → protozero 解析必然抛异常。
    bad = pb_varint((2 << 3) | 2) + pb_varint(200) + b"\xe5\xbc\xa0"
    old_timeout = sock.gettimeout()
    sock.settimeout(3.0)
    got = False
    try:
        sock.sendall(encode_frame(MSG_CREATE_NICKNAME, bad))
        recv_frame(sock, 3.0)
        got = True
    except Exception:
        got = False
    finally:
        sock.settimeout(old_timeout)
    rep.add("G2/wire 损坏 → 不回包（判失败，不静默返回垃圾值）", got is False,
            "实际 %s（期望 无响应）" % ("收到响应" if got else "无响应"))
    if srv is None:
        rep.skip("G2/wire 损坏记录 ERROR 日志", "非自管模式拿不到服务器 stdout")
    else:
        rep.add("G2/wire 损坏记录 ERROR 日志", srv.wait_log("malformed request"),
                "日志应含 'malformed request'")

    # ③ string 超上限（kNicknameMaxBytes=16）→ 10003 且 rule=-1
    long_name = "张" * 8          # 8 汉字 = 24 字节 > 16
    mid, f = req_rsp(sock, MSG_CREATE_NICKNAME,
                     pb_uint_field(1, 702) + pb_string_field(2, long_name))
    rep.add("G2/nickname 超 16 字节上限 → 10003（rule=-1）",
            pb_get_int(f, 2, -1) == ERR_NICKNAME_INVALID and pb_get_sint(f, 4, -999) == -1,
            "code=%d rule=%d（期望 10003 / -1）"
            % (pb_get_int(f, 2, -1), pb_get_sint(f, 4, -999)))

    # ④ 嵌套消息往返（PlayerStats）：S2 无对局数据，全 0 字段按 proto3 不编码，
    #    故"往返一致"在黑盒层无法观测 —— 结论见文档 9.6 的人工审查。
    rep.skip("G2/嵌套消息（PlayerStats）往返一致",
             "S2 无对局数据，stats 全 0 按 proto3 不编码，黑盒不可观测；"
             "审查结论见文档 9.6，待 S5 有战绩后补黑盒复验")


def scenario_race(rep, host, port, tls, registry_path=""):
    """方案书 5.5「并发同名昵称竞态」。

    ★为什么可以这样测：框架把 0x1000+ 的 handler **先 post 到 global strand
      再分发**（src/net/session.cpp → dispatch_game_logic），两次请求被**串行化**，
      不可能同时进入临界区。因此"并发"在服务端天然退化为"先到先得"，
      用两个 socket 先后（几乎同时）提交同名即可得到**确定性**结果。
      这正是该用例的意图——验证"查重→占用"这一步是原子的、不会双占。
      （"为什么不会双占"的完整解释见文档 9.2 的人工审查结论。）
    """
    print("\n=== 场景 R：并发同名昵称竞态 ===")
    pw = "Passw0rd1"
    stamp = int(time.time() * 1000) % 1000000
    name = make_name(801)
    socks = []
    codes = []
    try:
        for i in range(2):
            mail = "s2r%d_%d@test.com" % (stamp, i)
            sk, pid, _ = register_login(host, port, mail, pw, tls)
            socks.append(sk)
        # 两个 socket 交替发包，尽量贴近"同时提交"
        for i, sk in enumerate(socks):
            sk.sendall(encode_frame(MSG_CREATE_NICKNAME,
                                    pb_uint_field(1, 300 + i) + pb_string_field(2, name)))
        for sk in socks:
            mid, _, _, resp = recv_frame(sk, 10.0)
            codes.append(pb_get_int(pb_parse(resp), 2, -1))
    except Exception as e:
        rep.add("R/两个客户端同时提交同名", False, str(e))
        for sk in socks:
            try:
                sk.close()
            except Exception:
                pass
        return
    finally:
        pass

    wins = codes.count(ERR_OK)
    rep.add("R/恰好一个成功、另一个 10004", wins == 1 and ERR_NICKNAME_TAKEN in codes,
            "codes=%s（期望恰好一个 0、一个 10004）" % codes)

    if registry_path and os.path.exists(registry_path):
        try:
            with open(registry_path, "r", encoding="utf-8") as fh:
                lines = [ln for ln in fh.read().splitlines() if ln.strip()]
            hits = [ln for ln in lines if ln.split("\t")[0] == name]
            rep.add("R/注册表无双占（tsv 中该昵称恰好 1 条）", len(hits) == 1,
                    "tsv 中 '%s' 出现 %d 次（期望 1）" % (name, len(hits)))
        except Exception as e:
            rep.add("R/注册表无双占（tsv 中该昵称恰好 1 条）", False, str(e))
    else:
        rep.skip("R/注册表无双占（tsv 落盘一致）",
                 "未提供运行时目录或 tsv 尚未生成；结论见文档 9.2 的人工审查")

    for sk in socks:
        try:
            sk.close()
        except Exception:
            pass


def scenario_chat(rep, sock, pid):
    print("\n=== 场景 H：聊天二道防线（打码不丢弃）===")
    # 加入世界频道（框架托管频道；登录已自动加入，此处显式调用仍是 no-op 成功）
    mid, f = req_rsp(sock, MSG_JOIN_CHANNEL, pb_string_field(1, WORLD_CHANNEL))
    rep.add("H/加入世界频道（框架托管，no-op 成功）",
            mid == 0x0041 and pb_get_int(f, 1, 0) == 0,
            "msgId=0x%04X error_code=%d" % (mid, pb_get_int(f, 1, 0)))

    # ★帧序关键：发送一条消息后，框架会回**两帧**——
    #     ① 0x0048 ChatMessagePush（handler 内先广播，含发送者自己的回声）
    #     ② 0x0045 SendChannelMessageResp（handler 返回后由 service 发出）
    #   实测顺序是 **push 在 resp 之前**。早期脚本假定"一发一收"，
    #   第一次 recv_frame 读到的是 push，第二次读到的却成了 resp，
    #   导致"期望 0x0045 实际 0x0048"的错位。
    #   故改为：循环收帧直到拿到 0x0045，沿途收集所有 0x0048。

    def send_and_collect(text, timeout=10.0):
        return chat_send_and_collect(sock, text, timeout)

    # 第一条：普通消息（用于确认链路通则；世界频道默认冷却 5s）
    rf1, _ = send_and_collect("你好世界")
    rep.add("H/普通消息发送成功（0x0045 ok）",
            rf1 is not None and pb_get_int(rf1, 1, 0) == 0,
            "error_code=%s" % (pb_get_int(rf1, 1, 0) if rf1 is not None else "无响应"))

    # 等过世界频道冷却（chat.global_cooldown_sec 默认 5s），必要时重试
    time.sleep(6)
    rf2, pushes2 = None, []
    for attempt in range(3):
        rf2, pushes2 = send_and_collect("你是个傻瓜")
        if rf2 is not None and pb_get_int(rf2, 1, 0) == 0:
            break
        time.sleep(6)  # 仍被冷却挡住则再等一轮

    rep.add("H/敏感词消息发送成功（0x0045 ok）",
            rf2 is not None and pb_get_int(rf2, 1, 0) == 0,
            "error_code=%s" % (pb_get_int(rf2, 1, 0) if rf2 is not None else "无响应"))

    if not pushes2:
        rep.add("H/收到 0x0048 推送", False, "未收到 ChatMessagePush")
        return
    text = pushes2[-1]  # 取最后一条（自己的消息回声）
    rep.add("H/收到 0x0048 推送（消息未被丢弃）", True, "message='%s'" % text)
    rep.add("H/敏感词被逐字打码为 '*'", "傻瓜" not in text and "**" in text,
            "message='%s'（期望含 ** 且不含原词）" % text)


def scenario_reconnect(rep, host, port, tls, email, password, name):
    print("\n=== 场景 I：重入幂等代理验证（重连 3 次）===")
    # onPlayerLoaded 每次重连可能触发一次；若实现是"累加"，统计会翻倍。
    # S2 尚无对局，故以"昵称/资料不变、无重复副作用"作为代理判据。
    last = None
    ok = True
    details = []
    for i in range(3):
        try:
            sock, pid, _ = register_login(host, port, email, password, tls)
            mid, f = req_rsp(sock, MSG_QUERY_PROFILE,
                             pb_uint_field(1, 1) + pb_int64_field(2, 0))
            cur = (pb_get_str(f, 4), pb_get_int(f, 3, 0), pb_get_int(f, 5, 0))
            details.append("第%d次: nickname='%s' pid=%d score=%d" % (i + 1, *cur))
            if last is not None and cur != last:
                ok = False
            last = cur
            sock.close()
        except Exception as e:
            rep.add("I/重连 3 次资料一致（幂等）", False, "第%d次失败: %s" % (i + 1, e))
            return
    rep.add("I/重连 3 次资料一致（幂等）", ok, " | ".join(details))


def scenario_persist(rep, srv, host, port, tls, email, password, name, registry_file):
    print("\n=== 场景 J：注册表跨重启持久化 ===")
    srv.stop()
    wait_port_free(port)
    exists = os.path.exists(registry_file)
    rep.add("J/注册表文件已落盘", exists,
            "path=%s exists=%s" % (registry_file, exists))
    if exists:
        try:
            with open(registry_file, "r", encoding="utf-8") as fh:
                content = fh.read()
            rep.add("J/注册表文件含昵称记录", name in content,
                    "前 200 字符: %s" % content[:200].replace("\n", "\\n"))
        except Exception as e:
            rep.add("J/注册表文件含昵称记录", False, str(e))

    srv.start()
    try:
        sock, pid, _ = register_login(host, port, email, password, tls)
        mid, f = req_rsp(sock, MSG_QUERY_PROFILE,
                         pb_uint_field(1, 1) + pb_int64_field(2, 0))
        rep.add("J/重启后昵称保留（来自 blob）", pb_get_str(f, 4) == name,
                "'%s' vs '%s'" % (pb_get_str(f, 4), name))

        # 重启后同名不可再被他人注册（注册表已重建）
        email2 = "s2j%d@test.com" % (int(time.time() * 1000) % 1000000)
        sock2, pid2, _ = register_login(host, port, email2, "Passw0rd1", tls)
        mid, f = req_rsp(sock2, MSG_CREATE_NICKNAME,
                         pb_uint_field(1, 1) + pb_string_field(2, name))
        rep.add("J/重启后查重依旧（同名 → 10004）",
                pb_get_int(f, 2, -1) in (ERR_NICKNAME_TAKEN,),
                "code=%d" % pb_get_int(f, 2, -1))
        sock2.close()
        sock.close()
    except Exception as e:
        rep.add("J/重启后验证", False, str(e))


def scenario_change_password(rep, host, port, tls):
    print("\n=== 场景 K：改密走框架 0x0016 ===")
    email = "s2k%d@test.com" % (int(time.time() * 1000) % 1000000)
    old_pw = "OldPassw0rd"
    new_pw = "NewPassw0rd"
    try:
        sock, pid, _ = register_login(host, port, email, old_pw, tls)
    except Exception as e:
        rep.add("K/注册+登录", False, str(e))
        return

    # 旧密码错误 → 1011（有响应，连接保持）
    sock.sendall(encode_frame(MSG_CHANGE_PASSWORD,
                              pb_string_field(1, "WrongOld1") + pb_string_field(2, new_pw)))
    try:
        mid, _, _, resp = recv_frame(sock, 10.0)
        f = pb_parse(resp)
        code = pb_get_int(f, 1, -1)
        rep.add("K/旧密码错误 → 1011（有响应）", code == 1011, "error_code=%d" % code)
        # 连接仍可用
        mid2, f2 = req_rsp(sock, MSG_QUERY_PROFILE,
                           pb_uint_field(1, 9) + pb_int64_field(2, 0))
        rep.add("K/失败路径连接保持可用", mid2 == MSG_QUERY_PROFILE,
                "msgId=0x%04X" % mid2)
    except Exception as e:
        rep.add("K/旧密码错误 → 1011", False, "异常（可能连接被断）: %s" % e)

    # 新密码过弱 → 1002
    sock.sendall(encode_frame(MSG_CHANGE_PASSWORD,
                              pb_string_field(1, old_pw) + pb_string_field(2, "weak")))
    try:
        mid, _, _, resp = recv_frame(sock, 10.0)
        f = pb_parse(resp)
        rep.add("K/弱密码 → 1002", pb_get_int(f, 1, -1) == 1002,
                "error_code=%d" % pb_get_int(f, 1, -1))
    except Exception as e:
        rep.add("K/弱密码 → 1002", False, str(e))

    # 成功 → 连接被断开（收不到响应），用新密码可登录
    sock.sendall(encode_frame(MSG_CHANGE_PASSWORD,
                              pb_string_field(1, old_pw) + pb_string_field(2, new_pw)))
    disconnected = False
    try:
        mid, _, _, resp = recv_frame(sock, 3.0)
        f = pb_parse(resp)
        disconnected = False
        detail = "意外收到响应 msgId=0x%04X code=%d" % (mid, pb_get_int(f, 1, -1))
    except Exception:
        disconnected = True
        detail = "3s 内无响应/连接断开（符合'断开即成功'语义）"
    rep.add("K/改密成功 → 收不到响应（断开即成功）", disconnected, detail)

    try:
        sock.close()
    except Exception:
        pass

    # 新密码可登录
    try:
        sock3, pid3, _ = register_login(host, port, email, new_pw, tls)
        rep.add("K/新密码可登录", pid3 > 0, "player_id=%d" % pid3)
        sock3.close()
    except Exception as e:
        rep.add("K/新密码可登录", False, str(e))

    # 旧密码登录失败
    try:
        sock4, pid4, _ = register_login(host, port, email, old_pw, tls)
        rep.add("K/旧密码登录失败", False, "竟然登录成功 pid=%d" % pid4)
        sock4.close()
    except Exception:
        rep.add("K/旧密码登录失败", True, "登录被拒（符合预期）")

    # ★未绑定会话发 0x0016 → 被 kProtocolViolation 断开（方案书 5.5，此前漏测）
    #   ⚠️ 为什么必须单独构造：改密**成功**的表现也是"断开 + 无响应"，
    #      若不专门用一个**从未登录**的连接来测，就无法区分
    #      "断开是因为改密成功" 还是 "断开是因为根本没登录"。
    #      框架源码：src/service/galaxy_service.cpp:1826-1829
    #      （"ChangePassword from unbound session" → close(kProtocolViolation)）
    sock5 = connect(host, port, tls)
    try:
        do_version_check(sock5, "1.0.0")
        # 只做版本校验，**不注册也不登录** → 会话停在 Phase2 未 Bound
        disc, detail = expect_disconnect(
            sock5, MSG_CHANGE_PASSWORD,
            pb_string_field(1, old_pw) + pb_string_field(2, new_pw))
        rep.add("K/未登录发 0x0016 → 被 kProtocolViolation 断开", disc, detail)
    except Exception as e:
        rep.add("K/未登录发 0x0016 → 被 kProtocolViolation 断开", False, str(e))
    finally:
        try:
            sock5.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server-bin", default="")
    ap.add_argument("--cwd", default="")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--tls", action="store_true")
    ap.add_argument("--no-manage", action="store_true",
                    help="不启动/停止服务器（假定已在运行）")
    args = ap.parse_args()

    rep = Report()
    manage = not args.no_manage
    if manage and (not args.server_bin or not args.cwd):
        print("错误：自管模式需要 --server-bin 与 --cwd；或加 --no-manage")
        return 2

    cfg_path = os.path.join(args.cwd, "config", "sanguosha.json") if manage else ""
    words_path = os.path.join(args.cwd, "config", "filter_words.txt") if manage else ""
    registry_path = os.path.join(args.cwd, "data", "sgs_nickname_registry.tsv") if manage else ""

    backup_cfg = cfg_path + ".bak" if manage else ""
    backup_words = words_path + ".bak" if manage else ""
    had_words = os.path.exists(words_path) if manage else False

    if manage:
        if os.path.exists(cfg_path):
            shutil.move(cfg_path, backup_cfg)
        if os.path.exists(words_path):
            shutil.move(words_path, backup_words)
        write_json(cfg_path, {
            "debug_tools": True,
            "version": {"min_client_version": "1.0.0",
                        "reject_prerelease": True,
                        "min_client_version_beta": "1.0.0-beta.1"},
            "nickname": {
                "change_cooldown_days": 7,
                "filter_words_file": "config/filter_words.txt",
                "registry_file": "data/sgs_nickname_registry.tsv",
                "hot_reload_ms": 60000,
            },
        })
        write_text(words_path, "傻瓜\n笨*蛋\n垃圾\n")
        print("已写入临时配置：%s" % cfg_path)
        print("已写入敏感词表：%s（傻瓜 / 笨*蛋 / 垃圾）" % words_path)

    srv = Server(args.server_bin, args.cwd, args.host, args.port) if manage else None
    try:
        if manage:
            srv.start()
            print("服务器已启动\n")

        # A + B
        r = scenario_register(rep, args.host, args.port, args.tls)
        if r is None:
            return 1
        sock_a, pid_a, email_a, pw_a = r
        scenario_create_bounds(rep, sock_a)
        sock_a.close()

        # C + D + E + F + G + H
        r2 = scenario_create_flow(rep, args.host, args.port, args.tls)
        if r2 is None:
            return 1
        sock_c, pid_c, name_c, email_c, pw_c = r2

        scenario_filter(rep, sock_c, words_path)
        scenario_query(rep, sock_c, pid_c, name_c, args.host, args.port, args.tls)
        # F 组会改名，返回改名后的**当前昵称**，后续场景须用它比对
        cur_name = scenario_change(rep, sock_c, pid_c, name_c,
                                   args.host, args.port, args.tls) or name_c
        scenario_empty_payload(rep, sock_c)
        scenario_codec_contract(rep, sock_c, srv)
        scenario_race(rep, args.host, args.port, args.tls, registry_path)
        scenario_chat(rep, sock_c, pid_c)
        sock_c.close()

        # I 重入幂等
        scenario_reconnect(rep, args.host, args.port, args.tls, email_c, pw_c, cur_name)

        # K 改密
        scenario_change_password(rep, args.host, args.port, args.tls)

        # J 持久化（需要重启，最后做）——用**当前昵称**（F 组改名后的）
        if manage:
            scenario_persist(rep, srv, args.host, args.port, args.tls,
                             email_c, pw_c, cur_name, registry_path)
    finally:
        if manage:
            try:
                srv.stop()
            except Exception:
                pass
            wait_port_free(args.port)
            # 清理热加载追加的内容：直接恢复备份
            if os.path.exists(backup_cfg):
                shutil.move(backup_cfg, cfg_path)
            if os.path.exists(backup_words):
                shutil.move(backup_words, words_path)
            elif had_words and os.path.exists(words_path):
                os.remove(words_path)
            print("\n（已恢复原配置与词表）")

    print("\n" + "=" * 60)
    print("结果：%d/%d 通过" % (rep.passed, rep.total))
    if rep.skipped:
        print("跳过 %d 项（条件不满足，详见文档第 9 章人工审查结论）：%s"
              % (len(rep.skipped), "、".join(rep.skipped)))
    if rep.ok():
        print("S2 账号系统与玩家资料测试通过。")
        return 0
    print("存在失败用例，请检查上方 FAIL 项。")
    return 1


if __name__ == "__main__":
    sys.exit(main())
