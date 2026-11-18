#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""S9 阶段（客户端 SDK 与无头客户端）黑盒测试 —— 唯一入口。

用法（Windows / MSYS2 UCRT64）：
    python examples/sanguosha_client/tests/test_s9_all.py
    python examples/sanguosha_client/tests/test_s9_all.py \
      --server-bin <galaxy_server.exe> --cwd <运行目录> \
      --headless <sgs_headless.exe>

不给 --server-bin / --headless 时，端到端列为"必需项跳过"（不算过关）。

★本脚本的静态断言分两类：
   ① 契约级：把权威 proto 的**消息号/字段号**写成常量表，逐项比对源码实际取值。
      只有这类断言才能抓住"能编译、能运行、但服务端全部拒绝"的错位缺陷。
   ② 结构级：目录/文件/CLI 参数是否存在。
★禁止"恒真断言"（如 `xxx not in src` 而源码本就不会出现该串）——见文件末尾自检。
"""
from __future__ import print_function
import argparse
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
PLUGIN = os.path.join(os.path.dirname(CLIENT), "sanguosha_cpp_plugin")

# ★Windows 控制台默认 GBK：脚本文案含 ★/↔ 等非 GBK 字符，会让检查中途
#   UnicodeEncodeError 假崩溃（整批结果作废）。显式切 UTF-8 并允许替换。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass


# ===========================================================================
# 权威契约常量表（唯一依据：proto/framework/*.proto、sgs_core/src/proto/*.proto）
# 任何一侧改动都必须同步本表与本文件
# ===========================================================================
# 框架内置消息号
FW_MSG = {
    "kMsgHeartbeat":    0x0001,   # framework.proto
    "kMsgVersionCheck": 0x0002,
    "kMsgLogout":       0x0004,   # ★A-3：旧代码误用 0x0011（Register）
    "kMsgLogin":        0x0010,
    "kMsgRegister":     0x0011,
    "kMsgReconnect":    0x0012,   # ★A-14：0x0012 是 Reconnect，不是 RefreshToken
    "kMsgRefreshToken": 0x0013,
    "kMsgCreateRoom":   0x0020,
    "kMsgCreateRoomRsp":0x0021,
    "kMsgJoinRoom":     0x0022,
    "kMsgJoinRoomRsp":  0x0023,
    "kMsgLeaveRoom":    0x0026,
    "kMsgLeaveRoomRsp": 0x0027,
    "kMsgSetReady":     0x0028,   # ★A-5：旧代码误用 0x0027（LeaveRoomResponse）
    "kMsgSetReadyRsp":  0x0029,
    "kMsgRoomList":     0x002A,
    "kMsgRoomListRsp":  0x002B,
}

# 插件消息号（sgs_room.proto / sgs_game.proto）
SGS_MSG = {
    "kMsgStartGame":       0x1044,
    "kMsgRoomEventPush":   0x1048,
    "kMsgPveEvent":        0x104C,
    "kMsgPveCreate":       0x1050,
    "kMsgPveCreateRsp":    0x1050,  # ★业务消息同号回复（非 +1），见 S9-X25
    "kMsgPveLeave":        0x1052,
    "kMsgGameVersionBind": 0x1100,
    "kMsgGameStart":       0x1104,
    "kMsgGameOver":        0x1106,
    "kMsgSeatState":       0x1108,
    "kMsgSnapshot":        0x110A,
    "kMsgAskPush":         0x110C,
    "kMsgEventPush":       0x110E,
    "kMsgAskTimeout":      0x1110,
    "kMsgAnswerReq":       0x1200,
}

# AskType 枚举（权威：sgs_core/include/sgs/ask.h）
ASK_TYPE = {
    "YES_NO": 0, "CHOOSE_CARD": 1, "CHOOSE_TARGET": 2, "CHOOSE_CARD_AND_TARGET": 3,
    "CHOOSE_OPTIONS": 4, "DISCARD": 5, "RESPOND_SHAN": 6, "RESPOND_SHAN_DUAL": 7,
    "RESPOND_SHA_FOR_DUEL": 8, "RESPOND_TAO_SELF": 9, "RESPOND_TAO_OTHER": 10,
    "RESPOND_WUXIE": 11, "RESPOND_GIVE": 12, "USE_CARD": 13, "USE_SKILL": 14,
    "PLAY_CARD_PINDIAN": 15, "JUDGE_REPLACE": 16, "HERO_PICK": 17, "TRUSTEE_CONFIRM": 18,
}


class Report(object):
    def __init__(self):
        self.lines = []
        self.npass = 0
        self.fails = []
        self.skips = []

    def check(self, cond, name, detail="", fail_detail=None):
        """断言并立即打印。

        detail      —— **实测数值/通过依据**：PASS 与 FAIL 都打印。
                       黑盒运行时看不到服务端/客户端控制台，脚本 stdout 是唯一依据。
        fail_detail —— **失败诊断/处置建议**：只在 FAIL 时打印。

        ★红线：禁止把"失败诊断文案"当 detail 传。
          否则 PASS 行下面挂着"未观察到 xxx / 说明 xxx 坏了"这类自相矛盾的说明，
          报告无法照着读（实测缺陷：E2E 全绿但每条都配一段失败文案）。
        """
        if cond:
            self.npass += 1
            status = "[PASS] %s" % name
        else:
            self.fails.append(name)
            status = "[FAIL] %s" % name
        # ★status 必须先落变量再 print：self.lines[-1] 在 append(detail) 之后
        #   指向的是说明行而非状态行（实测缺陷：状态行被吞、说明行打印两遍）。
        self.lines.append(status)
        print(status)
        if detail:
            self.lines.append("       %s" % detail)
            print("       %s" % detail)
        if not cond and fail_detail:
            self.lines.append("       %s" % fail_detail)
            print("       %s" % fail_detail)
        sys.stdout.flush()

    def skip(self, name, why, required=True):
        self.skips.append((name, why, required))
        self.lines.append("[SKIP] %s" % name)
        self.lines.append("       %s" % why)
        for l in self.lines[-2:]:
            print(l)
        sys.stdout.flush()

    def note(self, s):
        self.lines.append(s)
        print(s)
        sys.stdout.flush()


def rd(*parts):
    p = os.path.join(CLIENT, *parts)
    try:
        return io.open(p, encoding="utf-8").read()
    except Exception:
        return ""


def rdp(*parts):
    """读插件侧文件"""
    p = os.path.join(PLUGIN, *parts)
    try:
        return io.open(p, encoding="utf-8").read()
    except Exception:
        return ""


def strip_comments(s):
    s = re.sub(r"/\*.*?\*/", "", s, flags=re.S)
    s = re.sub(r"(?m)//.*$", "", s)
    return s


def strip_shell_comments(s):
    """去掉 shell 的行注释（# 开头，且不在字符串内）。

    ★为什么需要它：同步脚本的**用法说明注释里**写了 --src / --dst 等字样，
      直接对原文判 "存在 --src" 是**恒真**的（变异测试已证实：把真正的
      参数解析分支删掉，断言照样 PASS）。故断言必须只看**实际生效的代码行**。
    """
    out = []
    for line in s.splitlines():
        st = line.lstrip()
        if st.startswith("#"):
            continue
        out.append(line)
    return "\n".join(out)


def func_body(src, sig):
    """按函数名（可含 Class::）提取函数体（大括号配对）。找不到返回空串。"""
    i = src.find(sig)
    if i < 0:
        return ""
    j = src.find("{", i)
    if j < 0:
        return ""
    depth = 0
    k = j
    while k < len(src):
        if src[k] == "{":
            depth += 1
        elif src[k] == "}":
            depth -= 1
            if depth == 0:
                return src[j:k + 1]
        k += 1
    return ""


def has_call(body, pattern):
    """在函数体内查找调用模式（已去注释、空白归一化）"""
    flat = re.sub(r"\s+", " ", body)
    return re.search(pattern, flat) is not None


def switch_body(src, marker):
    """提取以 marker 起始的 switch 语句体（大括号配对）。

    ★用途：断言"分支确实写在派发 switch 里"，而不是文件别处（如 askTypeName）
      出现同名字符串 —— 后者会让断言变成恒真的假 PASS（变异测试已证实）。
    """
    i = src.find(marker)
    if i < 0:
        return ""
    j = src.find("{", i)
    if j < 0:
        return ""
    depth = 0
    k = j
    while k < len(src):
        if src[k] == "{":
            depth += 1
        elif src[k] == "}":
            depth -= 1
            if depth == 0:
                return src[j:k + 1]
        k += 1
    return ""


# ===========================================================================
# 静态：契约级断言
# ===========================================================================
def check_msg_ids(rep):
    rep.note("---- 契约级：消息号（权威 proto）----")
    fpb = strip_comments(rd("3rdparty", "framework_pb", "framework_pb.h"))
    rep.check(bool(fpb), "S9-C01/★3rdparty/framework_pb 存在（框架消息单一权威来源）")

    # 框架消息号：必须从 framework_pb.h 取到且值正确
    bad = []
    for name, want in FW_MSG.items():
        m = re.search(r"constexpr\s+uint16_t\s+%s\s*=\s*0x([0-9A-Fa-f]+)" % name, fpb)
        if not m:
            bad.append("%s 缺失" % name)
        elif int(m.group(1), 16) != want:
            bad.append("%s=0x%s 应为 0x%04X" % (name, m.group(1), want))
    rep.check(not bad, "S9-C02/★框架消息号全部与 proto 一致（%d 条）" % len(FW_MSG),
              "; ".join(bad) if bad else "")

    # ★单点定义：业务层不得再各写一份（避免改一处漏一处）
    gs = strip_comments(rd("libs", "galaxy_client_sdk", "src", "session", "galaxy_session.cpp"))
    gc = strip_comments(rd("modules", "game", "src", "game_client.cpp"))
    dup = []
    for name in FW_MSG:
        if re.search(r"constexpr\s+quint16\s+%s\s*=" % name, gs):
            dup.append("galaxy_session.cpp:" + name)
        if re.search(r"constexpr\s+quint16\s+%s\s*=" % name, gc):
            dup.append("game_client.cpp:" + name)
    rep.check(not dup, "S9-C03/★框架消息号未在业务层重复定义（单一权威）",
              "; ".join(dup) if dup else "")
    rep.check("using namespace framework_pb" in gs and "using namespace framework_pb" in gc,
              "S9-C04/★业务层通过 using namespace framework_pb 引用常量")

    # 插件消息号
    bad = []
    for name, want in SGS_MSG.items():
        m = re.search(r"constexpr\s+quint16\s+%s\s*=\s*0x([0-9A-Fa-f]+)" % name, gc)
        if not m:
            bad.append("%s 缺失" % name)
        elif int(m.group(1), 16) != want:
            bad.append("%s=0x%s 应为 0x%04X" % (name, m.group(1), want))
    rep.check(not bad, "S9-C05/★插件消息号全部与 sgs proto 一致（%d 条）" % len(SGS_MSG),
              "; ".join(bad) if bad else "")


def check_field_numbers(rep):
    rep.note("---- 契约级：字段号（逐函数体比对）----")
    gc_raw = rd("modules", "game", "src", "game_client.cpp")
    gc = strip_comments(gc_raw)
    gs = strip_comments(rd("libs", "galaxy_client_sdk", "src", "session", "galaxy_session.cpp"))

    # ★A-7 AnswerReq：1=ask_seq 2=chosen_indices 3=chosen_cards(CardInfo) 4=chosen_targets 5=chosen_skill
    b = func_body(gc, "GameClient::answerAsk")
    rep.check(bool(b), "S9-F01/answerAsk 函数存在")
    rep.check(has_call(b, r"put_u64\(b,\s*1,\s*lastAskSeq_\)"),
              "S9-F02/★AnswerReq field1 = ask_seq")
    rep.check(has_call(b, r"put_u32\(b,\s*2,"),
              "S9-F03/★AnswerReq field2 = chosen_indices（YES_NO 用 [0]/[]）")
    rep.check(has_call(b, r"put_card_info\(b,\s*3,"),
              "S9-F04/★AnswerReq field3 = chosen_cards（CardInfo 消息，非 int32）")
    rep.check(has_call(b, r"put_i32\(b,\s*4,"),
              "S9-F05/★AnswerReq field4 = chosen_targets")
    rep.check(has_call(b, r"put_len\(b,\s*5,"),
              "S9-F06/★AnswerReq field5 = chosen_skill（转化技载体，缺则 8.9 全废）")

    # ★A-8 GameStartPush：5=lord_seat 6=seat_count 13=core 14=proto
    #   field5/6 的解析在**共用**的 sgs_apply_game_start（在线与回放同一份），
    #   GameClient::applyStart 只负责补业务字段（版本/模式）。
    b = func_body(gc, "sgs_apply_game_start")
    rep.check(has_call(b, r"fld_i64\(p,\s*6,\s*&n\).*seat_count|seat_count.*fld_i64\(p,\s*6,"),
              "S9-F07/★GameStartPush field6 = seat_count（旧代码取 field1=seq 恒 0）")
    rep.check(has_call(b, r"fld_i64\(p,\s*5,\s*&n\).*lord_seat|lord_seat.*fld_i64\(p,\s*5,"),
              "S9-F08/★GameStartPush field5 = lord_seat（旧代码取 field2=room_id）")
    b = func_body(gc, "GameClient::applyStart")
    rep.check(has_call(b, r"fld_str\(p,\s*13\)"), "S9-F09/★GameStartPush field13 = sgs_core_version")
    rep.check(has_call(b, r"fld_str\(p,\s*14\)"), "S9-F10/★GameStartPush field14 = sgs_protocol_version")

    # ★A-9 SnapshotPush：3=start(子消息) 5=self 8=state_fp
    b = func_body(gc, "sgs_apply_snapshot")
    rep.check(has_call(b, r"fld_bytes\(p,\s*3\)"), "S9-F11/★SnapshotPush field3 = start（嵌套子消息）")
    rep.check(has_call(b, r"fld_bytes\(p,\s*5\)"), "S9-F12/★SnapshotPush field5 = self")
    b = func_body(gc, "GameClient::applySnapshot")
    rep.check(has_call(b, r"fld_bytes\(p,\s*8\)"), "S9-F13/★SnapshotPush field8 = state_fp（对校基准）")
    rep.check("snapshotFpMismatched" in b, "S9-F14/★state_fp 不一致时发出信号（12.6 验收项）")

    # ★A-10 GameVersionBindPush：2=core 3=proto 4=client_version_min
    vb = ""
    i = gc.find("case kMsgGameVersionBind")
    if i >= 0:
        vb = gc[i:i + 900]
    rep.check(re.search(r"fld_str\(p,\s*2\)", vb) is not None,
              "S9-F15/★VersionBind field2 = sgs_core_version（旧代码整体错位一位）")
    rep.check(re.search(r"fld_str\(p,\s*3\)", vb) is not None,
              "S9-F16/★VersionBind field3 = sgs_protocol_version")
    rep.check(re.search(r"fld_str\(p,\s*4\)", vb) is not None,
              "S9-F17/★VersionBind field4 = client_version_min")

    # ★A-13 PveEventPush：1=session_id 2=evt_code
    b = func_body(gc, "GameClient::onPveEventPush")
    rep.check(has_call(b, r"fld_u64\(p,\s*1,\s*&sid\)"), "S9-F18/★PveEventPush field1 = session_id")
    rep.check(has_call(b, r"fld_i64\(p,\s*2,\s*&code\)"),
              "S9-F19/★PveEventPush field2 = evt_code（旧代码取 field1 → 多局循环死）")

    # ★A-4 LoginResponse：1=error_code 2=access_token 3=refresh_token 4=player_id 5=message
    i = gs.find("msgId == kMsgLogin")
    lr = gs[i:i + 700] if i >= 0 else ""
    rep.check(re.search(r"field_int\(payload,\s*1,\s*&code\)", lr) is not None,
              "S9-F20/★LoginResponse field1 = error_code（旧代码取 field2=token → 登录失败被判成功）")
    rep.check(re.search(r"field_bytes\(payload,\s*2,\s*&at\)", lr) is not None,
              "S9-F21/★LoginResponse field2 = access_token")
    rep.check(re.search(r"field_int\(payload,\s*4,\s*&pid\)", lr) is not None,
              "S9-F22/★LoginResponse field4 = player_id")
    rep.check(re.search(r"field_bytes\(payload,\s*5,\s*&msg\)", lr) is not None,
              "S9-F23/★LoginResponse field5 = message")
    rep.check("accessToken_ = at" in gs and "playerId_ = int(pid)" in gs,
              "S9-F24/★token 与 player_id 持久化（12.2 token 管理前提）")

    # ★A-6 createRoom：metadata(field5) 必传、label(field6)
    #   GameClient 只做业务参数归一化并委派 RoomService；wire 字段在
    #   framework_pb::encode_create_room（单一权威编解码）里落。
    b = func_body(gc, "GameClient::createRoom")
    rep.check("makeRoomMetadata" in b and "roomService_->createRoom" in b,
              "S9-F25/★createRoom 传 metadata（field5，含 mode_id/seat_count/play_time_sec）")
    fpb = strip_comments(rd("3rdparty", "framework_pb", "framework_pb.cpp"))
    b = func_body(fpb, "encode_create_room")
    rep.check(has_call(b, r"put_len_field\(o,\s*6,"),
              "S9-F26/★createRoom field6 = label（旧代码误写 field3=encrypted）")
    rep.check(has_call(b, r"put_int_field\(o,\s*2,") or has_call(b, r"put_len_field\(o,\s*2,"),
              "S9-F27/★createRoom field2 = max_players")

    # ★A-12 PveCreateReq：1=req_id 2=seat_count 3=play_time_sec
    b = func_body(gc, "GameClient::createPveSession")
    rep.check(has_call(b, r"put_u32\(b,\s*1,") or has_call(b, r"put_u64\(b,\s*1,"),
              "S9-F28/★PveCreateReq field1 = req_id（旧代码此处写 playTimeSec）")
    rep.check(has_call(b, r"put_i32\(b,\s*3,") or has_call(b, r"put_u32\(b,\s*3,"),
              "S9-F29/★PveCreateReq field3 = play_time_sec")


def check_ask_types(rep):
    rep.note("---- 契约级：AskType 枚举（权威 sgs/ask.h）----")
    ask_h = strip_comments(rdp("sgs_core", "include", "sgs", "ask.h"))
    # ★ask.h 是**顺序枚举**（仅 YES_NO 显式 =0，其余按顺序递增），必须按出现顺序推算
    m = re.search(r"enum class AskType[^{]*\{([^}]*)\}", ask_h)
    seq = {}
    if m:
        val = 0
        for part in m.group(1).split(","):
            part = part.strip()
            if not part:
                continue
            nm = part.split("=")[0].strip()
            if not re.match(r"^[A-Z_][A-Z0-9_]*$", nm):
                continue
            if "=" in part:
                try:
                    val = int(part.split("=")[1].strip(), 0)
                except ValueError:
                    continue
            seq[nm] = val
            val += 1
    bad = []
    for name, want in ASK_TYPE.items():
        if name not in seq:
            bad.append("%s 缺失" % name)
        elif seq[name] != want:
            bad.append("%s=%d 应为 %d" % (name, seq[name], want))
    rep.check(bool(seq), "S9-A00/★解析到 AskType 枚举（%d 项）" % len(seq))
    rep.check(not bad, "S9-A01/★AskType 枚举值与 sgs/ask.h 一致（%d 条）" % len(ASK_TYPE),
              "; ".join(bad) if bad else "")

    ap = strip_comments(rd("modules", "game", "src", "auto_play_driver.cpp"))
    # ★A-11：HERO_PICK 必须显式处理（落 default 答 no → 对局开不了）
    # ★作用域修正：必须判「派发 switch」内的分支，而非整文件同名字符串
    #   （askTypeName 里也有 AskType::HERO_PICK，整文件判存在会变成恒真假 PASS）
    disp = switch_body(ap, "switch (AskType(atype))")
    rep.check(bool(disp), "S9-A02a/★解析到 AskType 派发 switch")
    rep.check("case AskType::HERO_PICK:" in disp,
              "S9-A02/★HERO_PICK(17) 在派发 switch 内（落 default 答 no → 不选将）")
    rep.check("case AskType::USE_CARD:" in disp, "S9-A03/★USE_CARD(13) 在派发 switch 内")
    rep.check("case AskType::CHOOSE_OPTIONS:" in disp, "S9-A04/★CHOOSE_OPTIONS(4) 在派发 switch 内")
    # 不得再出现裸数字 switch（历史错位形态）
    rep.check(re.search(r"case\s+13\s*:", ap) is None and re.search(r"case\s+17\s*:", ap) is None,
              "S9-A05/★AskType 分支用枚举名而非裸数字")
    # ★B-16：AskPush.options 与本地 Query 一致性断言
    rep.check("askConsistency" in ap, "S9-A06/★Ask options 与本地 Query 一致性断言（12.6）")
    # ★D-1 修正：正向断言 AutoPlayDriver 真的调用了 Query（原断言 `"src/ai" not in ap` 恒真）
    qnames = ["legal_cards", "legal_discards", "legal_targets"]
    used = [q for q in qnames if re.search(r"\b%s\s*\(" % q, ap)]
    rep.check(len(used) >= 2, "S9-A07/★AutoPlayDriver 实际调用 sgs_core::Query（%s）" % "/".join(used),
              "仅找到：%s" % ",".join(used) if len(used) < 2 else "")
    rep.check('#include "sgs/query.h"' in ap or "#include <sgs/query.h>" in ap,
              "S9-A08/★包含 sgs/query.h（不链接服务端 src/ai）")
    # ★C-2：Query 必须提供这三个方法
    qh = strip_comments(rdp("sgs_core", "include", "sgs", "query.h"))
    miss = [m for m in ("legal_cards", "legal_discards") if m not in qh]
    rep.check(not miss, "S9-A09/★sgs_core::Query 已扩展 legal_cards/legal_discards",
              "缺失：%s" % ",".join(miss) if miss else "")

    # ★H-05（S9 实测定位的 P0）：选将候选在 AskPush **field13 hero_candidates**，
    #   不在 options(field6)。修复前 HERO_PICK 分支判 `options.isEmpty()` → 恒真
    #   → 答空 chosen_indices → session.cpp `if (req.chosen_indices.empty()) return 10021`
    #   → 每局必吃一个 10021（武将随后由超时兜底补选，对局仍能跑完，极易误判为抖动）。
    # ★断言必须落在 HERO_PICK **分支体**内：整文件判 "hero_candidates" 会被
    #   game_client.cpp 的同名读取点混淆，且本文件别处也出现该字符串 → 恒真假 PASS。
    disp2 = switch_body(ap, "switch (AskType(atype))")
    hp = ""
    if disp2:
        i = disp2.find("case AskType::HERO_PICK:")
        if i >= 0:
            j = disp2.find("break;", i)
            hp = disp2[i:j if j > 0 else len(disp2)]
    rep.check(bool(hp), "S9-A10a/★解析到 HERO_PICK 分支体")
    rep.check('hero_candidates' in hp,
              "S9-A10/★HERO_PICK 从 hero_candidates 取候选（options 恒空 → 空 indices 被判 10021）")
    # ★必须判「由 hero_candidates 门控 pickIndex」，只判 "pickIndex(0)" 存在是不够的：
    #   旧写法 `if (!options.isEmpty()) pickIndex(0); else pickNo();` 同样含 pickIndex(0)，
    #   会被当成通过（变异测试实测漏检）。判据要绑到**门控条件**上。
    hpflat = re.sub(r"\s+", " ", hp)
    rep.check(re.search(r"if \(!heroes\.isEmpty\(\)\) pickIndex\(0\)", hpflat) is not None,
              "S9-A11/★HERO_PICK 由 hero_candidates 门控回 indices=[0]（不得靠 options 判空）")

    # ★出站 AskPush 编码必须下发 option 的 viewas_skill(field5) / group_id(field6)。
    #   ★作用域必须限定在 encode_ask_push **函数体内**：write_ask（嵌套用）早就写了
    #     这两个字段，整文件判存在会恒真 —— 而实际出站走的是 encode_ask_push，
    #     于是"协议写了、线上从不发"，转化技应答永远带不上 skill_id。
    gc = strip_comments(rdp("src", "codec", "game.cpp"))
    eas = func_body(gc, "encode_ask_push")
    rep.check(bool(eas), "S9-A12a/★解析到 encode_ask_push 函数体")
    rep.check(has_call(eas, r"ow\.add_string\(5,\s*o\.viewas_skill\)"),
              "S9-A12/★encode_ask_push 下发 option field5 = viewas_skill（转化技回传所必需）")
    rep.check(has_call(eas, r"ow\.add_uint32\(6,\s*o\.group_id\)"),
              "S9-A13/★encode_ask_push 下发 option field6 = group_id（多牌转化分组）")


def check_codec_and_deps(rep):
    rep.note("---- 帧编解码与第三方依赖（T3 源码嵌入）----")
    fc = strip_comments(rd("libs", "galaxy_client_sdk", "src", "transport", "frame_codec.cpp"))
    rep.check("const uint32_t payload_len = 4u + static_cast<uint32_t>(len);" in fc,
              "S9-B01/★payload_len = 4 + N（与框架 frame.cpp 一致）")
    # ★D-2/D-3 修正：用**正向断言**替代恒真的 `not in`
    rep.check("inflateInit2(&zs, 15 + 16)" in fc,
              "S9-B02/★入站用 inflateInit2(15+16) 解 gzip（RFC1952）")
    rep.check('#include "zlib.h"' in fc or "#include <zlib.h>" in fc,
              "S9-B03/★帧编解码确实走 zlib（非 Qt qCompress）")
    rep.check("qUncompress" not in fc and "qCompress" not in fc,
              "S9-B04/禁止 Qt qCompress/qUncompress（RFC1950 与框架 gzip 不互通）")

    # zlib 源码嵌入：目录非空 + CMake 无系统回落
    zdir = os.path.join(CLIENT, "3rdparty", "zlib")
    zsrcs = [f for f in os.listdir(zdir) if f.endswith(".c")] if os.path.isdir(zdir) else []
    rep.check(len(zsrcs) >= 6, "S9-B05/★3rdparty/zlib 源码嵌入（%d 个 .c）" % len(zsrcs))
    rep.check("inflate.c" in zsrcs and "crc32.c" in zsrcs,
              "S9-B06/★含 inflate.c / crc32.c（解 gzip 必需）")
    top = rd("CMakeLists.txt")
    # ★方案书 2.6.3：zlib / framework_pb 的构建定义已下沉到 3rdparty/CMakeLists.txt，
    #   顶层只做 add_subdirectory(3rdparty)。断言必须跟着读**正确的文件**，
    #   否则"顶层找不到 FATAL_ERROR"会误报（不是缺陷，是读错了地方）。
    tp = rd("3rdparty", "CMakeLists.txt")
    # ★作用域修正：必须判「zlib 缺失分支」内确实是 FATAL_ERROR。
    #   整文件判 "FATAL_ERROR" in tp 会因别处也有 FATAL_ERROR 而恒真
    #   （变异测试已证实：把该分支降级为 STATUS 后断言仍 PASS）
    zblk = ""
    m = re.search(r"if\s*\(\s*NOT\s+SGS_ZLIB_SRCS\s*\)\s*\(?(.*?)\nendif\(\)", tp, flags=re.S)
    if m:
        zblk = m.group(1)
    rep.check(bool(zblk), "S9-B07a/★解析到 zlib 缺失分支（if(NOT SGS_ZLIB_SRCS)）")
    rep.check("FATAL_ERROR" in zblk,
              "S9-B07/★zlib 缺失时 FATAL_ERROR（禁止回落系统库 → 完全独立构建）",
              "该分支内未找到 FATAL_ERROR；当前内容：%s" % zblk[:80] if "FATAL_ERROR" not in zblk else "")
    rep.check(("ZLIB::ZLIB" not in top and "ZLIB::ZLIB" not in tp)
              and ("find_package(ZLIB" not in top and "find_package(ZLIB" not in tp),
              "S9-B08/★不引用系统 ZLIB 包（顶层与 3rdparty 均无）")
    rep.check("add_library(sgs_zlib STATIC" in tp, "S9-B09/sgs_zlib 静态库随工程编译")
    # ★去注释后再判：注释标题里也写了 add_subdirectory(3rdparty)，对原文判会恒真
    #   （变异测试已证实：删掉真正的 add_subdirectory 调用，断言仍 PASS）。
    top_code0 = strip_shell_comments(top)   # ★CMake 注释是 #，不是 //
    rep.check("add_subdirectory(3rdparty)" in top_code0,
              "S9-B09b/★顶层 add_subdirectory(3rdparty)（方案书 2.6.3）")
    # framework_pb
    pbdir = os.path.join(CLIENT, "3rdparty", "framework_pb")
    pbsrcs = [f for f in os.listdir(pbdir) if f.endswith(".cpp")] if os.path.isdir(pbdir) else []
    rep.check(len(pbsrcs) >= 1, "S9-B10/★3rdparty/framework_pb 源码存在（%d 个 .cpp）" % len(pbsrcs))
    rep.check("add_library(framework_pb STATIC" in tp, "S9-B11/framework_pb 静态库随工程编译")
    # ★方案书 2.4 ②/2.6.3：客户端工程自带 sgs_core 副本，顶层 add_subdirectory(sgs_core)
    rep.check(os.path.isfile(os.path.join(CLIENT, "sgs_core", "CMakeLists.txt")),
              "S9-B12/★客户端自带 sgs_core 副本（独立工程，不依赖插件侧目录）")
    rep.check(re.search(r"add_subdirectory\(sgs_core\)", top) is not None,
              "S9-B13/★顶层 add_subdirectory(sgs_core)（方案书 2.6.3 固定相对路径）")
    # ★只在**去注释后**的代码里判：注释里解释"为什么不用 SGS_CORE_DIR"是会命中字面的，
    #   直接对原文判会造成假 FAIL（变异测试思路：只看真正生效的代码行）。
    top_code = "\n".join(l for l in top.splitlines() if not l.lstrip().startswith("#"))
    rep.check("SGS_CORE_DIR" not in top_code,
              "S9-B14/★禁止 SGS_CORE_DIR 外部路径变量（那样客户端就不是独立工程）")
    # 再去掉字符串字面量（FATAL_ERROR 的提示文案里提到它属于合法提示，不算路径依赖）
    top_code_nostr = re.sub(r'"[^"]*"', '""', top_code)
    rep.check("sanguosha_cpp_plugin" not in top_code_nostr,
              "S9-B15/★顶层不得引用兄弟目录 sanguosha_cpp_plugin（牵出建仓即断）")
    rep.check("sgs_core/CMakeLists.txt" in top and "NOT EXISTS" in top,
              "S9-B12b/★顶层有 sgs_core 副本存在性守卫（缺失即 FATAL_ERROR）")
    rep.check(os.path.isfile(os.path.join(CLIENT, "tools", "sync_sgs_core.sh")),
              "S9-B16/★tools/sync_sgs_core.sh 存在（方案书 2.4 ④ 单向同步）")
    sc = rd("tools", "sync_sgs_core.sh") if os.path.isfile(
        os.path.join(CLIENT, "tools", "sync_sgs_core.sh")) else ""
    scc = strip_shell_comments(sc)
    # ★再去字符串字面量：--src 也出现在 echo 的提示文案里，不去会恒真
    scc_code = re.sub(r'"[^"]*"', '""', scc)
    #   · --src/--dst：判**去注释且去字符串**后的代码（echo 提示文案里也有这两个词）
    #   · SGS_CORE_SRC/DST：只去注释（它们本就出现在 ${...} 展开里，去字符串会误杀）
    rep.check("--src" in scc_code and "--dst" in scc_code,
              "S9-B17/★同步脚本支持 --src/--dst 参数（路径可配置，禁止写死）",
              "仅注释/提示文案中出现、实际参数解析缺失：直接对原文判会恒真")
    # ★只判变量名会恒真：配置文件解析分支里也有 SGS_CORE_SRC 字样
    #   （变异测试已证实：删掉环境变量读取那行，断言仍 PASS）。
    #   故必须判**环境变量展开形态** ${SGS_CORE_SRC:-}。
    rep.check("${SGS_CORE_SRC:-}" in scc and "${SGS_CORE_DST:-}" in scc,
              "S9-B17b/★同步脚本读取 SGS_CORE_SRC/DST 环境变量（牵出建仓后仍可用）")
    rep.check("sync_sgs_core.conf" in scc,
              "S9-B18/同步脚本支持配置文件（牵出独立建仓后仍可用）")
    # ★路径禁止写死：源码中不得出现"绝对路径字面量的 sgs_core"
    hardcoded = re.findall(r'["\'](/[^"\' ]*sgs_core)["\']', scc)
    rep.check(not hardcoded,
              "S9-B18b/★同步脚本无写死的绝对路径（牵出建仓后仍可配置）",
              "疑似写死：%s" % hardcoded[:3] if hardcoded else "")
    # ★方案书 2.6.3：AUTOMOC/AUTORCC 顶层统一设置
    rep.check("set(CMAKE_AUTOMOC ON)" in top and "set(CMAKE_AUTORCC ON)" in top,
              "S9-B19/★AUTOMOC/AUTORCC 顶层设置（方案书 2.6.3）")
    # ★★只设 AUTOMOC 开关是不够的：还必须把**头文件列入 target sources**。
    #   本工程头文件在 include/、源文件在 src/（跨目录），AUTOMOC 默认扫不到，
    #   moc 不生成 → 链接期报 undefined reference to `vtable for X` /
    #   `X::staticMetaObject` / `X::<signal>`。这是真实发生过的链接错误，故逐条锁死。
    gcm = rd("modules", "game", "CMakeLists.txt")
    rep.check(re.search(r"add_library\(game\s+STATIC\s+[^)]*GAME_HDRS", gcm) is not None,
              "S9-B19c/★game target 把 include/*.h 列入 sources（否则 moc 不生成）")
    rep.check("AUTOMOC_PATH_PREFIX" in gcm,
              "S9-B19d/★game 设 AUTOMOC_PATH_PREFIX（头/源跨目录）")
    scm = rd("libs", "galaxy_client_sdk", "CMakeLists.txt")
    rep.check(re.search(r"add_library\(gcsdk\s+STATIC\s+[^)]*GCSDK_HDRS", scm) is not None,
              "S9-B19e/★gcsdk target 把 include/*.h 列入 sources（GalaxySession 有 Q_OBJECT）")
    rep.check("AUTOMOC_PATH_PREFIX" in scm,
              "S9-B19f/★gcsdk 设 AUTOMOC_PATH_PREFIX")
    for rel in ("modules/game/include/game_client.h",
                "modules/game/include/auto_play_driver.h",
                "modules/game/include/room_flow_driver.h",
                "modules/game/include/mock_game_client.h",
                "libs/galaxy_client_sdk/include/gcsdk/session/galaxy_session.h"):
        h = rd(*rel.split("/"))
        rep.check("Q_OBJECT" in h,
                  "S9-B19g/%s 含 Q_OBJECT（moc 需求确认）" % rel.split("/")[-1])
    rep.check("framework_pb" in rd("libs", "galaxy_client_sdk", "CMakeLists.txt"),
              "S9-B12/gcsdk 链接 framework_pb")

    # ★方案书 12.6「AskPush.options 与本地 Query 一致性断言」
    #   本地侧能力由 sgs_core::Query::legal_options 提供（B2 限定：推不出 → applicable=false）
    qh = rd("sgs_core", "include", "sgs", "query.h")
    qc = rd("sgs_core", "src", "query.cpp")
    rep.check("legal_options" in qh and "LegalOptions" in qh,
              "S9-B20/★sgs_core::Query::legal_options 已提供（方案书 12.6 一致性断言）")
    rep.check("applicable" in qh,
              "S9-B21/★legal_options 带 applicable 标志（B2 限定：推不出不得硬断言）")
    # 实现必须复用 can_use/legal_cards/legal_discards，禁止另写一套规则
    lo = ""
    m = re.search(r"Query::LegalOptions Query::legal_options.*?\n}", qc, flags=re.S)
    if m:
        lo = m.group(0)
    rep.check(bool(lo), "S9-B22/★解析到 legal_options 实现体")
    rep.check("legal_cards(" in lo or "legal_discards(" in lo,
              "S9-B23/★legal_options 复用 legal_cards/legal_discards（不写第二套规则）")
    rep.check("can_use" not in lo or "legal_cards(" in lo,
              "S9-B24/legal_options 未绕过既有合法集合")
    # ★★作用域精确化：只判"applicable 字样存在"抓不到"把不该判的类型加进来了"
    #   （变异测试已证实：给 HERO_PICK 也 applicable=true 时断言仍 PASS）。
    #   故提取 switch 的**全部 case 标签**，与白名单逐一比对。
    sw = ""
    m3 = re.search(r"switch \(at\) \{(.*?)\n    \}", lo, flags=re.S)
    if m3:
        sw = m3.group(1)
    cases = set(re.findall(r"case AskType::(\w+):", sw))
    rep.check(bool(cases), "S9-B24a/★解析到 legal_options 的 switch case 列表")
    allowed = {"USE_CARD", "CHOOSE_CARD", "DISCARD", "YES_NO", "TRUSTEE_CONFIRM"}
    rep.check(cases <= allowed,
              "S9-B24b/★applicable 仅限公开信息可推导的 Ask 类型（B2 限定）",
              "越界类型：%s" % sorted(cases - allowed) if cases - allowed else "")
    rep.check("HERO_PICK" not in cases and "CHOOSE_OPTIONS" not in cases
              and "JUDGE_REPLACE" not in cases,
              "S9-B24c/★HERO_PICK/CHOOSE_OPTIONS/JUDGE_REPLACE 不得 applicable（服务端可见）")
    gc = rd("modules", "game", "src", "game_client.cpp")
    # ★★作用域精确化：只判"函数名出现"是**恒真**的——函数定义本身就含该名字，
    #   变异测试已证实：把 onAsk 里的调用注释掉，断言照样 PASS。
    #   故必须定位到 onAsk 函数体，判其中确有**调用语句**（带实参、非声明/定义）。
    onask = ""
    m4 = re.search(r"void GameClient::onAsk\(const QByteArray& p\) \{(.*?)\n\}", gc, flags=re.S)
    if m4:
        onask = m4.group(1)
    rep.check(bool(onask), "S9-B25a/★解析到 onAsk 函数体")
    rep.check(re.search(r"assertOptionsConsistent\s*\(", onask) is not None,
              "S9-B25/★onAsk 收到 AskPush 后实际调用一致性断言（方案书 12.6）",
              fail_detail="onAsk 体内未找到 assertOptionsConsistent( 调用语句")
    # 必须在 B2 限定下：applicable=false 时直接返回，不 assert
    ao = ""
    m2 = re.search(r"void GameClient::assertOptionsConsistent.*?\n}", gc, flags=re.S)
    if m2:
        ao = m2.group(0)
    rep.check(bool(ao), "S9-B26/★解析到 assertOptionsConsistent 实现体")
    # ★同理：只判 "applicable" 字样会恒真（注释里也提到）。
    #   必须判**实际生效的控制流**：取到 !lo.applicable 分支并确认其 return。
    b2 = ""
    m5 = re.search(r"if \(!lo\.applicable\) \{(.*?)\n    \}", ao, flags=re.S)
    if m5:
        b2 = m5.group(1)
    rep.check(bool(b2), "S9-B27a/★解析到 !lo.applicable 分支（B2 限定守卫）")
    rep.check("return" in b2,
              "S9-B27/★applicable=false 时直接返回、不做硬断言（方案书 B2 限定）")
    # ★★B2 收口（50 局验收实测出的三类假警，逐类固化判据）：
    #   客户端没有 Engine、也只有自己那份手牌镜像，以下两处若不做减法，
    #   硬断言就会把"本地推不出"当成"服务端非法"（judge.py 还会记 illegal）。
    #   ① CHOOSE_CARD 的候选池由触发牌现场决定（五谷亮牌池 / 拆·牵的目标牌 /
    #      反馈他人手牌 / 鬼才·制衡全部手牌 / 青龙偃月刀手里的杀），与 legal_cards 无关；
    rep.check("CHOOSE_CARD" not in cases,
              "S9-B27b/★CHOOSE_CARD 不得 applicable（候选池由触发牌决定，非 legal_cards）",
              "legal_options 仍把 CHOOSE_CARD 列为可本地推导")
    #   ② 只断言自己的座位（他人手牌本地无从得知）；
    rep.check(re.search(r"if \(seat != mySeat_\)", ao) is not None
              and "softWarnUnverifiable" in ao,
              "S9-B27c/★非本座位的 Ask 走软 WARN，不做硬断言",
              "assertOptionsConsistent 未对 seat != mySeat_ 提前分流")
    #   ③ 转化技选项（viewas_skill 非空）的额外条件在 Engine::viewas_extra_ok，
    #      本地推不出 → 必须从硬断言集合里剔除。
    rep.check(re.search(r'viewas_skill[^\n]*\)\.toString\(\)\.isEmpty\(\)\)\s*continue;',
                        ao) is not None,
              "S9-B27d/★转化技选项（viewas_skill 非空）不参与硬断言",
              "assertOptionsConsistent 未剔除 viewas_skill 选项")
    #   软 WARN 自身：限频（每类型每局一条）+ 不写 ask_options_mismatch
    softb = ""
    m6 = re.search(r"void GameClient::softWarnUnverifiable.*?\n}", gc, flags=re.S)
    if m6:
        softb = m6.group(0)
    rep.check(bool(softb), "S9-B27e/★解析到 softWarnUnverifiable 实现体")
    rep.check("WARN" in softb and "unverifiableWarned_" in softb
              and "ask_options_unverifiable" in softb
              and "ask_options_mismatch" not in softb,
              "S9-B27f/★软 WARN 限频且使用独立 jsonLog 键（不被 judge.py 记作 illegal）")


def check_session_and_flow(rep):
    rep.note("---- 会话/房间流程 ----")
    gsh = strip_comments(rd("libs", "galaxy_client_sdk", "include", "gcsdk", "session", "galaxy_session.h"))
    rep.check("hbIntervalSec_ = 30" in gsh, "S9-D01/心跳默认间隔 30s（< 服务端 120s）")
    rep.check("hbTimeoutSec_  = 120" in gsh, "S9-D02/★心跳超时 120s ≥ 服务端阈值")
    gs = strip_comments(rd("libs", "galaxy_client_sdk", "src", "session", "galaxy_session.cpp"))
    rep.check("sendBinaryMessage" in gs, "S9-D03/★WS 只发二进制帧（服务端收 text 即断开）")
    rep.check("reconnectWithToken" in gsh and "refreshToken" in gsh,
              "S9-D04/★0x0012 重连重绑 + 0x0013 刷新 token 入口（12.2）")

    # ★Qt 5.15 信号契约（本次真实编译错误：QWebSocket 在 Qt 5.15 没有 errorOccurred）
    #   Qt 5.15 只有 error(QAbstractSocket::SocketError)，且与同名 getter error() 构成重载，
    #   必须 QOverload 消歧；errorOccurred 是 Qt 6.5 才引入的（6.5 才废弃 error）。
    #   只判"文件里有 QWebSocket"会让这条错误整轮静默（沙箱桩当时也写错了，直到本地才暴露）。
    rep.check("&QWebSocket::errorOccurred" not in gs,
              "S9-D05/★禁止 &QWebSocket::errorOccurred（Qt 6.5+ 才有，本工程锁 Qt 5.15）",
              "Qt 5.15 的 QWebSocket 无此信号，编译直接失败")
    rep.check("QOverload<QAbstractSocket::SocketError>::of(&QWebSocket::error)" in gs,
              "S9-D06/★WS 错误信号用 QOverload 消歧的 QWebSocket::error（Qt 5.15 唯一形态）",
              fail_detail="必须与 error() getter 消歧，否则编译报 ambiguous")
    rep.check("&QTcpSocket::errorOccurred" in gs,
              "S9-D07/★TCP 用 QAbstractSocket::errorOccurred（Qt 5.15 已引入，非 6.x 专有）")

    # ★Qt 5 的 QVariant 构造契约（本次真实编译错误 #2）
    #   QVariant 没有 QVariant(QList<QVariantMap>) 重载；QML 侧只认 QVariantList==QList<QVariant>。
    #   沙箱桩原先有 template<class T> QVariant(const T&) 通配构造，导致沙箱静默放过。
    gcv = strip_comments(rd("modules", "game", "src", "game_client.cpp"))
    bad = re.search(r"QVariant\s*\(\s*results\s*\)", gcv)
    rep.check(bad is None,
              "S9-D08/★禁止 QVariant(results)（QList<QVariantMap> 无此重载，真实 Qt 编译失败）",
              "命中：%s" % (bad.group(0) if bad else ""))
    rep.check(re.search(r"QVariantList\s+rv\s*;", gcv) is not None
              and re.search(r"rv\.push_back\s*\(\s*QVariant\s*\(\s*r\s*\)\s*\)", gcv) is not None,
              "S9-D09/★results 逐项转 QVariant 再进 QVariantList（Qt 5 唯一合法形态）")

    gc = strip_comments(rd("modules", "game", "src", "game_client.cpp"))
    # ★A-15：四个房间响应必须注册，否则 roomId_/allReady_ 恒初值
    #   ★12.4.1 分层：房间响应由 gcsdk::RoomService 统一 typed 解析并转发
    #     finished 信号（GameClient 不再各自 switch 一份，避免双解码分叉）。
    rsc = strip_comments(rd("libs", "galaxy_client_sdk", "src", "service", "room_service.cpp"))
    for mid, fn in [("kMsgCreateRoomRsp", "createRoomFinished"), ("kMsgJoinRoomRsp", "joinRoomFinished"),
                    ("kMsgSetReadyRsp", "setReadyFinished"), ("kMsgRoomListRsp", "roomListReceived")]:
        rep.check(re.search(r"case\s+%s\s*:" % mid, rsc) is not None
                  and fn in rsc,
                  "S9-D10/★%s 已在 RoomService 注册并转发 %s" % (mid, fn))
    # ★作用域修正：必须判 onMessage 的**派发 switch 内**有 case，
    #   不能只判文件里出现常量名（常量定义行仍在 → 删掉 case 照样 PASS）
    om = switch_body(gc, "switch (msgId)")
    rep.check(bool(om), "S9-D11a/★解析到 onMessage 派发 switch")
    rep.check(re.search(r"case\s+kMsgRoomEventPush\s*:", om) is not None,
              "S9-D11/★0x1048 RoomEventPush 在派发 switch 内（B-13）")

    rfd = strip_comments(rd("modules", "game", "src", "room_flow_driver.cpp"))
    rep.check("Mode::Pve" in rfd and "createPveSession" in rfd,
              "S9-D20/★PVE 走独立分支（不建框架房间，直发 0x1050）")
    rep.check("onPveSessionEnded" in rfd, "S9-D21/★PVE 监听 Dismiss 作为重建触发点")
    rep.check("roomIdWritten_" in rfd, "S9-D22/--room-id-output 仅首局写一次")

    # ★多局循环（12.3 host/guest 流程第 6 条）。inGame 的 NOTIFY 是 gameStateChanged，
    #   roomStateChanged 只在 inRoom 变化时发 —— WaitBackPreparing 的完成点必须挂在
    #   gameStateChanged 上。实测缺陷：8 人普通场首局结束后 `in_game=0` 已到达，
    #   但 stage 3 无人解除 → 等满 --room-timeout 后 8 个进程全部 rc=1。
    # ★签名必须带 "void "：connect(...) 行里也出现 &RoomFlowDriver::onXxx，
    #   只按类名+函数名定位会命中 connect 所在的外层函数（假 FAIL/假 PASS 都出现过）。
    b = func_body(rfd, "void RoomFlowDriver::onGameStarted(")
    rep.check("!client_->inGame()" in b and "waitStage_ == 3" in b
              and "resetReadyAndWaitForNext" in b,
              "S9-D23/★inGame→false 时解除 WaitBackPreparing（多局循环完成点）",
              fail_detail="缺此分支则 --rounds>=2 的普通场必然 'wait stage 3 timeout' 失败")
    b = func_body(rfd, "void RoomFlowDriver::resetReadyAndWaitForNext(")
    rep.check("setReady(true)" in b and "startWait(2)" in b,
              "S9-D24/★回到 PREPARING 后直接 setReady(true) 并转 WaitStart",
              fail_detail="框架 end_game 已复位 is_ready（无需 cancelReady）；"
                          "不重报就绪则 allReady 永假、房主永不开下一局")
    b = func_body(rfd, "void RoomFlowDriver::onRoomDismissed(")
    rep.check("startWait" not in b and "fail(" in b,
              "S9-D25/★非预期解散立即失败退出（不得改等 WaitBackPreparing 傻等超时）")
    b = func_body(rfd, "void RoomFlowDriver::onOwnerChanged(")
    rep.check("role_ == Role::Host && !isSelf" in b and "role_ == Role::Guest && isSelf" in b
              and "fail(" in b,
              "S9-D26/★host 失主 / guest 得主立即失败退出（12.3 host 流程第 5 步）")
    rep.check("&GameClient::ownerChanged" in rfd,
              "S9-D27/★onOwnerChanged 已 connect（未接线则 D26 永不触发）")
    b = func_body(rfd, "void RoomFlowDriver::onGameOver(")
    rep.check("leaveRoom()" in b and "mode_ != Mode::Pve" in b,
              "S9-D28/★普通场达标后 leaveRoom 再退出；PVE 无框架房间不得 leaveRoom")

    # ★B-14/B-15：状态镜像主体
    b = func_body(gc, "GameClient::applyEvent")
    rep.check("apply_event" in b, "S9-D30/★applyEvent 实际调用 state_->apply_event（B-14）")
    b = func_body(gc, "GameClient::applySeatState")
    rep.check(len(b) > 200 and "fingerprint64" in b,
              "S9-D31/★applySeatState 已实现并更新 fp（B-15，漏处理会 fp 漂移）")


def check_replay_and_cli(rep):
    rep.note("---- 录像格式与 CLI ----")
    rf = strip_comments(rd("modules", "replay", "src", "sgsr_format.cpp"))
    rfh = strip_comments(rd("modules", "replay", "include", "replay", "sgsr_format.h"))
    rep.check("kFmtVersion = 2" in rfh, "S9-R01/sgsr fmt_version = 2")
    rep.check("O_RDWR | O_CREAT | O_TRUNC | kOBinary" in rf,
              "S9-R02/★Writer 以 O_RDWR|O_BINARY 打开（回读重算 CRC + Windows 二进制）")
    # ★Windows/MinGW 缺省为**文本模式**：写入时 0x0A 展开成 0x0D 0x0A、读取时折叠回来。
    #   后果：① close() 回读重算 CRC 用的是折叠后字节，与文件实际字节不一致；
    #         ② verify_crc() 用 file_size-8 作上界，file_size 是物理字节数、
    #            读出来却是逻辑字节数 → 覆盖区间整体错位 → CRC 必失败。
    #   Linux 无此转换，故沙箱永远测不出，只在 Windows 必现 → 必须静态锁住。
    rep.check("#ifdef O_BINARY" in rf and "constexpr int kOBinary" in rf,
              "S9-R12/★定义 kOBinary（Windows 必需，缺则 CRC 必失败）",
              fail_detail="MinGW 缺省文本模式：写入 0x0A 展开为 0x0D 0x0A、"
                          "回读折叠 → CRC 覆盖区间错位；Linux 无转换故测不出")
    rb = func_body(rf, "SgsrReader::open")
    rep.check("kOBinary" in rb,
              "S9-R13/★Reader 也以 O_BINARY 打开（与 Writer 一致）",
              fail_detail="Reader 用文本模式会把 \\r\\n 折叠，与 Writer 写入的"
                          "物理字节不一致 → verify_crc 必失败")
    rep.check("crc_ = crc32_of(prev.data(), got);" in rf,
              "S9-R03/★close() 回读文件重算 CRC（hero 槽位事后回写会使增量 CRC 失效）")
    rep.check("footer_size(header_.seat_count)" in rf,
              "S9-R04/帧区边界按 Footer 定长判定")
    # —— 回放 0 帧根因：verify_crc() 把读位置推到 EOF 后未恢复 ——
    #   链路：open() 停在 header_end_ → verify_crc() 一路读到 upto+8（即 EOF）
    #        → next_frame() 一上来 SEEK_CUR==EOF，判 here>=records_end_ 直接 eof → **0 帧**
    #        → read_footer() 在 EOF 处读 u32 失败 → 报 "footer:total_frames"
    #   ★此前 CRC 先失败、提前 return，掩盖了它；O_BINARY 修好后才暴露。
    #   ★只判"文件含 lseek"会被 writer 的 lseek 骗过 —— 必须定位到 verify_crc 函数体。
    rbv = func_body(rf, "SgsrReader::verify_crc")
    rep.check("lseek(fd_, saved, SEEK_SET)" in rbv,
              "S9-R14/★verify_crc 恢复读位置（不恢复 → 帧循环 0 帧 + footer 读失败）",
              fail_detail="verify_crc 结束位置停在 EOF；紧随的 next_frame 判 here>=records_end_ "
                          "立即 eof → 0 帧，read_footer 在 EOF 读 u32 失败报 footer:total_frames")
    rep.check("const off_t saved = ::lseek(fd_, 0, SEEK_CUR);" in rbv,
              "S9-R15/★verify_crc 进入时保存 SEEK_CUR（恢复的前提）")
    rbf = func_body(rf, "SgsrReader::read_footer")
    rep.check("lseek(fd_, static_cast<off_t>(records_end_), SEEK_SET)" in rbf,
              "S9-R16/★read_footer 自定位到 records_end_（不依赖调用方位置）",
              fail_detail="原实现'从当前位置读'：上游多/少读若干字节即整段错位，"
                          "且失败只报 footer:total_frames，看不出是定位错还是格式错")
    rep.check('"footer:result_count("' in rbf,
              "S9-R17/★result_count != seat_count 显式报错（边界不变量被打破）")

    mn = strip_comments(rd("apps", "sgs_headless", "main.cpp"))
    rep.check("QCoreApplication" in mn, "S9-M01/无头入口为 QCoreApplication（零 GUI）")
    rep.check("std::exit(2)" in mn, "S9-M02/★max-rounds 触发时 exit(2)")
    rep.check("expect < 3 || expect > 8" in mn, "S9-M03/--expect-players 边界 [3,8]")
    # ★作用域修正：必须在 p.addOptions({...}) **定义块**内，而非文件别处
    #   （p.value("record-dir") 等使用处也有同名字符串，整文件判存在会漏掉"参数被删"）
    opts = switch_body(mn, "p.addOptions(")
    rep.check(bool(opts), "S9-M10a/★解析到 addOptions 定义块")
    miss_opt = []
    for opt in ["script", "replay", "replay-step", "replay-speed", "record-dir",
                "json-log", "debug-tools", "ws-host", "ws-port",
                "auto-register", "room-label"]:
        if '"%s"' % opt not in opts:
            miss_opt.append("--" + opt)
    rep.check(not miss_opt, "S9-M10/★CLI 参数在 addOptions 内已定义（%d 项）" % 11,
              "缺失：%s" % ",".join(miss_opt) if miss_opt else "")
    # ★--version 由 Qt 的 addVersionOption() 提供（Qt 内建，无需自定义字面量）
    rep.check("addVersionOption" in mn, "S9-M11/★--version 可用（addVersionOption + 三版本串）")
    rep.check("client_version_min()" in mn and "core_version()" in mn and "protocol_version()" in mn,
              "S9-M12/★--version 输出含 client_min/core/proto 三版本号（12.3 B-3）")
    rep.check("enableRecording" in strip_comments(rd("modules", "game", "src", "game_client.cpp")),
              "S9-M20/★录像录制已接线（B-10）")

    # ---- 回放保真三件套（本轮新增；逐条经变异测试验证）----
    #   缺任何一条，"录像能回放对拍"都只在**没有座状态变更**的幸运情况下成立。
    gcs = strip_comments(rd("modules", "game", "src", "game_client.cpp"))
    gch = strip_comments(rd("modules", "game", "include", "game_client.h"))
    # ① Header.lord_seat 必须取真实主公位（GameStartPush field5），不得用本人座位
    rep.check("h.lord_seat          = uint8_t(qMax(0, lordSeat_));" in gcs,
              "S9-R05/★录像 Header.lord_seat 取真实主公位（非 mySeat_）",
              fail_detail="用 mySeat_ 会让回放 apply_start 建错初始态，"
                          "逐帧 fp 从第一帧起全漂")
    rep.check("lordSeat_ = info.lord_seat;" in gcs,
              "S9-R06/★onGameStart 记录 lordSeat_（回放初始态来源）",
              fail_detail="未从 GameStartPush field5 保存主公座位")
    # ② SeatStatePush 必须入帧：它改动镜像态却不是事件
    rep.check("recordFrame(kMsgSeatState, p);" in gcs,
              "S9-R07/★SeatStatePush(0x1108) 入帧（否则回放少一次状态变更）",
              fail_detail="座状态变更不入帧 → 回放 fp 从该帧起永久漂移")
    # ③ 回放侧必须用同一份解码重放 SeatStatePush
    # ★判"函数定义"而非"名字出现过"：后者会被 `xxx_DISABLED(` 之类的改名骗过
    #   （变异测试已证实：把声明改名后断言仍 PASS）。故按 `\bname\s*\(` 精确匹配。
    rep.check(re.search(r"\bsgs_decode_seat_state_push\s*\(", gch) is not None
              and re.search(r"\bsgs_decode_seat_state_push\s*\(", gcs) is not None,
              "S9-R08/★共用解码 sgs_decode_seat_state_push（录制/回放不分叉）",
              fail_detail="录制与回放两套解码 → 字段号一改就静默错位")
    repmn = strip_comments(rd("apps", "sgs_headless", "main.cpp"))
    rep.check("f.msg_id == 0x1108" in repmn and "sgs_decode_seat_state_push" in repmn,
              "S9-R09/★runReplay 重放 0x1108 帧",
              fail_detail="回放只处理 EventPush，遇到座状态变更帧就对不上")
    # ④ 空录像不得判成功：0 帧时 mismatch 恒为 0 → exit(0) 是假 PASS
    rep.check("if (total == 0) {" in repmn,
              "S9-R10/★空录像（0 帧）判失败（否则『回放通过』是假 PASS）",
              fail_detail="0 帧时 mismatch=0，直接 return 0 会让断言恒真")
    # ⑤ 回放输出必须带 [s9] 前缀：黑盒只能看脚本 stdout
    # ★判**汇总那一行**而非 "slog(\"replay frames=" 这个前缀：空录像分支里也有
    #   一条 slog("replay frames=0 ...")，判前缀会被它骗过（变异测试已证实）。
    rep.check('slog("replay frames=%llu mismatch=%llu first_bad=%llu winner=%u' in repmn,
              "S9-R11/★回放结果以 [s9] 前缀打印（黑盒判据来源）",
              fail_detail="用裸 printf 时前缀不一致，脚本抓取不到实测帧数")
    # ⑥ 跨版本回放必须拒绝加载并提示升级（12.5 版本校验 / 12.6 验收）
    #   必须在 verify_crc 之前判定：版本不符时负载语义已不可信。
    repb = func_body(repmn, "runReplay")
    rep.check(all(x in repb for x in
                  ["client_version", "sgs_core_version", "protocol_version",
                   "client_version_min()", "core_version()", "protocol_version()"]) and
              "replay_version_mismatch" in repb and "please upgrade" in repb,
              "S9-R18/★回放加载前三版本校验（任一不同即拒绝并提示升级）",
              fail_detail="未比对 Header 的 client/core/proto 与当前版本，"
                          "跨版本录像会被静默重放（字段语义漂移时产生假结果）")


def check_mock(rep):
    rep.note("---- MockGameClient 桩（12.9 S9a 交付物）----")
    mh = strip_comments(rd("modules", "game", "include", "mock_game_client.h"))
    mc = strip_comments(rd("modules", "game", "src", "mock_game_client.cpp"))
    rep.check(bool(mh) and bool(mc), "S9-K01/★MockGameClient 文件存在")
    # ① 8 人假座位表
    rep.check("kFakeNick[8]" in mc, "S9-K02/★8 人假座位表")
    # ② 假手牌
    rep.check("buildFakeHandCards" in mc, "S9-K03/★假手牌")
    # ③ 每 3 秒一条假 EventPush
    rep.check("3000" in mh or "3000" in mc, "S9-K04/★默认 3 秒一条假 EventPush")
    # ④ 预编排 Ask 序列
    for a in ["USE_CARD", "RESPOND_SHAN", "RESPOND_TAO_OTHER", "HERO_PICK"]:
        rep.check(a in mc, "S9-K05/假 Ask 序列含 %s" % a)
    # 与 GameClient 同契约（QML 可零改动切换）
    for prop in ["connected", "loggedIn", "inRoom", "inGame", "mySeat", "roomId",
                 "sessionId", "currentAsk", "allReady", "isOwner", "playerCount"]:
        rep.check("Q_PROPERTY" in mh and prop in mh, "S9-K10/Mock 属性 %s 与 GameClient 同名" % prop)
    # 零网络：不得引用 gcsdk / 不得连服务端
    rep.check("gcsdk" not in mc and "QTcpSocket" not in mc and "QWebSocket" not in mc,
              "S9-K20/★Mock 不引用网络栈（UI 可脱离服务端预览）")


def check_login_flow(rep):
    """--auto-register 登录链路（E2E 挂死的根因所在）"""
    rep.note("---- 登录链路（--auto-register）----")
    gc = rd("modules", "game", "src", "game_client.cpp")
    gh = rd("modules", "game", "include", "game_client.h")
    rep.check("autoRegister_" in gh, "S9-D40/★GameClient 有 autoRegister_ 状态位")
    # ★定位到 loggedIn 的 connect 块，再在块内找兜底 —— 只判"文件里有"会被
    #   同名标识符（SDK 内也有 registerThenLogin）骗过，形成假 PASS。
    i = gc.find("GalaxySession::loggedIn")
    blk = gc[i:i + 700] if i >= 0 else ""
    rep.check(i >= 0, "S9-D41/★解析到 loggedIn 回调块")
    rep.check("!ok" in blk and "autoRegister_" in blk,
              "S9-D42/★登录失败分支按 autoRegister_ 分派（非空壳）")
    rep.check("registerThenLogin" in blk,
              "S9-D43/★登录失败 → registerThenLogin 兜底（否则新账号永久挂死）")
    rep.check("registerTried_" in blk and "registerTried_ = true" in blk,
              "S9-D44/★注册只尝试一次（避免无限重试）")
    j = gc.find("GalaxySession::registerFinished")
    rblk = gc[j:j + 400] if j >= 0 else ""
    rep.check(j >= 0 and "errorOccurred" in rblk,
              "S9-D45/★注册失败显式报错（不静默挂死）")
    k = gc.find("GameClient::loginOrRegister")
    lblk = gc[k:k + 500] if k >= 0 else ""
    rep.check(k >= 0 and "sendVersionCheck" in lblk and "autoRegister_ = true" in lblk,
              "S9-D46/★loginOrRegister 发版本校验并置 autoRegister_")
    rep.check(gc.count("void GameClient::login(") == 1,
              "S9-D47/login() 唯一定义（重构不得留下重复定义）")



def noc(src):
    """剥离 C/C++ 注释 —— ★变异测试实证：注释里写到的标识符会让"块内含某串"
       型断言在真代码被删后照样 PASS（本次 V05/S03 就是这样漏掉的）。"""
    out = []
    i = 0
    n = len(src)
    while i < n:
        if src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j + 1
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            i = n if j < 0 else j + 2
        else:
            out.append(src[i]); i += 1
    return "".join(out)


def check_version_gate(rep):
    """★E2E 挂死根因：客户端声明版本必须 >= 服务端门禁 min_client_version"""
    rep.note("---- 版本门禁（E2E 挂死根因所在）----")
    vh = rd("sgs_core", "include", "sgs", "version.h")
    cfg = rdp("config", "sanguosha.json")
    import re as _re
    mcv = _re.search(r'"min_client_version"\s*:\s*"([^"]+)"', cfg)
    gate = mcv.group(1) if mcv else ""
    mv = _re.search(r'#define\s+SGS_CLIENT_VERSION\s+"([^"]+)"', vh)
    cver = mv.group(1) if mv else ""
    vhp = rdp("sgs_core", "include", "sgs", "version.h")

    def semver_tuple(s):
        core = s.split("-")[0].split("+")[0]
        parts = core.split(".")
        out = []
        for x in parts[:3]:
            try:
                out.append(int(x))
            except Exception:
                out.append(0)
        while len(out) < 3:
            out.append(0)
        return tuple(out)

    rep.check(bool(gate), "S9-V01/★解析到服务端门禁 min_client_version",
              "实测=%r" % gate)
    rep.check(bool(cver), "S9-V02/★解析到客户端声明版本 SGS_CLIENT_VERSION",
              "实测=%r" % cver)
    mv2 = _re.search(r'#define\s+SGS_CLIENT_VERSION\s+"([^"]+)"', vhp)
    cver2 = mv2.group(1) if mv2 else ""
    # ★两份副本都要判：客户端编译的是自己那份（决定上报值），插件侧是同步源
    for tag, cv in (("客户端副本", cver), ("插件侧副本", cver2)):
        rep.check(bool(gate) and bool(cv) and semver_tuple(cv) >= semver_tuple(gate),
                  "S9-V03/★%s 声明版本 >= 服务端门禁（否则 version rejected 挂死）" % tag,
                  "%s=%s gate=%s；低于门禁时 on_version_check 返回 0，"
                  "服务端回 error_code=4 并断开，客户端永不登录" % (tag, cv, gate))
    # 两份共享头文件必须逐字节一致（双端校验分叉的根源）
    rep.check(bool(vh) and vh == vhp,
              "S9-V04/★客户端副本与插件侧 sgs/version.h 完全一致",
              "不一致会导致 core/proto 版本比对分叉")
    # VersionBind field4 必须取服务端配置门槛（不是编译期常量）
    sc = rdp("src", "game", "session.cpp")
    # ★必须定位到**函数定义**而非调用点：find 首命中是 276 行的 send_game_version_bind();
    #   调用语句，块内自然没有赋值行 → 会永远 FAIL（或反过来被别处骗过）。
    i = sc.find("void GameSession::send_game_version_bind")
    blk = sc[i:i + 1200] if i >= 0 else ""
    blk = noc(blk)
    rep.check(i >= 0 and "v.client_version_min   = config().version.min_client_version_str;" in blk
              and "sgs::client_version_min()" not in blk,
              "S9-V05/★VersionBind field4 取服务端配置门槛（非编译期常量）",
              "用 sgs::client_version_min() 会使门槛改了仍需客户端发版，"
              "且与 0x1008 field6 取值来源不同 → 两通道分叉")


def check_skill_observable(rep):
    """技能触发必须可被黑盒观测（否则"技能测过了"是空话）"""
    rep.note("---- 技能可观测性 ----")
    gc = rd("modules", "game", "src", "game_client.cpp")
    gh = rd("modules", "game", "include", "game_client.h")
    mn = rd("apps", "sgs_headless", "main.cpp")
    rep.check("void skillTriggered(QString skillId)" in gh,
              "S9-S01/★GameClient 有 skillTriggered 信号")
    # ★按函数体定位，不用固定字符窗口：applyEvent 已接入手牌镜像/事件日志，
    #   函数体长度会随功能演进增长，固定 4000 字符窗口会把 emit 挤出去（假 FAIL）。
    blk = noc(func_body(gc, "void GameClient::applyEvent("))
    rep.check(bool(blk) and "emit skillTriggered(" in blk and "skill_id.empty()" in blk,
              "S9-S02/★applyEvent 在 skill_id 非空时 emit skillTriggered",
              fail_detail="只判'文件里有 skillTriggered'会被信号声明骗过（假 PASS）")
    mnc = noc(mn)
    rep.check("GameClient::skillTriggered" in mnc and 'slog("skill id=' in mnc,
              "S9-S03/★无头客户端打印 [s9] skill id=（黑盒判据来源）",
              fail_detail="只判'mn 含 skillTriggered 且含 slog(' 会被其它 slog 调用骗过")


def check_ci_observable(rep):
    """无头客户端必须可被黑盒观测（否则 E2E 断言要么假 PASS 要么永不可能过）"""
    rep.note("---- CI 可观测性（结构化进度输出）----")
    mn = rd("apps", "sgs_headless", "main.cpp")
    rep.check("slog(" in mn, "S9-M30/★有结构化输出函数 slog")
    rep.check("&GameClient::gameOver" in mn,
              "S9-M31/★main 连接 gameOver（否则结束事件无人打印）")
    # ★注意：前缀 "[s9] " 由 slog() 运行时统一添加，源码里只写消息体，
    #   断言须按源码形态判，否则永远 FAIL（源码里搜不到拼接后的串）。
    # ★判 std::printf("[s9] ") 这段代码本身，不能只判 '"[s9] "' 字面量：
    #   上方注释里也写了 "[s9] "，只判字面量会被注释骗过（变异测试实测漏检）。
    rep.check('std::printf("[s9] ")' in mn,
              "S9-M32a/★slog 统一加 [s9] 前缀（运行时拼接，判代码非注释）")
    rep.check('game_over winner_side=' in mn,
              "S9-M32/★打印 game_over winner_side（E2E 判据来源）")
    rep.check('ask type=' in mn,
              "S9-M33/★打印 ask type=（否则『无 10021』是假 PASS）")
    rep.check('finished rc=' in mn,
              "S9-M34/★打印 finished rc=（含 lastError）")
    rep.check('login ok=' in mn,
              "S9-M35/★打印登录结果")
    # ★被拒应答必须带 ask_type / ask_seq：否则黑盒只看到"有一个 10021"，
    #   无法定位是哪一条 Ask 被拒（H-05 正是靠 ask_type=17 才定位到的）。
    gcs = strip_comments(rd("modules", "game", "src", "game_client.cpp"))
    oar = func_body(gcs, "GameClient::onAnswerRsp")
    rep.check(bool(oar), "S9-M36a/★解析到 onAnswerRsp 函数体")
    rep.check("ask_type=" in oar and "ask_seq=" in oar,
              "S9-M36/★应答被拒时打印 ask_type/ask_seq（10021 定位判据）")


def check_gui_skeleton(rep):
    rep.note("---- GUI 骨架（A-2）----")
    rep.check(os.path.isfile(os.path.join(CLIENT, "apps", "sgs_qt", "main.cpp")),
              "S9-G01/★apps/sgs_qt/main.cpp 存在（缺失会导致 -DSGS_BUILD_QT_GUI=ON 配置失败）")
    rep.check(os.path.isfile(os.path.join(CLIENT, "apps", "sgs_qt", "qml", "main.qml")),
              "S9-G02/qml/main.qml 存在")
    top = rd("CMakeLists.txt")
    rep.check("option(SGS_BUILD_QT_GUI" in top, "S9-G03/★GUI 按 option 分段 find（C-4：未装 Qt Quick 也能配）")
    rep.check("SGS_CORE_DIR" in top, "S9-G04/★sgs_core 路径走变量（C-5）")


def check_hang_guards(rep):
    """★"跑完整局"类端到端挂死的三道防线（本轮实测缺陷，逐条由变异测试验证）。

    背景（真实故障）：端到端只看到 `login ok=1` 之后一路静默，直到看门狗 exit(3)。
    判据是**退出码本身**——若 waitTimer_ 已启动，应在 room-timeout(120s) 处
    fail→exit(1)；实测却是 watchdog(150s) exit(3)，说明 waitTimer_ 从未启动，
    即 RoomFlowDriver::onLoggedIn 根本没被调用。
    """
    rep.note("---- 挂死防线（E2E 静默挂死根因）----")
    mn  = strip_comments(rd("apps", "sgs_headless", "main.cpp"))
    rfs = strip_comments(rd("modules", "game", "src", "room_flow_driver.cpp"))
    aps = strip_comments(rd("modules", "game", "src", "auto_play_driver.cpp"))

    # ① 必须在 connectToServer 之前完成接线
    i_start = mn.find("flow.start(")
    i_conn  = mn.find("client.connectToServer(")
    rep.check(i_start > 0 and i_conn > 0 and i_start < i_conn,
              "S9-H01/★flow.start() 必须在 connectToServer 之前接线",
              "在 loggedInChanged 发射过程中才挂槽，新槽不会被本次发射调用"
              " → onLoggedIn 永不触发 → 不建房不开局 → 静默挂死"
              if not (i_start > 0 and i_conn > 0 and i_start < i_conn) else "")

    # ② start() 内必须有"已登录则补驱"兜底（定位到 start 函数体，非全文件）
    blk = func_body(rfs, "void RoomFlowDriver::start(")
    rep.check("loggedIn()" in blk and "onLoggedIn(true)" in blk,
              "S9-H02/★RoomFlowDriver::start 有『已登录则补驱』兜底",
              fail_detail="只判『文件含 onLoggedIn』会被真正的槽实现骗过（假 PASS）")

    # ③ DISCARD 必须回 chosen_cards（engine 侧按 cards 判定，只回下标 = 10021）
    #   ★必须从 onAsk 函数体开始找：文件里 ask_type_name() 也有一整串
    #     `case AskType::DISCARD:`，直接 find 会命中那里（定位错位 = 假判据）。
    i0 = aps.find("void AutoPlayDriver::onAsk")
    rep.check(i0 > 0, "S9-H03a/★解析到 AutoPlayDriver::onAsk 函数体")
    i = aps.find("case AskType::DISCARD:", i0)
    rep.check(i > i0, "S9-H03b/★在派发 switch 内解析到 DISCARD 分支")
    if i > i0:
        dblk = aps[i:i + 900]
        rep.check('ans[QStringLiteral("cards")]' in dblk
                  and 'ans[QStringLiteral("indices")]' not in dblk,
                  "S9-H03/★DISCARD 回 chosen_cards（非 indices，否则每次弃牌 10021）",
                  "engine.cpp: `if (ans.chosen_cards.size() < need) return false;`")

    # ④ 响应类（闪/杀/桃）同样要回卡牌本体
    j = aps.find("case AskType::RESPOND_SHAN:", i0)
    rep.check(j > i0 and "pickCard(0)" in aps[j:j + 900],
              "S9-H04/★RESPOND_* 回卡牌本体（pickCard，非下标）",
              "引擎按 ans.chosen_cards 判定是否打出，只回下标等于放弃响应")

    # ⑤ ★--max-rounds 的计数单位必须是**轮**（服务端 round_no 同尺），
    #    既不得按 Ask 条数计数（一条【南蛮入侵】给 8 个座位各发一条无懈询问，
    #    Ask≈轮×数十倍，200 的上限会在真实轮数个位数时先炸 exit(2)，
    #    把"服务端第 101 轮本会判平局"的正常长局误报成不收敛），
    #    也不得挂在 GameClient::turnChanged 上（applyStart/applySnapshot 也发它，
    #    重连快照会凭空多算一轮）。
    ep = func_body(aps, "void AutoPlayDriver::onEventPushed(")
    rep.check(bool(ep),
              "S9-H05a/★解析到 onEventPushed 函数体")
    rep.check("kEvtMessage" in ep and "round_start" in ep
              and 'QStringLiteral("value")' in ep and "r > roundCount_" in ep
              and "maxRoundsExceeded" in ep,
              "S9-H05/★轮次计数取服务端权威 round_start（MessageEvt.value，单调）",
              "onEventPushed 未取 round_start 的 round_no 或未发 maxRoundsExceeded")
    rep.check("kEvtTurnChange" not in ep and "turn_start" not in ep,
              "S9-H06/★不再按 TurnChange 数回合（引擎每回合 4 条 → 轮数×4）",
              "客户端自行复刻服务端回合计数规则会随引擎演进分叉")
    ob = func_body(aps, "void AutoPlayDriver::onAsk(")
    rep.check("++roundCount_" not in ob,
              "S9-H06b/★onAsk 不得按 Ask 条数累加轮次")
    st = func_body(aps, "void AutoPlayDriver::start(")
    rep.check("&GameClient::eventPushed" in st and "onEventPushed" in st,
              "S9-H07/★start() 已接线 eventPushed → onEventPushed（否则计数恒 0）")
    # ⑤b 服务端侧 liveness：锚点座位阵亡后必须重锚，否则 round_no 冻结、
    #     max_rounds 平局兜底（方案书 8.8）永不触发 → 残局僵持的对局永不终止。
    eng = strip_comments(rd("..", "sanguosha_cpp_plugin", "sgs_core", "src", "engine.cpp"))
    bt = func_body(eng, "void Engine::begin_turn()")
    rep.check(bool(bt), "S9-H07a/★解析到 Engine::begin_turn 函数体")
    i_anchor = bt.find("round_start_seat_")
    i_round = bt.find("++d.round_no")
    rep.check(i_anchor >= 0 and i_round > i_anchor
              and "alive" in bt[:i_round],
              "S9-H07b/★begin_turn 在递增 round_no 前重锚已阵亡的 round_start_seat_",
              "锚点阵亡后 round_no 冻结 → 回合上限失效 → 对局可能永不终止")

    # ⑥ ★全局看门狗必须是**活动复位**型：--room-timeout 只管"单个等待阶段"，
    #    而 --rounds 50 的连续对局总时长远超它（实测 >10 分钟）。旧实现
    #    singleShot(room-timeout+30) 只给进程 150 秒寿命，长跑必被 exit(3) 打死。
    rep.check(re.search(r"QTimer::singleShot\(\(p\.value\(\"room-timeout\"\)", mn) is None,
              "S9-H08/★看门狗不得是一次性 singleShot(room-timeout+30)（会打死多局长跑）",
              "main.cpp 仍用一次性 singleShot 作为全局兜底")
    rep.check("watchdog.setSingleShot(true)" in mn
              and mn.count("kickWatchdog") >= 4,
              "S9-H09/★看门狗为活动复位型（QTimer + 多处 kick）",
              "未找到可复位的 watchdog 计时器或复位点不足")
    for sig in ["&GameClient::eventPushed", "&GameClient::askReceived",
                "&RoomFlowDriver::progress"]:
        rep.check(sig in mn,
                  "S9-H10/★看门狗复位点覆盖 %s（对局中/阶段推进都有心跳）" % sig.split("::")[1])


# ===========================================================================
# 端到端
# ===========================================================================
# ---------------------------------------------------------------------------
# 抓 bug 能力建设（方案书 S9-后续）：SDK 覆盖 / 指定武将 / 录像与日志 / 批量判定
# ---------------------------------------------------------------------------
def check_bug_hunting(rep):
    print("---- 抓 bug 能力建设（SDK 覆盖 / 指定武将 / 批量判定）----")
    gc_h = rd("modules/game/include/game_client.h")
    gc_c = rd("modules/game/src/game_client.cpp")
    rfd_h = rd("modules/game/include/room_flow_driver.h")
    rfd_c = rd("modules/game/src/room_flow_driver.cpp")
    mn_c = rd("apps/sgs_headless/main.cpp")
    gc_h_nc = strip_comments(gc_h)

    # ============ S1-a：SDK 与业务解耦（Nakama 形态）============
    sdk_dir = os.path.join(CLIENT, "libs", "galaxy_client_sdk")
    sdk_src = ""
    for root, _dirs, files in os.walk(sdk_dir):
        for f in files:
            if f.endswith((".h", ".cpp")):
                sdk_src += io.open(os.path.join(root, f), encoding="utf-8").read()
    sdk_nc = strip_comments(sdk_src)
    # ★必须剥注释：galaxy_session.h 的注释里写了 "sanguosha"/"0x1000+" 字样，
    #   对原文判会恒真（变异测试已证实）。
    bad = [k for k in ("sanguosha", "sgs_core", "forced_heroes", "skill_db")
           if k in sdk_nc]
    rep.check(not bad, "S9-X01/★SDK 源码内不得出现业务关键字（Nakama 形态：与业务无关）",
              "命中：%s" % ", ".join(bad) if bad else "零命中（已剥注释）",
              "SDK 必须只做框架对接；业务语义全部落在 modules/game")
    # SDK 不得定义业务消息号（0x1000+）常量
    m = re.search(r"constexpr\s+\w+\s+\w*[Mm]sg\w*\s*=\s*0x1[0-9A-Fa-f]{3}", sdk_nc)
    rep.check(m is None,
              "S9-X02/★SDK 不得定义 0x1xxx 业务消息号常量（只认 7 个框架消息）",
              "命中：%s" % (m.group(0) if m else "无") if m else "无",
              "业务消息号属 modules/game，SDK 只提供 sendGameMessage(msgId,payload) 通用口子")
    # SDK 不得 include sgs_core
    inc = [ln.strip() for ln in sdk_nc.splitlines() if "#include" in ln]
    bad_inc = [ln for ln in inc if "sgs_core" in ln or "sanguosha" in ln]
    rep.check(not bad_inc,
              "S9-X03/★SDK 不得 include sgs_core 头（构建层解耦）",
              "命中：%s" % bad_inc if bad_inc else "无业务 include",
              "挂上即耦合：牵出独立建仓后 sgs_core 缺失会直接配置失败")
    # CMake 侧同样不得挂 sgs_core 路径
    # ★CMake 用 # 行注释（不是 //），故必须用 strip_shell_comments；
    #   我在 CMakeLists 里写了"sgs_core"字样解释为何删除，对原文判会恒真。
    sdk_cm = strip_shell_comments(rd("libs/galaxy_client_sdk/CMakeLists.txt"))
    rep.check("sgs_core" not in sdk_cm,
              "S9-X04/★SDK CMakeLists 不得挂 sgs_core include 路径",
              "无（已删除）" if "sgs_core" not in sdk_cm else "仍存在",
              "P-1：此前多挂三条路径而实际一个头文件都不包含，属残留耦合")

    # ============ S1-b：12 项缺失方法 + 3 项未处理推送 ============
    need_methods = [
        ("createNickname", "0x1000 昵称创建"), ("queryProfile", "0x1002 昵称/资料查询"),
        ("changeNickname", "0x1004 昵称修改"), ("listAnnouncements", "0x1020 公告列表"),
        ("getModeInfo", "0x1040 模式信息"), ("queryRoom", "0x1042 房间查询"),
        ("updateRoomConfig", "0x1046 房间配置"), ("kickPlayer", "0x104E 踢人"),
        ("debugEndGame", "0x104A 调试终局"), ("devPing", "0x14FF 连通测试"),
        ("setTrustee", "0x1204 托管"), ("queryLeaderboard", "0x1060 排行榜"),
    ]
    miss = [n for n, _d in need_methods
            if not re.search(r"\b%s\s*\(" % n, gc_h_nc)]
    rep.check(not miss, "S9-X05/★12 项缺失能力已补齐（方法真实声明，非注释）",
              "缺：%s" % ", ".join(miss) if miss else "12/12 齐备",
              "以服务端 kHandlerTable 注册项逐条比对得出")
    need_push = [("onAnnouncementChangedPush", "0x1022 公告变更"),
                 ("onLeaderboardRefreshedPush", "0x1062 榜单刷新"),
                 ("onGameLogPush", "0x1112 对局日志")]
    miss_p = [n for n, _d in need_push if not re.search(r"\b%s\s*\(" % n, gc_h_nc)]
    rep.check(not miss_p, "S9-X06/★3 项服务端推送已处理（此前收不到）",
              "缺：%s" % ", ".join(miss_p) if miss_p else "3/3 齐备",
              "推送不处理则客户端永远收不到对应通知")

    # ============ S1-c：5 项死代码已接线（有真实调用点）============
    # ★必须判"调用点"而非"定义"：定义一直都在，缺的是调用。
    dead = [("startGame", rfd_c), ("leavePveSession", rfd_c),
            ("requestDebugHero", rfd_c), ("requestDebugSeed", rfd_c),
            ("requestSnapshot", rfd_c)]
    no_call = []
    for name, src in dead:
        body = strip_comments(src)
        # 排除函数定义行本身：找 "client_->name(" 形式的调用
        if not re.search(r"client_->\s*%s\s*\(" % name, body):
            no_call.append(name)
    rep.check(not no_call,
              "S9-X07/★5 项死代码已接线（存在 client_->xxx() 真实调用点）",
              "未接线：%s" % ", ".join(no_call) if no_call else "5/5 已接线",
              "方法早已实现但零调用点 = 功能等于不存在")

    # ============ S2：指定武将 + 服务端种子 ============
    mn_nc = strip_comments(mn_c)
    cli_args = [a for a in ('"hero"', '"server-seed"', '"event-log"',
                            '"dump-heroes"', '"snapshot-interval"')]
    miss_a = [a for a in cli_args if a not in mn_nc]
    rep.check(not miss_a, "S9-X08/★CLI 新增参数已定义（hero/server-seed/event-log/dump-heroes/snapshot-interval）",
              "缺：%s" % ", ".join(miss_a) if miss_a else "5/5 齐备",
              "参数是黑盒入口；无入口则能力不可达")
    # --hero 必须校验 debug-tools（否则 0x120A 未注册 → 静默失效）
    hero_block = mn_nc
    rep.check("--hero requires --debug-tools" in hero_block,
              "S9-X09/★--hero 强制校验 --debug-tools（否则 0x120A 未注册、静默失效）",
              "已校验",
              "0x120A 仅在 debug_tools=true 时注册，未注册时服务端只打 WARN 并丢弃")
    # 武将必须在 startGame 之前注入（PREPARING 期）
    # ★必须带 "void " 前缀：文件里有 connect(...,&RoomFlowDriver::onPlayersUpdated) 语句，
    #   只 find 名字会命中该引用（位于定义之前），取到的是 startWait 的函数体 → 判据全错。
    body = strip_comments(func_body(rfd_c, "void RoomFlowDriver::onPlayersUpdated"))
    i_hero = body.find("requestDebugHero")
    i_start = body.find("client_->startGame()")
    rep.check(i_hero >= 0 and i_start > i_hero,
              "S9-X10/★指定武将注入在 startGame 之前（PREPARING 期 + 房主）",
              "顺序正确（hero@%d < startGame@%d）" % (i_hero, i_start),
              "★顺序错了就完全失效：服务端开局时才把 pending_debug_heroes_ 整体注入 forced_heroes")
    # 服务端侧：判定统一为 >= 0（P-5）
    pm = rdp("src/plugin_main.cpp")
    pm_nc = strip_comments(pm)
    n_ge0 = len(re.findall(r"dbg_seat\s*>=\s*0", pm_nc))
    n_gt0 = len(re.findall(r"dbg_seat\s*>\s*0", pm_nc))
    rep.check(n_ge0 >= 2 and n_gt0 == 0,
              "S9-X11/★插件侧 dbg_seat 判定统一为 >= 0（P-5，座位 0 不再误报 WARN）",
              ">= 0 出现 %d 次，> 0 出现 %d 次" % (n_ge0, n_gt0),
              "两处判定不一致（:1711 用 >=0、:2090 用 >0）会让座位 0 打误导性警告")

    # ============ S3：录像 6 类帧 + 事件日志双通道 ============
    rec = re.findall(r"recordFrame\(\s*(kMsg\w+)", strip_comments(gc_c))
    want = {"kMsgGameStart", "kMsgEventPush", "kMsgSnapshot",
            "kMsgSeatState", "kMsgAskPush", "kMsgGameOver"}
    lack = sorted(want - set(rec))
    rep.check(not lack,
              "S9-X12/★录像 6 类帧全部入录（GameStart/Ask/Event/Snapshot/SeatState/GameOver）",
              "缺：%s" % ", ".join(lack) if lack else "6/6 齐备",
              "缺 GameStart 就不知道座位↔武将映射，技能无法归因；缺 Snapshot 无法校验效果")
    rep.check("eventLogPath_" in strip_comments(gc_c) and "jsonLogPath_" in strip_comments(gc_c),
              "S9-X13/★事件日志双通道（jsonLog + eventLog 同时写）",
              "双通道已接线",
              "判定脚本需独立日志通道，避免与既有 json-log 用途混淆")
    rep.check('jsonLog(QStringLiteral("seat_hero")' in strip_comments(gc_c),
              "S9-X14/★记录座位↔武将映射（技能归因前提）",
              "已记录 seat_hero",
              "没有映射就无法判断某个技能是哪个武将放的")

    # ============ S4：批量编排 + 判定脚本 ============
    bp = rd("tests/batch_heroes.py")
    jp = rd("tests/judge.py")
    bp_nc = strip_comments(bp)
    jp_nc = strip_comments(jp)
    # ★不能只判"文件够长"：随便塞 100 行也能过。判它真有编排骨架。
    rep.check(re.search(r"random\.shuffle\s*\(", bp_nc) and "split_batches" in bp_nc,
              "S9-X15/★批量编排脚本存在（每轮 shuffle + 按批切分）",
              "shuffle + split_batches 齐备",
              "只判文件行数会被任意长文件骗过")
    # ★余数回补：必须判"补到 3 人"的算法，而非文件里出现过 == 2 / == 1
    rep.check(re.search(r"need\s*=\s*3\s*-\s*len\(batch\)", bp_nc) and "backfill" in bp_nc,
              "S9-X16/★最后一批不足 3 人时回补到 3 人",
              "backfill: need = 3 - len(batch)",
              "--expect-players 硬边界 [3,8]，1 人 2 人开不了局；"
              "只判 `== 2` 会被文件里任何比较骗过")
    rep.check('"--dump-heroes"' in bp_nc and '"--dump-skills"' in bp_nc,
              "S9-X17/★武将/技能数不硬编码（从客户端权威导出）",
              "动态导出 heroes + skills",
              "武将会扩充（当前 27），硬编码 27 会漏测新武将")
    # ★方案书 5.3：技能全集必须来自 --dump-skills（走 sgs_core），不能靠脚本读 JSON
    rep.check("skills_all" in jp_nc and "all_hero_skills = dumped" in jp_nc,
              "S9-X18/★判定全集取权威导出 --dump-skills（非脚本读 JSON）",
              "优先 skills_all.txt",
              "脚本解析 JSON 会与引擎实际数据脱节，字段改名即静默失真")
    # ★差集判定：必须真的做"全集 - 已触发"
    rep.check(re.search(r"all_hero_skills\s*-\s*touched", jp_nc),
              "S9-X19/★判定做全集与实际触发集的差集",
              "all_hero_skills - touched",
              "L3：从未触发过的技能几乎必是死钩子，是 bug 高发区")
    # 客户端不得内置判定（判"差集/未触发"这类判定语义，而非 judge 字样）
    gc_nc = strip_comments(gc_c)
    rep.check("untouched" not in gc_nc and "all_hero_skills" not in gc_nc,
              "S9-X20/★客户端只记录不判定（判定全部在脚本侧）",
              "客户端无差集/未触发判定",
              "判定规则会持续演进，放进客户端等于每次改判定都要重编译")

    # ============ S4-b：批量脚本可执行性（两个 P0 阻塞，源码核实）============
    # ① 必须传账号：不传则 login("") 必失败 → 不建房 → 挂死到看门狗
    #    ★注册用 --register 而非 --auto-register：后者会先试登录，一批 8 个
    #      新号产生 8 次失败，累积触发框架 IP 暴力破解阈值 → 1005 全席被拒。
    rep.check('"--user"' in bp_nc and '"--password"' in bp_nc
              and ('"--register"' in bp_nc or '"--auto-register"' in bp_nc),
              "S9-X21/★批量脚本传账号（否则登录失败必然挂死）",
              "user/password + register/auto-register 齐备",
              "client.login(\"\") 必然失败；此前脚本完全不可执行")
    # ② 普通场必须多进程：room_engine.cpp:610 要求 is_full()，单进程凑不满
    rep.check('"--room-role", "guest"' in bp_nc and 'range(1, n)' in bp_nc,
              "S9-X22/★普通场多进程（host + N-1 guest）",
              "host + guest 已接线",
              "★room_engine.cpp:610 `!is_full() || !all_ready()` → NotReadyToStart；"
              "单进程永远凑不满 8 人，只会挂到 room-timeout 被误计为崩溃")

    # ============ 红线：禁止 0 字节 payload（方案书 2.5）============
    dp = func_body(gc_c, "void GameClient::devPing")
    rep.check(re.search(r"put_u32\s*\(\s*b\s*,\s*1\s*,", strip_comments(dp)),
              "S9-X23/★devPing 必须带 req_id（禁止 0 字节 payload 红线）",
              "已带 req_id",
              "方案书 2.5 红线：空 payload 进 onBeforeMessage 判为拦截 MsgIntercepted(3)，"
              "handler 根本不执行")
    # ★必须同时校验"选项注册"与"处理函数"：只判 `"dump-skills"` 会被任一处骗过
    #   （变异测试已证实：删掉选项、只留 isSet 分支时断言仍绿）。
    rep.check('{"dump-skills"' in mn_nc and 'p.isSet("dump-skills")' in mn_nc,
              "S9-X24/★CLI --dump-skills 选项与处理函数齐备（方案书 5.3）",
              "选项 + isSet 处理均有",
              "L3 触达差集需要权威技能全集；脚本读 JSON 会与引擎数据脱节；"
              "只判字面量存在会被残留的半边实现骗过")

    # ============ 响应消息号约定：业务消息 0x1000+ 同号回复（非 +1）============
    #   galaxy_service.cpp:1533 `sendFrameToSession(session, msg_id, response_data)`
    #   —— 回的是**请求同一个 msg_id**。+1 只是框架自带消息（0x0020→0x0021）的约定。
    #   ★旧代码 kMsgPveCreateRsp=0x1051 / kMsgPveLeaveRsp=0x1053 → 响应永远收不到：
    #     sessionId_ 不落、失败码（10022 已在会话中）不报错，静默挂到看门狗。
    #     快乐路径之所以没暴露：0x104C evt_code=1 也会 emit pveSessionStarted，
    #     但那条路拿不到 code/session_id，错误被完全吞掉。
    gc_consts = {}
    for _m in re.finditer(r"constexpr\s+quint16\s+(kMsg\w+)\s*=\s*(0x[0-9A-Fa-f]+)",
                          strip_comments(gc_c)):
        gc_consts[_m.group(1)] = int(_m.group(2), 16)

    rep.check(gc_consts.get("kMsgPveCreateRsp") == 0x1050,
              "S9-X25/★PveCreateRsp 用请求同号 0x1050（非 +1 的 0x1051）",
              "实测 0x%04X" % (gc_consts.get("kMsgPveCreateRsp") or 0),
              "框架同号回复；用 0x1051 则 PveCreateRsp 永不触发，"
              "sessionId_ 不落、10022 等失败码被吞")
    rep.check(gc_consts.get("kMsgPveLeaveRsp") == 0x1052,
              "S9-X26/★PveLeaveRsp 用请求同号 0x1052（非 +1 的 0x1053）",
              "实测 0x%04X" % (gc_consts.get("kMsgPveLeaveRsp") or 0),
              "同上；0x1053 收不到离开响应")

    # 全局：任何 0x1xxx 的 *Rsp 常量，值必须等于同名请求常量（不得凭空 +1）
    bad_rsp = []
    for _name, _v in gc_consts.items():
        if not _name.endswith("Rsp") or not (0x1000 <= _v < 0x2000):
            continue
        base = _name[:-3]
        req_v = gc_consts.get(base)
        if req_v is not None and _v != req_v:
            bad_rsp.append("%s=0x%04X 但 %s=0x%04X" % (_name, _v, base, req_v))
    rep.check(not bad_rsp,
              "S9-X27/★所有业务响应常量与请求同号（无 +1 漂移）",
              "全部一致",
              "存在 +1 漂移：%s；业务消息响应同号，+1 会导致响应永远收不到" % "; ".join(bad_rsp))

    # ---- X28~X30：批量轮换的三个不变量（方案书第 4 章）----
    # ★判"参数被真正下发"，而非文件里出现过参数名（注释/帮助文案会骗过子串判据）
    rep.check('"--fixed-seed"' in bp_nc and re.search(r"seed\s*=\s*args\.fixed_seed", bp_nc),
              "S9-X28/★--fixed-seed 每局下发同一服务端种子（L5 确定性对拍前提）",
              "seed = args.fixed_seed or (轮次派生)",
              "只判参数名会被 --help 文案骗过；未下发则两次同种子对局不可复现，L5 失效")
    rep.check(re.search(r'"--strict",\s*action\s*=\s*"store_true"', jp_nc)
              and re.search(r"if\s+args\.strict\s+and\s+untouched", jp_nc),
              "S9-X29/★judge.py --strict 未触发技能非空时返回非零（CI 可拦截）",
              "--strict + untouched → 非零退出",
              "退出码恒 0 等于 CI 永远绿，死钩子不会被拦下")
    rep.check("args.rounds and round_no > args.rounds" in bp_nc,
              "S9-X30/★--rounds 0 = 无限跑（Ctrl-C 才停）",
              "rounds=0 不触发轮次上限",
              "写成 round_no >= args.rounds 会让 rounds=0 第一局就退出，无限跑失效")

    # ============ S4-d：L4/L5 判定层落地（方案书 §5.4 / §5.5）============
    # ★L5 的数据源：此前 applyEvent 只在 skill_id 非空时落日志，
    #   绝大多数 EventPush 未被记录 → "事件序列逐条全等"根本没有可比对的序列，
    #   L5 形同虚设。必须每条 EventPush 都记（skill 可为空）。
    rep.check(re.search(r'jsonLog\(QStringLiteral\("event"\)', gc_nc)
              and re.search(r'if\s*\(decoded\)\s*\{', gc_nc),
              "S9-X31/★applyEvent 记录每条 EventPush（L5 数据源）",
              'jsonLog("event", {seq,evt,seat,skill}) 在 decoded 分支内',
              "只记带 skill_id 的事件会让 L5 无序列可比，确定性对拍形同虚设")
    rep.check(re.search(r'def\s+run_l5\s*\(', jp_nc)
              and re.search(r'--compare', jp_nc)
              and re.search(r'first_bad', jp_nc),
              "S9-X32/★judge.py 实现 L5 确定性对拍（--compare）",
              "run_l5 + --compare + 首个不一致位置定位",
              "同 seed 两次事件序列不等即存在未受控随机源，是最有效的 bug 探测器")
    rep.check(re.search(r'def\s+run_l4\s*\(', jp_nc)
              and re.search(r'--golden', jp_nc),
              "S9-X33/★judge.py 实现 L4 黄金用例（--golden）",
              "run_l4 + --golden 断言期望事件序列",
              "L3 只证明触发了，不证明效果对；效果正确性必须靠黄金用例")
    rep.check(re.search(r'"--determinism",\s*action\s*=\s*"store_true"', bp_nc)
              and re.search(r'if\s+args\.determinism\s+and\s+not\s+args\.fixed_seed', bp_nc),
              "S9-X34/★--determinism 必须配 --fixed-seed（否则对拍无意义）",
              "--determinism 且 fixed_seed==0 → 报错返回 2",
              "两次用不同种子，比的是两局不同的对局，『比对通过』毫无意义")
    gf = os.path.join(HERE, "golden_cases.json")
    if os.path.isfile(gf):
        with open(gf, "r", encoding="utf-8") as f:
            gj = json.load(f)
        rep.check(isinstance(gj.get("cases"), list) and len(gj["cases"]) > 0,
                  "S9-X35/★黄金用例文件含 cases（L4 可执行）",
                  "cases 数=%d" % len(gj.get("cases", [])),
                  "空用例集会让 L4 恒通过，等于没做效果正确性判定")


def e2e(rep, args):
    rep.note("---- 端到端（无头客户端 + 服务端）----")
    if not args.headless or not os.path.isfile(args.headless):
        rep.skip("E2E/无头客户端", "未给 --headless 或文件不存在；先按文档 0.2 编译客户端再重跑",
                 required=True)
        return
    if not args.server_bin or not os.path.isfile(args.server_bin):
        rep.skip("E2E/服务端", "未给 --server-bin", required=True)
        return

    import socket
    srv = None
    t_srv0 = time.time()
    try:
        srv = subprocess.Popen([args.server_bin], cwd=args.cwd,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        ok = False
        for _ in range(150):
            try:
                s = socket.create_connection(("127.0.0.1", args.port), 0.5)
                s.close()
                ok = True
                break
            except Exception:
                time.sleep(0.2)
        t_srv = time.time() - t_srv0
        rep.check(ok, "E2E/服务端启动并监听 %d" % args.port,
                  "服务端启动耗时 %.2fs" % t_srv)
        if not ok:
            return

        user = "s9_%d@test.com" % int(time.time())
        # ★--json-log 提供第二条权威通道：即使 stdout 被截断，落盘日志仍可判读
        tmpd = tempfile.mkdtemp(prefix="s9e2e_")
        jlog = os.path.join(tmpd, "events.jsonl")
        # ★--record-dir：录制 .sgsr，供随后 --replay 逐帧对拍（方案书 12.5/12.6）
        #   录制与回放必须在同一次端到端里完成，否则"录像可回放"永远没有验证过。
        recd = os.path.join(tmpd, "rec")
        cmd = [args.headless, "--host", "127.0.0.1", "--port", str(args.port),
               "--user", user, "--password", "S9passw0rd!", "--auto-register",
               "--mode", "identity_pve", "--room-role", "host",
               "--expect-players", "3", "--rounds", "3",
               # 主动出牌后一局询问数远超旧的 200；上限仅防死循环，不限制正常对局。
               "--max-rounds", "20000", "--room-timeout", "120", "--auto-play",
               "--json-log", jlog, "--record-dir", recd]
        out = ""
        t_run0 = time.time()
        try:
            p = subprocess.run(cmd, cwd=os.path.dirname(args.headless) or ".",
                               timeout=args.timeout, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT)
            rc, out = p.returncode, (p.stdout or b"").decode("utf-8", "replace")
        except subprocess.TimeoutExpired:
            rep.check(False, "E2E/无头客户端跑完整局", "超时 %ds" % args.timeout)
            return
        t_run = time.time() - t_run0

        lines = [l for l in out.splitlines() if l.strip()]
        def dump(title, n=60):
            rep.note("---- %s（客户端输出最后 %d 行）----" % (title, min(n, len(lines))))
            for l in lines[-n:]:
                rep.note("  " + l)

        rcmean = {0: "正常", 1: "流程失败(wait timeout)", 2: "max-rounds 触发",
                  3: "看门狗超时"}.get(rc, "未知")
        rep.check(rc == 0, "E2E/★无头客户端跑完整局并正常退出",
                  "退出码=%d（%s）" % (rc, rcmean))
        # ★D-6 修正：客户端此前全程不打印，"无 10021" 在空输出下会 vacuously PASS
        #   （假 PASS）。必须先确认真的收到了 Ask 并应答过，那条断言才有意义。
        # ★驱动器是否真的被驱动过：证明 onLoggedIn 已触发（挂死根因的直接判据）
        _fl = [l for l in lines if "[s9] flow login ok ->" in l]
        rep.check(bool(_fl),
                  "E2E/★登录后立即驱动建房/建会话（onLoggedIn 已触发）",
                  "实测：%s" % _fl[0].strip() if _fl else "",
                  fail_detail="未观察到 [s9] flow login ok -> ... 说明 RoomFlowDriver 没被驱动，"
                              "后续一切断言都是在空集上判定（假 PASS）")
        ask_n = sum(1 for l in lines if "[s9] ask type=" in l)
        rep.check(ask_n > 0, "E2E/★确实收到 Ask 并进入对局（否则后续断言无意义）",
                  "实测 ask 次数=%d" % ask_n,
                  fail_detail="ask 次数=0 说明压根没开局，"
                              "此时『无 10021』是空集上的假 PASS")
        # ★不得在 ask_n==0 时判"无 10021"——那是空集上的假 PASS。
        if ask_n > 0:
            # ★只认错误日志行：`[s9] ask type=13 seq=10021` 的 Ask 序号也会
            #   命中裸子串 "10021"，把合法对局误判成非法应答（S9 实测）。
            rep.check("error code=10021" not in out,
                      "E2E/★全程无 10021（应答被判非法）",
                      "出现 10021 说明 AnswerReq 字段仍错位"
                      if "error code=10021" in out else "")
        else:
            rep.check(False, "E2E/★全程无 10021（应答被判非法）",
                      "ask 次数=0，无法判定该断言（拒绝在空集上假 PASS）")
        # ★D-6b：game_over 现在由 main.cpp 显式打印 [s9] game_over winner_side=N
        goline = [l for l in lines if "[s9] game_over" in l]
        rep.check(bool(goline),
                  "E2E/★收到对局结束（winner/game_over）",
                  "实测：%s" % goline[0].strip() if goline else "",
                  fail_detail="未观察到 [s9] game_over；退出码=%d（%s）" % (rc, rcmean))
        # 第二条通道：json-log 里也应有 game_over
        jtxt = ""
        if os.path.isfile(jlog):
            with open(jlog, "r", encoding="utf-8", errors="replace") as f:
                jtxt = f.read()
        rep.check(("game_over" in jtxt) if jtxt else False,
                  "E2E/★json-log 落盘含 game_over（双通道互证）",
                  "json-log 行数=%d" % len([l for l in jtxt.splitlines() if l.strip()]))
        # ---- 覆盖度：Ask 类型 / 技能触发（黑盒可观测的服务端功能面）----
        import re as _re
        ask_types = set()
        for l in lines:
            mm = _re.search(r"\[s9\] ask type=(\d+)", l)
            if mm:
                ask_types.add(int(mm.group(1)))
        # 17=HERO_PICK（选将）、13=USE_CARD（出牌）—— 对局骨架必经的两类
        for need, nm in ((17, "HERO_PICK(17) 选将"), (13, "USE_CARD(13) 出牌")):
            rep.check(need in ask_types,
                      "E2E/★Ask 类型覆盖含 %s" % nm,
                      "实测到的 Ask 类型=%s" % sorted(ask_types))
        skills = set()
        for l in lines:
            mm = _re.search(r"\[s9\] skill id=(\S+)", l)
            if mm:
                skills.add(mm.group(1))
        rep.check(len(skills) > 0,
                  "E2E/★对局中确有技能被触发（武将技能/卡牌技能）",
                  "触发到的技能=%d 种：%s" % (len(skills), sorted(skills)[:20]))
        rep.check("[s9] version_mismatch" not in out,
                  "E2E/★三版本全程一致（无 version_mismatch）",
                  "出现版本分叉" if "[s9] version_mismatch" in out else "")
        rep.check("[s9] fp_mismatch" not in out,
                  "E2E/★本地状态机与服务端快照 fp 全程一致",
                  "fp 漂移说明 applyEvent/applySeatState 漏处理"
                  if "[s9] fp_mismatch" in out else "")
        # ---- 无条件打印对局证据：供人工核对"端到端是否真跑完了一整局" ----
        # （PASS 时也打印，否则"全程绿灯"与"根本没跑"在观感上无法区分）
        expect_p = 3
        try:
            expect_p = int(cmd[cmd.index("--expect-players") + 1])
        except Exception:
            pass
        rep.note("---- 对局证据（核对端到端是否真跑完一整局）----")
        rep.note("  服务端启动耗时 = %.2fs；客户端运行耗时 = %.2fs（退出码 %d/%s）"
                 % (t_srv, t_run, rc, rcmean))
        rep.note("  game_over 行 = %s" % (goline[0].strip() if goline else "（无）"))
        rep.note("  Ask 次数 = %d；Ask 类型集合 = %s"
                 % (ask_n, sorted(ask_types)))
        rep.note("  技能触发 = %d 种：%s" % (len(skills), sorted(skills)[:20]))
        rep.note("  客户端日志总行数 = %d；json-log 行数 = %d"
                 % (len(lines), len([l for l in jtxt.splitlines() if l.strip()])))
        # ★对局实质内容下限：只被问 1~2 次就结束 = 对局异常短，"完整局"是假象
        rep.check(ask_n >= 3, "E2E/★对局有实质内容（Ask 次数 >= 3）",
                  "实测 Ask 次数=%d（下限 3）" % ask_n,
                  fail_detail="Ask 次数过少说明对局异常短（如刚开局就结束），"
                              "此时『跑完整局』是假象")
        # ★座位完整性：game_over 的 results 数应等于 expect-players
        _res = None
        for l in goline:
            mm = _re.search(r"results=(\d+)", l)
            if mm:
                _res = int(mm.group(1))
                break
        rep.check(_res == expect_p,
                  "E2E/★game_over 结果数 == expect-players（完整座位对局）",
                  "实测 results=%s，expect-players=%d" % (_res, expect_p),
                  fail_detail="不等说明对局未覆盖全部座位（有人中途掉线/未参与）")
        # ---- 录像录制 → 回放逐帧对拍（方案书 12.5 格式 / 12.6 验收）----
        # ★为什么必须端到端跑：此前只有 S9-R01~R04 四条静态检查（fmt_version、
        #   O_RDWR、回读重算 CRC、帧区边界），"录像能被正确回放"从未被执行验证过。
        #   这是黑盒完全可测的环节（录一局 → 回放 → 比对 state_fp），不应只靠静态。
        rep.note("---- 录像录制与回放对拍 ----")
        recs = []
        if os.path.isdir(recd):
            recs = sorted(os.path.join(recd, f) for f in os.listdir(recd)
                          if f.endswith(".sgsr"))
        rep.check(bool(recs),
                  "E2E/★对局录制成 .sgsr 落盘",
                  "实测录像数=%d：%s" % (len(recs), ", ".join(
                      os.path.basename(x) for x in recs[:3]) if recs else "无"),
                  fail_detail="未落盘任何 .sgsr：--record-dir 未接线，或 "
                              "openRecorder/closeRecorder 未被触发")
        if recs:
            rep.note("  录像文件 = %s（%d 字节）"
                     % (os.path.basename(recs[0]), os.path.getsize(recs[0])))
            try:
                rp = subprocess.run([args.headless, "--replay", recs[0]],
                                    cwd=os.path.dirname(args.headless) or ".",
                                    timeout=120, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT)
                rout = (rp.stdout or b"").decode("utf-8", "replace")
                rrc = rp.returncode
            except subprocess.TimeoutExpired:
                rep.check(False, "E2E/★录像回放完成", "回放超时 120s")
                rout, rrc = "", -1
            mf = _re.search(r"replay frames=(\d+) mismatch=(\d+)", rout)
            frames = int(mf.group(1)) if mf else None
            mism = int(mf.group(2)) if mf else None
            # ★空录像对拍必然 mismatch=0 → 退出 0，那是假 PASS，必须再卡帧数
            rep.check(frames is not None and frames > 0,
                      "E2E/★回放确有帧（0 帧的『对拍通过』是假 PASS）",
                      "实测 frames=%s" % frames,
                      fail_detail="frames 为 0 或解析不到 `replay frames=` 行；"
                                  "空录像退出码也是 0，仅看退出码会被骗过")
            rep.check(rrc == 0 and mism == 0,
                      "E2E/★录像回放逐帧 state_fp 全帧一致",
                      "实测 frames=%s mismatch=%s 退出码=%d" % (frames, mism, rrc),
                      fail_detail="mismatch>0 说明录制/回放的状态镜像不一致："
                                  "① SeatStatePush(0x1108) 是否入帧并重放；"
                                  "② Header.lord_seat 是否取真实主公位（非本人座位）")
            for l in [x for x in rout.splitlines() if x.strip()][-8:]:
                rep.note("  " + l)
        if t_run < 2.0:
            rep.note("  ★注意：客户端仅耗时 %.2fs 偏快，请以上方 Ask 次数与 "
                     "game_over 行为准，确认确实跑完一局而非空转退出。" % t_run)
        if rc != 0 or "[s9] game_over" not in out:
            dump("诊断")
            if jtxt:
                rep.note("---- json-log 最后 20 行 ----")
                for l in [x for x in jtxt.splitlines() if x.strip()][-20:]:
                    rep.note("  " + l[:300])
    except Exception as e:
        rep.skip("E2E/异常", "%s: %s" % (type(e).__name__, e), required=True)
    finally:
        if srv is not None:
            try:
                srv.terminate()
                srv.wait(timeout=10)
            except Exception:
                try:
                    srv.kill()
                except Exception:
                    pass


def main():
    ap_ = argparse.ArgumentParser()
    ap_.add_argument("--server-bin")
    ap_.add_argument("--cwd")
    ap_.add_argument("--headless")
    ap_.add_argument("--host", default="127.0.0.1")
    ap_.add_argument("--port", type=int, default=7777)
    ap_.add_argument("--timeout", type=int, default=300)
    args = ap_.parse_args()

    print("=" * 66)
    print("S9 阶段（客户端 SDK 与无头客户端）测试")
    print("=" * 66)
    rep = Report()
    for fn in (check_msg_ids, check_field_numbers, check_ask_types, check_codec_and_deps,
               check_session_and_flow, check_replay_and_cli, check_mock,
               check_login_flow, check_version_gate, check_skill_observable,
               check_ci_observable, check_gui_skeleton, check_hang_guards,
               check_bug_hunting):
        try:
            fn(rep)
        except Exception as e:
            rep.check(False, "%s 场景异常终止" % fn.__name__,
                      "%s: %s" % (type(e).__name__, e))
    e2e(rep, args)

    print("=" * 66)
    print("结果：%d 通过 / %d 失败 / %d 跳过" % (rep.npass, len(rep.fails), len(rep.skips)))
    if rep.skips:
        print()
        print("★必需项跳过（**跳过 ≠ 通过**，必须补跑）：")
        for n, w, r in rep.skips:
            if r:
                print("   - %s" % n)
                print("       %s" % w)
    if rep.fails:
        print()
        print("存在失败用例：")
        for f in rep.fails:
            print("   - %s" % f)
        return 1
    if any(r for _n, _w, r in rep.skips):
        print()
        print("无 FAIL，但存在必需项 SKIP，不算过关。")
        return 1
    print()
    print("S9 阶段全部测试通过。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
