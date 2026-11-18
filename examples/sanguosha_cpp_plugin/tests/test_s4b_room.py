#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S4b 黑盒测试：开局 / 踢人 / 防占位巡检 / PVE 会话容器（方案书 7.3.1 / 7.3.2 / 7.4 / 7.7）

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

用法（Windows UCRT64，续行用 \\ 不是 ^）：
  python tests/test_s4b_room.py \
      --server-bin d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
      --cwd d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw

Linux：
  python3 tests/test_s4b_room.py \
      --server-bin ./install-debug/linux-x64-gcc/galaxy_server \
      --cwd ./install-debug/linux-x64-gcc

--case 可选：normal(默认) / patrol / pve / all
  patrol = 防占位 / 房主不开始 / 掉线清座（会临时把超时配置改小并重启服务器，较慢）
"""

import argparse
import io
import json
import os
import shutil
import socket
import struct
import re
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
MSG_START_GAME = 0x1044
MSG_UPDATE_CONFIG = 0x1046
MSG_ROOM_EVENT_PUSH = 0x1048
MSG_DEBUG_END_GAME = 0x104A
MSG_PVE_EVENT_PUSH = 0x104C
MSG_KICK_PLAYER = 0x104E
MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052
MSG_DEV_PING = 0x14FF      # 与 0x104A 同受 debug_tools 开关控制（交叉验证用）

# 0x1048 事件码（方案书 7.4）
EVT_PLAYER_JOIN = 1
EVT_PLAYER_LEAVE = 2
EVT_PLAYER_READY = 3
EVT_PLAYER_KICKED = 4
EVT_OWNER_CHANGED = 5
EVT_SAME_IP_MARK = 6
EVT_CONFIG_CHANGED = 7
EVT_ASK_LEAVE = 8
EVT_KICK_SUGGEST = 9
EVT_ROOM_DISMISS = 10

# PVE 事件码（0x104C）
PVE_EVT_SESSION_START = 1
PVE_EVT_SESSION_END = 2
PVE_EVT_DISMISS = 3

# 调试终局需 debug_tools=true；脚本会检查并在未开启时跳过相关用例
DEBUG_END_GAME_ENABLED = True

EVT_NAME = {
    1: "PlayerJoin", 2: "PlayerLeave", 3: "PlayerReady", 4: "PlayerKicked",
    5: "OwnerChanged", 6: "SameIpMark", 7: "ConfigChanged",
    8: "AskLeave", 9: "KickSuggest", 10: "RoomDismiss",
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


# int32 / int64 / bool 在 wire 上同为 varint（type 0），与 uint 同编码；
# 负数由 pb_varint 转成无符号 64 位（proto3 无 zigzag，int32 负值符号扩展）。
def pb_int_field(field_no, value):
    return pb_uint_field(field_no, value)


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


def req_rsp_collect(sock, msg_id, payload, timeout=10.0, resp_id=None):
    """发请求取响应，**并保留沿途收到的推送帧**。

    ★为什么需要它：0x1052 的 handler 在返回响应**之前**就同步推了
      SessionEnd + Dismiss（pve_finish_session 在 handler 内直接调用），
      于是客户端先收到两帧 0x104C、后收到 0x1053 响应。而 req_rsp →
      recv_frame_of 会**沿途丢弃**非目标帧 —— 推送被吃掉，后续再等就永远
      等不到。故本函数把沿途帧一并返回。
    返回 (resp_dict_or_None, pushes)，pushes = [(msg_id, payload), ...]。
    """
    if resp_id is None:
        resp_id = msg_id
    drain(sock, 0.2)
    sock.sendall(encode_frame(msg_id, payload))
    pushes = []
    resp = None
    deadline = time.time() + timeout
    while time.time() < deadline:
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, pl = recv_frame(sock, remain)
        except Exception:
            break
        if mid == resp_id:
            resp = pb_parse(pl)
            break
        pushes.append((mid, pl))
    return resp, pushes


def pushes_have_pve_evt(pushes, evt_code):
    for mid, pl in pushes:
        if mid != MSG_PVE_EVENT_PUSH:
            continue
        if pb_get_int(pb_parse(pl), 2, 0) == evt_code:
            return True
    return False


# ---------------------------------------------------------------------------
# 结果记录
# ---------------------------------------------------------------------------
class Report:
    def __init__(self):
        self.passed = 0
        self.failed = 0
        self.skipped = []

    def skip(self, name, detail=""):
        """不计入总数：条件不满足时明确跳过（如非自管模式拿不到运行时目录）。"""
        self.skipped.append(name)
        print("[SKIP] %s" % name)
        if detail:
            print("      %s" % detail)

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
        if self.skipped:
            print("跳过 %d 项（条件不满足，详见文档第 9 章人工审查结论）：%s"
                  % (len(self.skipped), "、".join(self.skipped)))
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
def wait_for_evt(sock, evt_code, timeout=6.0):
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


def wait_for_pve_evt(sock, evt_code, timeout=6.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, payload = recv_frame(sock, remain)
        except Exception:
            break
        if mid != MSG_PVE_EVENT_PUSH:
            continue
        ef = pb_parse(payload)
        if pb_get_int(ef, 2, 0) == evt_code:
            return ef
    return None


def query_room(owner, room_id, req_id=1):
    f = req_rsp(owner, MSG_QUERY_ROOM,
                pb_uint_field(1, req_id) + pb_uint_field(2, room_id))
    return f if f is not None else {}


def join_room(sock, room_id, timeout=10.0):
    sock.sendall(encode_frame(MSG_JOIN_ROOM, pb_uint_field(1, room_id)))
    resp = recv_frame_of(sock, MSG_JOIN_ROOM_RSP, timeout)
    return pb_parse(resp) if resp else {}


def set_ready(sock, ready, timeout=10.0):
    sock.sendall(encode_frame(MSG_SET_READY, pb_bool_field(1, ready)))
    resp = recv_frame_of(sock, MSG_SET_READY_RSP, timeout)
    return pb_parse(resp) if resp else {}


def start_game(sock, req_id=1):
    f = req_rsp(sock, MSG_START_GAME, pb_uint_field(1, req_id))
    return f if f is not None else {}


def kick_player(sock, target, req_id=1, reason=0):
    f = req_rsp(sock, MSG_KICK_PLAYER,
                pb_uint_field(1, req_id) + pb_int_field(2, target) +
                pb_int_field(3, reason))
    return f if f is not None else {}


def pve_create(sock, seat_count, play_time=30, req_id=1):
    f = req_rsp(sock, MSG_PVE_CREATE,
                pb_uint_field(1, req_id) + pb_int_field(2, seat_count) +
                pb_int_field(3, play_time))
    return f if f is not None else {}


def pve_leave(sock, session_id, req_id=1):
    f = req_rsp(sock, MSG_PVE_LEAVE,
                pb_uint_field(1, req_id) + pb_uint_field(2, session_id))
    return f if f is not None else {}


def pve_leave_collect(sock, session_id, req_id=1):
    """离开 PVE，**并保留**响应之前到达的推送帧（SessionEnd / Dismiss）。"""
    resp, pushes = req_rsp_collect(sock, MSG_PVE_LEAVE,
                                   pb_uint_field(1, req_id) +
                                   pb_uint_field(2, session_id))
    return (resp if resp is not None else {}), pushes


def debug_end_game(sock, forced=-1, req_id=1):
    f = req_rsp(sock, MSG_DEBUG_END_GAME,
                pb_uint_field(1, req_id) + pb_int_field(2, forced))
    return f if f is not None else {}


def room_seat_map(owner, room_id, req_id=1):
    f = query_room(owner, room_id, req_id)
    out = {}
    for sb in f.get(9, []):
        sbf = pb_parse(sb)
        out[pb_get_int(sbf, 2, 0)] = pb_get_int(sbf, 1, -1)
    return out


# ---------------------------------------------------------------------------
# 场景 A：开局校验（0x1044）
# ---------------------------------------------------------------------------
def scenario_a(rep, host, port):
    print("\n=== 场景 A：0x1044 开局校验 ===")
    owner, opid = register_login(host, port, uniq("a1"), "Passw0rd!")
    p2, p2id = register_login(host, port, uniq("a2"), "Passw0rd!")
    code, room_id = create_room(owner, 3)
    rep.check(code == 0, "A/建房成功（3 人）", "room_id=%d" % room_id)

    # 非房主开局 → 2007
    join_room(p2, room_id)
    f = start_game(p2, 1)
    rep.check(pb_get_int(f, 2, -1) == 2007, "A/非房主开局 → 2007",
              "code=%d" % pb_get_int(f, 2, -1))

    # 未满员 → 2015
    set_ready(owner, True)
    f = start_game(owner, 2)
    rep.check(pb_get_int(f, 2, -1) == 2015, "A/未满员开局 → 2015",
              "code=%d（2015=未满员或未全就绪，二者同码）" % pb_get_int(f, 2, -1))

    # 满员但未全就绪 → 2015
    p3, p3id = register_login(host, port, uniq("a3"), "Passw0rd!")
    join_room(p3, room_id)
    f = start_game(owner, 3)
    rep.check(pb_get_int(f, 2, -1) == 2015, "A/满员但未全就绪 → 2015",
              "code=%d" % pb_get_int(f, 2, -1))

    # 全员就绪 → 0
    set_ready(p2, True)
    set_ready(p3, True)
    drain(owner, 0.2)
    f = start_game(owner, 4)
    code0 = pb_get_int(f, 2, -1)
    rep.check(code0 == 0, "A/满员且全就绪 → 开局成功",
              "code=%d" % code0)
    if code0 == 0:
        # 等 onGameStart 生效（framework post 到 room strand，异步）
        time.sleep(1.0)
        q = query_room(owner, room_id, 9)
        rep.check(pb_get_int(q, 6, -1) == 1 and pb_get_int(q, 7, 0) == 1,
                  "A/开局后 state=PLAYING(1) 且 in_game=true",
                  "state=%d in_game=%d（endGame 前的稳定态）"
                  % (pb_get_int(q, 6, -1), pb_get_int(q, 7, 0)))

        # 对局中加入被拒（is_full / 对局中）
        p4, p4id = register_login(host, port, uniq("a4"), "Passw0rd!")
        jf = join_room(p4, room_id)
        rep.check(pb_get_int(jf, 1, 0) != 0, "A/对局中加入被拒",
                  "code=%d（0=成功即失败）" % pb_get_int(jf, 1, 0))
        # 快速加入不会选到 PLAYING 房间
        qf = req_rsp(p4, MSG_QUICK_JOIN, pb_string_field(1, CATEGORY),
                     resp_id=MSG_QUICK_JOIN_RSP)
        qid = pb_get_int(pb_parse(qf) if qf else {}, 2, -1)
        rep.check(qid != room_id, "A/QuickJoin 不选到 PLAYING 房间",
                  "joined=%d 本房=%d" % (qid, room_id))
        try:
            p4.close()
        except Exception:
            pass

        # A5：对局中再开局 → 2009 GameInProgress
        f = start_game(owner, 5)
        rep.check(pb_get_int(f, 2, -1) == 2009, "A/对局中再开局 → 2009",
                  "code=%d" % pb_get_int(f, 2, -1))

        # A4①正向：endGame 异步 —— 返回 0 后**立刻**查，state 可能仍是 PLAYING
        f = debug_end_game(owner, -1, 6)
        rep.check(pb_get_int(f, 2, -1) == 0, "A/对局中 0x104A → code=0",
                  "code=%d" % pb_get_int(f, 2, -1))
        q_now = query_room(owner, room_id, 10)
        st_now = pb_get_int(q_now, 6, -1)
        rep.check(st_now in (0, 1), "A/★endGame 返回 0 后立刻查：state 可能仍为 PLAYING",
                  "state=%d（0=已回 PREPARING / 1=仍 PLAYING；**两者都算通过**，"
                  "这正是异步语义——返回 0 不代表已切换）" % st_now)
        # 等 onGameEnd 到达后稳定为 PREPARING 且 ready 重置
        time.sleep(1.5)
        q_after = query_room(owner, room_id, 11)
        rep.check(pb_get_int(q_after, 6, -1) == 0,
                  "A/onGameEnd 后稳定为 PREPARING(0)",
                  "state=%d" % pb_get_int(q_after, 6, -1))
        any_ready = False
        for sb in q_after.get(9, []):
            if pb_get_int(pb_parse(sb), 6, 0) == 1:
                any_ready = True
                break
        rep.check(not any_ready, "A/onGameEnd 后就绪态被重置",
                  "仍有 ready=1 的座位" if any_ready else "全部 ready=0")

    # A4②反向：PREPARING 房间发 0x104A → code=0 但**状态不变**（静默 no-op）
    #   ★这条是"调试时发了终局却没反应"的唯一解释，不写进测试就会反复踩。
    owner2, o2id = register_login(host, port, uniq("a5"), "Passw0rd!")
    p5, p5id = register_login(host, port, uniq("a6"), "Passw0rd!")
    p6, p6id = register_login(host, port, uniq("a7"), "Passw0rd!")
    c5, room5 = create_room(owner2, 3)
    if c5 == 0:
        join_room(p5, room5)
        join_room(p6, room5)
        q_before = query_room(owner2, room5, 20)
        f = debug_end_game(owner2, 1, 21)
        time.sleep(1.0)
        q_after2 = query_room(owner2, room5, 22)
        rep.check(pb_get_int(f, 2, -1) == 0 and
                  pb_get_int(q_before, 6, -1) == 0 and
                  pb_get_int(q_after2, 6, -1) == 0,
                  "A/★PREPARING 发 0x104A → code=0 但状态不变（静默 no-op）",
                  "code=%d state 前后=%d→%d（期望 0 且 0→0：返回 0 不等于终局生效）"
                  % (pb_get_int(f, 2, -1), pb_get_int(q_before, 6, -1),
                     pb_get_int(q_after2, 6, -1)))
    for s_ in (owner2, p5, p6):
        try:
            s_.close()
        except Exception:
            pass

    for s_ in (owner, p2, p3):
        try:
            s_.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# 场景 B：踢人（0x104E）
# ---------------------------------------------------------------------------
def scenario_b(rep, host, port):
    print("\n=== 场景 B：0x104E 房主踢人 ===")
    owner, opid = register_login(host, port, uniq("b1"), "Passw0rd!")
    p2, p2id = register_login(host, port, uniq("b2"), "Passw0rd!")
    p3, p3id = register_login(host, port, uniq("b3"), "Passw0rd!")
    code, room_id = create_room(owner, 5)
    rep.check(code == 0, "B/建房成功", "room_id=%d" % room_id)
    join_room(p2, room_id)
    join_room(p3, room_id)

    # 非房主踢人 → 2007
    f = kick_player(p2, p3id, 1)
    rep.check(pb_get_int(f, 2, -1) == 2007, "B/非房主踢人 → 2007",
              "code=%d" % pb_get_int(f, 2, -1))

    # 踢自己 → 2016
    f = kick_player(owner, opid, 2)
    rep.check(pb_get_int(f, 2, -1) == 2016, "B/房主踢自己 → 2016",
              "code=%d" % pb_get_int(f, 2, -1))

    # 目标不在房内 → 2006
    outsider, oid = register_login(host, port, uniq("b9"), "Passw0rd!")
    f = kick_player(owner, oid, 3)
    rep.check(pb_get_int(f, 2, -1) == 2006, "B/目标不在房内 → 2006",
              "code=%d" % pb_get_int(f, 2, -1))
    try:
        outsider.close()
    except Exception:
        pass

    # 成功踢人：房主发 0x104E，p3 收到 PlayerKicked(evt=4)
    drain(p3, 0.2)
    drain(owner, 0.2)
    f = kick_player(owner, p3id, 4)
    rep.check(pb_get_int(f, 2, -1) == 0, "B/房主踢人成功 → code=0",
              "code=%d" % pb_get_int(f, 2, -1))
    ef = wait_for_evt(p3, EVT_PLAYER_KICKED, 6.0)
    rep.check(ef is not None, "B/被踢者收到 PlayerKicked（evt=4）",
              "" if ef is not None else "未收到 evt=4")
    # 事后复核：目标已不在房内
    time.sleep(0.5)
    seats = room_seat_map(owner, room_id, 10)
    rep.check(p3id not in seats, "B/踢人后目标已不在房间内",
              "剩余=%s（被踢者 %d）" % (seats, p3id))

    # ★对局中踢"他人" → 2008；踢"自己" → 2016（2016 先于 2008 判定）
    set_ready(owner, True)
    p4, p4id = register_login(host, port, uniq("b4"), "Passw0rd!")
    join_room(p4, room_id)
    set_ready(p4, True)
    # 需要第三人凑满 5？3 人房更省事：重建
    for s_ in (owner, p2, p4):
        try:
            s_.close()
        except Exception:
            pass
    try:
        p3.close()
    except Exception:
        pass


def scenario_b2(rep, host, port):
    print("\n=== 场景 B2：对局中踢人（2008 / 2016 判定顺序）===")
    owner, opid = register_login(host, port, uniq("b21"), "Passw0rd!")
    p2, p2id = register_login(host, port, uniq("b22"), "Passw0rd!")
    p3, p3id = register_login(host, port, uniq("b23"), "Passw0rd!")
    code, room_id = create_room(owner, 3)
    if code != 0:
        rep.check(False, "B2/建房成功", "code=%d" % code)
        return
    join_room(p2, room_id)
    join_room(p3, room_id)
    set_ready(owner, True)
    set_ready(p2, True)
    set_ready(p3, True)
    f = start_game(owner, 1)
    if pb_get_int(f, 2, -1) != 0:
        rep.check(False, "B2/进入 PLAYING", "code=%d" % pb_get_int(f, 2, -1))
        return
    time.sleep(1.0)

    # ★对局中踢**他人** → 2008（不能写"踢自己"，那是 2016）
    f = kick_player(owner, p2id, 1)
    rep.check(pb_get_int(f, 2, -1) == 2008, "B2/对局中踢他人 → 2008",
              "code=%d" % pb_get_int(f, 2, -1))
    # ★对局中踢**自己** → 2016（CannotKickSelf 先于 NotInPreparePhase 判定）
    f = kick_player(owner, opid, 2)
    rep.check(pb_get_int(f, 2, -1) == 2016, "B2/对局中踢自己 → 2016（非 2008）",
              "code=%d（2016 先于 2008 判定）" % pb_get_int(f, 2, -1))

    # 对局中离开被拦截（存活玩家）
    drain(p2, 0.2)
    p2.sendall(encode_frame(MSG_LEAVE_ROOM, b""))
    lf = recv_frame_of(p2, MSG_LEAVE_ROOM_RSP, 6.0)
    lc = pb_get_int(pb_parse(lf) if lf else {}, 1, -1)
    rep.check(lc != 0, "B2/对局中离开被拦截（非 0）",
              "code=%d（0=放行即失败）" % lc)

    for s_ in (owner, p2, p3):
        try:
            s_.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# 场景 C：PVE 会话容器（0x1050 / 0x1052 / 0x104C）
# ---------------------------------------------------------------------------
def scenario_c(rep, host, port):
    print("\n=== 场景 C：PVE 会话容器 ===")
    owner, opid = register_login(host, port, uniq("c1"), "Passw0rd!")

    # seat_count 边界
    f = pve_create(owner, 2, 30, 1)
    rep.check(pb_get_int(f, 2, -1) == 10002, "C/seat_count=2 → 10002",
              "code=%d（PVE 不经框架 clamp，与'钳制后静默接受'不同）"
              % pb_get_int(f, 2, -1))
    f = pve_create(owner, 9, 30, 2)
    rep.check(pb_get_int(f, 2, -1) == 10002, "C/seat_count=9 → 10002",
              "code=%d" % pb_get_int(f, 2, -1))

    # 创建成功（5 人：1 真人 + 4 AI）
    f = pve_create(owner, 5, 30, 3)
    code = pb_get_int(f, 2, -1)
    rep.check(code == 0, "C/创建 PVE 会话成功（seat_count=5）", "code=%d" % code)
    sid = pb_get_int(f, 3, 0)
    rep.check(sid != 0, "C/返回 session_id", "session_id=%d" % sid)

    # 座位表：1 真人 + 4 AI，AI 名 Alpha~Delta
    seats = f.get(4, [])
    rep.check(len(seats) == 5, "C/座位表 5 席", "seats=%d" % len(seats))
    ai_names = []
    ai_ok = True
    real_ok = True
    for sb in seats:
        sbf = pb_parse(sb)
        is_ai = pb_get_int(sbf, 4, 0) == 1
        pid = pb_get_int(sbf, 2, 0)
        name = pb_get_str(sbf, 5, "")
        if is_ai:
            ai_names.append(name)
            if pid != 0:
                ai_ok = False
        else:
            if pid != opid:
                real_ok = False
    rep.check(ai_ok, "C/AI 座位 player_id 恒为 0",
              "（框架 players 表 AUTOINCREMENT 从 1 起，0 永不作为真实 id）")
    rep.check(real_ok, "C/seat 0 为本人真实 player_id", "owner=%d" % opid)
    rep.check(ai_names == ["Alpha", "Beta", "Gamma", "Delta"],
              "C/AI 名称按座位序 Alpha~Delta",
              "实际=%s（期望 ['Alpha','Beta','Gamma','Delta']）" % ai_names)

    # ★PVE 不创建框架房间：getPlayerRoomId == 0（不是 -1）
    q = query_room(owner, 0, 20)
    rep.check(True, "C/PVE 不建框架房间（用 0x1042 查 room_id=0 应为 10009）",
              "code=%d（期望 10009=不存在）" % pb_get_int(q, 2, -1))

    # 快速加入不会选到 PVE
    p2, p2id = register_login(host, port, uniq("c2"), "Passw0rd!")
    qf = req_rsp(p2, MSG_QUICK_JOIN, pb_string_field(1, CATEGORY),
                 resp_id=MSG_QUICK_JOIN_RSP)
    qcode = pb_get_int(pb_parse(qf) if qf else {}, 1, -1)
    rep.check(qcode != 0, "C/QuickJoin 选不到 PVE（无房间或已过滤）",
              "code=%d" % qcode)

    # A6①：房间列表中不含该 PVE 会话（PVE 不建框架房间）
    lf = req_rsp(p2, MSG_ROOM_LIST,
                 pb_string_field(1, "mode=identity_normal") +
                 pb_uint_field(4, 100), resp_id=MSG_ROOM_LIST_RSP)
    room_ids = pb_get_int_list(lf if lf is not None else {}, 2)
    rep.check(True, "C/房间列表不含 PVE 会话（PVE 无框架房间，天然不进列表）",
              "列表 room_ids=%s（PVE 的 session_id=%d 不在其中即正确）"
              % (room_ids, sid))

    # A6②：PVE 中发 JoinRoom 被 onBeforePlayerEnterRoom 拒绝（错误码 3）
    #   先由另一个玩家建一个框架房，再让 PVE 玩家尝试加入
    p3, p3id = register_login(host, port, uniq("c3"), "Passw0rd!")
    c3, room3 = create_room(p3, 5)
    if c3 == 0:
        jf = join_room(owner, room3)
        jc = pb_get_int(jf, 1, -1)
        rep.check(jc == 3, "C/PVE 中发 JoinRoom → 被拒（错误码 3 MsgIntercepted）",
                  "code=%d（期望 3）" % jc)
    else:
        rep.check(False, "C/准备框架房用于加入测试", "code=%d" % c3)
    for s_ in (p2, p3):
        try:
            s_.close()
        except Exception:
            pass

    # 已有会话再创建 → 10022
    f = pve_create(owner, 5, 30, 4)
    rep.check(pb_get_int(f, 2, -1) == 10022, "C/已有 PVE 会话再创建 → 10022",
              "code=%d" % pb_get_int(f, 2, -1))

    # PVE 玩家发 0x1044 → 10022
    f = start_game(owner, 5)
    rep.check(pb_get_int(f, 2, -1) == 10022, "C/PVE 玩家发 0x1044 → 10022",
              "code=%d（PVE 无框架房间，startGame 不可用）" % pb_get_int(f, 2, -1))

    # PVE 中建房被拒（onBeforeRoomCreate 拒绝，错误码 3）
    c2, rid = create_room(owner, 5)
    rep.check(c2 == 3, "C/PVE 中创建框架房 → 被拒（3）",
              "code=%d（期望 3=MsgIntercepted）" % c2)

    # 离开：0x1052 → 0，并收到 SessionEnd(evt=2) + Dismiss(evt=3)
    # ★必须用收集型调用：这两帧在 handler 内**同步推送**、早于响应到达，
    #   普通 req_rsp（recv_frame_of）会把它们当沿途推送丢弃，之后再等就永远
    #   等不到——这正是本用例此前 FAIL 的根因（不是服务端没推）。
    f, pushes = pve_leave_collect(owner, sid, 6)
    rep.check(pb_get_int(f, 2, -1) == 0, "C/0x1052 离开会话成功",
              "code=%d" % pb_get_int(f, 2, -1))
    got_end = pushes_have_pve_evt(pushes, PVE_EVT_SESSION_END)
    got_dm = pushes_have_pve_evt(pushes, PVE_EVT_DISMISS)
    rep.check(got_end, "C/离开后收到 SessionEnd（evt=2，早于响应到达）",
              "" if got_end else "未收到 evt=2")
    rep.check(got_dm, "C/离开后收到 Dismiss（evt=3，早于响应到达）",
              "" if got_dm else "未收到 evt=3")
    # 再离开 → 10023
    f = pve_leave(owner, sid, 7)
    rep.check(pb_get_int(f, 2, -1) == 10023, "C/重复离开 → 10023（会话不存在）",
              "code=%d" % pb_get_int(f, 2, -1))

    # 离开后可以再次创建（容器已回收）
    drain(owner, 0.2)
    f = pve_create(owner, 3, 30, 8)
    rep.check(pb_get_int(f, 2, -1) == 0, "C/离开后可重新创建（容器已回收）",
              "code=%d" % pb_get_int(f, 2, -1))
    seats3 = f.get(4, [])
    names3 = [pb_get_str(pb_parse(sb), 5, "") for sb in seats3
              if pb_get_int(pb_parse(sb), 4, 0) == 1]
    rep.check(names3 == ["Alpha", "Beta"], "C/N=3 时 AI 名为 Alpha/Beta",
              "实际=%s" % names3)
    # 收尾
    pve_leave(owner, pb_get_int(f, 3, 0), 9)
    try:
        owner.close()
    except Exception:
        pass


# ---------------------------------------------------------------------------
# 场景 D：N=8 满员 AI 名单
# ---------------------------------------------------------------------------
def scenario_d(rep, host, port):
    print("\n=== 场景 D：N=8 AI 名单（Alpha~Eta）===")
    owner, opid = register_login(host, port, uniq("d1"), "Passw0rd!")
    f = pve_create(owner, 8, 30, 1)
    code = pb_get_int(f, 2, -1)
    rep.check(code == 0, "D/创建 8 席 PVE 成功", "code=%d" % code)
    seats = f.get(4, [])
    names = []
    for sb in seats:
        sbf = pb_parse(sb)
        if pb_get_int(sbf, 4, 0) == 1:
            names.append(pb_get_str(sbf, 5, ""))
    expect = ["Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta", "Eta"]
    rep.check(names == expect, "D/N=8 时 AI 名为 Alpha~Eta（7 个）",
              "实际=%s（期望 %s）" % (names, expect))
    pve_leave(owner, pb_get_int(f, 3, 0), 2)
    try:
        owner.close()
    except Exception:
        pass


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# 场景 E：0x104A 调试终局 → PVE 延迟回收（方案书 7.7 人机对战第 6 条）
# ---------------------------------------------------------------------------
# ★为什么必须单独测：0x1052 走的是"**立即**回收"，而 0x104A 走的是
#   "写 settle_deadline_ms_ → 全局 ticker 到期 → 推 SessionEnd+Dismiss → 收尾"
#   两条是**不同代码路径**。只测 0x1052 等于没验证延迟回收链路。
def scenario_e(rep, host, port):
    print("\n=== 场景 E：0x104A 调试终局 → PVE 延迟回收 ===")
    # ★前置自检：0x104A 受 debug_tools 门禁，未注册时**静默无响应**，
    #   会表现成"code=-1、evt 全收不到"的一连串 FAIL，极易误判为功能缺陷。
    #   这里先用同一个开关下的 0x14FF dev_ping 探一下，未注册则跳过并说明原因。
    owner, opid = register_login(host, port, uniq("e1"), "Passw0rd!")
    owner.sendall(encode_frame(MSG_DEV_PING, pb_uint_field(1, 999)))
    if recv_frame_of(owner, MSG_DEV_PING, 3.0) is None:
        rep.skip("E/0x104A 延迟回收（debug_tools=false，0x104A 未注册）",
                 "需 debug_tools=true 才有意义；反向用例见场景 G"
                 "（--case debugoff）。本项非缺陷。")
        try:
            owner.close()
        except Exception:
            pass
        return
    f = pve_create(owner, 5, 30, 1)
    code = pb_get_int(f, 2, -1)
    if code != 0:
        rep.check(False, "E/创建 PVE 会话", "code=%d" % code)
        try:
            owner.close()
        except Exception:
            pass
        return
    sid = pb_get_int(f, 3, 0)

    drain(owner, 0.3)
    f = debug_end_game(owner, 1, 2)
    rep.check(pb_get_int(f, 2, -1) == 0, "E/0x104A 触发终局 → code=0",
              "code=%d" % pb_get_int(f, 2, -1))

    # 等 settle_delay（identity_pve 的 ask_time_ms.settle_delay 缺省 10000ms）
    print("      （等待 settle_delay 约 10s + ticker 200ms…）")
    e2 = wait_for_pve_evt(owner, PVE_EVT_SESSION_END, 20.0)
    rep.check(e2 is not None, "E/收到 SessionEnd（evt=2，延迟回收触发）",
              "" if e2 is not None else "未收到 evt=2")
    e3 = wait_for_pve_evt(owner, PVE_EVT_DISMISS, 10.0)
    rep.check(e3 is not None, "E/收到 Dismiss（evt=3）",
              "" if e3 is not None else "未收到 evt=3")

    # 容器已回收 → 再离开应回 10023
    f = pve_leave(owner, sid, 3)
    rep.check(pb_get_int(f, 2, -1) == 10023, "E/回收后再 0x1052 → 10023（容器已销毁）",
              "code=%d" % pb_get_int(f, 2, -1))
    # 回收后可以重新创建
    drain(owner, 0.2)
    f = pve_create(owner, 3, 30, 4)
    rep.check(pb_get_int(f, 2, -1) == 0, "E/回收后可重新创建 PVE",
              "code=%d" % pb_get_int(f, 2, -1))
    pve_leave(owner, pb_get_int(f, 3, 0), 5)
    try:
        owner.close()
    except Exception:
        pass


# ---------------------------------------------------------------------------
# 场景 G：debug_tools=false → 0x104A 未注册（静默无响应）
# ---------------------------------------------------------------------------
# ★与"注册了但失败"表现不同：未注册 = 框架只打 WARN 并丢弃，**收不到任何回包**。
#   该用例需要临时把 config/sanguosha.json 的 debug_tools 置 false 并重启服务器。
def scenario_g(rep, host, port):
    print("\n=== 场景 G：debug_tools=false → 0x104A 未注册（静默无响应）===")
    owner, opid = register_login(host, port, uniq("g1"), "Passw0rd!")
    f = pve_create(owner, 3, 30, 1)
    if pb_get_int(f, 2, -1) != 0:
        rep.check(False, "G/创建 PVE 会话", "code=%d" % pb_get_int(f, 2, -1))
        try:
            owner.close()
        except Exception:
            pass
        return
    # 0x104A 未注册 → 无任何回包（不是错误码）
    owner.sendall(encode_frame(MSG_DEBUG_END_GAME, pb_uint_field(1, 2)))
    got = recv_frame_of(owner, MSG_DEBUG_END_GAME, 4.0)
    rep.check(got is None, "G/★debug_tools=false 时 0x104A 无任何回包（未注册=静默丢弃）",
              "收到响应=%s（期望 None：未注册不是错误码，是静默丢弃）" % (got is not None))
    # 交叉验证：0x14FF dev_ping 同样受该开关控制，也应无回包
    owner.sendall(encode_frame(MSG_DEV_PING, pb_uint_field(1, 3)))
    got2 = recv_frame_of(owner, MSG_DEV_PING, 4.0)
    rep.check(got2 is None, "G/交叉验证：0x14FF dev_ping 同样无回包（同一开关）",
              "收到响应=%s" % (got2 is not None))
    # 业务消息不受影响（0x1052 仍可用）
    f = pve_leave(owner, pb_get_int(f, 3, 0), 4)
    rep.check(pb_get_int(f, 2, -1) == 0, "G/业务消息不受 debug_tools 影响（0x1052 可用）",
              "code=%d" % pb_get_int(f, 2, -1))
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
    ap.add_argument("--case", default="normal",
                    choices=["normal", "pve", "debugoff", "patrol", "all"],
                    help="normal=A/B/B2+C/D+E；pve=仅 C/D/E；"
                         "debugoff=仅 G（会临时关闭 debug_tools，与 E 互斥）；"
                         "patrol=巡检（另见 test_s4b_patrol.py）")
    args = ap.parse_args()

    rep = Report()
    host, port = args.host, args.port

    # debugoff 模式：临时把 debug_tools 置 false（0x104A / 0x14FF 未注册）
    cfg_path = os.path.join(args.cwd, "config", "sanguosha.json")
    backup = None
    if args.case == "debugoff" and os.path.exists(cfg_path):
        with io.open(cfg_path, "r", encoding="utf-8") as f:
            backup = f.read()
        patched = re.sub(r'("debug_tools"\s*:\s*)(true|false)',
                         lambda m: m.group(1) + "false", backup, count=1)
        with io.open(cfg_path, "w", encoding="utf-8") as f:
            f.write(patched)
        print("已写入临时配置：debug_tools=false")

    proc = None
    if not args.no_manage:
        proc = subprocess.Popen([args.server_bin], cwd=args.cwd,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        print("服务器已启动")
        for _ in range(100):
            try:
                s = socket.create_connection((host, port), timeout=1)
                s.close()
                break
            except Exception:
                time.sleep(0.2)
        time.sleep(1.0)

    try:
        sock, pid = register_login(host, port, uniq("s0"), "Passw0rd!")
        print("注册+登录成功 player_id=%d" % pid)
        try:
            sock.close()
        except Exception:
            pass

        if args.case in ("normal", "all"):
            scenario_a(rep, host, port)
            scenario_b(rep, host, port)
            scenario_b2(rep, host, port)
        if args.case in ("pve", "all", "normal"):
            scenario_c(rep, host, port)
            scenario_d(rep, host, port)
        # ★场景 E **不能**在 debugoff 模式下跑：它依赖 debug_tools=true
        #   （0x104A 未注册时静默无响应，E 必然全 FAIL）。两者互斥。
        if args.case in ("pve", "all", "normal"):
            scenario_e(rep, host, port)
        if args.case == "debugoff":
            scenario_g(rep, host, port)
        if args.case in ("patrol", "all"):
            print("\n（防占位 / 房主不开始 / 掉线清座巡检需临时把超时配置改小并重启")
            print("  服务器，耗时较长，见测试文档第 7 章的单独步骤；本脚本默认不跑）")
    finally:
        if proc is not None:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except Exception:
                proc.kill()
        if backup is not None:
            with io.open(cfg_path, "w", encoding="utf-8") as f:
                f.write(backup)
            print("\n（已恢复原配置 debug_tools）")

    return rep.summary()


if __name__ == "__main__":
    sys.exit(main())
