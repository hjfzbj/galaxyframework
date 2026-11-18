#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S4a 黑盒测试：玩法模式框架与普通场房间流（方案书 7.1 / 7.2 / 7.3 / 7.4）

覆盖场景：
  A 0x1040 查询模式信息
  B 建房人数边界（★按框架"钳制在钩子之前"的真实顺序断言）
  C 建房长度硬校验（2012 / 2013 / 2014，早于插件钩子）
  D metadata.mode_id 强制
  E 房间列表 label 过滤
  F 加入房间 + 0x1042 精确查询
  G 准备/取消准备 → 0x1048 事件推送
  H 0x1046 改配置（可改项生效 / 锁定项 10001 / 越界 10002 / 非房主 2007）
  I 0x1048 自构帧验证（能被正常解析，不会因长度校验失败断连）
  J 离开房间 → PlayerLeave 事件

用法：
  python tests/test_s4a_room.py --server-bin <galaxy_server> --cwd <运行目录>
"""

import argparse
import io
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import time

# ---------------------------------------------------------------------------
# 常量
# ---------------------------------------------------------------------------
K_FLAG_GZIP = 0x01

MSG_VERSION_CHECK = 0x0002
# ★框架实际：Login=0x0010、Register=0x0011（protocol_constants.hpp:39-40）。
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011

# 每次运行用唯一邮箱后缀：data/galaxy.db 会持久化，固定邮箱第二次注册
# 会返回 EmailAlreadyExists(1003)，导致整个脚本起不来。
import uuid as _uuid
RUN_TAG = "%d_%s" % (int(time.time()), _uuid.uuid4().hex[:6])


def uniq(prefix):
    return "%s_%s@x.com" % (prefix, RUN_TAG)

# ★框架消息的响应号 = 请求号 + 1（protocol_constants.hpp:52-63）。
#   插件消息（0x1000+）才是"用请求 ID 回包"。两者不可混用。
MSG_CREATE_ROOM = 0x0020
MSG_JOIN_ROOM = 0x0022
MSG_QUICK_JOIN = 0x0024
MSG_LEAVE_ROOM = 0x0026
MSG_SET_READY = 0x0028
MSG_ROOM_LIST = 0x002A

MSG_CREATE_ROOM_RSP = 0x0021
MSG_JOIN_ROOM_RSP = 0x0023
MSG_QUICK_JOIN_RSP = 0x0025
MSG_LEAVE_ROOM_RSP = 0x0027
MSG_SET_READY_RSP = 0x0029
MSG_ROOM_LIST_RSP = 0x002B

MSG_GET_MODE_INFO = 0x1040
MSG_QUERY_ROOM = 0x1042
MSG_UPDATE_CONFIG = 0x1046
MSG_ROOM_EVENT_PUSH = 0x1048

# 0x1048 事件码（方案书 7.4）
EVT_PLAYER_JOIN = 1
EVT_PLAYER_LEAVE = 2
EVT_PLAYER_READY = 3
EVT_PLAYER_KICKED = 4
EVT_OWNER_CHANGED = 5
EVT_SAME_IP_MARK = 6
EVT_CONFIG_CHANGED = 7
EVT_ROOM_DISMISS = 10

EVT_NAME = {
    1: "PlayerJoin", 2: "PlayerLeave", 3: "PlayerReady", 4: "PlayerKicked",
    5: "OwnerChanged", 6: "SameIpMark", 7: "ConfigChanged", 10: "RoomDismiss",
}

CATEGORY = "sanguosha_identity"


# ---------------------------------------------------------------------------
# protobuf 最小编解码（只覆盖本测试用到的字段类型）
# ---------------------------------------------------------------------------
def pb_varint(value):
    # BUGFIX: 负数必须转成无符号 64 位再编码。
    # 原写法对 -1 会无限循环：Python 是算术右移，-1 >> 7 仍是 -1，
    # "if value:" 永远为真 —— 表现为脚本**卡死不动**。
    # 0x1046 用 -1 表示"不改"、场景 B 传 max_players=-1，都会命中。
    if value < 0:
        value += 1 << 64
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


def pb_bytes_field(field_no, raw):
    return pb_varint((field_no << 3) | 2) + pb_varint(len(raw)) + raw


def pb_uint_field(field_no, value):
    return pb_varint((field_no << 3) | 0) + pb_varint(value)


def pb_bool_field(field_no, value):
    return pb_uint_field(field_no, 1 if value else 0)


def pb_parse(data):
    """返回 {field_no: [value, ...]}；varint 存 int，LEN 存 bytes。

    data 为 None 或空时返回空 dict —— req_rsp 超时返回 None，
    调用方若忘记判空就会在这里 IndexError/KeyError 崩溃。
    """
    fields = {}
    if not data:
        return fields
    if isinstance(data, dict):
        # 防御：调用方误把 req_rsp 的返回值（dict）再传进来。
        # dict 非空且 data[0] 会抛 KeyError，故显式拦下。
        return data
    i = 0
    n = len(data)
    while i < n:
        key, i = _read_varint(data, i)
        field_no = key >> 3
        wire = key & 7
        if wire == 0:
            v, i = _read_varint(data, i)
            fields.setdefault(field_no, []).append(v)
        elif wire == 2:
            ln, i = _read_varint(data, i)
            v = data[i:i + ln]
            i += ln
            fields.setdefault(field_no, []).append(v)
        elif wire == 5:
            v = data[i:i + 4]
            i += 4
            fields.setdefault(field_no, []).append(v)
        elif wire == 1:
            v = data[i:i + 8]
            i += 8
            fields.setdefault(field_no, []).append(v)
        else:
            raise ValueError("unsupported wire type %d" % wire)
    return fields


def _read_varint(data, i):
    result = 0
    shift = 0
    while True:
        b = data[i]
        i += 1
        result |= (b & 0x7F) << shift
        if not (b & 0x80):
            return result, i
        shift += 7


def pb_get_int(fields, no, default=0):
    """★proto3 默认值坑：值为 0 时不产生字节，必须用缺省 0 读取。"""
    v = fields.get(no)
    if not v:
        return default
    x = v[0]
    if isinstance(x, int):
        return x
    if isinstance(x, (bytes, bytearray)) and len(x) <= 8:
        return int.from_bytes(x, "little")
    return default


def unpack_varints(blob):
    """解包 proto3 packed repeated int 字段（wire type 2 里塞一串 varint）。

    RoomListResponse 的 room_ids(2)/current_players(4)/max_players(5)/states(6)
    都是 packed repeated int32 —— 解析出来是**一个 bytes**，不是列表。
    直接把它当 int 用会得到 None/垃圾值（表现为 max_players=None）。
    """
    out = []
    i = 0
    n = len(blob)
    while i < n:
        v, i = _read_varint(blob, i)
        out.append(v)
    return out


def pb_get_int_list(fields, no):
    """取 int 列表：兼容 packed(bytes) 与 repeated varint(list) 两种形态。"""
    vals = fields.get(no, [])
    if not vals:
        return []
    out = []
    for v in vals:
        if isinstance(v, (bytes, bytearray)):
            out.extend(unpack_varints(v))
        else:
            out.append(v)
    return out


def pb_get_bytes(fields, no, default=b""):
    """取 LEN 字段的原始 bytes（嵌套消息 / bytes payload 用）。"""
    v = fields.get(no)
    if not v:
        return default
    x = v[0]
    return x if isinstance(x, (bytes, bytearray)) else default


def pb_get_str(fields, no, default=""):
    v = fields.get(no)
    if not v:
        return default
    x = v[0]
    return x.decode("utf-8", errors="replace") if isinstance(x, (bytes, bytearray)) else default


# ---------------------------------------------------------------------------
# 帧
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


def drain(sock, timeout=0.3):
    """清空接收缓冲里的积压帧，返回 [(msg_id, payload), ...]。"""
    out = []
    old = sock.gettimeout()
    sock.settimeout(timeout)
    try:
        while True:
            try:
                mid, _, _, payload = recv_frame(sock, timeout)
            except Exception:
                break
            out.append((mid, payload))
    finally:
        sock.settimeout(old)
    return out


def wait_for_push(sock, msg_id, timeout=6.0):
    """等待指定 msg_id 的推送，沿途收集其它帧（返回 (payload, others)）。"""
    others = []
    deadline = time.time() + timeout
    while time.time() < deadline:
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, payload = recv_frame(sock, remain)
        except Exception:
            break
        if mid == msg_id:
            return payload, others
        others.append((mid, payload))
    return None, others


def wait_for_evt(sock, evt_code, timeout=6.0):
    """等待 0x1048 中**指定 evt_code** 的事件。

    必须用这个而不是"取第一个 0x1048"：本机所有连接都是 127.0.0.1，
    加入时会连发 PlayerJoin + SameIpMark 两条推送，直接取第一条可能
    拿到前一次事件的残留推送（表现为断言拿到错误事件码）。
    """
    deadline = time.time() + timeout
    while time.time() < deadline:
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, payload = recv_frame(sock, remain)
        except Exception:
            break
        if mid != MSG_ROOM_EVENT_PUSH:
            continue
        ef = pb_parse(payload)
        if pb_get_int(ef, 2, 0) == evt_code:
            return ef
    return None


def wait_for_evts(sock, evt_codes, timeout=6.0):
    """等待 0x1048 中**多个**指定 evt_code，返回 {code: fields}（未到的不含）。

    ★为什么要"同时等多个"：同一次加入会连发 PlayerJoin + SameIpMark。
      若用 wait_for_evt(PLAYER_JOIN) 单等，先到的 SameIpMark 会被**丢弃**，
      之后再等它就等不到了 —— 表现为"同 IP 标记收不到"的假失败。
    """
    want = set(evt_codes)
    got = {}
    deadline = time.time() + timeout
    while time.time() < deadline and not want.issubset(got.keys()):
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, payload = recv_frame(sock, remain)
        except Exception:
            break
        if mid != MSG_ROOM_EVENT_PUSH:
            continue
        ef = pb_parse(payload)
        code = pb_get_int(ef, 2, 0)
        if code in want:
            got[code] = ef
    return got


def recv_frame_of(sock, msg_id, timeout=10.0):
    """循环收帧直到拿到指定 msg_id（沿途丢弃其它帧，如事件推送）。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, payload = recv_frame(sock, remain)
        except Exception:
            return None
        if mid == msg_id:
            return payload
    return None


# ---------------------------------------------------------------------------
# 连接与登录
# ---------------------------------------------------------------------------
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
    sock.sendall(encode_frame(MSG_VERSION_CHECK, pb_string_field(1, version)))
    msg_id, _, _, resp = recv_frame(sock, timeout)
    if msg_id != MSG_VERSION_CHECK:
        return False, {}
    f = pb_parse(resp)
    return bool(pb_get_int(f, 1, 0)), f


def register_login(host, port, email, password, tls=False, timeout=10.0):
    """注册（已存在则返回 1003，忽略）→ 登录，返回 (sock, player_id)。"""
    sock = connect(host, port, tls)
    ok, _ = do_version_check(sock, "1.0.0", timeout)
    if not ok:
        sock.close()
        raise RuntimeError("version check rejected")
    # ① 注册
    sock.sendall(encode_frame(MSG_REGISTER,
                              pb_string_field(1, email) + pb_string_field(2, password)))
    rresp = recv_frame_of(sock, MSG_REGISTER, timeout)
    if rresp is not None:
        rc = pb_get_int(pb_parse(rresp), 1, 0)
        # 1003 EmailAlreadyExists：重复运行属正常，继续登录
        if rc != 0 and rc != 1003:
            sock.close()
            raise RuntimeError("register failed: error_code=%d" % rc)
    # ② 登录
    sock.sendall(encode_frame(MSG_LOGIN,
                              pb_string_field(1, email) + pb_string_field(2, password)))
    resp = recv_frame_of(sock, MSG_LOGIN, timeout)
    if resp is None:
        sock.close()
        raise RuntimeError("login: no response")
    lg = pb_parse(resp)
    if pb_get_int(lg, 1, 0) != 0:
        sock.close()
        raise RuntimeError("login failed: error_code=%d" % pb_get_int(lg, 1, 0))
    return sock, pb_get_int(lg, 4, 0)


def req_rsp(sock, msg_id, payload, timeout=10.0, resp_id=None):
    """发请求并取响应（跳过沿途的事件推送）。

    resp_id：响应 msgId。框架消息必须传 request+1（如 0x0020→0x0021）；
    插件 0x1000+ 消息不传，即用 msg_id 本身。
    返回 None 表示**无响应**（与"收到响应但字段取默认值"严格区分）。
    """
    if resp_id is None:
        resp_id = msg_id
    drain(sock, 0.2)
    sock.sendall(encode_frame(msg_id, payload))
    resp = recv_frame_of(sock, resp_id, timeout)
    return pb_parse(resp) if resp is not None else None


# ---------------------------------------------------------------------------
# 结果记录
# ---------------------------------------------------------------------------
class Report:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def check(self, ok, name, detail=""):
        if ok:
            self.passed += 1
            print("[PASS] %s" % name)
        else:
            self.failed += 1
            print("[FAIL] %s" % name)
        if detail:
            print("      %s" % detail)

    def summary(self):
        print("\n" + "=" * 60)
        print("结果：%d/%d 通过" % (self.passed, self.passed + self.failed))
        if self.failed == 0:
            print("S4a 玩法模式与普通场房间流测试通过。")
            return 0
        print("存在失败用例，请检查上方 FAIL 项。")
        return 1


# ---------------------------------------------------------------------------
# 建房辅助
# ---------------------------------------------------------------------------
def make_metadata(mode_id, seat_count=None):
    cfg = {"mode_id": mode_id}
    if seat_count is not None:
        cfg["seat_count"] = seat_count
    return json.dumps(cfg, ensure_ascii=False).encode("utf-8")


def create_room(sock, max_players, mode_id="identity_normal",
                metadata=None, label=None, encrypted=False, password="",
                timeout=10.0):
    if metadata is None:
        metadata = make_metadata(mode_id, max_players)
    if label is None:
        label = "mode=%s" % mode_id
    payload = (pb_string_field(1, CATEGORY) +
               pb_uint_field(2, max_players) +
               pb_bool_field(3, encrypted) +
               pb_string_field(4, password) +
               pb_bytes_field(5, metadata) +
               pb_string_field(6, label))
    f = req_rsp(sock, MSG_CREATE_ROOM, payload, timeout,
                resp_id=MSG_CREATE_ROOM_RSP)
    if f is None:
        return -999, 0          # -999 = 无响应，与真实错误码区分
    return pb_get_int(f, 1, 0), pb_get_int(f, 2, 0)


# ---------------------------------------------------------------------------
# 场景
# ---------------------------------------------------------------------------
def scenario_sanity(rep, sock):
    """连通性自检：用 S2 已验证过的 0x1002 确认"插件消息通道"是通的。

    放在最前面，用于快速区分两类故障：
      - 0x1002 也无响应 → 插件未重新编译/未部署，或插件 init 失败
                          （此时 0x1040 必然也不响应，与本阶段代码无关）
      - 0x1002 正常、0x1040 无响应 → 才是本阶段（S4a）代码的问题
    """
    print("\n=== 场景 S：连通性自检（0x1002，S2 已验证）===")
    f = req_rsp(sock, 0x1002, pb_uint_field(1, 1) + pb_uint_field(2, 0))
    code = -999 if f is None else pb_get_int(f, 2, 0)
    rep.check(code == 0, "S/0x1002 插件消息通道正常",
              "code=%d（0=正常；-1=无响应，说明插件未部署或 init 失败）" % code)
    if code != 0:
        print("\n" + "!" * 60)
        print("! 连通性自检失败：插件消息通道不通。")
        print("! 请依次确认：")
        print("!   1) 补丁覆盖后是否**重新编译**了插件 dll/so")
        print("!   2) 新产物是否已拷贝到 plugins/ 目录")
        print("!   3) config/sanguosha_rooms.json 与 sanguosha_room_defaults.json 是否已部署")
        print("!   4) 服务器启动日志中是否有 'game modes registered: 3'")
        print("!" * 60)


def scenario_a(rep, sock):
    print("\n=== 场景 A：0x1040 查询模式信息 ===")
    f = req_rsp(sock, MSG_GET_MODE_INFO, pb_uint_field(1, 1))
    code = -999 if f is None else pb_get_int(f, 2, 0)
    rep.check(code == 0, "A/拉取成功", "code=%d" % code)
    modes = f.get(3, [])
    rep.check(len(modes) >= 3, "A/至少 3 个模式", "modes=%d（期望 >=3）" % len(modes))

    ids = []
    for m in modes:
        mf = pb_parse(m)
        ids.append(pb_get_str(mf, 1, ""))
    for expect in ("identity_normal", "identity_pve", "identity_arena"):
        rep.check(expect in ids, "A/含模式 %s" % expect, "实际 ids=%s" % ids)

    # 取 identity_normal 的 min/max
    for m in modes:
        mf = pb_parse(m)
        if pb_get_str(mf, 1, "") == "identity_normal":
            rep.check(pb_get_int(mf, 3, -1) == 3, "A/identity_normal min_seats=3",
                      "实际=%d" % pb_get_int(mf, 3, -1))
            rep.check(pb_get_int(mf, 4, -1) == 8, "A/identity_normal max_seats=8",
                      "实际=%d" % pb_get_int(mf, 4, -1))
            break


def scenario_b(rep, host, port):
    print("\n=== 场景 B：建房人数边界（★钳制在钩子之前）===")
    # 3/5/8 正常建成
    for n in (3, 5, 8):
        s, _ = register_login(host, port, uniq("b%d" % n), "Passw0rd!")
        code, rid = create_room(s, n)
        rep.check(code == 0, "B/%d 人房建成" % n, "code=%d room_id=%d" % (code, rid))
        s.close()

    # 9 / 100 → 钳制成 8，静默建成 8 人房（★不是拒绝）
    for n in (9, 100):
        s, _ = register_login(host, port, uniq("bx%d" % n), "Passw0rd!")
        code, rid = create_room(s, n)
        if code == 0:
            # 按 room_id 在列表中定位，确认 max_players 被钳制成 8
            f = req_rsp(s, MSG_ROOM_LIST,
                        pb_string_field(1, "mode=identity_normal") +
                        pb_uint_field(4, 100),
                        resp_id=MSG_ROOM_LIST_RSP)
            if f is None:          # 无响应：req_rsp 超时返回 None
                f = {}
            # ★req_rsp 返回的已经是 dict，不能再 pb_parse(dict)
            #   （dict 非空且 data[0] 会 KeyError: 0）
            pf = f
            ids = pb_get_int_list(pf, 2)
            mps = pb_get_int_list(pf, 5)
            maxp = None
            for i, v in enumerate(ids):
                if pb_get_int({'x': [v]}, 'x', -1) == rid and i < len(mps):
                    maxp = pb_get_int({'x': [mps[i]]}, 'x', -1)
                    break
            rep.check(maxp == 8, "B/传 %d → 建成且钳制为 8 人" % n,
                      "room_id=%d max_players=%s（期望 8）" % (rid, maxp))
        else:
            rep.check(False, "B/传 %d → 建成（钳制为 8）" % n, "code=%d" % code)
        s.close()

    # 2 / 1 / 0 / -1 → 钳制成 2，被钩子按 seat_count.min=3 拒绝，回错误码 3
    for n in (2, 1, 0, -1):
        s, _ = register_login(host, port, uniq("by%d" % (n + 10)), "Passw0rd!")
        code, _ = create_room(s, n)
        rep.check(code == 3, "B/传 %d → 拒绝（错误码 3）" % n, "code=%d" % code)
        s.close()


def scenario_c(rep, host, port):
    print("\n=== 场景 C：建房长度硬校验（早于插件钩子）===")
    # metadata > 4096 → 2012
    s, _ = register_login(host, port, uniq("c1"), "Passw0rd!")
    code, _ = create_room(s, 5, metadata=b"x" * 4097)
    rep.check(code == 2012, "C/metadata 超 4096B → 2012", "code=%d" % code)
    s.close()

    # label > 256 → 2013
    s, _ = register_login(host, port, uniq("c2"), "Passw0rd!")
    code, _ = create_room(s, 5, label="mode=identity_normal;" + "k" * 300)
    rep.check(code == 2013, "C/label 超 256B → 2013", "code=%d" % code)
    s.close()

    # encrypted && password > 32 → 2014
    s, _ = register_login(host, port, uniq("c3"), "Passw0rd!")
    code, _ = create_room(s, 5, encrypted=True, password="p" * 33)
    rep.check(code == 2014, "C/加密房 password 超 32B → 2014", "code=%d" % code)
    s.close()


def scenario_d(rep, host, port):
    print("\n=== 场景 D：metadata.mode_id 强制 ===")
    # 漏传 mode_id → 钩子拒绝 → 3
    s, _ = register_login(host, port, uniq("d1"), "Passw0rd!")
    code, _ = create_room(s, 5, metadata=b'{"seat_count":5}')
    rep.check(code == 3, "D/metadata 缺 mode_id → 拒绝（3）", "code=%d" % code)
    s.close()

    # label 缺 mode= → 3
    s, _ = register_login(host, port, uniq("d2"), "Passw0rd!")
    code, _ = create_room(s, 5, label="foo=bar")
    rep.check(code == 3, "D/label 缺 mode= → 拒绝（3）", "code=%d" % code)
    s.close()

    # metadata 与 label 的 mode 不一致 → 3
    s, _ = register_login(host, port, uniq("d3"), "Passw0rd!")
    code, _ = create_room(s, 5, mode_id="identity_normal", label="mode=identity_pve")
    rep.check(code == 3, "D/mode 不一致 → 拒绝（3）", "code=%d" % code)
    s.close()

    # PVE 不允许建框架房间（use_framework_room=false）→ 3
    s, _ = register_login(host, port, uniq("d4"), "Passw0rd!")
    code, _ = create_room(s, 5, mode_id="identity_pve")
    rep.check(code == 3, "D/identity_pve 建框架房 → 拒绝（3）", "code=%d" % code)
    s.close()


def scenario_efg(rep, host, port):
    print("\n=== 场景 E/F/G：列表 / 加入 / 查询 / 准备 ===")
    owner, opid = register_login(host, port, uniq("e1"), "Passw0rd!")
    code, room_id = create_room(owner, 5)
    rep.check(code == 0, "E/建房成功", "room_id=%d" % room_id)

    # 列表 label 过滤（全 kv 精确匹配）
    f = req_rsp(owner, MSG_ROOM_LIST,
                pb_string_field(1, "mode=identity_normal") + pb_uint_field(4, 100),
                resp_id=MSG_ROOM_LIST_RSP)
    if f is None:
        f = {}
    ids = pb_get_int_list(f, 2)   # packed repeated，需解包
    rep.check(room_id in ids, "E/房间列表含该房",
              "ids=%s room_id=%d" % (ids, room_id))

    # 0x1042 精确查询
    f = req_rsp(owner, MSG_QUERY_ROOM,
                pb_uint_field(1, 1) + pb_uint_field(2, room_id))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, 0) == 0, "F/0x1042 查询成功",
              "code=%d" % pb_get_int(f, 2, 0))
    rep.check(pb_get_str(f, 4, "") == "identity_normal", "F/mode_id 正确",
              "mode_id=%s" % pb_get_str(f, 4, ""))
    seats = f.get(9, [])
    rep.check(len(seats) == 1, "F/座位表 1 人（房主）", "seats=%d" % len(seats))

    # 第二个玩家加入
    p2, p2id = register_login(host, port, uniq("e2"), "Passw0rd!")
    drain(owner, 0.2)
    p2.sendall(encode_frame(MSG_JOIN_ROOM, pb_uint_field(1, room_id)))
    resp = recv_frame_of(p2, MSG_JOIN_ROOM_RSP, 10.0)
    jf = pb_parse(resp) if resp else {}
    rep.check(pb_get_int(jf, 1, 0) == 0, "F/加入房间成功",
              "code=%d" % pb_get_int(jf, 1, 0))

    # ★房主加入后：PlayerJoin 与 SameIpMark 会**连发两条**，必须同时等，
    #   否则先到的那条被单等函数丢弃，之后再也等不到（假失败）。
    got = wait_for_evts(owner, [EVT_PLAYER_JOIN, EVT_SAME_IP_MARK], 6.0)
    rep.check(EVT_PLAYER_JOIN in got, "G/房主收到 PlayerJoin",
              "" if EVT_PLAYER_JOIN in got else "未收到 evt=1")
    # ★同 IP 标记现在靠**真实 IP** 触发（房主 IP 由 onBeforeRoomCreate 用
    #   getPlayerIp 抓取，加入者 IP 由 onBeforePlayerEnterRoom 抓取）：
    #   故**第二个**人加入时就已经能比到房主（同为 127.0.0.1）→ 推 evt=6。
    rep.check(EVT_SAME_IP_MARK in got,
              "G/第二人加入即触发 SameIpMark（房主与本人同址）",
              "" if EVT_SAME_IP_MARK in got else
              "未收到 evt=6（若房主 IP 未知则无法比对，见文档 9.7）")

    p3, p3id = register_login(host, port, uniq("e3"), "Passw0rd!")
    drain(owner, 0.2)
    p3.sendall(encode_frame(MSG_JOIN_ROOM, pb_uint_field(1, room_id)))
    recv_frame_of(p3, MSG_JOIN_ROOM_RSP, 10.0)
    got3 = wait_for_evts(owner, [EVT_PLAYER_JOIN], 6.0)
    rep.check(EVT_PLAYER_JOIN in got3, "G/第三人加入触发 PlayerJoin",
              "" if EVT_PLAYER_JOIN in got3 else "未收到 evt=1")

    # 准备 → PlayerReady 推送
    drain(owner, 0.2)
    p2.sendall(encode_frame(MSG_SET_READY, pb_bool_field(1, True)))
    recv_frame_of(p2, MSG_SET_READY_RSP, 10.0)
    ef = wait_for_evt(owner, EVT_PLAYER_READY, 6.0)
    rep.check(ef is not None, "G/房主收到 PlayerReady",
              "" if ef is not None else "未收到 evt=3（可能被 SameIpMark 顶掉）")

    # 0x1042 再查：2 人且 p2 就绪
    f = req_rsp(owner, MSG_QUERY_ROOM,
                pb_uint_field(1, 2) + pb_uint_field(2, room_id))
    if f is None:
        f = {}
    seats = f.get(9, [])
    rep.check(len(seats) == 3, "F/查询返回 3 个座位（房主+p2+p3）",
              "seats=%d" % len(seats))
    ready_found = False
    for sb in seats:
        sf = pb_parse(sb)
        if pb_get_int(sf, 2, 0) == p2id and pb_get_int(sf, 6, 0) == 1:
            ready_found = True
    rep.check(ready_found, "F/p2 就绪态可见", "p2id=%d" % p2id)

    return owner, opid, p2, p2id, room_id


def scenario_h(rep, owner, p2, room_id):
    print("\n=== 场景 H：0x1046 改配置 ===")
    # 非房主 → 2007
    f = req_rsp(p2, MSG_UPDATE_CONFIG,
                pb_uint_field(1, 1) + pb_uint_field(3, 30) +
                pb_uint_field(4, -1) + pb_uint_field(5, -1))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, -1) == 2007, "H/非房主改配置 → 2007",
              "code=%d" % pb_get_int(f, 2, -1))

    # 可改项：play_time_sec=60（三态字段显式 -1 表示不改）
    drain(owner, 0.2)
    f = req_rsp(owner, MSG_UPDATE_CONFIG,
                pb_uint_field(1, 2) + pb_uint_field(3, 60) +
                pb_uint_field(4, -1) + pb_uint_field(5, -1))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, 0) == 0, "H/改 play_time_sec=60 成功",
              "code=%d" % pb_get_int(f, 2, 0))

    # 越界：play_time_sec=999 → 10002
    f = req_rsp(owner, MSG_UPDATE_CONFIG,
                pb_uint_field(1, 3) + pb_uint_field(3, 999) +
                pb_uint_field(4, -1) + pb_uint_field(5, -1))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, -1) == 10002, "H/play_time_sec 越界 → 10002",
              "code=%d" % pb_get_int(f, 2, -1))

    # 锁定项：seat_count → 10001
    f = req_rsp(owner, MSG_UPDATE_CONFIG,
                pb_uint_field(1, 4) + pb_uint_field(2, 6) +
                pb_uint_field(4, -1) + pb_uint_field(5, -1))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, -1) == 10001, "H/seat_count 锁定 → 10001",
              "code=%d" % pb_get_int(f, 2, -1))


def scenario_i(rep, owner, p2, room_id):
    print("\n=== 场景 I：0x1048 自构帧验证 ===")
    # 只要能持续收到合法的 0x1048 帧且连接未断，即说明建帧正确
    drain(owner, 0.2)
    p2.sendall(encode_frame(MSG_SET_READY, pb_bool_field(1, False)))
    recv_frame_of(p2, MSG_SET_READY_RSP, 10.0)
    ef = wait_for_evt(owner, EVT_PLAYER_READY, 6.0)
    ok = ef is not None
    rep.check(ok, "I/收到结构合法的 0x1048（未断连）",
              "" if ok else "未收到，可能是漏建帧导致客户端断连")
    if ef is not None:
        rep.check(pb_get_int(ef, 1, -1) == room_id, "I/推送含 room_id",
                  "room_id=%d（期望 %d）" % (pb_get_int(ef, 1, -1), room_id))


def scenario_j(rep, owner, p2, room_id):
    print("\n=== 场景 J：离开房间 ===")
    drain(owner, 0.2)
    p2.sendall(encode_frame(MSG_LEAVE_ROOM, b""))
    recv_frame_of(p2, MSG_LEAVE_ROOM_RSP, 10.0)
    ef = wait_for_evt(owner, EVT_PLAYER_LEAVE, 6.0)
    ok = ef is not None
    rep.check(ok, "J/房主收到 PlayerLeave", "" if ok else "未收到 evt=2")


def scenario_h2(rep, owner, room_id):
    print("\n=== 场景 H2：0x1046 三态字段『不传』语义（proto3 默认值坑）===")
    # 先显式开启 allow_chat
    f = req_rsp(owner, MSG_UPDATE_CONFIG,
                pb_uint_field(1, 10) + pb_uint_field(3, 30) +
                pb_uint_field(4, 1) + pb_uint_field(5, -1))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, 0) == 0, "H2/显式开启 allow_chat=1",
              "code=%d" % pb_get_int(f, 2, 0))

    # ★只改 play_time_sec，**不传 allow_chat 字段** → 服务端按 0 解释为"关闭"
    f = req_rsp(owner, MSG_UPDATE_CONFIG,
                pb_uint_field(1, 11) + pb_uint_field(3, 45))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, 0) == 0, "H2/不传 allow_chat 时请求成功",
              "code=%d" % pb_get_int(f, 2, 0))

    # 用 0x1042 复核：allow_chat 已被关闭
    q = req_rsp(owner, MSG_QUERY_ROOM,
                pb_uint_field(1, 12) + pb_uint_field(2, room_id))
    if q is None:
        q = {}
    cfgf = None
    for raw in q.get(8, []):
        cfgf = pb_parse(raw)
        break
    if cfgf is None:
        rep.check(False, "H2/查询到 cfg", "0x1042 未返回 cfg 字段")
    else:
        # ★allow_chat 是 bool：false 是 proto3 默认值、**不编码**，
        #   字段不在包里时必须按 0 读，不能用 -1 当哨兵。
        ac = pb_get_int(cfgf, 3, 0)
        rep.check(ac == 0, "H2/不传 allow_chat → 被关闭（值 0）",
                  "allow_chat=%d（期望 0）" % ac)
        pt = pb_get_int(cfgf, 2, -1)
        rep.check(pt == 45, "H2/play_time_sec=45 生效",
                  "play_time_sec=%d（期望 45，验证未被前次改动冲掉）" % pt)


def scenario_k(rep, host, port):
    print("\n=== 场景 K：快速加入（QuickJoin，仅按 category 过滤）===")
    # 先确保存在一个未满的 PREPARING 房间
    o, _ = register_login(host, port, uniq("k0"), "Passw0rd!")
    code, rid = create_room(o, 5)
    rep.check(code == 0, "K/准备一个未满房间", "room_id=%d" % rid)

    p, _ = register_login(host, port, uniq("k1"), "Passw0rd!")
    f = req_rsp(p, MSG_QUICK_JOIN, pb_string_field(1, CATEGORY),
                resp_id=MSG_QUICK_JOIN_RSP)
    if f is None:
        f = {}
    qf_code = pb_get_int(f, 1, 0)
    joined = pb_get_int(f, 2, 0)
    rep.check(qf_code == 0, "K/快速加入成功", "code=%d room_id=%d" % (qf_code, joined))
    rep.check(joined > 0, "K/返回有效 room_id", "room_id=%d" % joined)
    o.close()
    p.close()


def scenario_l(rep, host, port):
    print("\n=== 场景 L：空房自动解散 ===")
    s, _ = register_login(host, port, uniq("l1"), "Passw0rd!")
    code, room_id = create_room(s, 5)
    rep.check(code == 0, "L/建房成功", "room_id=%d" % room_id)

    # 唯一成员离开 → 框架自动解散空房 → onRoomDestroyed → 插件表 erase
    s.sendall(encode_frame(MSG_LEAVE_ROOM, b""))
    recv_frame_of(s, MSG_LEAVE_ROOM_RSP, 10.0)
    time.sleep(1.0)

    f = req_rsp(s, MSG_QUERY_ROOM,
                pb_uint_field(1, 20) + pb_uint_field(2, room_id))
    if f is None:
        f = {}
    rep.check(pb_get_int(f, 2, -1) == 10009, "L/解散后 0x1042 查询失败（10009）",
              "code=%d（期望 10009）" % pb_get_int(f, 2, -1))
    s.close()


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------
def parse_join_seat(ef):
    """从 PlayerJoinEvt 解出 (seat, player_id)。

    RoomEventPush: 1=room_id 2=evt_code 3=payload(bytes)
    PlayerJoinEvt : 1=SeatBrief(嵌套) 2=same_ip_with(repeated)
    SeatBrief     : 1=seat 2=player_id 3=nickname ...
    """
    if not ef:
        return None, None
    payload = pb_get_bytes(ef, 3)
    if not payload:
        return None, None
    evt = pb_parse(payload)
    sb_raw = pb_get_bytes(evt, 1)
    if not sb_raw:
        return None, None
    sb = pb_parse(sb_raw)
    return pb_get_int(sb, 1, -1), pb_get_int(sb, 2, 0)


def query_room_seats(owner, room_id, req_id):
    """0x1042 查询，返回 {player_id: seat}。"""
    f = req_rsp(owner, MSG_QUERY_ROOM,
                pb_uint_field(1, req_id) + pb_uint_field(2, room_id))
    if f is None:
        return None
    out = {}
    for sb in f.get(9, []):
        sbf = pb_parse(sb)
        out[pb_get_int(sbf, 2, 0)] = pb_get_int(sbf, 1, -1)
    return out


def scenario_m(rep, host, port):
    """★A2：0x1048 推送的座位号 与 0x1042 查询的座位号**必须一致**。

    为什么必须专门测：两者曾经**不一致**——
      · onPlayerEnterRoom 按"最小未占用下标"写入 rc->seats_ 并推送；
      · handle_query_room 却忽略 rc->seats_，拿 getRoomPlayers 数组的**下标**
        当座位号。
    rc->seats_ 在有人离开后会留空洞（0,2），而下标永远连续（0,1），
    于是"一次离开"之后两个通道就给出不同座位号 → 客户端状态漂移。
    本用例的**关键一步是"中途让一人离开再查"**：满员时两者恰好相同，
    不留空洞就测不出差异。
    """
    print("\n=== 场景 M：座位号一致性（0x1048 推送 vs 0x1042 查询）===")
    owner, opid = register_login(host, port, uniq("m1"), "Passw0rd!")
    code, room_id = create_room(owner, 8)
    if code != 0:
        rep.check(False, "M/建房成功（8 人）", "code=%d" % code)
        return
    rep.check(True, "M/建房成功（8 人）", "room_id=%d" % room_id)

    pushed = {}   # player_id -> 0x1048 推送的座位号
    guests = []
    for i in range(2, 4):     # 再进两人：p2 -> seat 1, p3 -> seat 2
        g, gpid = register_login(host, port, uniq("m%d" % i), "Passw0rd!")
        drain(owner, 0.2)
        g.sendall(encode_frame(MSG_JOIN_ROOM, pb_uint_field(1, room_id)))
        resp = recv_frame_of(g, MSG_JOIN_ROOM_RSP, 10.0)
        jf = pb_parse(resp) if resp else {}
        if pb_get_int(jf, 1, 0) != 0:
            rep.check(False, "M/第%d人加入成功" % i, "code=%d" % pb_get_int(jf, 1, 0))
            return
        ef = wait_for_evt(owner, EVT_PLAYER_JOIN, 6.0)
        seat, pid = parse_join_seat(ef)
        if seat is None:
            rep.check(False, "M/收到第%d人的 PlayerJoin" % i, "未收到或无法解析")
            return
        pushed[pid] = seat
        guests.append((g, pid))
        print("      PlayerJoin: pid=%d seat=%d" % (pid, seat))

    seatsnow = query_room_seats(owner, room_id, 1)
    if seatsnow is None:
        rep.check(False, "M/0x1042 查询成功", "无响应")
        return
    ok_all = all(seatsnow.get(pid) == seat for pid, seat in pushed.items())
    rep.check(ok_all, "M/满员时 0x1042 座位号 == 推送座位号",
              "推送=%s 查询=%s" % (pushed, seatsnow))

    # ★关键：让 p2（seat 1）离开，制造座位空洞，再查
    g2, g2pid = guests[0]
    drain(owner, 0.2)
    g2.sendall(encode_frame(MSG_LEAVE_ROOM, b""))
    recv_frame_of(g2, MSG_LEAVE_ROOM_RSP, 10.0)
    wait_for_evt(owner, EVT_PLAYER_LEAVE, 6.0)

    seatsnow2 = query_room_seats(owner, room_id, 2)
    if seatsnow2 is None:
        rep.check(False, "M/离开后 0x1042 查询成功", "无响应")
        return
    remaining = {pid: seat for pid, seat in pushed.items() if pid != g2pid}
    ok2 = all(seatsnow2.get(pid) == seat for pid, seat in remaining.items())
    rep.check(ok2, "M/★离开后座位号仍与推送一致（空洞不被压缩）",
              "推送=%s 查询=%s（修复前此处 p3 会被压成 1）" % (remaining, seatsnow2))
    # 离开者不应再出现在查询结果里
    rep.check(g2pid not in seatsnow2, "M/离开者已从查询中移除",
              "离开者 pid=%d" % g2pid)

    for g, _ in guests:
        try:
            g.close()
        except Exception:
            pass
    try:
        owner.close()
    except Exception:
        pass


def scenario_n(rep, host, port):
    """★A1：0x1048 payload ≤512B 回归 + "单事件只传增量"约定锁死。

    方案书 7.7 第 13 条要求构造 8 席满员事件断言 payload ≤512B 且可解码。
    这条用例真正的价值不是验证"实现写对了"，而是**锁死"单事件只传增量"**：
    一旦后人改成"PlayerJoin 携带全量座位表"（看似方便客户端），8 席满员时
    payload 就会逼近/超过 512B → 服务端丢弃事件 + 客户端**无感知**地漂移
    （这类故障服务端几乎没有症状）。故这里除长度外，还断言
    PlayerJoinEvt **只携带 1 个 SeatBrief**。
    """
    print("\n=== 场景 N：0x1048 payload ≤512B（8 席满员）===")
    owner, opid = register_login(host, port, uniq("n1"), "Passw0rd!")
    code, room_id = create_room(owner, 8)
    if code != 0:
        rep.check(False, "N/建房成功（8 人）", "code=%d" % code)
        return

    max_len = 0
    join_evt_count = 0
    incremental_ok = True
    decode_ok = True
    guests = []
    for i in range(2, 9):        # 房主 + 7 人 = 8 席满员
        g, gpid = register_login(host, port, uniq("n%d" % i), "Passw0rd!")
        drain(owner, 0.2)
        g.sendall(encode_frame(MSG_JOIN_ROOM, pb_uint_field(1, room_id)))
        resp = recv_frame_of(g, MSG_JOIN_ROOM_RSP, 10.0)
        jf = pb_parse(resp) if resp else {}
        if pb_get_int(jf, 1, 0) != 0:
            print("      第%d人加入失败 code=%d，提前结束满员构造"
                  % (i, pb_get_int(jf, 1, 0)))
            g.close()
            break
        guests.append(g)
        # 收本轮所有 0x1048，逐条检查长度可解码
        deadline = time.time() + 6.0
        while time.time() < deadline:
            remain = max(0.1, deadline - time.time())
            try:
                mid, _, _, payload = recv_frame(owner, remain)
            except Exception:
                break
            if mid != MSG_ROOM_EVENT_PUSH:
                continue
            if len(payload) > max_len:
                max_len = len(payload)
            try:
                ef = pb_parse(payload)
            except Exception as e:
                decode_ok = False
                print("      解码失败: %s" % e)
                continue
            if pb_get_int(ef, 2, 0) == EVT_PLAYER_JOIN:
                join_evt_count += 1
                body = pb_get_bytes(ef, 3)
                evt = pb_parse(body) if body else {}
                if len(evt.get(1, [])) != 1:
                    incremental_ok = False

    rep.check(max_len <= 512, "N/所有 0x1048 帧 payload ≤512B",
              "实测最大 %d 字节（上限 512）" % max_len)
    rep.check(decode_ok, "N/所有 0x1048 帧均可解码", "")
    rep.check(join_evt_count > 0, "N/收到 PlayerJoin 事件",
              "共 %d 条" % join_evt_count)
    rep.check(incremental_ok,
              "N/★PlayerJoin 只携带 1 个 SeatBrief（增量，非全量座位表）",
              "全量座位表会让 8 席满员时逼近 512B 上限")

    for g in guests:
        try:
            g.close()
        except Exception:
            pass
    try:
        owner.close()
    except Exception:
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server-bin", required=True)
    ap.add_argument("--cwd", required=True)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--no-manage", action="store_true")
    args = ap.parse_args()

    rep = Report()
    host, port = args.host, args.port

    proc = None
    if not args.no_manage:
        print("服务器已启动")
        proc = subprocess.Popen([args.server_bin], cwd=args.cwd,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        # 等待端口就绪
        for _ in range(100):
            try:
                s = socket.create_connection((host, port), timeout=1)
                s.close()
                break
            except Exception:
                time.sleep(0.2)
        time.sleep(1.0)

    try:
        sock, pid = register_login(host, port, uniq("a1"), "Passw0rd!")
        print("注册+登录成功 player_id=%d" % pid)

        scenario_sanity(rep, sock)
        scenario_a(rep, sock)
        scenario_b(rep, host, port)
        scenario_c(rep, host, port)
        scenario_d(rep, host, port)
        owner, opid, p2, p2id, room_id = scenario_efg(rep, host, port)
        scenario_h(rep, owner, p2, room_id)
        scenario_h2(rep, owner, room_id)
        scenario_i(rep, owner, p2, room_id)
        scenario_j(rep, owner, p2, room_id)
        scenario_k(rep, host, port)
        scenario_l(rep, host, port)
        scenario_m(rep, host, port)
        scenario_n(rep, host, port)
    finally:
        if proc is not None:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except Exception:
                proc.kill()

    return rep.summary()


if __name__ == "__main__":
    sys.exit(main())
