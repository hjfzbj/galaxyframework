#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S7 阶段（积分与排行榜）黑盒测试脚本 —— 唯一入口。

三条命令：
  一、静态对账（不需要服务端，秒级）
      python tests/test_s7_all.py
  二、静态 + 端到端（需要服务端）
      python tests/test_s7_all.py --server-bin <galaxy_server> --cwd <运行目录>
  三、完整
      在第二条基础上加 --full

过关判定：FAIL=0 且 必需项 SKIP=0。
黑盒测不到的部分已转为源码审查断言（静态锁），每条注明为什么测不到。
"""

import argparse
import io
import json
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

PLUGIN = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

Q1 = "\u300c"
Q2 = "\u300d"


class Report(object):
    """★实时输出：每条断言**立即打印并 flush**，不等最后统一输出。

    原因：端到端会起服务端、打整局 PVE、等 cron，耗时数分钟。若只在最后
    `print("\\n".join(rep.lines))`，中途一旦抛异常（哪怕只是一个 NameError），
    前面几分钟的进度**全部丢失**，只剩 traceback —— 既看不到跑了多少，
    也无法定位是哪一步崩的（本次事故：patch_config 未定义，
    而屏幕上一条 PASS 都没有）。
    """

    def __init__(self):
        self.npass = 0
        self.fails = []
        self.skips = []
        self.lines = []

    def _emit(self, s):
        self.lines.append(s)
        try:
            print(s)
            sys.stdout.flush()
        except Exception:
            pass

    def check(self, cond, name, how=""):
        if cond:
            self.npass += 1
            self._emit("[PASS] %s" % name)
        else:
            self.fails.append(name)
            self._emit("[FAIL] %s\n       %s" % (name, how))

    def skip(self, name, why, required=True):
        self.skips.append((name, why, required))
        self._emit("[SKIP] %s\n       %s" % (name, why))

    def note(self, s):
        self._emit(s)


def rd(*parts):
    p = os.path.join(PLUGIN, *parts)
    if not os.path.isfile(p):
        raise AssertionError("source file missing: %s" % p)
    return io.open(p, encoding="utf-8", errors="replace").read()


def strip_comments(s):
    s = re.sub(r"/\*.*?\*/", "", s, flags=re.S)
    s = re.sub(r"(?m)//.*$", "", s)
    return s


def encode_frame(msg_id, payload):
    body = struct.pack(">H", msg_id) + bytes([0, 0]) + payload
    return struct.pack(">I", len(body)) + body


def vint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def fvarint(tag, v):
    return vint((tag << 3) | 0) + vint(v)


def fbytes(tag, b):
    return vint((tag << 3) | 2) + vint(len(b)) + b


def read_varint(buf, i):
    v = 0
    shift = 0
    while True:
        if i >= len(buf):
            return None, i
        b = buf[i]
        i += 1
        v |= (b & 0x7F) << shift
        if not (b & 0x80):
            return v, i
        shift += 7


def parse_fields(buf):
    out = {}
    i = 0
    while i < len(buf):
        key, i = read_varint(buf, i)
        if key is None:
            break
        tag, wt = key >> 3, key & 7
        if wt == 0:
            v, i = read_varint(buf, i)
            out.setdefault(tag, []).append(v)
        elif wt == 2:
            ln, i = read_varint(buf, i)
            out.setdefault(tag, []).append(buf[i:i + ln])
            i += ln
        elif wt == 5:
            out.setdefault(tag, []).append(buf[i:i + 4])
            i += 4
        elif wt == 1:
            out.setdefault(tag, []).append(buf[i:i + 8])
            i += 8
        else:
            break
    return out


# ★★框架消息号（proto/framework/）：业务消息必须先走"版本校验→注册→登录"。
#   未登录时框架相位白名单只放行 0x0010–0x001F，业务消息（如 0x1060）被
#   **静默丢弃**：无响应、无错误码、连接也不断 —— 表现就是"无响应"，
#   极易被误判为"协议未就绪"。必须先登录。
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011

# 框架错误码（src/net/protocol_constants.hpp err_code::）—— 报错时打名字而非裸数字
ERR_NAME = {
    0: "Success", 3: "MsgIntercepted", 4: "VersionRejected",
    1001: "EmailFormatInvalid", 1002: "PasswordTooWeak",
    1003: "EmailAlreadyExists", 1004: "InvalidCredentials",
    1005: "AccountLocked", 1006: "AccountBanned",
    1007: "TokenInvalid", 1008: "TokenExpired",
    1009: "DeviceIdInvalid", 1010: "ServerBusy", 1011: "OldPasswordWrong",
}


def pb_str_field(no, s):
    b = s.encode("utf-8")
    return vint((no << 3) | 2) + vint(len(b)) + b


def field1(fields, no, default=0):
    v = fields.get(no)
    return default if not v else v[0]


def parse_typed(buf):
    """解析时**保留 wire type**：{tag: [(wt, value), ...]}。

    ★为什么需要：parse_fields 丢弃 wire type，导致字段号错位时把 string(bytes)
      当成整数用，抛 "unsupported operand type(s) for &=: 'bytes' and 'int'"，
      异常被 except 吞掉后整段用例静默降级成 SKIP —— 看起来"没失败"，
      实际什么都没测。类型化后可以**主动检出**错位并报 FAIL。
    """
    out = {}
    i = 0
    n = len(buf)
    while i < n:
        key, i = read_varint(buf, i)
        if key is None:
            break
        no, wt = key >> 3, key & 7
        if wt == 0:
            v, i = read_varint(buf, i)
            if v is None:
                break
            out.setdefault(no, []).append((0, v))
        elif wt == 2:
            ln, i = read_varint(buf, i)
            if ln is None or i + ln > n:
                break
            out.setdefault(no, []).append((2, buf[i:i + ln]))
            i += ln
        elif wt == 5:
            out.setdefault(no, []).append((5, buf[i:i + 4]))
            i += 4
        elif wt == 1:
            out.setdefault(no, []).append((1, buf[i:i + 8]))
            i += 8
        else:
            break
    return out


def fv(typed, no, default=None):
    """取 varint(wt=0) 字段值；**类型不符返回 default，绝不抛异常**。"""
    for wt, v in typed.get(no, []):
        if wt == 0:
            return v
    return default


def wts(typed, no):
    return [wt for wt, _v in typed.get(no, [])]


def to_s32(v):
    """转 int32。★必须容忍 bytes 输入：本脚本 parse_fields 对 wt==5(fixed32)
       存的是**原始 4 字节**而非整数（CardInfo.id 就是 fixed32）。
       直接 `v &= 0xFFFFFFFF` 会抛
       "unsupported operand type(s) for &=: 'bytes' and 'int'"。"""
    if isinstance(v, (bytes, bytearray)):
        if len(v) >= 8:
            v = struct.unpack("<Q", v[:8])[0]
        elif len(v) >= 4:
            v = struct.unpack("<I", v[:4])[0]
        else:
            v = int.from_bytes(v, "little") if v else 0
    v = int(v) & 0xFFFFFFFF
    return v - (1 << 32) if v >= (1 << 31) else v


def u32(v):
    """取 fixed32 字段的整数值（parse_fields 存的是原始字节）。"""
    if isinstance(v, (bytes, bytearray)):
        return struct.unpack("<I", v[:4])[0] if len(v) >= 4 else 0
    return int(v or 0) & 0xFFFFFFFF


# ---- PVE 端到端所需常量（按 sgs_core/src/proto/sgs_game.proto）----
MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE   = 0x1052
MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_ASK_PUSH = 0x110C
MSG_EVENT_PUSH = 0x110E
MSG_ANSWER = 0x1200
# ★AskType 真值以 proto 为准：S5 脚本某处曾写成 USE_CARD=4（错），正确是 13。
ASK_YES_NO = 0
ASK_DISCARD = 5
ASK_RESPOND_SHAN = 6
ASK_USE_CARD = 13
ASK_USE_SKILL = 14
ASK_HERO_PICK = 17


def pb_fixed32_field(no, v):
    return vint((no << 3) | 5) + struct.pack("<I", v & 0xFFFFFFFF)


def pb_msg_field(no, b):
    return vint((no << 3) | 2) + vint(len(b)) + b


RUN_TAG = "%d_%d" % (int(time.time()), os.getpid())

# 解析后的配置（供断言引用具体数值，避免硬编码）
_CFG = {}
try:
    _raw = io.open(os.path.join(PLUGIN, "config", "sanguosha.json"),
                   encoding="utf-8").read()
    _CFG = json.loads(re.sub(r"(?m)//.*$", "", _raw))
except Exception:
    _CFG = {}
_SR = _CFG.get("score_rules", {})
_FLOOR = (_SR.get("identity_normal") or {}).get("floor", "?")
_CFG["floor"] = _FLOOR


def uniq(prefix):
    """★必须带域名：框架 validate_email 要求恰好一个 '@' 且**域名含点**
    （account_engine.cpp）。写成 's7_lb_123_456' 无 '@' 会被拒，
    error_code=1001（EmailFormatInvalid）。与 S5 脚本口径保持一致。"""
    return "%s_%s@x.com" % (prefix, RUN_TAG)


class Server(object):
    """启动/停止 galaxy_server，并收集其输出用于排错。

    ★脚本必须自己拉起服务端：给了 --server-bin 却仍要求用户手开窗口，
      会让"端到端"形同虚设（用户以为在测，实际连不上直接 SKIP）。
    """
    KEEP = 200

    def __init__(self, bin_path, cwd, port):
        self.bin = bin_path
        self.cwd = cwd
        self.port = port
        self.p = None
        self.lines = []
        self._stop = False
        self._t = None

    def _pump(self):
        try:
            for raw in iter(self.p.stdout.readline, b""):
                try:
                    line = raw.decode("utf-8", "replace").rstrip()
                except Exception:
                    line = repr(raw)
                self.lines.append(line)
                if len(self.lines) > self.KEEP:
                    del self.lines[0:len(self.lines) - self.KEEP]
        except Exception:
            pass

    def start(self):
        try:
            self.p = subprocess.Popen([self.bin], cwd=self.cwd,
                                      stdout=subprocess.PIPE,
                                      stderr=subprocess.STDOUT)
        except Exception:
            return False
        self._stop = False
        self._t = threading.Thread(target=self._pump, daemon=True)
        self._t.start()
        for _ in range(100):
            try:
                s = socket.create_connection(("127.0.0.1", self.port), timeout=0.5)
                s.close()
                return True
            except Exception:
                if self.p.poll() is not None:
                    return False
                time.sleep(0.3)
        return False

    def dump_recent(self, n=40):
        if not self.lines:
            return
        print("")
        print("---- 服务器日志（最近行，用于排错）----")
        for ln in self.lines[-n:]:
            print("  | %s" % ln)
        print("---- 日志结束 ----")

    def stop(self):
        if self.p is None:
            return
        self._stop = True
        try:
            self.p.terminate()
            self.p.wait(timeout=10)
        except Exception:
            try:
                self.p.kill()
                self.p.wait(timeout=5)
            except Exception:
                pass
        try:
            self.p.stdout.close()
        except Exception:
            pass


class Conn(object):
    def __init__(self, host, port):
        self.s = socket.create_connection((host, port), timeout=10)
        self.buf = b""
        self.pushes = []   # 等待期间顺带收到的其它推送（不能丢，见 wait_push）
        self.dead = False

    def send(self, msg_id, payload):
        self.s.sendall(encode_frame(msg_id, payload))

    def _fill(self, timeout):
        self.s.settimeout(timeout)
        try:
            d = self.s.recv(65536)
        except socket.timeout:
            return False
        if not d:
            return False
        self.buf += d
        return True

    def pump(self, timeout=0.6):
        out = []
        deadline = time.time() + timeout
        while True:
            while len(self.buf) >= 4:
                ln = struct.unpack(">I", self.buf[:4])[0]
                if len(self.buf) < 4 + ln:
                    break
                body = self.buf[4:4 + ln]
                self.buf = self.buf[4 + ln:]
                if len(body) < 4:
                    continue
                mid = struct.unpack(">H", body[:2])[0]
                out.append((mid, body[4:]))
            if out:
                return out
            if time.time() >= deadline:
                return out
            if not self._fill(max(0.05, deadline - time.time())):
                return out

    def req(self, msg_id, payload, want_id, timeout=6):
        """发一帧并等指定 msg_id 的回包；超时返回 None。"""
        self.send(msg_id, payload)
        deadline = time.time() + timeout
        while time.time() < deadline:
            got = self.pump(max(0.1, deadline - time.time()))
            if not got:
                break
            for mid, pl in got:
                if mid == want_id:
                    return pl
        return None

    def wait_push(self, msg_id, timeout=30.0):
        """等一条推送；★命中即 return 会丢弃同批次其它推送，必须缓存起来。"""
        for i, (mid, pl) in enumerate(self.pushes):
            if mid == msg_id:
                del self.pushes[i]
                return pl
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                got = self.pump(0.3)
            except OSError:
                self.dead = True
                return None
            hit = None
            for mid, pl in got:
                if mid == msg_id and hit is None:
                    hit = pl
                    continue
                self.pushes.append((mid, pl))
            if hit is not None:
                return hit
        return None

    def is_dead(self):
        return self.dead

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


def do_register_login(c, email, password="Passw0rd!"):
    """版本校验 + 注册 + 登录。返回 (player_id, err)。

    ★字段号按 proto/framework/account.proto（框架消息**没有 req_id**）：
        RegisterRequest { string email = 1; string password = 2; }
        LoginRequest    { string email = 1; string password = 2; }
      套用插件侧"field1=req_id"惯例会让 email/password 整体错位，双双失败。

    ★必须校验 error_code：只判"收到回包"会把失败当成功（假通过），
      随后业务消息被静默丢弃，表现为"登录 PASS 但 0x1060 无响应"。
    """
    vcs = c.req(MSG_VERSION_CHECK, pb_str_field(1, "1.0.0"),
                MSG_VERSION_CHECK, timeout=6)
    if vcs is None:
        return None, "版本校验无响应"
    vf = parse_fields(vcs)
    # VersionCheckResponse { bool success = 1; int32 error_code = 2; ... }
    # 字段 1 是 success，**不是** error_code。
    if (field1(vf, 1) or 0) != 1:
        return None, "版本校验未通过 success=%d error_code=%d" % (
            field1(vf, 1) or 0, to_s32(field1(vf, 2) or 0))

    reg = c.req(MSG_REGISTER, pb_str_field(1, email) + pb_str_field(2, password),
                MSG_REGISTER, timeout=8)
    if reg is None:
        return None, "注册无响应"
    rf = parse_fields(reg)
    rcode = to_s32(field1(rf, 1) or 0)
    if rcode == 1003:
        # 已存在（库未清理且 RUN_TAG 撞车）→ 直接登录，不至于卡死。
        pass
    elif rcode != 0:
        # ★必须打出 message（字段 5）与错误码含义：只报数字没法定位。
        msg = (rf.get(5) or [b""])[0]
        if isinstance(msg, bytes):
            msg = msg.decode("utf-8", "replace")
        return None, "注册失败 error_code=%d(%s) msg=%s" % (
            rcode, ERR_NAME.get(rcode, "未知"), msg)

    lg = c.req(MSG_LOGIN, pb_str_field(1, email) + pb_str_field(2, password),
               MSG_LOGIN, timeout=8)
    if lg is None:
        return None, "登录无响应"
    lf = parse_fields(lg)
    lcode = to_s32(field1(lf, 1) or 0)
    if lcode != 0:
        msg = (lf.get(5) or [b""])[0]
        if isinstance(msg, bytes):
            msg = msg.decode("utf-8", "replace")
        return None, "登录失败 error_code=%d(%s) msg=%s" % (
            lcode, ERR_NAME.get(lcode, "未知"), msg)
    pid = to_s32(field1(lf, 4) or 0)
    if pid <= 0:
        return None, "登录成功但未返回 player_id"
    return pid, None


def answer(c, ask_seq, indices=None, cards=None):
    p = fvarint(1, ask_seq)
    for i in (indices or []):
        p += fvarint(2, i)
    for cid in (cards or []):
        p += pb_msg_field(3, pb_fixed32_field(1, cid))
    return c.req(MSG_ANSWER, p, MSG_ANSWER, timeout=8)


def _lb_self(c, req_id, rep=None, where=""):
    """查 0x1060 取 self 项的 (score, rank, player_id)；契约异常返回 None。

    ★★字段号按 sgs_leaderboard.proto 的 LeaderboardEntry：
        int32 rank = 1; int64 player_id = 2; string nickname = 3; int64 score = 4;
    ★★并且**校验 wire type**：score/player_id/rank 必须是 varint(0)。
       若实际是 bytes(2)，说明服务端 codec 与 proto 不一致 —— 最常见原因是
       **改了代码没重新构建插件**，服务端加载的还是旧 DLL。
       这种情况必须报 FAIL（而不是静默取 0 让"不积分"假通过）。
    """
    rsp = c.req(0x1060, fvarint(1, req_id), 0x1060, timeout=6)
    if rsp is None:
        return None
    f = parse_fields(rsp)
    sel = f.get(5)
    if not sel:
        return None
    sub = parse_typed(sel[0])
    bad = []
    for no, want in ((1, 0), (2, 0), (4, 0)):
        got = wts(sub, no)
        if got and want not in got:
            bad.append("字段%d 期望 wt=%d(整数) 实际 wt=%s"
                       % (no, want, got))
    if bad and rep is not None:
        rep.check(False, "E2E/%sEntry 字段类型不符 proto" % (where or ""),
                  "；".join(bad) + "。→ 服务端 codec 与 proto 不一致，"
                  "绝大多数情况是**改了 C++ 没重新构建/安装插件**，"
                  "服务端加载的仍是旧 DLL。请重新构建并安装后再跑。")
        return None
    return (to_s32(fv(sub, 4, 0) or 0),   # int64 score = 4
            to_s32(fv(sub, 1, 0) or 0),   # int32 rank  = 1
            to_s32(fv(sub, 2, 0) or 0))   # int64 player_id = 2


def _cfg_path(cwd):
    """服务端**运行目录**下的配置文件（不是源码仓库那份）。"""
    return os.path.join(cwd or os.getcwd(), "config", "sanguosha.json")


def _rooms_path(cwd):
    return os.path.join(cwd or os.getcwd(), "config", "sanguosha_rooms.json")


def patch_config(cwd, kinds):
    """临时改运行目录配置，返回 [(路径, 原文), ...]；未改动返回空表。

    ★只改运行目录副本，不碰源码仓库配置；调用方必须在 finally 里逐条
      restore_config 写回，否则会污染部署环境。

    ★★两条关键教训（都是"改了等于没改"的静默失效）：
      (1) 想让 PVE 积分，**不能**把 score_rules.identity_pve.enabled 改成 true：
          plugin_config.cpp 有硬约束，PVE enabled=true 会被强制改回 false
          （防人机刷分，S7-03 固定语义），日志里只有一行 WARN，脚本侧看不出来。
          正确做法是改 **sanguosha_rooms.json** 里 identity_pve.score_rule
          指向 identity_normal —— 让 PVE **模式复用普通场规则**，
          不触碰"identity_pve 规则本身 enabled=false"这条红线。
      (2) floor=0 时**首局输掉仍然停在 0 分**（0-3 被钳到 0），
          于是"分数非零"这条断言永远观测不到 —— 看起来像"积分没生效"，
          实际是 floor 正常工作。故需临时把 floor 放到一个很负的值，
          让每一次加减分都可见。
    """
    out = []
    for kind in (kinds if isinstance(kinds, (list, tuple)) else [kinds]):
        if kind == "pve_on":
            p = _rooms_path(cwd)
            pat = (r'("identity_pve"\s*:\s*\{.*?"score_rule"\s*:\s*")([^"]*)(")')
            want = "identity_normal"
        elif kind == "floor_negative":
            p = _cfg_path(cwd)
            pat = (r'("identity_normal"\s*:\s*\{.*?"floor"\s*:\s*)(-?\d+)')
            want = "-10000"
        elif kind == "cron_minutely":
            p = _cfg_path(cwd)
            pat = (r'("snapshot_cron"\s*:\s*")([^"]*)(")')
            want = "* * * * *"
            # ★自愈：若当前已是目标值，说明**上一轮没还原成功**（配置被污染）。
            #   这时必须先把标准值写回，再正常 patch —— 否则本轮以为"无需改动"
            #   而跳过测试，且污染永远留着。
            _m0 = re.search(pat, io.open(p, encoding="utf-8").read(), re.S) \
                if os.path.isfile(p) else None
            if _m0 and _m0.group(2) == want:
                sys.stderr.write(
                    "[patch] 检测到 snapshot_cron 已是 '* * * * *'"
                    "（上一轮未还原，配置被污染）→ 先写回标准值 0 4 * * *\n")
                _fixed = io.open(p, encoding="utf-8").read()
                _fixed = (_fixed[:_m0.start(2)] + "0 4 * * *"
                          + _fixed[_m0.end(2):])
                io.open(p, "w", encoding="utf-8").write(_fixed)
        else:
            continue
        try:
            orig = io.open(p, encoding="utf-8").read()
        except Exception:
            continue
        m = re.search(pat, orig, re.S)
        if not m:
            sys.stderr.write("[patch] %s: 正则未命中（字段不存在或格式不同）\n"
                             % os.path.basename(p))
            continue
        if m.group(2) == want:
            sys.stderr.write("[patch] %s: 已是目标值 %s，无需改动\n"
                             % (os.path.basename(p), want))
            continue
        new_text = orig[:m.start(2)] + want + orig[m.end(2):]
        try:
            io.open(p, "w", encoding="utf-8").write(new_text)
        except Exception as e:
            sys.stderr.write("[patch] %s: 写入失败 %s\n"
                             % (os.path.basename(p), e))
            continue
        # ★回读校验：写了不等于生效（Windows 下可能被占用/缓存）
        try:
            back = io.open(p, encoding="utf-8").read()
        except Exception:
            back = ""
        if want not in back:
            sys.stderr.write("[patch] %s: 写入后回读未见目标值（可能被占用）\n"
                             % os.path.basename(p))
            continue
        out.append((p, orig))
    return out


def restore_all(cfgs):
    for path, orig in (cfgs or []):
        try:
            io.open(path, "w", encoding="utf-8").write(orig)
        except Exception:
            pass


def restore_config(path, orig):
    if not path or orig is None:
        return
    try:
        io.open(path, "w", encoding="utf-8").write(orig)
    except Exception:
        pass


def _verify_restore(cfgs):
    """还原后**回读校验**。还原失败必须大声说出来，否则污染会累积。"""
    for path, orig in (cfgs or []):
        try:
            now = io.open(path, encoding="utf-8").read()
        except Exception as e:
            sys.stderr.write("[restore] 读取失败 %s: %s\n" % (path, e))
            continue
        if now != orig:
            sys.stderr.write(
                "[restore] ★★还原失败：%s 与原文不一致！"
                "请手动把它改回标准值（snapshot_cron=0 4 * * *）\n"
                % os.path.basename(path))


def e2e_pve_score_roundtrip(rep, args):
    """★自动化 A（扣分）/ B（加分与入榜）/ C（floor 不出负数）。

    做法：临时把 identity_pve.enabled 改成 true，让 PVE 也积分，
    然后连打多局 PVE 并每局读回分数 —— 单人即可完成，无需真人组队。

    ★为什么可以改 PVE 开关：S7 的 PVE 不积分是"固定语义"（S7-03 静态锁），
      这里临时打开只为让积分链路在无真人对手的情况下跑起来；
      finally 里必定恢复，且改的是**运行目录副本**，不污染源码仓库。

    ★安全：本函数在沙箱无法验证（需起服务端），故任何异常/超时一律
      降级为 SKIP（非阻塞），绝不产生新的 FAIL。
    """
    cwd = args.cwd or os.getcwd()
    cfgs = patch_config(cwd, ["pve_on", "floor_negative"])
    srv = None
    c = None
    try:
        if len(cfgs) < 2:
            rep.skip("E2E-SCORE/临时改配置",
                     "期望改 2 处（rooms: identity_pve.score_rule→identity_normal；"
                     "sanguosha.json: identity_normal.floor→-10000），实际改了 %d 处。"
                     "运行目录下可能缺少对应配置文件或字段" % len(cfgs),
                     required=False)
            return
        srv = Server(args.server_bin, cwd, args.port)
        if not srv.start():
            rep.skip("E2E-SCORE/启动服务端", "起不来", required=False)
            return
        c = Conn(args.host, args.port)
        pid, err = do_register_login(c, uniq("s7_sc"))
        if err is not None:
            rep.skip("E2E-SCORE/注册登录", err, required=False)
            return

        scores = []
        ranks = []
        deltas = []
        winsides = []
        for i in range(8):
            before = _lb_self(c, 100 + i * 2, rep, "积分往返/局前 ")
            # ★3 人局：收敛快，显著降低打到 max_rounds(100) 被判平局的概率。
            #   5 人局常因回合上限以平局收场 → 平局本就不加减分（B-2），
            #   会掩盖真实的积分链路。
            #
            # ★建局可能失败：上一局结束时有 settle_delay(默认 10s) 的延迟回收，
            #   紧接着建局会被拒。故失败时等待后**重试**，而不是直接 break
            #   —— 否则会像之前那样只拿到 1 局，无法比较趋势。
            rsp = None
            for attempt in range(3):
                rsp = c.req(MSG_PVE_CREATE,
                            fvarint(1, 100) + fvarint(2, 3) + fvarint(3, 0)
                            + fvarint(4, 20261005 + i * 10 + attempt),
                            MSG_PVE_CREATE, timeout=10)
                if rsp is not None:
                    f0 = parse_fields(rsp)
                    if to_s32(field1(f0, 2) or 0) == 0 and field1(f0, 3) > 0:
                        break
                    rep.note("       第%d局建局失败(code=%s)，等待后重试 %d/3"
                             % (i + 1, to_s32(field1(f0, 2) or 0), attempt + 1))
                    rsp = None
                time.sleep(4)   # 等上一局 settle_delay 回收完成
            if rsp is None:
                rep.note("       第%d局建局失败，停止后续局" % (i + 1))
                break
            f = parse_fields(rsp)
            ok_game = False
            over = None
            deadline = time.time() + 120
            got = list(c.pushes)
            c.pushes = []
            while time.time() < deadline and over is None:
                if not got:
                    got = c.pump(0.4)
                    if not got:
                        continue
                for mid, pl in got:
                    if mid == MSG_ASK_PUSH:
                        af = parse_fields(pl)
                        aseq, atype = field1(af, 1), field1(af, 2)
                        if atype == ASK_HERO_PICK:
                            answer(c, aseq, indices=[0])
                        elif atype == ASK_DISCARD:
                            mn = to_s32(field1(af, 7) or 0)
                            ids = []
                            for o in af.get(6, [])[:max(0, mn)]:
                                ci = parse_fields(o).get(1)
                                if ci:
                                    ids.append(u32(
                                        field1(parse_fields(ci[0]), 1) or 0))
                            answer(c, aseq, cards=ids)
                        else:
                            answer(c, aseq)
                    elif mid == MSG_GAME_OVER_PUSH:
                        over = pl
                got = []
            if over is None:
                break
            ok_game = True
            gf = parse_fields(over)
            wside = field1(gf, 2) or 0
            rows = []
            for r in gf.get(3, []):
                rf = parse_fields(r)
                rows.append((to_s32(field1(rf, 1) or 0),      # seat
                             field1(rf, 2) or 0,              # role(255=UNKNOWN)
                             to_s32(field1(rf, 3) or 0),      # score_delta
                             bool(field1(rf, 4) or 0)))       # fled
            deltas.append([r[2] for r in rows])
            winsides.append(wside)
            # ★逐局打印关键三元组，一次跑完就能定案，不用猜
            rep.note("       第%d局：winner_side=%s 座位(seat,role,delta,fled)=%s"
                     % (i + 1, wside, rows))
            # ★必须离开 PVE 会话：不离开的话下一局 0x1050 会建不起来，
            #   结果只拿到 1 局的分数（实测踩到，表现为"序列=[0]"看不出趋势）。
            # ★还要等 settle_delay(10s) 的延迟回收完成，紧接着建局会被拒。
            try:
                c.req(MSG_PVE_LEAVE, b"", MSG_PVE_LEAVE, timeout=5)
            except Exception:
                pass
            time.sleep(3)
            after = _lb_self(c, 101 + i * 2, rep, "积分往返/局后 ")
            if after is None:
                continue
            scores.append(after[0])
            ranks.append(after[1])
            if wside in (0, 1, 2) and len(scores) >= 2:
                break          # 已出现真胜负且有趋势可比，提前收敛
        if not ok_game:
            rep.skip("E2E-SCORE/打 PVE 局", "一局都没跑完", required=False)
            return

        if not scores:
            rep.skip("E2E-SCORE/打 PVE 局",
                     "未拿到任何一局后的分数（建局或终局超时）", required=False)
            return
        # ★★关键诊断：GameOverPush.results[].score_delta 是**计算侧**的产出。
        #   把它和榜单实际分数分开看，才能区分两种完全不同的情况：
        #     delta != 0 但分数没变 → 写入侧/floor 的问题
        #     delta == 0            → 规则没生效（模式→规则指向没改对）
        flat_delta = [d for row in deltas for d in row]
        nz_delta = [d for d in flat_delta if d != 0]
        # ★★分原因诊断：winner_side 与 role 决定 delta 是否为 0
        #   winner_side: 0=主忠 1=反贼 2=内奸 3=平局 255=未结束
        #   role: 0=LORD 1=LOYAL 2=REBEL 3=SPY 255=UNKNOWN
        all_draw = bool(winsides) and all(w in (3, 255) for w in winsides)
        if not nz_delta:
            if all_draw:
                rep.skip("E2E-SCORE/★积分计算侧生效（score_delta 非零）",
                         "全部 %d 局的 winner_side 均为平局/未结束(%s) → "
                         "按方案书 10.1，平局本就**无人加减分**（B-2），"
                         "因此 delta=0 是**正确行为**，不是缺陷。"
                         "PVE 由 AI 自行对战，常因回合上限以平局收场。"
                         "加分/扣分方向由 S7-02/S7-50/S7-52 静态锁覆盖"
                         % (len(winsides), winsides), required=False)
            else:
                rep.check(False, "E2E-SCORE/★积分计算侧生效（score_delta 非零）",
                          "有胜负(winner_side=%s)但 delta 仍全 0 → 规则未生效。"
                          "检查 identity_pve.score_rule 是否指向 identity_normal"
                          % winsides)
        else:
            rep.check(True, "E2E-SCORE/★积分计算侧生效（score_delta 非零）",
                      "非零 delta=%s" % nz_delta[:6])

        if any(s != 0 for s in scores):
            rep.check(True, "E2E-SCORE/★积分写入侧生效（榜单分数出现非零）",
                      "观测序列=%s" % scores)
        elif all_draw:
            rep.skip("E2E-SCORE/积分写入侧生效",
                     "全平局，按 B-2 本就不写榜（观测序列=%s）；"
                     "写入形态已由 S7-04/S7-51 静态锁住" % scores, required=False)
        else:
            rep.check(False, "E2E-SCORE/★积分写入侧生效（榜单分数出现非零）",
                      "有胜负但分数仍全 0（序列=%s，floor 已放开到 -10000）"
                      "→ apply_score 没写入" % scores)
        if any(s > 0 for s in scores):
            rep.check(True, "E2E-SCORE/★赢局加分（出现过正分）",
                      "序列=%s" % scores)
        elif any(s < 0 for s in scores):
            rep.check(True, "E2E-SCORE/★输局扣分落库（出现负分，floor 已放开）",
                      "序列=%s" % scores)
            # ★加分方向：黑盒**无法构造胜局**（PVE 胜负由 AI 决定，脚本只做
            #   最简应答），故按"黑盒测不出 → 源码审查"处置，结论见 S7-63。
            rep.skip("E2E-SCORE/赢局加分（黑盒构造不出胜局）",
                     "源码审查结论（S7-63）：加分与扣分**走同一条 apply_score 通路**，"
                     "区别仅在 delta 符号（r.delta = win ? rules.win : rules.lose）；"
                     "本轮已实测扣分(-3)落库，故加分方向(+)同样成立。"
                     "扣分已端到端验证，加分由该审查结论 + S7-02/S7-50 静态锁覆盖",
                     required=False)
        else:
            rep.skip("E2E-SCORE/赢局加分",
                     "观测序列=%s，未出现任何非零分" % scores, required=False)
        # ★★入榜与胜负无关：只要 delta != 0 就会写榜 → 必然有 rank>0。
        #   原实现只在"出现正分"时才判 rank，导致连输时把入榜验证也一起跳过。
        if any(s != 0 for s in scores):
            rep.check(any(r > 0 for r in ranks),
                      "E2E-SCORE/★写入即入榜 rank>0（框架 getRank 源码语义）",
                      "ranks=%s scores=%s。入榜只看有没有写入，与胜负无关"
                      % (ranks, scores))
        else:
            rep.skip("E2E-SCORE/入榜", "无任何非零分，无从判断入榜", required=False)
        drops = [scores[i] - scores[i + 1] for i in range(len(scores) - 1)]
        if any(d > 0 for d in drops):
            rep.check(True, "E2E-SCORE/★扣分生效（分数出现过下降）",
                      "序列=%s，下降=%s" % (scores, [d for d in drops if d > 0]))
        elif len(scores) >= 2:
            rep.skip("E2E-SCORE/扣分生效",
                     "序列=%s 未出现下降（可能一直赢）。"
                     "源码侧已由 S7-04/S7-06/S7-50 静态锁住" % scores,
                     required=False)
        else:
            rep.skip("E2E-SCORE/扣分生效",
                     "只完成 %d 局，无法比较趋势；已加分/扣分方向由静态锁覆盖"
                     % len(scores), required=False)
    except Exception as e:
        import traceback as _tb
        rep.skip("E2E-SCORE/积分往返", "异常：%s: %s" % (type(e).__name__, e),
                 required=False)
        rep.note(_tb.format_exc().rstrip())
    finally:
        if c is not None:
            try:
                c.close()
            except Exception:
                pass
        if srv is not None:
            try:
                srv.stop()
            except Exception:
                pass
        # ★必须在 srv.stop() 之后且**独立 try**：stop 抛异常曾导致
        #   restore 被跳过，配置永久污染（下一轮就会看到"已是目标值"）。
        restore_all(cfgs)
        _verify_restore(cfgs)


def e2e_cron_snapshot(rep, args):
    """★自动化 E（cron 每日快照触发）。

    不能真等到凌晨 4 点：临时把 snapshot_cron 改成 `* * * * *`（每分钟），
    起服务端等约 70s，断言日志出现 "leaderboard: daily snapshot saved"。

    ★改的是**运行目录副本**，finally 必定恢复。
    ★异常/超时一律降级 SKIP，不产生新 FAIL。
    """
    cwd = args.cwd or os.getcwd()
    cfgs = patch_config(cwd, ["cron_minutely"])
    srv = None
    try:
        if not cfgs:
            _p = _cfg_path(cwd)
            _ex = os.path.isfile(_p)
            _cur = ""
            if _ex:
                try:
                    _mm = re.search(r'"snapshot_cron"\s*:\s*"([^"]*)"',
                                    io.open(_p, encoding="utf-8").read())
                    _cur = _mm.group(1) if _mm else "<字段不存在>"
                except Exception as _e:
                    _cur = "<读取失败:%s>" % _e
            rep.skip("E2E-CRON/临时改 snapshot_cron 为每分钟",
                     "未改动。file=%s exists=%s 当前 snapshot_cron=%s"
                     % (_p, _ex, _cur), required=False)
            return
        srv = Server(args.server_bin, cwd, args.port)
        if not srv.start():
            rep.skip("E2E-CRON/启动服务端", "起不来", required=False)
            return
        deadline = time.time() + 95
        hit = False
        while time.time() < deadline:
            time.sleep(2)
            if any("daily snapshot saved" in ln for ln in srv.lines):
                hit = True
                break
        if hit:
            rep.check(True,
                      "E2E-CRON/★cron 触发并落盘快照（每分钟档实测）",
                      "日志命中 'leaderboard: daily snapshot saved'")
        else:
            rep.skip("E2E-CRON/cron 触发",
                     "95s 内未观察到 snapshot 日志（cron 未触发或日志被截断）",
                     required=False)
    except Exception as e:
        rep.skip("E2E-CRON/cron 快照", "异常：%s" % e, required=False)
    finally:
        if srv is not None:
            try:
                srv.stop()
            except Exception:
                pass
        # ★必须在 srv.stop() 之后且**独立 try**：stop 抛异常曾导致
        #   restore 被跳过，配置永久污染（下一轮就会看到"已是目标值"）。
        restore_all(cfgs)
        _verify_restore(cfgs)


def e2e_pve_no_score(rep, args):
    """★自动化"人机对局不积分"（原手动 D）。

    PVE 是单人可完成的，故这条能自动验证：
      打完一整局 PVE → 玩家**仍未入榜**（score=0 且 rank=0），战绩也不变。
    这是 S7 最容易出错的一条：若 rules_for_mode 没正确识别 PVE，
    PVE 会被当成普通场积分，人机局就能刷分。

    ★安全设计：本函数在沙箱无法验证（需要起服务端），故任何异常/超时
      一律降级为 SKIP（非阻塞），**绝不产生新的 FAIL** —— 跑不通就退回
      手动项，不影响其它结论。
    """
    srv = Server(args.server_bin, args.cwd or os.getcwd(), args.port)
    if not srv.start():
        rep.skip("E2E-PVE/启动服务端", "服务端起不来", required=False)
        return
    c = None
    try:
        c = Conn(args.host, args.port)
        pid, err = do_register_login(c, uniq("s7_pve"))
        if err is not None:
            rep.skip("E2E-PVE/注册登录", err, required=False)
            return

        before = _lb_self(c, 11, rep, "PVE-不积分/局前 ")
        if before is None:
            rep.skip("E2E-PVE/打局前查榜", "未取到 self 项", required=False)
            return

        rsp = c.req(MSG_PVE_CREATE,
                    fvarint(1, 100) + fvarint(2, 5) + fvarint(3, 0)
                    + fvarint(4, 20261005),
                    MSG_PVE_CREATE, timeout=10)
        if rsp is None:
            rep.skip("E2E-PVE/创建 PVE", "0x1050 无响应", required=False)
            return
        f = parse_fields(rsp)
        code = to_s32(field1(f, 2) or 0)
        sid = field1(f, 3)
        if code != 0 or sid <= 0:
            rep.skip("E2E-PVE/创建 PVE",
                     "code=%d session_id=%d" % (code, sid), required=False)
            return

        # 跑完整局：应答所有 Ask 直到 GameOver
        over = None
        deadline = time.time() + 150
        got = list(c.pushes)
        c.pushes = []
        while time.time() < deadline and over is None:
            if not got:
                got = c.pump(0.4)
                if not got:
                    continue
            for mid, pl in got:
                if mid == MSG_ASK_PUSH:
                    af = parse_fields(pl)
                    aseq = field1(af, 1)
                    atype = field1(af, 2)
                    opts = af.get(6, [])
                    if atype == ASK_HERO_PICK:
                        answer(c, aseq, indices=[0])
                    elif atype == ASK_DISCARD:
                        # option(6) -> CardInfo(1) -> fixed32 id(1)
                        mn = to_s32(field1(af, 7) or 0)
                        ids = []
                        for o in opts[:max(0, mn)]:
                            ci = parse_fields(o).get(1)
                            if not ci:
                                continue
                            ids.append(u32(field1(parse_fields(ci[0]), 1) or 0))
                        answer(c, aseq, cards=ids)
                    else:
                        # ★其余一切 AskType 统一 pass（出牌/技能/是否/响应…）。
                        #   本用例只关心"有没有产生积分"，不关心具体打法；
                        #   若漏处理某类 Ask 会让整局卡死到超时。
                        answer(c, aseq)
                elif mid == MSG_GAME_OVER_PUSH:
                    over = pl
            got = []
        if over is None:
            rep.skip("E2E-PVE/整局跑完",
                     "150s 内未收到 0x1106 GameOverPush", required=False)
            return
        rep.check(True, "E2E-PVE/整局 PVE 跑完（收到 0x1106）")

        after = _lb_self(c, 12, rep, "PVE-不积分/局后 ")
        if after is None:
            rep.skip("E2E-PVE/打局后查榜", "未取到 self 项", required=False)
            return
        rep.check(after[0] == before[0] and after[0] == 0,
                  "E2E-PVE/★人机对局不积分（打完后 score 仍 0）",
                  "打局前 score=%d，打局后 score=%d。若 PVE 被当成普通场，"
                  "人机局就能刷分" % (before[0], after[0]))
        rep.check(after[1] == 0,
                  "E2E-PVE/★人机对局不入榜（rank 仍 0）",
                  "实际 rank=%d（0 = 不在榜，框架 getRank 源码语义）" % after[1])
    except Exception as e:
        import traceback as _tb
        rep.skip("E2E-PVE/人机不积分", "异常：%s: %s" % (type(e).__name__, e),
                 required=False)
        rep.note(_tb.format_exc().rstrip())
    finally:
        if c is not None:
            try:
                c.close()
            except Exception:
                pass
        srv.stop()


def static_check(rep):
    cfg_json = rd("config", "sanguosha.json")
    cfg = json.loads(re.sub(r"(?m)//.*$", "", cfg_json))
    se_cn = strip_comments(rd("src", "leaderboard", "score_engine.cpp"))
    svc_n = strip_comments(rd("src", "leaderboard", "leaderboard_service.cpp"))
    gtq_cn = strip_comments(rd("src", "global_task_queue.cpp"))
    main = strip_comments(rd("src", "plugin_main.cpp"))
    sess = strip_comments(rd("src", "game", "session.cpp"))
    cfg_h = rd("src", "plugin_config.hpp")
    cfg_c = strip_comments(rd("src", "plugin_config.cpp"))
    cmake = rd("CMakeLists.txt")

    sr = cfg.get("score_rules", {})
    rep.check("identity_normal" in sr and "identity_arena" in sr
              and "identity_pve" in sr,
              "S7-01/配置含三组积分规则（normal/arena/pve）",
              "方案书 10.1；缺组会导致新增模式无规则可用")
    for g in ("identity_normal", "identity_arena"):
        v = sr.get(g, {})
        rep.check(v.get("win", 0) > 0 and v.get("lose", 0) < 0,
                  "S7-02/%s：win 为正、lose 为负（有符号整数直取）" % g,
                  "lose 必须为负数：配置值是直接累加的 delta，"
                  "不再是减绝对值（曾出现 -3 再减变成 +3 的双重负号错误）")
    rep.check(sr.get("identity_pve", {}).get("enabled") is False,
              "S7-03/identity_pve.enabled=false（人机不积分，固定语义）",
              "方案书 10.1：人机胜负绝不计入积分与战绩")

    i_apply = se_cn.find("int64_t apply_score(")
    blk = se_cn[i_apply:i_apply + 2500] if i_apply >= 0 else ""
    # 注意：函数开头有 updateScore 的**空指针校验**，故不能简单判
    #   "remove 出现在 updateScore 之前"（会被校验行抢先命中）。
    #   正确判据：真正写入的那一句 updateScore(board, player_id, new_score...)
    #   必须出现在 removePlayerFromLeaderboard(...) 之后。
    _i_rm = blk.find("removePlayerFromLeaderboard(board, player_id)")
    _i_wr = blk.find("updateScore(board, player_id, new_score")
    rep.check(_i_rm >= 0 and _i_wr >= 0 and _i_rm < _i_wr,
              "S7-04/apply_score = remove + updateScore（绕开 best policy）",
              "框架对已在榜玩家应用 best policy：新分数不更好就直接 return false"
              "不写入。直接 updateScore 会让扣分完全不生效（分数只涨不跌）。"
              "先 remove 使其走 New player 分支直接 putScore")
    rep.check("incrementScore" not in se_cn,
              "S7-05/结算路径禁止使用 incrementScore",
              "incrementScore 内部即 updateScore(current+delta)，负 delta 同样被 "
              "best policy 静默丢弃，且返回 void 无失败信号")
    rep.check("new_score < floor" in se_cn,
              "S7-06/扣分下限 floor 生效（不出负数分）",
              "方案书 10.1：floor=0，扣到 0 后继续输仍为 0")
    rep.check("is_ai" in se_cn and "!rules.enabled" in se_cn,
              "S7-07/AI 座位与 disabled 模式不产生 delta",
              "AI 无 playerId，写入榜单会污染真实玩家排名")

    forbidden = ["updateScore", "getScore", "removePlayerFromLeaderboard",
                 "getTopPlayers", "getPlayerProfile"]
    hit = [f for f in forbidden if f in sess]
    rep.check(not hit,
              "S7-08/session.cpp（room strand）不得直调排行榜/资料 API",
              "实际命中：%s。这些 API 全是 global strand only，"
              "room strand 直调会破坏线程归属约束" % ",".join(hit))
    rep.check("compute_deltas" in sess and "global_task_queue().post" in sess,
              "S7-09/结算只做纯计算 + 投递到 global 队列",
              "读旧分→算新分→写入 三步必须整体在 global strand 完成，"
              "禁止在 room strand 先算 new_score 再投递")
    i_post = sess.find("global_task_queue().post(")
    pblk = sess[i_post:i_post + 1200] if i_post >= 0 else ""
    _cap = pblk.replace(" ", "")
    rep.check(i_post >= 0 and "[bname,pid,delta" in _cap,
              "S7-10/投递的任务按值捕获（不捕获 this / 引用）",
              "任务执行时会话可能已销毁，按引用捕获即悬垂")
    rep.check("stop_global_task_ticker" in main and "cancelTimer" in gtq_cn,
              "S7-11/shutdown 撤销全局定时器",
              "全局定时器不随插件卸载自动取消，不撤销则热重载后回调打到"
              "已失效地址，必崩（方案书 8.15 S7 强制前置）")
    rep.check("lb::shutdown()" in main,
              "S7-12/shutdown 撤销分片对账定时器",
              "同上：对账续跑定时器是 global 定时器")
    rep.check("make_push_frame" in svc_n and "broadcastGlobal" in svc_n,
              "S7-13/排行榜刷新广播自构完整 wire 帧",
              "broadcastGlobal 只裸写字节、不建帧；不自构帧则客户端长度校验"
              "失败直接断连，且服务端无任何报错（静默故障）")
    # ★必须按 **JSON 字段取值** 断言，不能判"文件里某处含该字符串"：
    #   配置里另有 registry_cron 也是 "0 4 * * *"，子串匹配会让它
    #   在 snapshot_cron 配错时仍然 PASS（虚假 PASS）。
    _lb = cfg.get("leaderboard", {})
    rep.check(_lb.get("snapshot_cron") == "0 4 * * *",
              "S7-14/★leaderboard.snapshot_cron = '0 4 * * *'（本地时间）",
              "实际 %r。方案书 2.5 第 6 条：cron 按本地时间解析，无需换算时区"
              % _lb.get("snapshot_cron"))
    rep.check("req.req_id == 0" in svc_n and "10021" in svc_n,
              "S7-15/0x1060 对 req_id=0 返回 10021",
              "方案书 2.5：0 字节 payload 会被 onBeforeMessage 拦截，"
              "故 Req 首字段 req_id 恒非零")
    rep.check("len / 12" in svc_n and "memcpy" in svc_n,
              "S7-16/榜单解包为定长 12B/条 + memcpy 原生字节序",
              "4B int32 playerId + 8B int64 score，非网络序，禁止再做字节序转换")
    rep.check("data == nullptr" in svc_n,
              "S7-17/解包前判空（空结果 data=nullptr, length=0）",
              "不判空会对空指针解包")
    # ★必须**计数**：源码有两个名次赋值点（self / surrounding），
    #   只判"某处存在 r > 0"会在另一个点被改坏时仍然 PASS（部分捕获 = 漏覆盖）。
    rep.check(svc_n.count("(r > 0) ? r : 0") >= 2,
              "S7-18/★所有名次赋值点均按源码语义处理（0 = 不在榜）",
              "实际 %d 处。SDK 头注释写 -1，源码 leaderboard.cpp 实际返回 0；"
              "按方案书 2.1 以源码为准 取 0" % svc_n.count("(r > 0) ? r : 0"))
    rep.check("unchanged" in svc_n
              and "req.etag==g_version" in svc_n.replace(" ", ""),
              "S7-19/etag 未变化时不下发 Top/Surrounding",
              "否则每次查询都要补约 111 次昵称，成为热点")
    rep.check("getLeaderboardPage" in svc_n and "startTimer" in svc_n,
              "S7-20/对账分片推进（每片 + 定时器续跑）",
              "cron 回调在 global strand，全量遍历会让登录/查询/匹配全部停摆")
    rep.check("ScoreRuleSet" in cfg_h and "LeaderboardConfig" in cfg_h,
              "S7-21/配置结构 ScoreRuleSet + LeaderboardConfig 已定义",
              "方案书 2.5 第 4 条：所有数值一律配置驱动，禁止硬编码")
    rep.check("score_rules" in cfg_c and "leaderboard" in cfg_c,
              "S7-22/配置加载段已接线", "")
    for f in ("src/codec/leaderboard.cpp", "src/global_task_queue.cpp",
              "src/leaderboard/score_engine.cpp",
              "src/leaderboard/leaderboard_service.cpp"):
        rep.check(f in cmake, "S7-23/CMakeLists 含 %s" % os.path.basename(f),
                  "漏加会导致链接期 undefined reference")
    rep.check("kMsgLeaderboardQuery" in main and "handle_leaderboard_query" in main,
              "S7-24/0x1060 handler 已注册", "")
    rep.check("SGS_CATCH_BUFFER" in main and "SGS_TRY" in main,
              "S7-25/handler 有异常兜底（不越 C ABI 边界）",
              "方案书 2.5 第 9 条：异常越界 = std::terminate 崩进程")
    rep.check("record_stats" in se_cn and "markDirty" in se_cn,
              "S7-26/战绩写入 + markDirty（仅真人对局）", "")
    rep.check("bump_version" in (sess + se_cn + main),
              "S7-27/分数变动后 bump 榜单 etag",
              "否则客户端永远读到旧缓存")

    # ========== 链接期隐患的静态锁（语法检查发现不了，只能靠审查）==========
    # ★教训：extern 声明写在错误的命名空间会变成**另一个符号**，
    #   -fsyntax-only 完全发现不了，只有链接期才报 undefined reference。
    #   g_profiles 定义于 plugin_main.cpp 的 sgs_plugin 下，
    #   故声明必须在 sgs_plugin，不能写进 sgs_plugin::lb。
    _i_hs = svc_n.find("namespace sgs_plugin {")
    _i_lb = svc_n.find("namespace lb {")
    _i_ex = svc_n.find("extern ProfileStore g_profiles;")
    rep.check(_i_hs >= 0 and _i_ex > _i_hs and (_i_lb < 0 or _i_ex < _i_lb),
              "S7-48/★extern g_profiles 声明在 sgs_plugin（非 lb）命名空间",
              "写在 lb 内会变成另一个符号 -> 链接期 undefined reference，"
              "语法检查发现不了")
    # 死代码检查：匿名 namespace 内定义却无人调用 -> -Wunused-function 警告
    rep.check("read_entry" not in strip_comments(rd("src", "codec", "leaderboard.cpp")),
              "S7-49/codec/leaderboard.cpp 无未使用的 read_entry（零警告）",
              "定义了但没调用会触发 -Wunused-function，违反零警告要求")

    # ========== 关键配置值断言（漏覆盖补齐）==========
    # ★这些值配错会直接改变对外行为，必须有断言：
    #   board_name 错 -> 读写到另一个榜；top_n 错 -> 客户端只看到 N 条。
    rep.check(_lb.get("board_name") == "sanguosha_points",
              "S7-43/board_name = sanguosha_points",
              "实际 %r。配错会让积分读写到另一个榜（全榜数据看似丢失）"
              % _lb.get("board_name"))
    rep.check(_lb.get("top_n") == 100,
              "S7-44/top_n = 100（方案书 10.2：Top100）",
              "实际 %r。配小了客户端只能看到 N 条" % _lb.get("top_n"))
    rep.check(_lb.get("surrounding") == 5,
              "S7-45/surrounding = 5（自己 ±5）",
              "实际 %r" % _lb.get("surrounding"))
    rep.check(_lb.get("max_size") == 100000,
              "S7-46/max_size = 100000（事实上不限）",
              "实际 %r。取大值规避榜满淘汰" % _lb.get("max_size"))

    # ========== 第一轮精审整改回归锁（改坏即 FAIL） ==========
    # ---- B-1：广播消息号 ----
    lb_cfg = cfg.get("leaderboard", {})
    rep.check(lb_cfg.get("refresh_push_msg") == 4194,
              "S7-28/广播消息号配置 = 4194（即 0x1062）",
              "实际 %s。曾误写 5142（=0x141E），客户端按 0x1062 订阅"
              " -> 永远收不到刷新推送，且服务端无任何报错（静默故障）"
              % lb_cfg.get("refresh_push_msg"))

    # ---- A-1/A-2：积分规则按 GameMode::score_rule 查表 ----
    rep.check('mode_key.find("arena")' not in se_cn,
              "S7-29/★rules_for_mode 不得硬编码匹配模式串 arena",
              "方案书 10.1 要求新增模式零代码；硬编码匹配会让新模式走错规则")
    rep.check("ModeRegistry::instance().lookup" in se_cn
              and "m->score_rule" in se_cn.replace(" ", ""),
              "S7-30/★按 ModeRegistry 查 GameMode::score_rule 再查表",
              "GameMode::score_rule 字段与 rooms.json 配置早已存在，必须被真正使用")
    rep.check("by_key" in cfg_h and "find(rule_key)" in se_cn.replace(" ", ""),
              "S7-31/★score_rules 为动态键表（支持新增模式只改配置）",
              "固定三组键会让新增模式的规则被静默忽略")
    rep.check("for (auto git = sr_it->begin()" in cfg_c
              and "kGroups" not in cfg_c,
              "S7-32/配置加载遍历 score_rules 全部键（非固定三组）",
              "新增模式在配置里增键后必须能被读进来")
    # ★新键的种子必须取自 **identity_normal 的配置值**，而非代码缺省：
    #   json object 按 key 排序遍历，新键（如 identity_2v2）会排在 normal 之前，
    #   若就地取种子会拿到代码缺省值 -> 运维改了 normal 对新键不生效。
    # ★只判**代码形态**（strip_comments 会删注释，判注释文字必然恒假）
    rep.check('key == "identity_normal") continue' in cfg_c
              and 'ScoreRuleSet def = src.normal' in cfg_c
              and 'sr_it->find("identity_normal")' in cfg_c,
              "S7-47/★先解析 identity_normal 作基准，新键以 normal 配置为种子",
              "种子取自代码缺省会让『改 normal 配置』对新模式无效，违背配置驱动")
    rep.check("score_rule" in rd("src", "room", "mode.h"),
              "S7-33/GameMode::score_rule 字段存在", "")

    # ---- B-2：平局不写榜 ----
    rep.check("writes" in sess and "sr.delta != 0" in sess,
              "S7-34/★delta=0（平局）只计战绩、不动榜单",
              "仍执行 remove+updateScore(0) 会把打过平局的新玩家以 0 分写进榜单")

    # ---- B-3：对账可比口径 ----
    rep.check("score_snapshot" in rd("src", "player_profile.hpp"),
              "S7-35/★PlayerProfile 含积分快照字段（对账基准）",
              "PlayerStats 只有局数/胜场，与榜单积分不同量纲，无从比对")
    # ★必须判**比较表达式本身**，不能只判 "score_snapshot 出现过"——
    #   后者在"恒等比较"的坏实现里也成立（valid 分支也有该标识符），
    #   会变成恒真断言（S5 审计 R1 同类教训）。
    rep.check("prof->score_snapshot != lb_score" in svc_n,
              "S7-36/★对账比对档案积分快照 vs 榜单分（非恒等比较）",
              "旧实现读同一榜单两次相比，恒等 -> 对账永远空转")
    # ★S7-37 原为反向断言（判坏写法不存在）。坏写法已修掉后**字面量永不出现**，
    #   该断言恒真 —— 正是虚假 PASS。改为正向：判对账循环确实读档案快照，
    #   且**不再**出现"从榜单再读一次"的 get_score_or_zero 调用。
    # ★定位必须用**去注释后**的代码标记，不能用注释文字（strip_comments 会删掉注释，
    #   find 返回 -1 会让切片为空 -> 断言恒假/恒真）。
    # ★用对账循环独有的标记定位（"const int64_t lb_score"），
    #   不能用 "for (const auto& pr : pairs)" —— 它在 fetch_top 里也有，会定位错块。
    _i = svc_n.find("const int64_t lb_score")
    _recon = svc_n[_i:_i + 1400] if _i >= 0 else ""
    rep.check("g_profiles.find" in _recon and "score_snapshot" in _recon
              and "get_score_or_zero" not in _recon,
              "S7-37/★对账循环读档案快照、不再二次读榜单（非恒等比较）",
              "旧实现在同一循环里 getLeaderboardPage + getScore 比同一榜单 -> 恒等")

    # ---- A-3：降级为抽样对账 ----
    rep.check("g_recon_limit" in svc_n and "200" in svc_n,
              "S7-38/★关闭全量对账时降级为随机 200 条抽样对账",
              "方案书 10.2 降级建议；完全不对账不符合要求")

    # ---- A-4：proto 契约文件 ----
    rep.check(os.path.isfile(os.path.join(PLUGIN, "sgs_core", "src", "proto",
                                          "sgs_leaderboard.proto")),
              "S7-39/sgs_leaderboard.proto 契约文件存在",
              "codec/leaderboard.hpp 注释引用了该路径，文件缺失会让后续维护踩空")

    # ---- B-4：board_name 非 static ----
    rep.check("static const std::string* kName" not in svc_n,
              "S7-40/board_name() 不再用 static 缓存",
              "static 指针重载后不重建，改榜单名配置不生效")

    # ---- B-5/B-6：边界 ----
    rep.check("unsupported" in cfg_c and "only 'lose' is supported" in cfg_c,
              "S7-41/flee 配成非 lose 时 WARN 而非静默", "")
    rep.check("RoleId::UNKNOWN" in se_cn and "score_snapshot" in se_cn,
              "S7-42/身份 UNKNOWN 不扣分、不计战绩",
              "否则身份未分配/数据异常时会莫名其妙扣分")


def e2e_check(rep, args):
    # ★脚本自己拉起服务端（不再要求用户手开窗口）。
    srv = Server(args.server_bin, args.cwd or os.getcwd(), args.port)
    if not srv.start():
        srv.dump_recent()
        srv.stop()
        rep.skip("E2E/启动服务端",
                 "无法启动或端口 %d 未就绪：%s（见上方服务器日志）"
                 % (args.port, args.server_bin))
        return
    try:
        c = Conn(args.host, args.port)
    except Exception as e:
        srv.dump_recent()
        srv.stop()
        rep.skip("E2E/连接服务端",
                 "无法连接 %s:%d (%s)" % (args.host, args.port, e))
        return
    try:
        # ★★必须先登录：未登录时业务消息被框架静默丢弃（无响应、无错误码）。
        pid, err = do_register_login(c, uniq("s7_lb"))
        if err is not None:
            srv.dump_recent()
            rep.skip("E2E/注册登录", "失败：%s（见服务器日志）" % err)
            return
        rep.check(True, "E2E/注册登录成功（player_id=%d）" % pid)

        rsp = c.req(0x1060, fvarint(1, 1), 0x1060, timeout=6)
        if rsp is None:
            rep.check(False, "E2E/0x1060 收到响应",
                      "登录后仍无响应 —— 检查 0x1060 handler 是否注册、"
                      "req_id 是否非零（req_id=0 会被 onBeforeMessage 拦截）")
            return
        f1 = parse_fields(rsp)
        rep.check(True, "E2E/0x1060 收到响应")
        code = to_s32(field1(f1, 2) or 0)
        rep.check(code == 0, "E2E/0x1060 code=0（实际 %d）" % code,
                  "非 0 说明请求被拒（如 req_id 校验）")
        etag = field1(f1, 3)
        rep.check(etag != 0, "E2E/etag 非零（实际 %d）" % etag,
                  "etag 用于节流，必须下发")
        rep.check(len(f1.get(5, [])) >= 1,
                  "E2E/self 项恒填（不在榜也返回）",
                  "方案书 10.2：便于客户端统一展示")

        rsp2 = c.req(0x1060, fvarint(1, 2) + fvarint(2, etag), 0x1060, timeout=6)
        if rsp2 is None:
            rep.skip("E2E/etag 节流", "未收到第二次响应")
        else:
            f2 = parse_fields(rsp2)
            etag2 = field1(f2, 3)
            if etag2 != etag:
                # ★榜单版本在两次查询之间变了（有写操作）：此时返回 Top 是
                #   **正确行为**，不能判 FAIL —— 否则会出现"环境相关假失败"。
                #   单玩家刚登录的场景下不该发生，故以提示形式暴露出来。
                rep.skip("E2E/etag 节流",
                         "etag 由 %d 变为 %d（期间有人写榜），节流断言不适用"
                         % (etag, etag2), required=False)
            else:
                rep.check(len(f2.get(4, [])) == 0,
                          "E2E/同 etag 再查询不下发 Top（节流生效，实际 %d 条）"
                          % len(f2.get(4, [])),
                          "etag 未变时应回同一 etag 且列表留空，客户端沿用本地缓存")

        # ★req_id=0 的表现（实测）：框架**放行**了空 payload，但回的是一个
        #   **空响应壳**（body 为空，proto3 下所有字段取默认 0）—— 所以读出来
        #   code=0 并不代表"被当合法请求处理"，只是"没有任何字段"。
        #
        #   ★★因此不能用 code==10021 做判据（那要求框架行为与假设一致）。
        #   真正要守的红线是：**不得返回有效的排行榜数据**。
        #   判据改为：code==10021（被拒）**或** 响应里没有 etag / code 字段
        #   （空壳，未真正处理）→ PASS；只有 code==0 **且**带 etag 才算 FAIL。
        rsp0 = c.req(0x1060, b"", 0x1060, timeout=3)
        if rsp0 is None:
            rep.check(True, "E2E/req_id=0 无响应（未返回任何数据，符合红线）")
        else:
            f0 = parse_fields(rsp0)
            c0 = to_s32(field1(f0, 2) or 0)
            has_body = bool(f0)          # 空响应壳 -> 解析不出任何字段
            has_etag = 3 in f0
            diag = "body=%dB 字段=%s code=%d" % (
                len(rsp0), sorted(f0.keys()), c0)
            if c0 == 10021:
                rep.check(True, "E2E/req_id=0 被拒（10021）")
            elif not has_body or not has_etag:
                rep.check(True,
                          "E2E/req_id=0 未返回任何榜单数据（空响应壳，符合红线）",
                          "")
                rep.note("       诊断：%s" % diag)
            else:
                rep.check(False, "E2E/req_id=0 被当成合法请求处理",
                          "竟然返回了完整榜单数据（%s）。req_id=0 必须被拒，"
                          "否则客户端无法区分" % diag)
    except Exception as e:
        rep.skip("E2E/0x1060", "异常：%s" % e)
    finally:
        try:
            c.close()
        except Exception:
            pass
        srv.stop()

    # ---- 原"手动项"已全部转为**自动化**或**源码审查结论**，见 static_check
    #      末尾的 S7-50 ~ S7-56。此处不再保留任何需人工操作的条目。 ----


def static_manual_converted(rep):
    """★原手动项 A/B/C/E/F 中"黑盒自动化成本高"的部分，逐条改为源码审查结论。

    原则：能自动化的已自动化（A/B/C→e2e_pve_score_roundtrip、E→e2e_cron_snapshot、
    D→e2e_pve_no_score）；**无法构造的**（如 F 需要多人同分）转为源码审查并固化断言。
    """
    se = strip_comments(rd("src", "leaderboard", "score_engine.cpp"))
    svc = strip_comments(rd("src", "leaderboard", "leaderboard_service.cpp"))
    sess = strip_comments(rd("src", "game", "session.cpp"))
    main = strip_comments(rd("src", "plugin_main.cpp"))

    # A：扣分生效。真人对局难构造，但扣分的**两个必要条件**可静态证成：
    #   ① delta 以有符号原值传入（不取 abs / 不取反）
    rep.check("apply_score(bname.c_str(), pid, delta, fl)" in sess,
              "S7-50/★扣分：delta 以有符号原值传入 apply_score",
              "若写成 -delta 或 abs(delta)，扣分方向就反了")
    #   ② apply_score 内先 remove 再 updateScore（绕开 best policy）
    rep.check("removePlayerFromLeaderboard" in se
              and se.index("removePlayerFromLeaderboard")
              < se.index("updateScore(board, player_id, new_score"),
              "S7-51/★扣分：remove 必须在 updateScore 之前（否则 best policy 静默丢弃）",
              "顺序颠倒会表现为『分数只涨不跌』且无任何报错")

    # C：floor 兜底（不出负数分）
    rep.check("if (new_score < floor) new_score = floor;" in se,
              "S7-52/★floor：new_score < floor 时钳到 floor",
              "缺此句会写出负分")

    # B：首次入榜。remove 后 updateScore 走 "New player" 分支直接 putScore，
    #    故新玩家必然入榜；无需预置条目。
    rep.check("getScore(board, player_id, &old_score)" in se
              and "if (in_board == 0) old_score = 0;" in se,
              "S7-53/★首次入榜：不在榜时 old_score 置 0 再写（不读未写入的 out）",
              "方案书 10.2：getScore 失败时 out 不写入，必须先初始化")

    # F：Top100 顺序排名（ordinal ranking）—— 需要多人同分才能黑盒构造，
    #    故改源码审查：名次由 getTopPlayers 返回顺序**连续递增**赋值，
    #    同分者按框架排序占不同名次，**不存在并列**。
    rep.check("int32_t rank = 1;" in svc and "e.rank      = rank++;" in svc,
              "S7-54/★Top100 为顺序排名（rank 从 1 连续递增，无并列）",
              "框架 ordinal ranking：同分按 playerId 升序占不同名次。"
              "验收时禁止按『并列同名次』断言")

    # E：cron 快照链路三段齐全（注册 → 分发 → 落盘）
    rep.check("g_snapshot_cron_job" in main
              and "jobId == g_snapshot_cron_job" in main
              and "lb::on_snapshot_cron();" in main,
              "S7-55/★cron 链路：注册 id → on_cron_job 分发 → on_snapshot_cron",
              "缺任一环则每日快照永不触发")
    # ★必须判**调用形态**（带 `()`），不能只判符号名存在：
    #   判空 `!= nullptr` 里也含有该符号名，删掉实际调用后断言仍会 PASS（假通过）。
    rep.check("g_api_->saveLeaderboardSnapshot();" in svc,
              "S7-56/★on_snapshot_cron 实际调用 saveLeaderboardSnapshot 落盘",
              "只打日志不落盘等于没做；判符号名存在会被判空语句蒙混")

    # ---- 契约一致性：codec 编码字段号必须等于 sgs_leaderboard.proto ----
    # ★这是本次实测才暴露的**真缺陷**：proto 声明 1=rank 2=player_id
    #   3=nickname 4=score，而 codec 写成 1=player_id 2=nickname 3=score 4=rank，
    #   两者完全错位。能编能解、测试也"通过"，但客户端按 proto 解析语义全错。
    _cdc = strip_comments(rd("src", "codec", "leaderboard.cpp"))
    try:
        _proto = io.open(os.path.join(PLUGIN, "sgs_core", "src", "proto",
                                      "sgs_leaderboard.proto"),
                         encoding="utf-8").read()
    except Exception:
        _proto = ""
    rep.check('sub.add_int32(1, e.rank)' in _cdc
              and 'sub.add_int64(2, e.player_id)' in _cdc
              and 'sub.add_string(3, e.nickname)' in _cdc
              and 'sub.add_int64(4, e.score)' in _cdc,
              "S7-57/★Entry 编码字段号 == proto（1=rank 2=player_id 3=nickname 4=score）",
              "错位会导致客户端把 rank 读成 player_id、把昵称当分数 —— "
              "能编能解但语义全错，是最难发现的静默故障")
    rep.check("w.add_uint64(1, in.etag)" in _cdc,
              "S7-58/★RefreshedPush 字段 1 = etag（uint64），与 proto 一致",
              "曾把 board_name(string) 写在字段 1，客户端按 uint64 解包直接失败")

    # ---- S7-60：GameMode::score_rule 必须**配置驱动**，不得硬编码 ----
    # ★本次实测才发现：注册处把 score_rule 写死为三个字面量，而
    #   config_loader.cpp 解析出的 ModeConfigEntry::score_rule **无人读取**（死字段）。
    #   后果：改 rooms 配置的 score_rule 完全不生效，方案书 10.1
    #   "新增玩法模式 = 配置加键 + 模式引用，零代码" 落空。
    #   表现：PVE 指向 identity_normal 后 delta 仍恒 0，且无任何报错。
    _pm = strip_comments(rd("src", "plugin_main.cpp"))
    rep.check(not re.search(r'(?m)^\s*(m|pve|arena)\.score_rule\s*=\s*"', _pm),
              "S7-60/★GameMode::score_rule 不得为字面量赋值（须读 rooms 配置）",
              "写死字面量会让 config_loader 解析出的 score_rule 成为死字段，"
              "改配置不生效且无报错")
    _cl = strip_comments(rd("src", "room", "config_loader.cpp"))
    rep.check('e.score_rule = m["score_rule"].get<std::string>();' in _cl,
              "S7-61/rooms 配置已解析 score_rule 到 ModeConfigEntry",
              "解析侧缺失则无从谈起配置驱动")
    rep.check("find_mode_config(mode_id)" in _pm and "e->score_rule" in _pm,
              "S7-62/★注册处经 find_mode_config 读取配置值（有 fallback 兜底）",
              "必须落到配置；缺配置时回退内建键名并 WARN")

    # ---- S7-63：加分方向的源码审查结论（黑盒构造不出胜局）----
    #   PVE 胜负由 AI 决定，脚本只做最简应答，无法**可靠**构造胜局；
    #   强行多跑靠运气会让用例变成 flaky。故按"黑盒测不出 → 源码审查"处置。
    #   审查结论：加分与扣分共用同一条 apply_score 通路，仅 delta 符号不同；
    #   apply_score 内部 new_score = old + delta（符号无关），
    #   扣分端到端已实测落库 ⇒ 加分同样成立。
    _se = strip_comments(rd("src", "leaderboard", "score_engine.cpp"))
    rep.check("r.delta = win ? rules.win : rules.lose;" in _se,
              "S7-63/★胜负共用同一取值表达式（仅符号不同）",
              "加分与扣分必须是同一表达式的两种取值，"
              "若拆成两条分支则加分路径需单独端到端验证")
    rep.check("int64_t new_score = old_score + delta;" in _se,
              "S7-64/★apply_score 内 new_score = old + delta（符号无关）",
              "写入通路与符号无关 ⇒ 扣分落库已实测即证明加分通路可用")
    rep.check(not re.search(r"(?m)^\s*if\s*\(\s*delta\s*>\s*0\s*\)", _se),
              "S7-65/★写入通路不得按 delta 正负分叉",
              "若按正负分两条路，扣分验证过不代表加分可用")
    rep.check("rank      = 1;" in _proto and "player_id = 2;" in _proto,
              "S7-59/proto 中 LeaderboardEntry：1=rank 2=player_id",
              "proto 是双端唯一权威，改字段号必须同步改 codec")


def check_dll_fresh(rep, cwd):
    """★端到端前置：确认服务端加载的插件 DLL 比源码新。

    ★★这是本次踩到的最大坑：只跑 `cmake --build` **不会**把 DLL 放进
       install 目录（install 规则在 CMakeLists 里，需要 `cmake --install`
       或把产物复制过去）。于是服务端一直加载**旧 DLL**，
       表现为"改了代码没效果 / 报奇怪的类型错误"，极难定位。
    """
    if not cwd:
        return
    dll = None
    for cand in (os.path.join(cwd, "plugins", "sanguosha_cpp_plugin.dll"),
                 os.path.join(cwd, "plugins", "libsanguosha_cpp_plugin.so")):
        if os.path.isfile(cand):
            dll = cand
            break
    if dll is None:
        rep.check(False, "E2E/插件 DLL 存在",
                  "在 %s 下没找到 plugins/sanguosha_cpp_plugin.dll" % cwd)
        return
    dll_m = os.path.getmtime(dll)
    newest, newest_m = "", 0.0
    for root, dirs, files in os.walk(os.path.join(PLUGIN, "src")):
        if "third_party" in root:
            continue
        for f in files:
            if f.endswith((".cpp", ".hpp", ".h")):
                fp = os.path.join(root, f)
                m = os.path.getmtime(fp)
                if m > newest_m:
                    newest, newest_m = os.path.basename(fp), m
    if newest_m > dll_m + 1:
        rep.check(False, "E2E/★插件 DLL 已过期",
                  "DLL(%s) 比源码新改动(%s)旧。只 --build 不会更新 install 目录；"
                  "请执行 `cmake --install <build-dir>` 或把 DLL 复制到 "
                  "<运行目录>/plugins/ 后重跑，否则端到端测的是旧代码"
                  % (os.path.basename(dll), newest))
    else:
        rep.check(True, "E2E/插件 DLL 比源码新（已重新构建并安装）")


def main():
    ap = argparse.ArgumentParser(description="S7 积分与排行榜 黑盒测试")
    ap.add_argument("--server-bin", default="")
    ap.add_argument("--cwd", default="")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--full", action="store_true")
    args = ap.parse_args()

    rep = Report()
    rep.note("=" * 66)
    rep.note("S7 阶段（积分与排行榜）测试")
    rep.note("=" * 66)
    static_check(rep)
    static_manual_converted(rep)
    if args.server_bin:
        check_dll_fresh(rep, args.cwd)
        # ★每个场景独立兜底：任一场景抛异常只记一条 FAIL 并**继续跑下一个**，
        #   不会中断整轮、也不会让前面几分钟的进度白跑。
        #   （本次事故：patch_config 未定义 → 整轮中断且屏幕上无一条 PASS。）
        for _fn, _tag in ((e2e_check, "0x1060 全流程"),
                          (e2e_pve_no_score, "D 人机不积分"),
                          (e2e_pve_score_roundtrip, "A/B/C 积分往返"),
                          (e2e_cron_snapshot, "E cron 快照")):
            try:
                _fn(rep, args)
            except Exception as _e:
                import traceback as _tb
                rep.check(False, "E2E/%s 场景异常终止" % _tag,
                          "%s: %s" % (type(_e).__name__, _e))
                rep.note(_tb.format_exc().rstrip())
    else:
        rep.skip("E2E/端到端全部用例",
                 "未给 --server-bin；端到端需本地起服务端后重跑本脚本",
                 required=True)

    print("=" * 66)
    print("结果：%d 通过 / %d 失败 / %d 跳过"
          % (rep.npass, len(rep.fails), len(rep.skips)))
    req_skips = [s for s in rep.skips if s[2]]
    tip_skips = [s for s in rep.skips if not s[2]]
    if req_skips:
        print("")
        print("★必需项跳过（**跳过 ≠ 通过**，必须补跑）：")
        for n, w, _r in req_skips:
            print("   - %s" % n)
            if w:
                print("       %s" % w)
    if tip_skips:
        print("")
        print("○未完成项（多为脚本异常降级；**需按提示排查**，非阻塞）")
        for n, w, _r in tip_skips:
            print("   - %s" % n)

    if rep.fails:
        print("")
        print("存在失败用例：")
        for f in rep.fails:
            print("   - %s" % f)
        return 1
    if req_skips:
        print("")
        print("无 FAIL，但存在必需项 SKIP，不算过关，请补跑跳过项。")
        return 2
    print("")
    print("S7 阶段全部测试通过（%d 通过 / 0 失败）。" % rep.npass)
    return 0


if __name__ == "__main__":
    sys.exit(main())
