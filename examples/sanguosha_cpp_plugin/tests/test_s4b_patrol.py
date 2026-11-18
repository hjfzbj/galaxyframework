#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S4b-Patrol 黑盒测试：防占位 / 房主不开始 / 掉线清座（方案书 7.3.1 第 6/7/10 条）

★为什么要单独一个脚本：这三条都是"超时 → 降级"，默认配置下要等
  120s / 180s 才触发，混进主流程会让每次跑测试都多花十分钟。本脚本会**临时
  把超时配置改小**（auto_kick_unready_sec / degrade_grace_sec / preparing_
  offline_kick_sec），跑完**自动恢复原配置**并重启服务器。

★★防占位单步直出（2026-11-16 用户红线，替代旧三段式）：
  倒计时归零 → **一步直接移出 + 提示**，不弹对话框、不给目标操作时间：
  · 在线目标 → AskLeave(stage=1, auto=true) → 客户端自动 leaveRoom()+Toast；
  · 掉线目标 → KickSuggest(stage=2, auto=true) 给房主 → 房主客户端幂等
    自动回 0x104E 代踢（ticker 里 kickPlayerFromRoom 取 currentCallerPlayerId()
    必非房主 → 2007 静默失败，房主客户端代踢是唯一可靠路径）；
  · 房主本人掉线/缺位 → 退回 AskLeave 直推 + 框架 prepare_timeout(5min) 兜底。
  房间恒保持 PREPARING，插件**不主动 dismissRoom**：房内有人则存续；
  最后一人离房由框架 dissolve，离房者由 on_player_leave_room 点对点补发
  RoomDismiss(10)（空房解散广播盲区修复）。
  degrade_final_pushed_ 节流：每次入座只推一次直出指令。

★本脚本按**真实客户端契约**模拟目标/房主的 auto 行为：
  收 AskLeave(auto=1) → 发 0x0026 LeaveRoom；收 KickSuggest(auto=1) → 发
  0x104E 代踢。断言覆盖：单步到达（auto=1/seat=目标座位）、自动离席/代踢
  生效、反向绝迹（在线无第二段 KickSuggest、无 RoomDismiss、节流不重推）、
  房间存续（0x1042 ≠ 10009）、空房补发 RoomDismiss（== 10009）。

用法（Windows UCRT64，续行用 \\ 不是 ^）：
  python tests/test_s4b_patrol.py --server-bin <exe> --cwd <运行目录>
"""

import argparse
import io
import json
import os
import re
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
MSG_START_GAME = 0x1044
MSG_UPDATE_CONFIG = 0x1046
MSG_ROOM_EVENT_PUSH = 0x1048
MSG_DEBUG_END_GAME = 0x104A
MSG_PVE_EVENT_PUSH = 0x104C
MSG_KICK_PLAYER = 0x104E
MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052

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
            print("S4b-Patrol 防占位 / 房主不开始 / 掉线清座（单步直出）测试通过。")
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
# 配置临时改小 / 恢复
# ---------------------------------------------------------------------------
def patch_rooms_config(path, overrides):
    """把 sanguosha_rooms.json 里指定键的 default 改小（保留注释与其余内容）。"""
    with io.open(path, "r", encoding="utf-8") as f:
        s = f.read()
    for key, val in overrides:
        s2 = re.sub(r'("%s"\s*:\s*\{\s*"default"\s*:\s*)\d+' % key,
                    lambda m, v=val: m.group(1) + str(v), s)
        if s2 == s:
            print("  ⚠ 未找到键 %s（可能已改过或键名不同）" % key)
        s = s2
    with io.open(path, "w", encoding="utf-8") as f:
        f.write(s)


CONFIG_OVERRIDES = [
    ("auto_kick_unready_sec", 5),
    ("auto_kick_owner_sec", 5),
    ("preparing_offline_kick_sec", 5),
    ("degrade_grace_sec", 3),
]


# ---------------------------------------------------------------------------
# 场景
# ---------------------------------------------------------------------------
# ★注意：本文件**不要**重复定义 wait_for_evt（曾有两个同名定义，后者静默覆盖
#   前者、仅 timeout 默认值不同，极易造成"改了没生效"）。改用下面的收集型版本。


def wait_for_evt_collect(sock, evt_code, timeout=6.0):
    """等待指定 evt_code，并**保留**沿途收到的其它 0x1048 事件码。

    ★为什么需要它：wait_for_evt 会丢弃沿途帧。而"断言某事件**不出现**"
      这种否定断言，必须靠"一直等到下一个事件到达（或等满超时）"才能成立；
      在这段等待窗口里，**后续事件到达即被丢弃**，之后再等它就永远等不到。
      典型：P2 中等 evt=9（期望不出现）12s，而 evt=10 在第 3s 到达并被丢掉
      → 表现成"第③段没执行"，实际是脚本自己吃掉了那一帧。
    返回 (found_or_None, seen_list)，seen_list 为沿途出现的全部 evt_code。
    """
    seen = []
    found = None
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
        code = pb_get_int(ef, 2, 0)
        seen.append(code)
        if code == evt_code:
            found = ef
            break
    return found, seen


def set_ready(sock, ready, timeout=10.0):
    sock.sendall(encode_frame(MSG_SET_READY, pb_bool_field(1, ready)))
    resp = recv_frame_of(sock, MSG_SET_READY_RSP, timeout)
    return pb_parse(resp) if resp else {}


def join_room(sock, room_id, timeout=10.0):
    sock.sendall(encode_frame(MSG_JOIN_ROOM, pb_uint_field(1, room_id)))
    resp = recv_frame_of(sock, MSG_JOIN_ROOM_RSP, timeout)
    return pb_parse(resp) if resp else {}


def query_room_code(owner, room_id, req_id=1):
    f = req_rsp(owner, MSG_QUERY_ROOM,
                pb_uint_field(1, req_id) + pb_uint_field(2, room_id))
    return pb_get_int(f if f is not None else {}, 2, -1)


def room_seat_map(sock, room_id, req_id=1):
    """0x1042 座位表 {player_id: seat}（SeatBrief: field1=seat, field2=player_id）。"""
    f = req_rsp(sock, MSG_QUERY_ROOM,
                pb_uint_field(1, req_id) + pb_uint_field(2, room_id))
    out = {}
    if f is None:
        return out
    for sb in f.get(9, []):
        sbf = pb_parse(sb)
        out[pb_get_int(sbf, 2, 0)] = pb_get_int(sbf, 1, -1)
    return out


def parse_anti_squat(ef):
    """0x1048 外层（field2=evt_code, field3=嵌套负载）→ AntiSquatEvt 字段。

    AntiSquatEvt 字段号契约（room.hpp，只增不改）：
      field1=seat  field2=player_id  field3=stage  field4=auto_action(bool)
    ★seat 必须是**目标座位**（M6-8 缺陷教训：曾误填房主座位）。
    """
    inner = pb_parse(pb_get_bytes(ef, 3))
    return {
        "seat": pb_get_int(inner, 1, -1),
        "player_id": pb_get_int(inner, 2, 0),
        "stage": pb_get_int(inner, 3, 0),
        "auto": pb_get_int(inner, 4, 0) != 0,
    }


def collect_evts(sock, timeout=6.0):
    """收满 timeout 秒内**全部** 0x1048 事件码（不提前退出），返回 code 列表。

    用于否定断言（"某事件不出现"）与节流断言（"只推一次"）：
    这两类断言必须等满窗口，不能在命中目标码时提前返回。
    ★沿用"丢弃非 0x1048 帧"的口径；evt=11 倒计时条会进列表，调用方按需过滤。
    """
    seen = []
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
        seen.append(pb_get_int(ef, 2, 0))
    return seen


def leave_room(sock, timeout=10.0):
    """主动离席（0x0026→0x0027），返回 error_code（-999=无响应）。

    ★proto3 缺省坑：框架响应走 protobuf 全量序列化，error_code=0 是 proto3
      默认值**不上线路**，payload 解析为空 dict。必须「f is None = 无响应、
      字段缺省 = 0」两层判别；若把 -999 当字段缺省值，成功离席会被误判成
      "无响应"（本脚本改写初版即栽在这里，三条 FAIL 全是假阴性）。
    """
    f = req_rsp(sock, MSG_LEAVE_ROOM, b"", timeout, resp_id=MSG_LEAVE_ROOM_RSP)
    if f is None:
        return -999
    return pb_get_int(f, 1, 0)


def kick_player(sock, target, reason=0, req_id=1, timeout=10.0):
    """房主踢人（0x104E），返回 code（-999=无响应；缺省 0=成功）。"""
    f = req_rsp(sock, MSG_KICK_PLAYER,
                pb_uint_field(1, req_id) + pb_int_field(2, target) +
                pb_int_field(3, reason))
    if f is None:
        return -999
    return pb_get_int(f, 2, 0)


# ---- 场景 P1：防占位（在线不准备 → 单步直出 AskLeave(auto)）----
def scenario_p1(rep, host, port):
    print("\n=== 场景 P1：防占位（在线不准备，单步直出）===")
    owner, opid = register_login(host, port, uniq("p1"), "Passw0rd!")
    p2, p2id = register_login(host, port, uniq("p1b"), "Passw0rd!")
    p3, p3id = register_login(host, port, uniq("p1c"), "Passw0rd!")
    code, room_id = create_room(owner, 3)
    if code != 0:
        rep.check(False, "P1/建房成功", "code=%d" % code)
        return
    join_room(p2, room_id)
    join_room(p3, room_id)
    # ★房主与 p3 先准备：隔离出 p2 一个未就绪目标（就绪者不进防占位），
    #   同时"除房主外全就绪"不成立 → 房主不开始倒计时不会混入本场景。
    set_ready(owner, True)
    set_ready(p3, True)
    time.sleep(0.3)
    seats = room_seat_map(owner, room_id, 90)
    p2_seat = seats.get(p2id, -1)

    print("      （等待单步直出：unready 5s，最长 40s…）")
    # ① 不准备者收到 AskLeave(8)，auto=1（单步直出指令，客户端须自动离席）
    e1 = wait_for_evt(p2, EVT_ASK_LEAVE, 40.0)
    ok1 = e1 is not None
    rep.check(ok1, "P1/①不准备者收到 AskLeave（evt=8）",
              "" if ok1 else "未收到 evt=8")
    if ok1:
        a = parse_anti_squat(e1)
        rep.check(a["auto"] and a["stage"] == 1 and a["player_id"] == p2id
                  and a["seat"] == p2_seat,
                  "P1/①直出指令：auto=1、stage=1、player_id/seat 指向目标本人",
                  "解析=%s（期望 auto=1 stage=1 pid=%d seat=%d）"
                  % (a, p2id, p2_seat))
    # ★节流断言：直出指令只推一次（degrade_final_pushed_）。
    #   deadline 会在触发 tick 重设为 now+grace，4s 窗口盖住下一个重触发点，
    #   若节流失效这里会出现第二条 evt=8。
    seen_throttle = collect_evts(p2, 4.0)
    rep.check(EVT_ASK_LEAVE not in seen_throttle,
              "P1/①节流：直出指令不重推（窗口内无第二条 evt=8）",
              "沿途事件=%s" % seen_throttle)
    # ② 模拟真实客户端契约：收 auto=1 的 AskLeave → 自动 leaveRoom()
    lc = leave_room(p2)
    rep.check(lc == 0, "P1/②自动离席生效（LeaveRoom → 0）",
              "code=%d" % lc)
    # ③ 房主收到 PlayerLeave(2)（离席广播）
    e2 = wait_for_evt(owner, EVT_PLAYER_LEAVE, 10.0)
    ok2 = e2 is not None
    rep.check(ok2, "P1/③房主收到 PlayerLeave（evt=2）",
              "" if ok2 else "未收到 evt=2")
    if ok2:
        inner = pb_parse(pb_get_bytes(e2, 3))
        rep.check(pb_get_int(inner, 2, 0) == p2id,
                  "P1/③PlayerLeave 指向目标本人",
                  "player_id=%d（期望 %d）" % (pb_get_int(inner, 2, 0), p2id))
    # ④ 座位表复核：目标清出、就绪者仍在
    time.sleep(0.5)
    seats2 = room_seat_map(owner, room_id, 91)
    rep.check(p2id not in seats2 and p3id in seats2 and opid in seats2,
              "P1/④目标已清出座位、就绪者与房主仍在",
              "座位表=%s" % seats2)
    # ⑤ 反向：在线目标单步直出——房主**不收**第二段 KickSuggest(9)，
    #   也不收 RoomDismiss(10)（插件不主动解散，房间存续）。
    #   ★否定断言必须等满窗口（collect_evts 不提前退出）。
    seen_owner = collect_evts(owner, 6.0)
    rep.check(EVT_KICK_SUGGEST not in seen_owner,
              "P1/⑤反向：在线目标无第二段 KickSuggest（evt=9 绝迹）",
              "沿途事件=%s" % seen_owner)
    rep.check(EVT_ROOM_DISMISS not in seen_owner,
              "P1/⑤反向：房间存续、无 RoomDismiss（evt=10 绝迹）",
              "沿途事件=%s" % seen_owner)
    # ⑥ 房间存续：0x1042 仍能查到（与旧三段式"解散后 10009"断言反转）
    rep.check(query_room_code(owner, room_id, 92) == 0,
              "P1/⑥房间存续（0x1042 code=0，不再 10009）",
              "code=%d" % query_room_code(owner, room_id, 93))
    # ⑦ 就绪者不被降级：p3 全程不收 AskLeave
    seen_p3 = collect_evts(p3, 3.0)
    rep.check(EVT_ASK_LEAVE not in seen_p3,
              "P1/⑦就绪者不进防占位（p3 无 evt=8）",
              "沿途事件=%s" % seen_p3)
    for s_ in (owner, p2, p3):
        try:
            s_.close()
        except Exception:
            pass


# ---- 场景 P2：房主不开始（单步直出 AskLeave(auto) → 自动离席 → 空房补发）----
def scenario_p2(rep, host, port):
    print("\n=== 场景 P2：房主不开始（单步直出，房主本人收 AskLeave）===")
    owner, opid = register_login(host, port, uniq("p2"), "Passw0rd!")
    p2, p2id = register_login(host, port, uniq("p2b"), "Passw0rd!")
    code, room_id = create_room(owner, 3)
    if code != 0:
        rep.check(False, "P2/建房成功", "code=%d" % code)
        return
    join_room(p2, room_id)
    # 双方都准备 → "除房主外全就绪"成立，房主却不开始 → 房主本人进降级
    set_ready(owner, True)
    set_ready(p2, True)
    time.sleep(0.3)
    seats = room_seat_map(owner, room_id, 80)
    owner_seat = seats.get(opid, -1)

    print("      （等待：owner 不开始 5s，最长 30s…）")
    # ① 房主收到 AskLeave(8)，auto=1，目标=房主本人（在线路径，不能自踢故无 evt=9）
    e1, seen_pre = wait_for_evt_collect(owner, EVT_ASK_LEAVE, 30.0)
    ok1 = e1 is not None
    rep.check(ok1, "P2/①房主收到 AskLeave（evt=8）",
              "" if ok1 else "未收到 evt=8")
    if ok1:
        a = parse_anti_squat(e1)
        rep.check(a["auto"] and a["stage"] == 1 and a["player_id"] == opid
                  and a["seat"] == owner_seat,
                  "P2/①直出指令：auto=1、stage=1、目标=房主本人、seat=房主座位",
                  "解析=%s（期望 auto=1 stage=1 pid=%d seat=%d）"
                  % (a, opid, owner_seat))
    rep.check(EVT_KICK_SUGGEST not in seen_pre,
              "P2/②反向：房主不收 KickSuggest（不能自踢，2016）",
              "沿途事件=%s" % seen_pre)
    # ② 直出后 4s 窗口：不重推（节流）、无 evt=9、无 evt=10
    seen_mid = collect_evts(owner, 4.0)
    rep.check(EVT_ASK_LEAVE not in seen_mid,
              "P2/②节流：直出指令不重推（窗口内无第二条 evt=8）",
              "沿途事件=%s" % seen_mid)
    rep.check(EVT_KICK_SUGGEST not in seen_mid and EVT_ROOM_DISMISS not in seen_mid,
              "P2/②反向：无 evt=9 / evt=10（单步直出，插件不主动解散）",
              "沿途事件=%s" % seen_mid)
    # ③ 模拟真实客户端契约：房主收 auto=1 的 AskLeave → 自动 leaveRoom()
    lc = leave_room(owner)
    rep.check(lc == 0, "P2/③房主自动离席生效（LeaveRoom → 0）",
              "code=%d" % lc)
    # ④ 房内还有人 → 房间存续 + 房主移交（join-order 最早者）
    got = wait_for_evts(p2, [EVT_PLAYER_LEAVE, EVT_OWNER_CHANGED], 10.0)
    rep.check(EVT_PLAYER_LEAVE in got,
              "P2/④p2 收到 PlayerLeave（evt=2，房主离席）",
              "收到=%s" % sorted(got.keys()))
    if EVT_PLAYER_LEAVE in got:
        inner = pb_parse(pb_get_bytes(got[EVT_PLAYER_LEAVE], 3))
        rep.check(pb_get_int(inner, 2, 0) == opid,
                  "P2/④PlayerLeave 指向房主本人",
                  "player_id=%d（期望 %d）" % (pb_get_int(inner, 2, 0), opid))
    rep.check(EVT_OWNER_CHANGED in got,
              "P2/④p2 收到 OwnerChanged（evt=5，房主移交）",
              "收到=%s" % sorted(got.keys()))
    if EVT_OWNER_CHANGED in got:
        inner = pb_parse(pb_get_bytes(got[EVT_OWNER_CHANGED], 3))
        rep.check(pb_get_int(inner, 2, 0) == p2id,
                  "P2/④房主移交给留房者（join-order 最早）",
                  "player_id=%d（期望 %d）" % (pb_get_int(inner, 2, 0), p2id))
    # ⑤ 房间存续 + p2 在座
    time.sleep(0.5)
    seats2 = room_seat_map(p2, room_id, 81)
    rep.check(p2id in seats2 and opid not in seats2,
              "P2/⑤p2 仍在座、房主已清出",
              "座位表=%s" % seats2)
    rep.check(query_room_code(p2, room_id, 82) == 0,
              "P2/⑤房间存续（0x1042 code=0）",
              "code=%d" % query_room_code(p2, room_id, 83))
    # ⑥ 反向：房间有人则不许解散
    seen_p2 = collect_evts(p2, 6.0)
    rep.check(EVT_ROOM_DISMISS not in seen_p2,
              "P2/⑥反向：房间存续期间无 RoomDismiss（evt=10 绝迹）",
              "沿途事件=%s" % seen_p2)
    # ⑦ p2 主动离席 → 空房 → ★点对点补发 RoomDismiss（空房解散广播盲区修复：
    #   框架 leave 顺序是 remove → dispatch → dissolve，广播列表已无离房者，
    #   onRoomDestroyed 的 push_room_dismiss 恒发空，必须由 on_player_leave_room
    #   点对点补发，"最后一人离开"才能稳定得到「房间已解散」知会）。
    lc2 = leave_room(p2)
    rep.check(lc2 == 0, "P2/⑦p2 主动离席（LeaveRoom → 0）",
              "code=%d" % lc2)
    e10, _ = wait_for_evt_collect(p2, EVT_ROOM_DISMISS, 8.0)
    rep.check(e10 is not None,
              "P2/⑦空房点对点补发 RoomDismiss（evt=10 到达离房者）",
              "" if e10 is not None else "未收到 evt=10")
    if e10 is not None:
        inner = pb_parse(pb_get_bytes(e10, 3))
        rep.check(pb_get_int(inner, 1, -1) == room_id
                  and pb_get_int(inner, 2, -1) == 0,
                  "P2/⑦RoomDismiss 负载：room_id 一致、reason=0",
                  "room_id=%d reason=%d"
                  % (pb_get_int(inner, 1, -1), pb_get_int(inner, 2, -1)))
    # ⑧ 恰好一条（补发≠重发）：短窗口复核无第二条 evt=10
    seen_tail = collect_evts(p2, 2.0)
    rep.check(EVT_ROOM_DISMISS not in seen_tail,
              "P2/⑧RoomDismiss 只补发一次（无重发）",
              "沿途事件=%s" % seen_tail)
    # ⑨ 解散后 0x1042 查不到（10009）
    rep.check(query_room_code(p2, room_id, 84) == 10009,
              "P2/⑨解散后 0x1042 查不到房间（10009）",
              "code=%d（期望 10009）" % query_room_code(p2, room_id, 85))
    for s_ in (owner, p2):
        try:
            s_.close()
        except Exception:
            pass


# ---- 场景 P3：PREPARING 掉线占座 → 单步直出 KickSuggest(auto) → 房主代踢 ----
def scenario_p3(rep, host, port):
    print("\n=== 场景 P3：PREPARING 掉线占座（单步直出，房主代踢）===")
    owner, opid = register_login(host, port, uniq("p3"), "Passw0rd!")
    p2, p2id = register_login(host, port, uniq("p3b"), "Passw0rd!")
    code, room_id = create_room(owner, 3)
    if code != 0:
        rep.check(False, "P3/建房成功", "code=%d" % code)
        return
    join_room(p2, room_id)
    # ★p2 **不准备**：让"除房主外全就绪"不成立，房主不开始倒计时不会混入；
    #   p2 掉线后 unready/offline 两条 deadline 都指向 step_degrade，
    #   掉线镜像命中 → 统一走 KickSuggest(auto) 给房主代踢。
    set_ready(owner, True)
    time.sleep(0.3)
    seats = room_seat_map(owner, room_id, 70)
    p2_seat = seats.get(p2id, -1)
    # ★掉线：直接关闭 socket（intentionalFlag=0 的异常断连）
    try:
        p2.close()
    except Exception:
        pass
    print("      （等待：unready/offline 5s，最长 40s…）")
    # ① 房主收到 KickSuggest(9)，auto=1，seat=**目标座位**（M6-8 红线）
    e9, seen_pre = wait_for_evt_collect(owner, EVT_KICK_SUGGEST, 40.0)
    ok1 = e9 is not None
    rep.check(ok1, "P3/①房主收到 KickSuggest（evt=9，掉线者占座）",
              "" if ok1 else "未收到 evt=9")
    if ok1:
        a = parse_anti_squat(e9)
        rep.check(a["auto"] and a["stage"] == 2 and a["player_id"] == p2id
                  and a["seat"] == p2_seat,
                  "P3/①直出指令：auto=1、stage=2、seat=目标座位（非房主座位）",
                  "解析=%s（期望 auto=1 stage=2 pid=%d seat=%d）"
                  % (a, p2id, p2_seat))
    rep.check(EVT_ASK_LEAVE not in seen_pre and EVT_ROOM_DISMISS not in seen_pre,
              "P3/①反向：掉线路径直达 KickSuggest，沿途无 evt=8 / evt=10",
              "沿途事件=%s" % seen_pre)
    # ★节流断言：4s 窗口盖住 unready/offline deadline 的重触发点，
    #   degrade_final_pushed_ 生效则无第二条 evt=9。
    seen_throttle = collect_evts(owner, 4.0)
    rep.check(EVT_KICK_SUGGEST not in seen_throttle,
              "P3/①节流：直出指令不重推（窗口内无第二条 evt=9）",
              "沿途事件=%s" % seen_throttle)
    # ② 模拟真实房主客户端契约：收 auto=1 的 KickSuggest → 幂等自动 0x104E 代踢
    kc = kick_player(owner, p2id, 0)
    rep.check(kc == 0, "P3/②房主代踢生效（0x104E → 0）",
              "code=%d" % kc)
    # ③ 房主收到 PlayerKicked(4)（被踢者已掉线收不到，房内广播给房主）
    e4 = wait_for_evt(owner, EVT_PLAYER_KICKED, 10.0)
    ok3 = e4 is not None
    rep.check(ok3, "P3/③房主收到 PlayerKicked（evt=4）",
              "" if ok3 else "未收到 evt=4")
    if ok3:
        inner = pb_parse(pb_get_bytes(e4, 3))
        rep.check(pb_get_int(inner, 2, 0) == p2id,
                  "P3/③PlayerKicked 指向掉线目标",
                  "player_id=%d（期望 %d）" % (pb_get_int(inner, 2, 0), p2id))
    # ④ 座位表复核：掉线者清出、房主仍在
    time.sleep(0.5)
    seats2 = room_seat_map(owner, room_id, 71)
    rep.check(p2id not in seats2 and opid in seats2,
              "P3/④掉线者已清出座位、房主仍在",
              "座位表=%s" % seats2)
    # ⑤ 房间存续（房主仍在座，插件不主动解散）
    rep.check(query_room_code(owner, room_id, 72) == 0,
              "P3/⑤房间存续（0x1042 code=0）",
              "code=%d" % query_room_code(owner, room_id, 73))
    # ⑥ 反向：无 RoomDismiss、无多余降级事件
    seen_tail = collect_evts(owner, 6.0)
    rep.check(EVT_ROOM_DISMISS not in seen_tail,
              "P3/⑥反向：无 RoomDismiss（evt=10 绝迹）",
              "沿途事件=%s" % seen_tail)
    rep.check(EVT_KICK_SUGGEST not in seen_tail and EVT_ASK_LEAVE not in seen_tail,
              "P3/⑥反向：清座后无多余直出指令",
              "沿途事件=%s" % seen_tail)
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
    ap.add_argument("--case", default="all", choices=["p1", "p2", "p3", "all"])
    args = ap.parse_args()

    rep = Report()
    host, port = args.host, args.port
    cfg_path = os.path.join(args.cwd, "config", "sanguosha_rooms.json")
    backup = None
    if os.path.exists(cfg_path):
        with io.open(cfg_path, "r", encoding="utf-8") as f:
            backup = f.read()
        patch_rooms_config(cfg_path, CONFIG_OVERRIDES)
        print("已写入临时配置（超时改小）：%s" % cfg_path)
    else:
        print("⚠ 未找到 %s，将使用现有配置（耗时可能很长）" % cfg_path)

    proc = subprocess.Popen([args.server_bin], cwd=args.cwd,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print("服务器已启动（临时配置）")
    for _ in range(100):
        try:
            s = socket.create_connection((host, port), timeout=1)
            s.close()
            break
        except Exception:
            time.sleep(0.2)
    time.sleep(1.0)

    try:
        if args.case in ("p1", "all"):
            scenario_p1(rep, host, port)
        if args.case in ("p2", "all"):
            scenario_p2(rep, host, port)
        if args.case in ("p3", "all"):
            scenario_p3(rep, host, port)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except Exception:
            proc.kill()
        if backup is not None:
            with io.open(cfg_path, "w", encoding="utf-8") as f:
                f.write(backup)
            print("\n（已恢复原配置）")

    return rep.summary()


if __name__ == "__main__":
    sys.exit(main())
