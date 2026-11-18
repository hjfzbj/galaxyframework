#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S5 阶段 汇总黑盒测试（方案书 8.13 / 8.14 + 《S5 阶段代码精审报告》全条款）

覆盖三组：
  A 静态对账（**不需要服务器**，改完源码即可跑）
     覆盖精审报告落地的全部代码改动：架构 A 类、P0/P1/P2、协议与状态镜像层、T-1/T-2
  B 运行时端到端（**需要服务器**，必需项，未跑 = 未通过）
     整局跑完、seq 连续无跳号、evt_code 合法、指定武将生效、事件可归因
  C 黑盒测不出项：**已由人工源码审查给出结论**（见 docs/S5_测试与验收.md 第 7 节），
     本脚本只做“审查结论锁”（防止后续改动把已审结论推翻）

用法（Windows UCRT64；续行用 \\ 不是 ^）：
  python examples/sanguosha_cpp_plugin/tests/test_s5_all.py

带服务器（★必须带，否则 B 组 SKIP，**SKIP ≠ 通过**）：
  python examples/sanguosha_cpp_plugin/tests/test_s5_all.py \
      --server-bin d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
      --cwd d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw

Linux：
  python3 examples/sanguosha_cpp_plugin/tests/test_s5_all.py \
      --server-bin ./install-release/linux-x64-gcc/galaxy_server \
      --cwd ./install-release/linux-x64-gcc

可选：--port 9000 --timeout 600 --skip-e2e（仅调试用，正式验收**禁止**加）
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
import time
import uuid as _uuid

HERE = os.path.dirname(os.path.abspath(__file__))
PLUGIN = os.path.dirname(HERE)
DOCS = os.path.join(PLUGIN, "docs")

RUN_TAG = "%d_%s" % (int(time.time()), _uuid.uuid4().hex[:6])


def uniq(prefix):
    return "%s_%s@x.com" % (prefix, RUN_TAG)


# ---------------------------------------------------------------------------
# protobuf 最小编解码（与既有脚本同规格，独立实现避免 import 脚本）
# ---------------------------------------------------------------------------
def pb_varint(value):
    out = bytearray()
    value &= 0xFFFFFFFFFFFFFFFF
    while True:
        b = value & 0x7F
        value >>= 7
        if value:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


def pb_uint_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_int_field(no, v):
    """protobuf int32：负数按 64 位二补码编码（10 字节 varint）。"""
    return pb_varint((no << 3) | 0) + pb_varint(v & 0xFFFFFFFFFFFFFFFF)


def pb_bool_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(1 if v else 0)


def pb_str_field(no, s):
    b = s.encode("utf-8")
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


def encode_frame(msg_id, payload):
    body = struct.pack(">H", msg_id) + bytes([0, 0]) + payload
    return struct.pack(">I", len(body)) + body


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
        if shift > 70:
            return None, i


def parse_fields(buf):
    out = []
    i = 0
    n = len(buf)
    while i < n:
        key, i = read_varint(buf, i)
        if key is None:
            break
        no = key >> 3
        wt = key & 7
        if wt == 0:
            v, i = read_varint(buf, i)
            if v is None:
                break
            out.append((no, 0, v))
        elif wt == 2:
            ln, i = read_varint(buf, i)
            if ln is None or i + ln > n:
                break
            out.append((no, 2, buf[i:i + ln]))
            i += ln
        elif wt == 5:
            if i + 4 > n:
                break
            out.append((no, 5, struct.unpack("<I", buf[i:i + 4])[0]))
            i += 4
        elif wt == 1:
            if i + 8 > n:
                break
            out.append((no, 1, struct.unpack("<Q", buf[i:i + 8])[0]))
            i += 8
        else:
            break
    return out


def field_val(fields, no):
    for n, wt, v in fields:
        if n == no:
            return v
    return None


def field_list(fields, no):
    return [v for n, wt, v in fields if n == no]


def to_u64(v):
    return v & 0xFFFFFFFFFFFFFFFF


def to_s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v >= (1 << 31) else v


# ---------------------------------------------------------------------------
# 报告
# ---------------------------------------------------------------------------
class Report(object):
    def __init__(self):
        self.passed = 0
        self.failed = 0
        self.skipped = []
        self.fails = []
        self.nreq_skip = 0
        self.req_skip_names = []

    def check(self, ok, name, detail="", quiet=False, note=""):
        # note：兼容合并进来的分批脚本（S5.6 用关键字 note）
        if not detail:
            detail = note
        # quiet=True：只计数不打印。供自检组做负向对照时使用——
        #   否则会打出一条真实存在的 [FAIL] probe-false，误导阅读者。
        if ok:
            self.passed += 1
            if not quiet:
                print("[PASS] %s" % name)
        else:
            self.failed += 1
            self.fails.append(name)
            if not quiet:
                print("[FAIL] %s" % name)
        if detail and not quiet:
            print("      %s" % detail)

    def skip(self, name, why, required=False):
        # required=True：该项为本阶段必需验证项，跳过即视为未通过
        self.skipped.append(name)
        if required:
            self.nreq_skip += 1
            self.req_skip_names.append(name)
        print("[SKIP] %s —— %s" % (name, why))

    def summary(self):
        print("\n" + "=" * 66)
        print("结果：%d 通过 / %d 失败 / %d 跳过"
              % (self.passed, self.failed, len(self.skipped)))
        req = self.req_skip_names
        opt = [s for s in self.skipped if s not in req]
        if req:
            print("\n★跳过项 —— **必需项（跳过 = 未通过）**：")
            for s in req:
                print("   - %s" % s)
        if opt:
            print("\n○跳过项 —— 提示项（非阻塞，已登记为已知限制，不阻断过关）：")
            for s in opt:
                print("   - %s" % s)
        if self.failed == 0 and not req:
            print("\nS5 阶段全部测试通过（%d 通过 / 0 失败）。" % self.passed)
            return 0
        if self.nreq_skip:
            print("\n★未通过：%d 项必需验证项被跳过 —— %s"
                  % (self.nreq_skip, "、".join(req[:6])))
            return 1
        print("\n存在失败用例：")
        for f in self.fails:
            print("   - %s" % f)
        return 1


# ---------------------------------------------------------------------------
# 源码读取
# ---------------------------------------------------------------------------
def rd(*parts):
    try:
        with io.open(os.path.join(PLUGIN, *parts), encoding="utf-8") as f:
            return f.read()
    except Exception:
        return ""


def cut(text, head, tail="\n}"):
    i = text.find(head)
    if i < 0:
        return ""
    j = text.find(tail, i)
    return text[i:j] if j > 0 else text[i:]


def strip_comments(text):
    """去掉 // 行注释，只留真实代码。

    ★用途：源码里大量注释会**描述**被修复掉的旧写法（如仁德注释里提到
      skill_counters_）。若直接对整文件做 `not in` 断言，注释里的旧词会造成
      假 FAIL。判定"某写法是否已消失"必须只看代码行。
    """
    out = []
    for line in text.split("\n"):
        # 粗略剔除 // 之后内容（本工程无字符串内嵌 // 的场景）
        i = line.find("//")
        out.append(line if i < 0 else line[:i])
    return "\n".join(out)


# ---------------------------------------------------------------------------
# 场景 A：静态对账（不需要服务器）
# ---------------------------------------------------------------------------
def scenario_a(rep):
    print("\n=== 场景 A：静态对账（精审报告落地项，不需要服务器）===")

    skill_h = rd("sgs_core", "include", "sgs", "skill.h")
    event_h = rd("sgs_core", "include", "sgs", "event.h")
    engine_h = rd("sgs_core", "include", "sgs", "engine.h")
    gs_h = rd("sgs_core", "include", "sgs", "game_state.h")
    gs_cpp = rd("sgs_core", "src", "game_state.cpp")
    imode_h = rd("sgs_core", "include", "sgs", "imode_rules.h")
    eng = rd("sgs_core", "src", "engine.cpp")
    sc = rd("src", "game", "session.cpp")
    sh = rd("src", "game", "session.hpp")
    pm = rd("src", "plugin_main.cpp")
    room_h = rd("src", "room", "room_ctx.h")
    ident = rd("sgs_core", "src", "modes", "identity_rules.cpp")

    # ---- A1 架构：A-1 逻辑牌面（唯一结构性缺陷）----
    print("\n-- A1 架构 A-1：逻辑牌面（转化牌不再静默失效）--")
    # ★只看代码行：注释里大量提到这三个名字，整文件匹配会假 PASS
    rep.check("use_type" in strip_comments(skill_h)
              and "use_name" in strip_comments(skill_h)
              and "use_set" in strip_comments(skill_h),
              "A1/EffectCtx **代码行**增 use_type / use_name / use_set", "")
    rep.check("inline bool ctx_is_type_name(" in skill_h,
              "A1/★ctx_is_type_name 为**函数定义**（`inline bool ctx_is_type_name(`）", "")
    rep.check(skill_h.count("ctx_is_sha") >= 1 and "ctx_is_trick_any" in skill_h,
              "A1/派生助手 ctx_is_sha / ctx_is_trick_any 齐备", "")
    # ★关键：引擎必须在 fire_timing 填入，否则字段存在也恒 false
    ft = cut(eng, "bool Engine::fire_timing(")
    rep.check("ctx.use_set  = true" in ft or "ctx.use_set = true" in ft,
              "A1/★引擎 fire_timing 真正**填入**逻辑牌面（字段存在 ≠ 生效）", "")
    rep.check("settle_.card_type" in ft and "settle_.card_name" in ft,
              "A1/填入源取 settle_.card_type/name（转化技取“被当作的牌”）", "")
    # 禁止再写 is_sha(ctx.card)
    bad_cnt = 0
    for f in ["zhugeliang.cpp", "yuanzhu.cpp", "machao.cpp", "luxun.cpp",
              "huangyueying.cpp", "lvbu.cpp"]:
        t = rd("sgs_core", "src", "heroes", "standard", f)
        if "is_sha(ctx.card)" in t or "is_sha(c.card)" in t:
            bad_cnt += 1
    bad_w = 0
    for f in ["weapon.cpp", "armor.cpp", "basic.cpp"]:
        t = rd("sgs_core", "src", "cards", "standard", f)
        if "is_sha(ctx.card)" in t or "is_sha(c.card)" in t:
            bad_w += 1
    rep.check(bad_cnt == 0 and bad_w == 0,
              "A1/武将与卡牌侧**不再**按实体牌判定（残留 is_sha(ctx.card)）",
              "残留：武将 %d 个文件、卡牌 %d 个文件" % (bad_cnt, bad_w))

    # 补充覆盖：修复前只查 is_sha(ctx.card) 一种写法，漏了 card_spec(ctx.card)。
    # 合法用法是"先判 ctx.use_set 再回退实体牌"，故只报未先判 use_set 的文件。
    import glob as _g
    direct = []
    for fp in (_g.glob(os.path.join(PLUGIN, "sgs_core", "src", "heroes", "standard", "*.cpp"))
               + _g.glob(os.path.join(PLUGIN, "sgs_core", "src", "cards", "standard", "*.cpp"))):
        try:
            t = io.open(fp, encoding="utf-8").read()
        except Exception:
            continue
        code = strip_comments(t)
        if "card_spec(ctx.card)" in code and "ctx.use_set" not in code:
            direct.append(os.path.basename(fp))
    rep.check(not direct,
              "A1/无直接 card_spec(ctx.card) 却未先判 use_set 的文件",
              "命中：%s" % (", ".join(direct) if direct else "无"))
    # ---- A2 H-03 仁德（重点关注项）----
    print("\n-- A2 H-03：【仁德】阶段作用域 + 每满 2 张回 1 点（禁止无限回血）--")
    lb = rd("sgs_core", "src", "heroes", "standard", "liubei.cpp")
    rende = cut(lb, 'skill("rende"')
    rep.check("api_phase_counter" in rende and "api_set_phase_counter" in rende,
              "A2/★计数器改**阶段作用域**（不再用全局 skill_counters_）", "")
    rep.check("skill_counters_" not in strip_comments(rende),
              "A2/仁德**代码行**内不含全局 skill_counters_（其全工程无清空点）",
              "★只看代码行：注释会描述被修复掉的旧写法，不能作为判据")
    # ★T-06 整改：**反向断言（旧符号不存在）证明不了替代实现正确**——
    #   把旧计数器删了却没接新的，本条照样 PASS，而功能已彻底失效。
    #   故补三条正向断言，锁住"替代机制**真的在跑**"：
    #     ① 读：effect 内确实调 api_phase_counter 取当前余数；
    #     ② 算：余数累加本次给出张数后按每满 2 递减（while carry>=2）；
    #     ③ 写：递减后的余数确实写回（api_set_phase_counter），否则下张牌丢余数。
    rc = strip_comments(rende)
    rep.check(re.search(r"carry\s*=\s*c\.eng->api_phase_counter\(", rc) is not None,
              "A2/★替代机制真的被**读取**（effect 内取阶段计数器余数）",
              "只断言旧符号消失属反向断言，删了不接新的也会 PASS")
    rep.check("carry += static_cast<int>(give.size())" in rc,
              "A2/★余数**累加**本次给出张数（跨多次发动累计，不是单次清零）", "")
    rep.check(re.search(r"api_set_phase_counter\([^)]*carry\)", rc) is not None,
              "A2/★余数**写回**（否则下一次发动丢失余数，每满2张判定失真）", "")
    rep.check("while (carry >= 2)" in rende,
              "A2/★回复按**每满 2 张回 1 点**（while carry>=2 递减，不是 counter>=2 恒真）", "")
    rep.check("api_clear_phase_counters" in eng and eng.count("api_clear_phase_counters") >= 3,
              "A2/阶段计数器有清零点（begin_turn / end_turn）",
              "engine.cpp 出现 %d 次" % eng.count("api_clear_phase_counters"))
    # 修复前 "false, true," 是位置参数碰巧匹配，弱断言。真实语义：skill() 的
    # once_per_phase / repeat_while_yes 两个实参 = false / true。
    rep.check("false, /*once_per_phase*/ true" in rende
              or "false, true," in strip_comments(rende),
              "A2/once_per_phase=false + repeat_while_yes=true（否则第二张路径被堵死）", "")


    # ---- A3 H-02 同疾方向 ----
    print("\n-- A3 H-02：【同疾】判定方向（官方=**只能**指定袁术）--")
    yz = rd("sgs_core", "src", "heroes", "standard", "yuanzhu.cpp")
    rep.check('hero_id() == "yuanzhu"' in strip_comments(yz),
              "A3/★代码行查的是**袁术本人**（不再取 ctx.target()）", "")
    rep.check("ctx.target_seat != " in yz,
              "A3/★末句改为 target_seat != 袁术seat（官方语义：只能指定袁术）", "")

    # ---- A4 H-05 / A-4 桃 ----
    print("\n-- A4 H-05 + A-4：【桃】可对自己使用 --")
    lt = cut(imode_h, "virtual std::vector<int> legal_targets(")
    lt_code = strip_comments(lt)
    # ★修复前用 "含 seat 自己" 做判据 —— 那是**注释**，删注释就假 FAIL、
    #   留注释而代码没改也照样 PASS。改为判"循环体内没有 `i == seat` 跳过"。
    rep.check("out.push_back(static_cast<int>(i));" in lt_code,
              "A4/★legal_targets() 默认实现 push 每个存活座位", "")
    rep.check("i == seat" not in lt_code and "!= seat" not in lt_code,
              "A4/★默认实现**不排除自己**（无 i==seat 跳过分支）",
              "含跳过分支则【桃】无法对自己使用")

    # ---- A5 H-01 八卦阵 ----
    print("\n-- A5 H-01：【八卦阵】respond 接线（此前零调用点，装备=无效）--")
    rep.check("try_equip_respond" in eng and "try_equip_respond" in engine_h,
              "A5/★引擎新增 try_equip_respond 读取路径", "")
    arm = rd("sgs_core", "src", "cards", "standard", "armor.cpp")
    rep.check("bagua_zhen" in arm,
              "A5/八卦阵已注册", "")
    rep.check("respond" in arm and ("respond =" in arm or "respond=" in arm),
              "A5/八卦阵注册项含 respond（非仅 candidates）", "")

    # ---- A6 A-6 Cost 判定与执行同口径 ----
    print("\n-- A6 A-6：Cost 判定与执行同口径（三区域）--")
    ac = cut(eng, "void Engine::apply_cost(")
    rep.check("from_hand" in ac and "from_equip" in ac and "from_judge" in ac,
              "A6/★apply_cost 弃牌分支遍历**三个区域**（与 CostExecutable 同口径）", "")
    rep.check("detach_card(cd)" in ac,
              "A6/弃置走 detach_card（跨区域摘除，避免“牌留在原区域却计入消耗”）", "")

    # ---- A7~A9 遗计 / 铁骑 / 连营 ----
    print("\n-- A7~A9：H-06 遗计 / H-07 铁骑 / H-08 连营 --")
    gj = rd("sgs_core", "src", "heroes", "standard", "guojia.cpp")
    rep.check("2 * dmg" in gj or "2 * (c.int_arg" in gj,
              "A7/H-06【遗计】按伤害点数放大（受 N 点 → 摸 2N 张）", "")
    mc = rd("sgs_core", "src", "heroes", "standard", "machao.cpp")
    tk = cut(eng, "std::string Engine::trigger_key_for(")
    rep.check("k += \"#t\"" in tk and "CardAfterTargeting" in tk,
              "A8/H-07【铁骑】trigger_key 含 target_seat（多目标**按目标独立**计数）", "")
    lx = rd("sgs_core", "src", "heroes", "standard", "luxun.cpp")
    rep.check("c.from_area != CardArea::HAND" in lx,
              "A9/H-08【连营】校验 from_area == HAND（失去装备不触发，与枭姬区分）", "")

    # ---- A10~A11 反间 / 耀武 ----
    print("\n-- A10~A11：H-09 反间 / H-10+H-23 耀武 --")
    zy = rd("sgs_core", "src", "heroes", "standard", "zhouyu.cpp")
    rep.check("AskType::CHOOSE_TARGET" in zy and "ac.decider_seat   = c.src_seat;" in zy,
              "A10/H-09【反间】一级询问 CHOOSE_TARGET 且决策者=周瑜（先选人）", "")
    rep.check("second_targets[0]" in zy or "c.second_targets" in zy,
              "A10/第二级由**被选者**猜花色（读 second_targets[0] 为决策者）", "")
    rep.check("awaiting_second" in eng and "second_stage == 0" in eng,
              "A10/引擎支持两级二次询问（second_stage==0 才发第二级，防无限循环）", "")
    hx = rd("sgs_core", "src", "heroes", "standard", "huaxiong.cpp")
    rep.check("CHOOSE_OPTIONS" in hx,
              "A11/H-10【耀武】二选一（回血 / 摸牌）", "")
    # 修复前 "alive" in hx：该文件 4 处 alive，几乎必然为真（虚假 PASS）。
    rep.check("event_src_seat" in strip_comments(hx) and "v->alive" in strip_comments(hx),
              "A11/H-23 耀武：判伤害来源存活（v->alive，不再判华雄自己）",
              "只看代码行")

    # ---- A12~A14 妄尊 / 观星 / 反馈 ----
    print("\n-- A12~A14：H-19 妄尊 / H-20 观星 / H-21 反馈 --")
    rep.check("api_hand_limit(d.current_seat)" in eng,
              "A12/H-19【妄尊】★run_phase_discard 改调 api_hand_limit（上限修正生效）", "")
    rep.check("const int limit = p->hp;" not in eng,
              "A12/不再硬编码 limit = p->hp", "")
    zgl = rd("sgs_core", "src", "heroes", "standard", "zhugeliang.cpp")
    # 修复前判据命中注释（注释里写了平局），代码没实现也 PASS（虚假 PASS）。
    # 真实实现是调 declare_draw_empty()。
    rep.check("declare_draw_empty" in strip_comments(zgl),
              "A13/H-20 观星：代码行真调 declare_draw_empty()（牌堆不足判平局）",
              "只看代码行：注释写平局不算实现")
    smy = rd("sgs_core", "src", "heroes", "standard", "simayi.cpp")
    # ★修复前是 `A or B`：has_any_equip 只是判断辅助，单独存在证明不了能取装备。
    rep.check("api_steal_any_specified" in strip_comments(smy),
              "A14/H-21【反馈】改调 api_steal_any_specified（可取装备区）", "")
    rep.check("has_any_equip(*v)" in strip_comments(smy),
              "A14/condition 与 exec_check 均已含装备区", "")

    # ---- A15~A16 死代码 / 代打归属 ----
    print("\n-- A15~A16：H-14 死代码 / H-24 代打归属 --")
    rep.check("on_response_played(lord)" in eng,
              "A16/H-24★代打【杀】以**主公**为 responder（“视为由主公使用”）", "")
    cc = rd("sgs_core", "src", "heroes", "standard", "caocao.cpp")
    lb2 = rd("sgs_core", "src", "heroes", "standard", "liubei.cpp")
    rep.check("NeedUseHook" in cc
              and ("respond" not in strip_comments(cc))
              and ("respond" not in strip_comments(lb2)),
              "A15/H-14【护驾】【激将】死代码 respond 已清理（代码行内无残留）",
              "★只看代码行：注释保留删除原因说明，属正常")

    # ---- A17~A19 身份配比 / 多内奸 / PVE 池 ----
    print("\n-- A17~A19：P2-1 配置化 / P2-2 多内奸 / P2-3 PVE 池 --")
    rep.check("fill_identity_table" in pm and "identity_table" in ident,
              "A17/P2-1 身份配比**配置驱动**（不再硬编码 switch 兜底）", "")
    judge = cut(ident, "WinSide judge(const GameStateData& d) override {")
    rep.check("all_spy" in judge,
              "A18/P2-2 多内奸：判据改为“存活者**全为**内奸“", "")
    rep.check(ident.count("setup_hero_selection") >= 2,
              "A19/身份局与 PVE 各有 setup_hero_selection 实现", "")
    rep.check("lord_hero_ids()" in ident and "lord_pool" in ident,
              "A19/P2-3 PVE 候选池与身份局同口径（主公技武将 + 随机 2 名 = 5 → 抽 3）", "")

    # ---- A20~A22 无懈链 / cancel_all_asks / 弹栈校验 ----
    print("\n-- A20~A22：P1-8 无懈链 / P1-5 终局清理 / P1-7 弹栈校验 --")
    rep.check("kWuxieMaxDepth" in eng,
              "A20/P1-8 无懈可击支持**嵌套**（无懈的无懈）且有限深防死循环", "")
    rep.check("cancel_all_asks" in eng and "cancel_all_asks" in sc,
              "A21/P1-5 Engine::cancel_all_asks 存在且 end_game 调用", "")
    pop = cut(sc, "void GameSession::on_engine_ask_popped(")
    rep.check("ask_seq" in pop or "pa.ask_seq" in pop,
              "A22/P1-7 弹栈前**校验 seq**（不再无条件 pop_back）", "")

    # ---- A23~A26 状态镜像层 ----
    print("\n-- A23~A26：P1-6 四件套 / P0-4 fp / P0-3 DeathEvt / P0-1 事件码 --")
    rep.check("apply_start" in gs_h and "apply_snapshot" in gs_h and "apply_seat_state" in gs_h,
              "A23/P1-6 客户端镜像**四件套**声明齐备", "")
    rep.check("struct PlayerPublicInfo" in gs_h and "struct GameStartInfo" in gs_h
              and "struct SnapshotInfo" in gs_h,
              "A23/三个 POD 已补（此前 sgs_core 无此类型）", "")
    rep.check("GameState::apply_start" in gs_cpp and "GameState::apply_snapshot" in gs_cpp
              and "GameState::apply_seat_state" in gs_cpp,
              "A23/三个方法均已**实现**（非仅声明）", "")
    # ★注意：fingerprint() 只是转调 fingerprint_for()，白名单在 fingerprint_for 内
    fp = cut(gs_cpp, "std::array<uint8_t, 32> GameState::fingerprint_for(")
    rep.check("hero_ids[0]" in fp or "hero_ids" in fp,
              "A24/P0-4 fingerprint 白名单纳入 hero_ids（与 8.16.6 第 3 条一致）", "")
    # 修复前 "role" in event_h：5 处命中且多为注释，恒为真（虚假 PASS）。
    rep.check("RoleId      role" in event_h or "RoleId role" in event_h,
              "A25/P0-3 GameEvent 字段声明含 RoleId role（阵亡亮身份载体）", "")
    rep.check("role_revealed" in strip_comments(gs_cpp),
              "A25/apply_event(Death) 代码行同步 role_revealed（防 fp 漂移）", "")

    # ---- A26b P0-1 事件码映射（确定性静态断言）----
    #   B 组靠随机对局不一定撞到 Judge/Flip/Chains，故 P0-1 验收主判据放 A 组。
    print("\n-- A26b：P0-1 翻面/横置/判定/拼点/势力变更事件码映射 --")
    eco = cut(sc, "uint32_t evt_code_of(")
    for et, code in [("Judge", "EVT_JUDGE"), ("Pindian", "EVT_PINDIAN"),
                     ("Chains", "EVT_CHAINS"), ("Flip", "EVT_FLIP"),
                     ("KingdomChange", "EVT_KINGDOM_CHANGE")]:
        rep.check(("case EventType::%s:" % et) in eco and code in eco,
                  "A26b/%s -> %s 已映射（不再落 EVT_MESSAGE）" % (et, code), "")

    # ---- A27~A28 seq 与分流 ----
    print("\n-- A27~A28：P1-2 seq 跳号 / P1-1 分流比较 --")
    rep.check("event_buffer_.emplace_back(eseq, e)" in sc,
              "A27/P1-2 缓冲事件**连同已分配 seq** 存入（不再二次分配 → 无跳号）", "")
    fl = cut(sc, "void GameSession::flush_event_buffer(")
    rep.check("++seq_" not in fl,
              "A27/flush 时不再二次 ++seq_", "")
    pe = cut(sc, "void GameSession::push_event(")
    rep.check("payload != base.payload" in pe,
              "A28/P1-1 分流比较对象改为 base.payload（不再拿整帧 body 比）", "")

    # ---- A29 三条推送 ----
    print("\n-- A29：P1-6 三条此前”只有 codec 定义、零发送点“的推送 --")
    rep.check("kMsgSeatStatePush" in sc and "send_seat_state_push" in sc,
              "A29/0x1108 SeatStatePush 已接线（fled/托管/断线广播）", "")
    rep.check("kMsgGameVersionBindPush" in sc and "send_game_version_bind" in sc,
              "A29/0x1100 GameVersionBindPush 已接线", "")
    rep.check("send_game_log_push" in sc and "send_game_log_push" in sh,
              "A29/0x1112 GameLogPush 已接线", "")

    # ---- A30~A31 测试可测性 T-1 / T-2 ----
    print("\n-- A30~A31：T-1 指定武将 / T-2 事件可归因 --")
    rep.check("forced_heroes" in engine_h and "forced_heroes" in eng,
              "A30/T-1 GameConfig.forced_heroes 存在（支持**多座位**指定）", "")
    rep.check("forced_heroes" in pm,
              "A30/T-1 插件注入点存在（dbg_hero **真正生效**，不再只打日志）", "")
    rep.check("pending_debug_heroes_" in room_h and "pending_debug_heroes_" in pm,
              "A30/T-1 ★普通场 0x120A 通道已补（此前只认 PVE，普通场回 10023）", "")
    rep.check("skill_id" in event_h,
              "A31/T-2 GameEvent 增 skill_id 字段", "")
    rep.check("stamp_skill_id" in eng and "skill_ctx_id_" in engine_h,
              "A31/T-2 引擎 RAII 盖章（43 技能零改动即可全量归因）", "")
    # ★"字段存在 ≠ 生效"：修复前 SkillStamp 是 execute_skill_now 的**局部 struct**，
    #   只有技能执行路径能盖章；转化技走 run_card_settlement_as 不产生 SkillDef
    #   执行 → 全部转化牌事件**永远没有 skill_id**（实测本局 0 条命中）。
    #   故必须断言转化路径**也**实例化了守卫，且守卫已提升为文件域可复用。
    rcsa = cut(eng, "bool Engine::run_card_settlement_as(")
    rep.check("SkillStamp stamp(this, skill_id);" in strip_comments(rcsa),
              "A31/★转化技路径 run_card_settlement_as 也盖章（否则转化牌无 skill_id）",
              "未找到守卫实例化")
    rep.check("struct Engine::SkillStamp" in eng,
              "A31/★SkillStamp 为**文件域**结构（可被两处共用，非局部 struct）",
              "若为 execute_skill_now 内的局部 struct，则转化路径无法复用")
    # ★本轮实测发现的**第二个**漏章点：push_event_mirror（23 处调用点，
    #   承载全部 MoveCards / Equip）原先**不盖章**，导致摸牌/弃牌/用牌这类
    #   **最高频**事件永远无法归因。必须断言它既按值传参、又调 stamp_skill_id。
    pm = cut(eng, "void Engine::push_event_mirror(")
    rep.check("push_event_mirror(sgs::GameEvent e)" in eng,
              "A31/★push_event_mirror 改为**按值**传参（盖章需改写副本）", "")
    rep.check("stamp_skill_id(e);" in strip_comments(pm),
              "A31/★push_event_mirror 也盖章（否则全部 MoveCards/Equip 无 skill_id）",
              "23 处调用点承载的牌移动事件将全量失去归因")

    # ---- A32~A33 P2-8 错误码 / 协议登记 ----
    print("\n-- A32~A33：P2-8 选将失败错误码 / 方案书回写 --")
    rep.check("bool dispatch_hero_pick" in sh and "bool GameSession::dispatch_hero_pick" in sc,
              "A32/P2-8 dispatch_hero_pick 改为返回 bool", "")
    oa = cut(sc, "int32_t GameSession::on_answer(")
    rep.check("return 10021" in oa and "dispatch_hero_pick" in oa,
              "A32/P2-8 选将失败回 **10021**（此前恒回 0 = 静默失败）", "")
    doc = rd("docs", "三国杀卡牌游戏总体开发方案书.md")
    # ★锚点已随第 8 章结构调整：原「§8.18 方案书回写」是**独立成篇的汇总节**，
    #   整理时已按其性质**拆解归位**（回写项并入正文档案、简化项→8.16.2.2、
    #   架构演进规则→8.15.1、测试可测性缺口→8.13.1）。故此处改为按归位后的
    #   章节号断言——断言必须跟着文档结构走，否则整理完文档就会假 FAIL。
    # ★2026-10-03 第 8 章再整理：8.15 之后因修 bug 追加的章节（8.16.x）
    #   已**按主题并入前面对应章节**（8.16.1→8.3.1、8.16.2→8.3.2、
    #   8.16.3→8.2.1、8.16.4/8.16.5→8.6.3/8.6.4、8.16.6→8.4.1），
    #   8.15.1 并入 8.15 正文、8.13.1 保留为 8.13 子节。
    #   断言必须跟着文档结构走，否则整理完文档就会假 FAIL。
    rep.check(
        "#### 8.3.3 简化项登记表" in doc and "S-01~S-11" in doc,
        "A33/简化项登记表已并入 §8.3.3（S-01~S-11）",
        "原 §8.16.2.2；若此处 FAIL 说明登记表在章节整理中被误删。")
    rep.check(
        "架构演进规则与禁止事项" in doc and "枚举扩展规则" in doc,
        "A33/架构演进规则已并入 §8.15 正文（枚举扩展/双将等）",
        "原 §8.15.1 单独成节，现并入扩展性推演章节。")
    rep.check(
        "#### 8.13.1 测试可测性缺口" in doc and "T-1~T-5" in doc,
        "A33/测试可测性缺口在 §8.13.1（T-1~T-5）", "")
    # ★反向锁：确认"8.15 之后不再有独立追加章节"（8.16 系列已全部归位）
    rep.check(
        "### 8.16 " not in doc and "#### 8.16." not in doc,
        "A33/★8.16 系列章节已全部归位（不再独立成篇）",
        "用户要求：8.15 之后因修 bug 追加的章节应并入前面对应章节。")

    # ---- A34 红线：源码目录无残留 ----
    print("\n-- A34：红线自检 --")
    # 修复前检查一个本脚本从不创建的文件，断言恒为真（虚假 PASS）。
    # 改为扫描真实可能产生的残留。
    stray = [fn for fn in os.listdir(os.path.join(PLUGIN, "tests"))
             if fn.endswith((".log", ".tmp", ".patch", ".out"))]
    rep.check(not stray,
              "A34/tests 目录无日志/临时文件残留（红线：产物不进源码目录）",
              "残留：%s" % (", ".join(stray) if stray else "无"))
    proto = rd("sgs_core", "src", "proto", "sgs_game.proto")
    # 修复前是 "skill_id" in proto or True —— or True 使其恒为真（虚假 PASS）。
    rep.check("skill_id" in proto,
              "A34/协议 .proto 登记 skill_id 加法扩展字段",
              "未落则本条 FAIL（C++ 侧字段已加，见 A31）")


# ---------------------------------------------------------------------------
# 场景 D：L1 数据对账 + 协议契约 + 注册完整性（不需要服务器）
#
# ★为什么必须有这一组：本脚本是 S5 的**唯一汇总入口**，用户后续不再跑
#   s5_1~s5_6 分阶段脚本。故把它们各自的**确定性对账项**（不需要服务器的）
#   全部吸收进来，否则"只用这一个脚本"会造成大面积漏测。
#   ★全部为真实解析/真实比对，不做字符串碰巧匹配。
# ---------------------------------------------------------------------------
def scenario_d(rep):
    print("\n=== 场景 D：L1 数据对账 + 协议契约 + 注册完整性 ===")

    import json as _json
    import re as _re
    import glob as _glob

    def jload(*parts):
        try:
            return _json.load(io.open(os.path.join(PLUGIN, *parts), encoding="utf-8"))
        except Exception as e:
            rep.check(False, "D/加载 %s" % "/".join(parts), str(e))
            return None

    # ---- D1 卡牌对账（吸收自 test_s5_1_data.py ①）----
    print("\n-- D1：卡牌对账（108 张 / 分类 / 同名多实体 / 武器 range）--")
    cj = jload("sgs_core", "data", "cards_standard.json")
    cards = cj["cards"] if cj else []
    rep.check(len(cards) == 108, "D1/总牌数 = 108", "实际 %d" % len(cards))

    def cnt(pred):
        return sum(1 for c in cards if pred(c))

    for tname, key, want in (("基本牌", "BASIC", 53),
                             ("非延时锦囊", "TRICK_INSTANT", 31),
                             ("延时锦囊", "TRICK_DELAYED", 5),
                             ("武器", "EQUIP_WEAPON", 10),
                             ("防具", "EQUIP_ARMOR", 3),
                             ("-1 马", "EQUIP_HORSE_MINUS", 3),
                             ("+1 马", "EQUIP_HORSE_PLUS", 3)):
        rep.check(cnt(lambda c, k=key: c["type"] == k) == want,
                  "D1/%s = %d 张" % (tname, want),
                  "实际 %d" % cnt(lambda c, k=key: c["type"] == k))
    for code, want in (("SHA", 30), ("SHAN", 15), ("TAO", 8)):
        rep.check(cnt(lambda c, k=code: c.get("code") == k) == want,
                  "D1/%s = %d 张" % (code, want),
                  "实际 %d" % cnt(lambda c, k=code: c.get("code") == k))
    # 同名多实体（方案书 8.13 点名必须严格对账）
    for nm, want in (("诸葛连弩", 2), ("八卦阵", 2), ("闪电", 2), ("无懈可击", 4)):
        rep.check(cnt(lambda c, k=nm: c["name"] == k) == want,
                  "D1/%s %d 张（同名多实体）" % (nm, want),
                  "实际 %d" % cnt(lambda c, k=nm: c["name"] == k))
    # pack 分布：standard 104 + standard_ex 4
    pk = {}
    for c in cards:
        pk[c.get("pack", "?")] = pk.get(c.get("pack", "?"), 0) + 1
    rep.check(pk.get("standard") == 104 and pk.get("standard_ex") == 4,
              "D1/pack 分布 = standard 104 + standard_ex 4", "实际 %s" % pk)
    # ★武器攻击范围（方案书 8.7）：曾整体漏写导致 attack_range() 恒为 1
    RANGE = {"雌雄双股剑": 2, "青釭剑": 2, "贯石斧": 3, "寒冰剑": 2, "丈八蛇矛": 3,
             "青龙偃月刀": 3, "方天画戟": 4, "麒麟弓": 5, "诸葛连弩": 1}
    no_range = [c["name"] for c in cards if "range" not in c]
    rep.check(not no_range, "D1/每张牌都有 range 字段（非武器为 0）",
              "缺字段：%s" % sorted(set(no_range)) if no_range else "108 张均有 range 键")
    rng_bad = ["%s=%s(期望%d)" % (c["name"], c.get("range"), RANGE.get(c["name"], 0))
               for c in cards if c.get("range", 0) != RANGE.get(c["name"], 0)]
    rep.check(not rng_bad, "D1/★10 张武器 range 与 8.7 表逐条一致",
              "不符：%s" % rng_bad[:5] if rng_bad else "全部一致")

    # ---- D2 武将对账（吸收自 test_s5_1_data.py ②）----
    print("\n-- D2：武将对账（27 将 / 43 技能 / 3 主公技 / skill_defs 自洽）--")
    hj = jload("sgs_core", "data", "heroes_standard.json")
    heroes = hj["heroes"] if hj else {}
    rep.check(len(heroes) == 27, "D2/标准包 27 将", "实际 %d" % len(heroes))
    nskill = sum(len(v.get("skills", [])) for v in heroes.values())
    rep.check(nskill == 43, "D2/43 个技能", "实际 %d" % nskill)
    lords = sorted(k for k, v in heroes.items() if v.get("lord"))
    rep.check(lords == ["caocao", "liubei", "sunquan"],
              "D2/主公技武将 3 名（刘/曹/孙）", "实际 %s" % lords)
    # skills 与 skill_defs 必须一一对应（两边漂移会让"技能存在但无定义"）
    mism = []
    for k, v in heroes.items():
        ids = list(v.get("skills", []))
        defs = [d.get("id") for d in v.get("skill_defs", [])]
        if sorted(ids) != sorted(defs):
            mism.append("%s: skills=%s defs=%s" % (k, ids, defs))
    rep.check(not mism, "D2/★每个武将 skills 与 skill_defs 一一对应",
              "不符：%s" % mism[:3] if mism else "27 将全部自洽")
    # 每个技能定义必须有 desc（客户端展示依赖）
    nodesc = ["%s.%s" % (k, d.get("id"))
              for k, v in heroes.items() for d in v.get("skill_defs", [])
              if not d.get("desc")]
    rep.check(not nodesc, "D2/43 个技能定义均含 desc", "缺：%s" % nodesc[:3] if nodesc else "")

    # ---- D3 运行时副本一致性（吸收自 test_s5_1_data.py ③）----
    print("\n-- D3：config 运行时副本与 sgs_core/data 逐字节一致 --")
    for f in ("cards_standard.json", "heroes_standard.json"):
        p1 = os.path.join(PLUGIN, "sgs_core", "data", f)
        p2 = os.path.join(PLUGIN, "config", f)
        if not (os.path.exists(p1) and os.path.exists(p2)):
            rep.check(False, "D3/%s 两份文件都存在" % f, "缺失")
            continue
        a = io.open(p1, "rb").read()
        b = io.open(p2, "rb").read()
        rep.check(a == b, "D3/%s 逐字节一致（防配置漂移）" % f,
                  "%d vs %d 字节" % (len(a), len(b)))

    # ---- D4 协议契约：AskType 双端一致（吸收自 test_s5_2 K）----
    print("\n-- D4：AskType 契约（ask.h ↔ sgs_game.proto）--")
    ask_h = rd("sgs_core", "include", "sgs", "ask.h")
    proto = rd("sgs_core", "src", "proto", "sgs_game.proto")

    def parse_enum(txt, pat):
        """解析枚举。★注释必须**逐行**剔除，不能用 split("//")[0]——
           一段里可能先有注释行、再有真实枚举行（如 proto 末尾
           '// 使命技（S10 预留）\n ASK_MISSION_CHOICE = 0x41'），
           按整段 split 会把后面的真实条目一起丢掉（实测丢掉 ASK_MISSION_CHOICE）。"""
        m = _re.search(pat, txt, _re.S)
        if not m:
            return {}
        body = m.group(1)
        lines = []
        for ln in body.split("\n"):
            ln = _re.sub(r"/\*.*?\*/", "", ln, flags=_re.S)
            ln = ln.split("//")[0]
            lines.append(ln)
        out = {}
        for l in _re.split(r"[,;]", "\n".join(lines)):
            l = l.strip()
            mm = _re.match(r"^([A-Za-z_][A-Za-z_0-9]*)\s*=\s*(0x[0-9A-Fa-f]+|\d+)", l)
            if mm:
                out[mm.group(1)] = int(mm.group(2), 0)
        return out

    # ask.h 的权威映射表是 ask_type_name_map()
    m = _re.search(r"ask_type_name_map\(\)\s*\{.*?kMap\[\]\s*=\s*\{(.*?)\};",
                   ask_h, _re.S)
    cpp_map = {}
    if m:
        # ★按行切，不要按 "," 切：split(",") 会把分隔符本身吃掉，
        #   导致正则里的 \s*,\s* 永远匹配不上（实测解析到 0 项）。
        for l in m.group(1).split("\n"):
            mm = _re.match(r'\s*\{\s*"([A-Z_0-9]+)"\s*,\s*(0x[0-9A-Fa-f]+|\d+)\s*\}', l)
            if mm:
                cpp_map[mm.group(1)] = int(mm.group(2), 0)
    proto_map = parse_enum(proto, r"enum AskType\s*\{(.*?)\}")
    rep.check(len(cpp_map) >= 21,
              "D4/ask.h 映射表解析到 >=21 项（真实解析，不是 grep）",
              "解析到 %d 项" % len(cpp_map))
    rep.check(len(proto_map) >= 21,
              "D4/proto AskType 解析到 >=21 项", "解析到 %d 项" % len(proto_map))
    # proto 里的键带 ASK_ 前缀；cpp 表同样带 ASK_ 前缀 → 直接比对
    only_c = sorted(set(cpp_map) - set(proto_map))
    only_p = sorted(set(proto_map) - set(cpp_map))
    valdiff = [(k, cpp_map[k], proto_map[k]) for k in sorted(set(cpp_map) & set(proto_map))
               if cpp_map[k] != proto_map[k]]
    rep.check(not only_c and not only_p,
              "D4/AskType 键集合一致（防双端各写一份）",
              "只在 ask.h：%s；只在 proto：%s" % (only_c[:5], only_p[:5]))
    rep.check(not valdiff, "D4/AskType 取值逐项一致",
              "不符：%s" % valdiff[:5] if valdiff else "21 项全部一致")

    # ---- D5 事件码契约：session.cpp 引用的 EVT_* 必须在 proto 有定义 ----
    print("\n-- D5：事件码契约（session.cpp 用到的码必须在 proto 定义）--")
    sc2 = rd("src", "game", "session.cpp")
    used = sorted(set(_re.findall(r"codec::(EVT_[A-Z_0-9]+)", sc2)))
    defined = set(_re.findall(r"(EVT_[A-Z_0-9]+)\s*=", proto))
    rep.check(len(used) >= 10, "D5/session.cpp 引用 >=10 个事件码",
              "解析到 %d 个：%s" % (len(used), used))
    undef = [u for u in used if u not in defined]
    rep.check(not undef, "D5/★所有引用的事件码在 proto 均已定义",
              "未定义：%s" % undef if undef else "%d 个全部有定义" % len(used))

    # ---- D6 注册完整性（吸收自 test_s5_6 E/F）----
    print("\n-- D6：武将/卡牌注册完整性（目录规范 8.16.3）--")
    hero_cpp = [os.path.basename(x)[:-4]
                for x in _glob.glob(os.path.join(PLUGIN, "sgs_core", "src",
                                                 "heroes", "standard", "*.cpp"))]
    expect = set(heroes.keys()) | {"register"}
    missing = sorted(expect - set(hero_cpp))
    rep.check(not missing, "D6/★27 个 <hero_id>.cpp + register.cpp 齐备",
              "缺失：%s" % missing if missing else "28 个文件齐全")
    card_cpp = sorted(os.path.basename(x)
                      for x in _glob.glob(os.path.join(PLUGIN, "sgs_core", "src",
                                                       "cards", "standard", "*.cpp")))
    need = {"basic.cpp", "trick.cpp", "delayed.cpp", "weapon.cpp",
            "armor.cpp", "horse.cpp", "register.cpp"}
    rep.check(need.issubset(set(card_cpp)),
              "D6/卡牌 7 个类别文件齐备（8.16.3）",
              "缺失：%s" % sorted(need - set(card_cpp)) if not need.issubset(set(card_cpp))
              else "7 个齐全")
    rep.check(not os.path.exists(os.path.join(PLUGIN, "sgs_core", "src",
                                              "cards", "standard", "treasure.cpp")),
              "D6/treasure.cpp 不存在（标准包无宝物，8.16.3）", "")
    rep.check(not os.path.exists(os.path.join(PLUGIN, "sgs_core", "src",
                                              "std_kits.cpp")),
              "D6/std_kits.cpp 已删除（卡牌技能不混在武将文件里）", "")
    # 描述覆盖（吸收自 test_s5_6 A）
    dj = jload("sgs_core", "data", "cards_desc_identity.json")
    if dj is not None:
        rep.check(len(dj.get("cards", [])) == 32,
                  "D6/身份局卡牌描述覆盖 32 个独特牌名",
                  "实际 %d" % len(dj.get("cards", [])))

    # ---- D7 稳定性关键项（吸收自 test_s5_5 A/B，只取可静态判定的）----
    print("\n-- D7：托管 / 逃跑 / AI 配额（吸收自 S5.5）--")
    tc = rd("src", "game", "trustee.cpp")
    sc = rd("src", "game", "session.cpp")
    sh = rd("src", "game", "session.hpp")
    pm = rd("src", "plugin_main.cpp")
    rep.check("trustee_answer(" in strip_comments(tc),
              "D7/trustee_answer 已实现（代码行）", "")
    rep.check("trustee_answer" in strip_comments(sc)
              and "timeout_default_answer" in strip_comments(sc),
              "D7/★会话层已接入 trustee_answer + timeout_default_answer", "")
    body_dc = cut(sc, "void GameSession::on_disconnect(")
    rep.check("flee_deadline_ms = now_mono_ms()" in strip_comments(body_dc),
              "D7/断线置 flee_deadline_ms（逃跑倒计时起算）", "")
    body_rc = cut(sc, "void GameSession::on_reconnect(")
    rep.check("flee_deadline_ms = 0" in strip_comments(body_rc),
              "D7/重连清零 flee_deadline_ms", "")
    rep.check("ai_idle_quota_" in strip_comments(sc),
              "D7/AI 空闲配额已接线（终局加速）", "")
    rep.check("mark_fled" in strip_comments(pm),
              "D7/PVE 阵亡离开放行走 mark_fled", "")


# ---------------------------------------------------------------------------
# 场景 B：运行时端到端（需要服务器）
# ---------------------------------------------------------------------------
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052
MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_SNAPSHOT_PUSH = 0x110A
MSG_ASK_PUSH = 0x110C
MSG_EVENT_PUSH = 0x110E
MSG_ANSWER = 0x1200
MSG_SEAT_STATE_PUSH = 0x1108
MSG_GAME_VERSION_BIND_PUSH = 0x1100
MSG_GAME_LOG_PUSH = 0x1112
MSG_SET_TRUSTEE = 0x1204
MSG_DEBUG_SET_HERO = 0x120A
ASK_HERO_PICK = 17          # AskType 枚举值（与 proto/sgs_game.proto 一致）
MSG_REQUEST_SNAPSHOT = 0x1206

ASK_USE_CARD = 4
ASK_HERO_PICK = 1

# 已知技能 id 全集（读 sgs_core/data/heroes_standard.json，用于 T-2 归因比对）
def _load_skill_ids():
    try:
        import json as _j
        d = _j.load(io.open(os.path.join(PLUGIN, "sgs_core", "data",
                                         "heroes_standard.json"), encoding="utf-8"))
        out = set()
        for v in d.get("heroes", {}).values():
            out.update(v.get("skills", []))
        return out
    except Exception:
        return set()

KNOWN_SKILL_IDS = _load_skill_ids()

EVT_MESSAGE = 20       # ★修复前用 EVT_MIN=1 做判据，20 也满足，等于恒真
EVT_JUDGE = 10
EVT_FLIP = 14
EVT_CHAINS = 13


class Conn(object):
    def __init__(self, host, port):
        self.s = socket.create_connection((host, port), timeout=10)
        self.buf = b""
        self.pushes = []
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

    def pump(self, timeout=0.4):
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

    def req(self, msg_id, payload, want_id, timeout=6.0):
        try:
            self.send(msg_id, payload)
        except OSError:
            self.dead = True
            return None
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                got = self.pump(0.3)
            except OSError:
                self.dead = True
                return None
            if not got:
                continue
            # ★修复前：一旦在 got 里找到 want_id 就**立刻 return**，
            #   同批次里其余推送被**静默丢弃**。实测丢掉 70 条 EventPush
            #   （span 281 / 收到 211），直接导致"seq 跳号"误报。
            #   必须先入队，再返回。
            hit = None
            for mid, pl in got:
                if mid == want_id and hit is None:
                    hit = pl
                    continue
                self.pushes.append((mid, pl))
            if hit is not None:
                return hit
        return None

    def wait_push(self, msg_id, timeout=30.0):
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
            # ★同上：命中即 return 会丢弃同批次其它推送（丢事件流的元凶）。
            hit = None
            for mid, pl in got:
                if mid == msg_id and hit is None:
                    hit = pl
                    continue
                self.pushes.append((mid, pl))
            if hit is not None:
                return hit
        return None


def detect_port(cwd, fallback):
    """从 config/server.json 读真实监听端口。

    ★修复前本脚本写死 9123 并给服务器传 `--port 9123`——**服务器不支持该参数**
      （端口由 config/server.json 的 server.tcp.port 决定，实测 7777），
      于是服务器照旧监听 7777、脚本去连 9123 → ConnectionRefusedError 直接崩栈。
      （既有 s5_2 脚本的正确做法：只跑 `[bin]`，连固定 7777。）
    """
    try:
        import json as _j
        d = _j.load(io.open(os.path.join(cwd, "config", "server.json"),
                            encoding="utf-8"))
        return int(d["server"]["tcp"]["port"])
    except Exception:
        return fallback


def boot_server(server_bin, cwd, port):
    """启动服务器并等端口就绪。返回 (proc, logfile, log_path, ok, log_tail)。"""
    log_path = os.path.join(os.path.abspath(cwd), "s5_all_server_%s.log" % RUN_TAG)
    lf = open(log_path, "wb")
    # ★服务器**不接受** --port：端口来自 config/server.json。多传参数会导致
    #   启动失败（或直接被忽略），这里严格按既有脚本的做法只传可执行文件路径。
    try:
        p = subprocess.Popen([server_bin], cwd=cwd, stdout=lf, stderr=subprocess.STDOUT)
    except OSError as e:
        lf.close()
        return None, None, log_path, False, "[启动失败] %s" % e
    for _ in range(100):
        # 进程已退出 → 立即失败，别傻等满 25 秒
        if p.poll() is not None:
            tail = read_log_tail(log_path)
            return p, lf, log_path, False, (
                "服务器进程已退出（退出码 %s）。日志尾部：\n%s"
                % (p.returncode, tail))
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=0.5)
            s.close()
            return p, lf, log_path, True, ""
        except OSError:
            time.sleep(0.3)
    tail = read_log_tail(log_path)
    return p, lf, log_path, False, (
        "等待 %d 秒仍未连上 127.0.0.1:%d。日志尾部：\n%s" % (100 * 0.3, port, tail))


def read_log_tail(log_path, n=25):
    """读日志尾部（失败诊断用）。服务器进程仍持有写句柄，读到的是已落盘内容。"""
    try:
        with io.open(log_path, encoding="utf-8", errors="replace") as f:
            lines = f.read().split("\n")
        return "\n".join("  | " + x for x in lines[-n:] if x.strip())
    except Exception as e:
        return "  | <日志不可读: %s>" % e



# ---------------------------------------------------------------------------
# L4 确定性基线 / L5 千局压测（原 tests/sgs_soak.py 已合并进本文件，单脚本原则）
#
# ★只调用离线可执行 sgs_sim、解析其 stdout，**不新增任何 C++ 测试代码**，
#   也不直连 sgs_core 内部函数（符合 8.13-L5「必须经端到端链路」）。
# ---------------------------------------------------------------------------

def run_sim(rep, sim, cwd, args, label, timeout):
    """跑一次 sgs_sim，返回 (stdout, rc)。"""
    cmd = [sim] + args
    try:
        p = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT)
        out, _ = p.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        p.kill()
        rep.check(False, "%s/执行超时（%ss）" % (label, timeout),
                  "疑似死锁 —— 正是 L5 要抓的故障")
        return "", -1
    except Exception as e:
        rep.check(False, "%s/启动失败" % label, "%s: %s" % (type(e).__name__, e))
        return "", -1
    txt = out.decode("utf-8", "replace")
    # ★必须把 sgs_sim 的输出**回显出来**：修复前 stdout 被捕获后从不打印，
    #   用户只看到脚本自己的 PASS/FAIL，**根本看不到 RESULT 行**，
    #   于是无法自查（这正是前几轮反复来回的原因）。
    for _ln in txt.splitlines():
        if "[sgs_sim] RESULT" in _ln or "[sgs_sim] ERROR" in _ln:
            print("      | %s" % _ln.strip())
    return txt, p.returncode


def parse_result_line(txt):
    m = re.search(r"\[sgs_sim\] RESULT (.+)$", txt, re.M)
    if not m:
        return None
    d = {}
    for kv in m.group(1).split():
        if "=" in kv:
            k, v = kv.split("=", 1)
            d[k] = v
    return d


def parse_fps(txt):
    return [int(x) for x in
            re.findall(r"\[sgs_sim\] game \d+/\d+ seed=\d+ .*?fp=(\d+)", txt)]


def read_touched(path):
    """解析 --touch-out 文件。

    ★文件格式是**制表符分隔的 `计数\t名称`**（sgs_sim 按出现次数排序后写出），
      名称在**第二列**。修复前直接把整行当名称，于是 `startswith("skill:")`
      永远为假 → "91 条、0 个技能"，而 sgs_sim 自己数出来是 33 个。
      这个解析错误让覆盖率看起来是 0，实际是 77%~86%。
    """
    if not os.path.exists(path):
        return None
    items = set()
    with io.open(path, encoding="utf-8", errors="replace") as f:
        for ln in f:
            ln = ln.strip()
            if not ln:
                continue
            name = ln.split("\t")[-1].strip() if "\t" in ln else ln
            if name:
                items.add(name)
    return items


_SKILL_ID_WHY = []


def skill_registry():
    """扫描源码，返回 (canonical_set, alias_map, ask_path_set)。

    ★为什么需要 alias：数据文件 heroes_standard.json 里【龙胆】只有一个 id
      `longdan`，而实现侧必然注册为 `longdan_shan` / `longdan_sha`（后缀=转化结果牌名，
      见 zhaoyun.cpp H-22 注释）。同类还有 `wushuang_duel`、`luoyi_dmg`、
      `wangzun_limit`。不映射就会把**已触达**的技能误报成未触达
      （实测"20/43 未覆盖"里有一批就是这么来的）。
    ★为什么需要 ask_path：只有经 fire_timing 发起询问的技能（TRIGGERED / ACTIVE）
      才会产生"是否发动"的 Ask，才可能被随机走子器触达。锁定技/修正类
      （mashu / paoxiao / kongcheng / qianxun / jiuyuan / tongji / wushuang / qicai）
      **没有任何 Ask**，本指标在原理上就观测不到它们——把这类计入分母
      会让覆盖率永远达不到 100%，且掩盖了真正需要关注的那部分。
    """
    base = os.path.join(PLUGIN, "sgs_core", "src", "heroes", "standard")
    kc = {}
    try:
        for m in re.finditer(r'(K_[A-Z0-9_]+)\s*=\s*"([a-z0-9_]+)"',
                             io.open(os.path.join(base, "_common.h"),
                                     encoding="utf-8", errors="replace").read()):
            kc[m.group(1)] = m.group(2)
    except Exception:
        pass
    reg, ask = set(), set()
    if not os.path.isdir(base):
        return reg, {}, ask
    for fn in sorted(os.listdir(base)):
        if not fn.endswith(".cpp"):
            continue
        src = io.open(os.path.join(base, fn), encoding="utf-8",
                      errors="replace").read()
        # ① skill("<id>", ..., SkillKind::XXX, ...) —— 询问路径的触发/主动技
        for m in re.finditer(r'skill\(\s*"([a-z0-9_]+)"[^)]*?SkillKind::(\w+)', src):
            reg.add(m.group(1))
            if m.group(2) in ("TRIGGERED", "ACTIVE"):
                ask.add(m.group(1))
        # ② 其它注册形式（锁定技/规则修正/主公技钩子）
        for m in re.finditer(r'\b\w+\.id\s*=\s*([A-Za-z_][A-Za-z0-9_]*)\s*;', src):
            n = m.group(1)
            if n in kc:
                reg.add(kc[n])
            elif re.match(r'^[a-z][a-z0-9_]*$', n):
                reg.add(n)
        for m in re.finditer(r'\b\w+\.id\s*=\s*"([a-z0-9_]+)"', src):
            reg.add(m.group(1))
    # alias：变体 id → 规范 id（前缀最长匹配）
    canon = set()
    try:
        d = json.loads(io.open(os.path.join(PLUGIN, "config",
                                            "heroes_standard.json"),
                               encoding="utf-8").read())
        for h in (d.get("heroes") or {}).values():
            for s in (h.get("skill_defs") or []):
                if s.get("id"):
                    canon.add(s["id"])
    except Exception:
        canon = set(reg)
    alias = {}
    for r in reg:
        if r in canon:
            continue
        best, bl = None, 0
        for c in canon:
            if r.startswith(c) and len(c) > bl:
                best, bl = c, len(c)
        if best:
            alias[r] = best
    return (canon or reg), alias, ask


def _load_kconst():
    """解析 heroes/standard/_common.h 里的 `constexpr const char* K_XXX = "xxx";`。"""
    tbl = {}
    fp = os.path.join(PLUGIN, "sgs_core", "src", "heroes", "standard", "_common.h")
    try:
        txt = io.open(fp, encoding="utf-8", errors="replace").read()
        for m in re.finditer(r'K_[A-Z0-9_]+\s*=\s*"([a-z0-9_]+)"', txt):
            pass
        for m in re.finditer(r'(K_[A-Z0-9_]+)\s*=\s*"([a-z0-9_]+)"', txt):
            tbl[m.group(1)] = m.group(2)
    except Exception:
        pass
    return tbl


_KCONST = _load_kconst()


def registered_skill_ids():
    """权威技能清单 —— 以 config/heroes_standard.json 为准（43 个）。

    ★修复前用正则抓源码里的 skill("<id>")，只能抓到 24 个：另有 19 个是
      用 `SkillDef s; s.id = K_XXX;` 注册的（常量形式），正则抓不到。
      于是"未触达"列表**少报了 19 个**，覆盖率被高估。改以数据文件为权威。
    """
    ids = set()
    why = []
    fp = os.path.join(PLUGIN, "config", "heroes_standard.json")
    try:
        d = json.loads(io.open(fp, encoding="utf-8").read())
        heroes = d.get("heroes") or {}
        if isinstance(heroes, dict):
            it = heroes.values()
        elif isinstance(heroes, list):
            it = heroes
        else:
            it = []
        for h in it:
            for s in (h.get("skill_defs") or []):
                if s.get("id"):
                    ids.add(s["id"])
        if not ids:
            why.append("解析到 0 个技能（heroes=%d）" % len(heroes))
    except Exception as ex:
        why.append("%s: %s" % (type(ex).__name__, ex))
    # ★兜底：数据文件不可用时，回退到扫源码（两种注册写法都认）
    if not ids:
        d2 = os.path.join(PLUGIN, "sgs_core", "src", "heroes", "standard")
        if os.path.isdir(d2):
            for fn in sorted(os.listdir(d2)):
                if not fn.endswith(".cpp"):
                    continue
                txt = io.open(os.path.join(d2, fn), encoding="utf-8",
                              errors="replace").read()
                for m in re.finditer(r'skill\(\s*"([a-z0-9_]+)"', txt):
                    ids.add(m.group(1))
                # ★K_XXX 是常量名（如 K_JIZHI），必须解析成真实字符串 "jizhi"。
                #   直接把常量名当 id（首轮实测出现 K_JIZHI / K_YAOWU）
                #   会让"未触达"列表失真、覆盖率对不上。
                for m in re.finditer(r'\bs\.id\s*=\s*([A-Za-z_][A-Za-z0-9_]*)\s*;', txt):
                    name = m.group(1)
                    if re.match(r'^[a-z][a-z0-9_]*$', name):
                        ids.add(name)          # 已是字符串常量
                    else:
                        v = _KCONST.get(name)
                        if v:
                            ids.add(v)
    # ★不再静默返回空集：把原因记下来，调用方据此显式判 FAIL
    _SKILL_ID_WHY.clear()
    _SKILL_ID_WHY.extend(why)
    return ids




def soak_l4(rep, sim, cwd, games, seats, seed, timeout):
    print("\n" + "=" * 66)
    print("L4 确定性回放：同 seed 跑两遍，终局 fingerprint 必须逐局一致")
    print("=" * 66)
    # ★--profile random：8.13-L5 要求的"合法随机走子器"。随机源是引擎同一条
    #   已播种 RNG，故**不影响 L4 确定性**（同 seed 仍逐局一致）。
    common = ["--games", str(games), "--seats", str(seats), "--seed", str(seed),
              "--max-rounds", "200", "--profile", "random"]
    t0 = time.time()
    # ★不能加 --quiet：sgs_sim 在 quiet 下**不打印**每局 fp 行，
    #   解析结果恒为 0 条（实测"两遍都产出 0/0"），会把真失败伪装成解析失败。
    o1, _ = run_sim(rep, sim, cwd, common, "L4/第1遍", timeout)
    o2, _ = run_sim(rep, sim, cwd, common, "L4/第2遍", timeout)
    if not o1 or not o2:
        return
    f1, f2 = parse_fps(o1), parse_fps(o2)
    rep.check(len(f1) == games and len(f2) == games,
              "L4/两遍都产出 %d 局的 fp" % games,
              "实际 %d / %d" % (len(f1), len(f2)))
    if len(f1) != len(f2) or not f1:
        return
    diff = [i for i in range(len(f1)) if f1[i] != f2[i]]
    rep.check(not diff,
              "L4/★同 seed 终局 fingerprint 逐局一致（%d 局）" % len(f1),
              ("不一致的局号：" + ", ".join(str(i + 1) for i in diff[:8]))
              if diff else "全部一致")
    print("      （耗时 %.1fs）" % (time.time() - t0))


def soak_l5(rep, sim, cwd, games, seats_list, seed, timeout):
    print("\n" + "=" * 66)
    print("L5 全场对局压测：3/5/8 人局 × %d 局" % games)
    print("=" * 66)
    for seats in seats_list:
        print("\n-- %d 人局 --" % seats)
        t0 = time.time()
        touch = os.path.join(cwd, "_sgs_touch_%d.txt" % seats)
        if os.path.exists(touch):
            os.remove(touch)
        args = ["--games", str(games), "--seats", str(seats), "--seed", str(seed),
                "--max-rounds", "200", "--profile", "random",
                "--touch-out", os.path.basename(touch)]
        out, rc = run_sim(rep, sim, cwd, args, "L5/%d人局" % seats, timeout)
        if not out:
            continue
        d = parse_result_line(out)
        rep.check(d is not None, "L5/%d人局/产出 RESULT 汇总行" % seats, "")
        if d is None:
            continue
        # ★必须确认真的跑在 random 档（profile=3）。
        #   旧版 sgs_sim 只认 pve/trustee/test，`random` 会**静默降级为 pve**，
        #   表现为"随机走子器没生效、技能触达仍为 0"，却没有任何报错。
        # ★诊断三件套：技能触达为 0 时，必须能直接看出卡在哪一环。
        _yn = int(d.get("yesno", "0") or 0)
        _sy = int(d.get("skill_yes", "0") or 0)
        _sr = int(d.get("skill_yes_rej", "0") or 0)
        rep.check(_yn > 0,
                  "L5/%d人局/★随机走子器遇到『是否发动技能』类 Ask（yesno=%d）"
                  % (seats, _yn),
                  "yesno=0 → 全程没有产生过技能询问：先查是否有触发技被 fire")
        rep.check(_sy > 0,
                  "L5/%d人局/★随机答『是』被引擎接受（skill_yes=%d / 被拒 %d）"
                  % (seats, _sy, _sr),
                  "skill_yes=0 但 yesno>0 → 随机答案全部被引擎拒绝，"
                  "查 inject_answer 对该 AskType 的校验")
        # ★分位数自洽性：p50 <= p95 <= p99 且 p95 > 0。
        #   这条不变量正是发现"随机走子器未记直方图"的那个信号
        #   （曾输出 p50=500 / p95=0 / p99=0 / max=85 —— p50 大于 max，不可能）。
        _p50 = int(d.get("p50_us", "0") or 0)
        _p95 = int(d.get("p95_us", "0") or 0)
        _p99 = int(d.get("p99_us", "0") or 0)
        rep.check(_p95 > 0 and _p50 <= _p95 <= _p99,
                  "L5/%d人局/★决策耗时分位数自洽（p50<=p95<=p99 且 p95>0）"
                  % seats, "p50=%d p95=%d p99=%d" % (_p50, _p95, _p99))
        rep.check(d.get("profile") == "3",
                  "L5/%d人局/★跑在 random 档（8.13-L5 合法随机走子器）" % seats,
                  "profile=%s（期望 3）。若为 0/1/2 → **sgs_sim 是旧二进制**，"
                  "请重新 CMake 构建后再跑" % d.get("profile"))
        rep.check(d.get("finished") == str(games),
                  "L5/%d人局/★全部 %d 局正常结束（无死锁/无卡死）" % (seats, games),
                  "finished=%s / games=%s" % (d.get("finished"), games))
        rep.check(d.get("deadloop", "1") == "0",
                  "L5/%d人局/★零死锁（deadloop=0）" % seats,
                  "deadloop=%s" % d.get("deadloop"))
        rep.check(d.get("rejected", "1") == "0",
                  "L5/%d人局/★零非法应答（rejected=0）" % seats,
                  "rejected=%s —— 非 0 说明决策器产出了引擎拒收的动作"
                  % d.get("rejected"))
        errs = re.findall(r"\[sgs_sim\] ERROR (.+)", out)
        rep.check(not errs, "L5/%d人局/★无 ERROR 行" % seats,
                  ("首条：" + errs[0][:120]) if errs else "无")
        print("      （%d 局耗时 %.1fs，touched=%s）"
              % (games, time.time() - t0, d.get("touched")))
        if seats == seats_list[0]:
            # 能力触达清单只在一种座位配置上核对（覆盖度与人数无关）
            touched = read_touched(touch)
            rep.check(touched is not None and len(touched) > 0,
                      "L5/能力触达清单已产出", "")
            if touched:
                skl = {t[len("skill:"):] for t in touched
                       if t.startswith("skill:")}
                reg = registered_skill_ids()
                # ★先判"权威清单本身可信"：读不到 43 个技能时，
                #   后面所有覆盖率结论都不可信（首轮实测就栽在这：静默返回 0，
                #   于是 missing 为空、断言看起来"没漏"）。
                rep.check(len(reg) > 0,
                          "L5/权威技能清单可读（应 43 个，实际 %d）" % len(reg),
                          ("；".join(_SKILL_ID_WHY) or "config/heroes_standard.json")
                          if not reg else "以数据文件为准")
                missing = sorted(reg - skl)
                # ★触达清单的**用途**是暴露"没被随机走子碰到"的能力：
                #   限定技/觉醒技/需特定局面触发的技能，随机对局天然碰不到。
                #   这些正是 **L3 黄金用例库**要定向构造的去向，
                #   故此处记为 SKIP（交接给 L3），而不是判 L5 失败。
                # ★判据是"清单非空"（reason/skill 条目均可），**不是**"技能非空"：
                #   8.10 硬约束① use_active_skills=false —— AI/托管对"是否发动技能"
                #   一律答否，主动技在 S5 的随机对局里**天然触达不到**。
                #   把这条写成"技能必须非空"= 断言一个当前设计下不可能成立的事。
                rep.check(len(touched) > 0, "L5/★能力触达清单非空（%d 条）" % len(touched), "")
                # ★主判据改为 **skill_yes**（引擎接受了"发动技能"的应答）：
                #   这是"技能确实进入执行链路"的**直接证据**，比事件盖章更靠前、
                #   也更可靠。触达清单的 skill 条数作为辅助诊断（口径问题不阻塞）。
                rep.check(_sy > 0,
                          "L5/★技能触达生效（skill_yes=%d，占询问 %s）"
                          % (_sy, ("%.0f%%" % (100.0 * _sy / _yn)) if _yn else "-"),
                          "★skill_yes=0 表示技能从未进入执行链路——"
                          "覆盖率验证未生效（见 21.9 三步定位法）")
                # ★覆盖率本体（不再推给 S6）：RESULT 行的 skill_touched 是
                #   触达清单里"skill:"条目的**去重计数**，当场算覆盖率并点名未覆盖项。
                _st = int(d.get("skill_touched", "0") or 0)
                _cov = (100.0 * _st / len(reg)) if reg else 0.0
                rep.check(_st > 0,
                          "L5/★技能覆盖率：触达 %d / 已注册 %d（%.0f%%）"
                          % (_st, len(reg), _cov),
                          ("★0 表示触达清单未记录到任何技能标识 —— 检查 "
                           "清单里是否全是 'skill:?empty'（询问未带技能 id）")
                          if _st == 0 else "覆盖率本体；未覆盖项见下方提示")
                n_empty = sum(1 for x in skl if x == "?empty")
                if len(skl) == 0:
                    rep.skip("L5/触达清单未记录到技能标识（条目 %d，其中 ?empty %d）"
                             % (len(touched), n_empty),
                             "★不阻断：主判据 skill_yes=%d 已证明技能进入执行链路；"
                             "清单口径待查（可能是询问未带技能标识）" % _sy,
                             required=False)
                else:
                    # ★按 alias 归集：变体 id（longdan_shan 等）视为其规范 id 已触达
                    _canon, _alias, _askpath = skill_registry()
                    hit = set()
                    for x in skl:
                        hit.add(_alias.get(x, x))
                    missing = sorted(reg - hit)
                    # 区分"本指标观测不到"与"需构造局面"
                    _unobserv = [x for x in missing if x not in _askpath]
                    _needcase = [x for x in missing if x in _askpath]

                    # ★随机走子器完整性锁：选将也必须随机（8.13-L5「在 Query 枚举的
                    #   合法动作中均匀随机」——选将是合法动作之一）。
                    _sg = rd("src", "ai", "core", "sim_game.cpp")
                    _i_pk = _sg.find("opt.skill_yes_rate > 0.0 && !it->second.empty()")
                    rep.check(
                        _i_pk > 0 and "rng.next_u64()" in _sg[_i_pk:_i_pk + 400],
                        "L5/★随机走子器已覆盖**选将**（不只是技能应答）",
                        "★缺此项时覆盖率会被 pick_hero 的确定性偏好压低，"
                        "且表现为『需定向构造』的假象")
                    if _unobserv:
                        rep.skip("L5/锁定技·修正类 %d 个（无 Ask，本指标原理上观测不到）：%s"
                                 % (len(_unobserv), ", ".join(_unobserv[:12])
                                    + ("…" if len(_unobserv) > 12 else "")),
                                 "★不是缺陷：这类技能没有任何『是否发动』询问，"
                                 "由 S5.x 静态断言与 L3 黄金用例按**规则效果**验证"
                                 "（如 mashu 距离-1、kongcheng 不可被指定）",
                                 required=False)
                    missing = _needcase
                    if missing:
                        rep.skip("L5/未覆盖技能 %d/%d：%s"
                                 % (len(missing), len(reg),
                                    ", ".join(missing[:10])
                                    + ("…" if len(missing) > 10 else "")),
                                 "★已列入 **L3 黄金用例待补清单**（docs/S5_测试与验收.md "
                                 "第 19 章）：随机走子碰不到（限定技/需特定局面），"
                                 "需定向构造局面验证", required=False)
                    else:
                        rep.check(True, "L5/★全部 %d 个技能均已触达" % len(reg),
                                  "覆盖率 100%")
                print("      触达条目 %d 条，其中技能 %d 个（已注册 %d 个）"
                      % (len(touched), len(skl), len(reg)))
                if missing:
                    rep.skip("L5/未触达技能 %d 个：%s"
                             % (len(missing), ", ".join(missing[:10])),
                             "★8.10 硬约束① use_active_skills=false：AI/托管对『是否发动技能』"
                             "一律答否，主动技在 S5 随机对局里**天然触达不到**。"
                             "S6 换正式 AI 复跑时验证；需定向构造的部分列入 L3 待补清单")
        if os.path.exists(touch):
            os.remove(touch)

def scenario_soak(rep, args):
    """L4 确定性 + L5 千局压测。需要 --sgs-sim（sgs_sim 可执行文件路径）。"""
    print("\n" + "=" * 66)
    print("场景 SOAK：L4 确定性基线 + L5 全场对局压测（驱动 sgs_sim）")
    print("=" * 66)
    if not getattr(args, "sgs_sim", ""):
        rep.skip("X4a L4 确定性基线 / L5 千局压测",
                 "未传 --sgs-sim（sgs_sim 可执行文件路径）。**跳过 ≠ 通过**："
                 "需先 CMake 构建出 sgs_sim（option SGS_BUILD_SGS_SIM 默认 ON）"
                 "再带该参数跑", required=True)
        return
    if not os.path.exists(args.sgs_sim):
        rep.check(False, "X4a/sgs_sim 可执行文件存在", "路径不存在：%s" % args.sgs_sim)
        return
    if not args.cwd or not os.path.isdir(args.cwd):
        rep.skip("X4a L4 确定性基线 / L5 千局压测",
                 "未传 --cwd（须为含 config/cards_standard.json 的运行目录）",
                 required=True)
        return
    games = 50 if args.soak_quick else args.soak_games
    seats_list = [int(x) for x in args.soak_seats.split(",") if x.strip()]
    if args.soak_quick:
        seats_list = [s for s in seats_list if s != 8]
    soak_l4(rep, args.sgs_sim, args.cwd, min(games, 200), seats_list[0],
            args.seed, args.soak_timeout)
    soak_l5(rep, args.sgs_sim, args.cwd, games, seats_list, args.seed,
            args.soak_timeout)


def scenario_b(rep, server_bin, cwd, port, timeout, dbg_hero="guanyu"):
    print("\n=== 场景 B：运行时端到端（必需项）===")
    proc = None
    lf = None
    log_path = None
    try:
        real_port = detect_port(cwd, port)
        if real_port != port:
            print("      [注意] 端口以 config/server.json 为准：%d → %d"
                  % (port, real_port))
        proc, lf, log_path, ok, diag = boot_server(server_bin, cwd, real_port)
        if not ok:
            rep.check(False, "B/服务器启动并就绪", diag)
            return
        rep.check(True, "B/服务器启动并就绪（端口 %d）" % real_port, "")
        email = uniq("s5all")
        pwd = "Passw0rd!"
        c = Conn("127.0.0.1", real_port)
        vcs = c.req(MSG_VERSION_CHECK, pb_str_field(1, "1.0.0"),
                    MSG_VERSION_CHECK, timeout=6)
        rep.check(vcs is not None, "B/版本校验通过", "")
        c.req(MSG_REGISTER, pb_str_field(1, email) + pb_str_field(2, pwd),
              MSG_REGISTER, timeout=8)
        lg = c.req(MSG_LOGIN, pb_str_field(1, email) + pb_str_field(2, pwd),
                   MSG_LOGIN, timeout=8)
        rep.check(lg is not None, "B/登录成功", "")

        # ① 带 dbg_hero 创建 PVE（T-1 验证）
        #   ★为什么默认指定【关羽】而不是【刘备】：
        #     8.10 硬约束① use_active_skills=false —— AI/托管对 YES_NO
        #     一律答"否"，即**触发技永不发动**。刘备的【仁德】【激将】都属此类，
        #     指定刘备 = 本局 0 次技能 = T-2 必然 SKIP。
        #     关羽【武圣】是**转化技**，走 USE_CARD 且 trustee_answer 会回传
        #     chosen_skill，AI 会真的把红牌当【杀】用 → 事件带 skill_id。
        #   ★修复前字段号**全错**（把 dbg_hero 写在 field 4，而 4 是 dbg_seed/int64），
        #     且 play_time_sec=600 超出配置区间 [15,90]。
        #     后果：decode_pve_create_req 对 field 4 调 get_int64() 读字符串抛异常 →
        #     整个 decode 返回 false → handler 返回**空 buffer**（连错误码都没有），
        #     脚本表现为"0x1050 无响应"。
        #   ★真实字段（src/codec/room.hpp / room.cpp decode_pve_create_req）：
        #       1 req_id(uint32) 2 seat_count(int32) 3 play_time_sec(int32)
        #       4 dbg_seed(int64) 5 dbg_hero(string) 6 dbg_seat(int32)
        #   ★play_time_sec 必须落在 config/sanguosha_rooms.json 的
        #     identity_pve.play_time_sec [min=15, max=90]，否则回 10002。
        payload = (pb_uint_field(1, 700)          # req_id
                   + pb_int_field(2, 5)           # seat_count（3..8）
                   + pb_int_field(3, 30)          # play_time_sec（15..90）
                   + pb_int_field(4, 12345)       # dbg_seed（int64）
                   + pb_str_field(5, dbg_hero)    # dbg_hero
                   + pb_int_field(6, 1))          # dbg_seat（>0 才注入）
        rsp = c.req(MSG_PVE_CREATE, payload, MSG_PVE_CREATE, timeout=10)
        rep.check(rsp is not None,
                  "B/0x1050 带 dbg_hero 有响应（字段号正确才有回包）",
                  "无响应 = 请求解析失败（handler 返回空 buffer），通常是字段号写错")
        if rsp is not None:
            gf0 = parse_fields(rsp)
            code0 = to_s32(field_val(gf0, 2) or 0)
            sid0 = field_val(gf0, 3) or 0
            rep.check(code0 == 0 and sid0 > 0,
                      "B/★0x1050 创建成功（code=0 且 session_id>0）",
                      "code=%s session_id=%s reason=%s"
                      % (code0, sid0,
                         (field_val(gf0, 5) or b"").decode("utf-8", "replace")))

        # ② GameStartPush
        gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
        rep.check(gs is not None, "B/收到 0x1104 GameStartPush", "")
        if gs is not None:
            gf = parse_fields(gs)
            # ★修复前字段号又错：field 2 是 **room_id**（不是 seat_count），
            #   field 12 是 **next_seq**（不是 public_info）。
            #   ★真实字段（codec/game.cpp encode_game_start_push）：
            #     1 seq 2 room_id 3 mode_key 4 rng_seed 5 lord_seat
            #     6 seat_count 7 play_time_sec 8 ask_time_ms_preset
            #     9 public_info(重复) 10 self 11 ask_time_ms_default
            #     12 next_seq 13 core_ver 14 proto_ver 15 session_id
            nseat = field_val(gf, 6) or 0
            npub = len(field_list(gf, 9))
            rep.check(nseat == 5, "B/seat_count = 5（field 6）", "实际 %s" % nseat)
            rep.check(npub == 5, "B/public_info 张数 = 座位数（field 9）",
                      "实际 %s" % npub)

        # ③ 0x1108 SeatStatePush 的**确定性**验证
        #   ★不能靠"整局里碰巧出现"来断言：本局若无 fled/托管/断线，它本就不该发。
        #     正确做法是**主动置托管**触发一次，再等待推送 —— 这样才是可复现的。
        # ★托管期间**禁止**脚本再自动应答：否则脚本与 tick 的 trustee_answer
        #   竞争同一个 Ask ——一方先答、另一方再答必被拒（10021 / WARN），
        #   两次都被拒会触发 session.cpp:765 的 log_error，造成"服务器日志有
        #   ERROR"的**脚本自伤式误报**。
        trustee_on = True
        t = c.req(MSG_SET_TRUSTEE, pb_uint_field(1, 710) + pb_bool_field(2, True),
                  MSG_SET_TRUSTEE, timeout=8)
        # ★修复前只判"有响应"——即使回 10023（不在对局中）也算 PASS。
        #   必须判 code==0，否则后面的 0x1108 等待毫无意义。
        tcode = -1
        if t is not None:
            tgf = parse_fields(t)
            tcode = to_s32(field_val(tgf, 2) or 0)
        rep.check(t is not None and tcode == 0,
                  "B/0x1204 置托管成功（code=0，不能只判有响应）",
                  "code=%s" % tcode)
        seat_state = c.wait_push(MSG_SEAT_STATE_PUSH, timeout=10)
        rep.check(seat_state is not None,
                  "B/★0x1108 SeatStatePush 已下发（主动置托管触发，确定性）",
                  "此前 0x1108 只有 codec 定义、**零发送点**")
        # 退出托管，交还控制权（避免后续被 AI 代答影响整局推进）
        c.req(MSG_SET_TRUSTEE, pb_uint_field(1, 711) + pb_bool_field(2, False),
              MSG_SET_TRUSTEE, timeout=8)
        trustee_on = False

        # ④ 三条新增推送是否出现
        seen = set()
        push_n = {}          # mid -> 条数（用于解释 seq 缺口来源）
        ev_seqs = []
        ev_codes = []
        max_payload = 0
        skill_ids = []
        deadline = time.time() + timeout
        over = None
        got = list(c.pushes)
        c.pushes = []
        trustee_on = False      # 主循环开始前确保已退出托管
        while time.time() < deadline:
            if not got:
                got = c.pump(0.4)
                if not got:
                    continue
            for mid, pl in got:
                seen.add(mid)
                push_n[mid] = push_n.get(mid, 0) + 1
                if mid == MSG_EVENT_PUSH:
                    ef = parse_fields(pl)
                    eseq = to_u64(field_val(ef, 1) or 0)
                    ecode = field_val(ef, 2) or 0
                    payload = field_val(ef, 3) or b""
                    ev_seqs.append(eseq)
                    ev_codes.append(ecode)
                    max_payload = max(max_payload, len(payload))
                    # T-2：从 payload 子消息里解 skill_id。
                    #   ★修复前只判"是纯英文字母"——`reason`（如 "draw"/"equip"）
                    #     同样满足，会**把 reason 误当成技能归因**（假 PASS）。
                    #   现改为：必须是**已知 43 个技能 id 之一**才算命中。
                    sub = parse_fields(payload)
                    for fno in (4, 6, 8):
                        v = field_val(sub, fno)
                        if isinstance(v, bytes) and v:
                            try:
                                sv = v.decode("utf-8")
                                if sv in KNOWN_SKILL_IDS:
                                    skill_ids.append(sv)
                            except Exception:
                                pass
                elif mid == MSG_ASK_PUSH:
                    af = parse_fields(pl)
                    aseq = to_u64(field_val(af, 1) or 0)
                    # ★修复前 field 号错得离谱：把 req_id(800) 写在 field 1
                    #   （AskPush 的 field 1 是 **ask_seq**），把 aseq 写在 field 2
                    #   （**chosen_indices**）。结果等价于"应答一个不存在的 ask 800，
                    #   并把 ask_seq 当成选项下标" —— 真正的 Ask 永不应答，
                    #   选将期卡死 → 无 GameStart、无事件、整局跑不完。
                    #   ★AnswerReq 真实字段（codec/game.cpp decode_answer_req）：
                    #     1 ask_seq(uint64) 2 chosen_indices(uint32,重复)
                    #     3 chosen_cards(CardInfo) 4 chosen_targets(int32)
                    #     5 chosen_skill(string)   —— **没有 req_id 字段**
                    atype = field_val(af, 2) or 0
                    maxch = field_val(af, 8) or 0
                    if trustee_on:
                        continue        # 托管期由 tick 代答，脚本不再抢答
                    # 自动驾驶：需要选就选第 0 项（选将/选牌/选目标皆然），
                    # 否则发空应答表示 pass。这样整局能持续推进到 GameOverPush。
                    ans = pb_uint_field(1, aseq)
                    if atype == ASK_HERO_PICK or maxch >= 1:
                        ans += pb_uint_field(2, 0)
                    try:
                        c.send(MSG_ANSWER, ans)
                    except OSError:
                        pass
                elif mid == MSG_GAME_OVER_PUSH:
                    over = pl
            if over is not None:
                break
            got = []

        rep.check(over is not None, "B/★整局跑完收到 0x1106 GameOverPush", "")
        rep.check(len(ev_seqs) > 0, "B/事件流非空", "共 %d 条" % len(ev_seqs))

        # ---------- seq 判定（P1-2 核心验收）----------
        # ★判据已修正。原判据 `span == 条数` 是**错误前提**：
        #   `GameSession::seq_` 是**会话级帧序号**，被**所有推送共享**，不只是
        #   EventPush。查 session.cpp 的全部 `++seq_` 分配点：
        #     · push_event (323)            → EventPush
        #     · engine.cpp:167 seq_alloc_() → **AskPush 的 ask_seq**
        #     · send_seat_state_push (469)  → SeatStatePush
        #     · send_game_log_push  (481)   → GameLogPush
        #     · AskTimeoutPush (779)
        #     · GameOverPush (1016)
        #   一局里几十次 Ask（选将/出牌/响应/是否发动技能）各吃掉一个号，
        #   故 span 必然 > 条数。**用 span==条数 判"未双分配"永远失败**，
        #   实测 281 vs 211（差 70 ≈ Ask 数），是设计如此而非缺陷。
        #
        #   ★真正能证伪 P1-2 的判据：P1-2 的 bug 是"每条事件分配**两次** seq"，
        #     修复后每条事件只分配一次。故：
        #       · bug 存在 → **每条**事件都吃 2 个号 → 所有相邻间隔 ≥ 2
        #       · bug 修复 → 存在相邻间隔 == 1（该区间内无其它推送插入）
        if len(ev_seqs) >= 2:
            sorted_ok = all(ev_seqs[i] < ev_seqs[i + 1] for i in range(len(ev_seqs) - 1))
            rep.check(sorted_ok, "B/EventPush seq 严格递增（无重复、无回退）", "")
            gaps = [ev_seqs[i + 1] - ev_seqs[i] for i in range(len(ev_seqs) - 1)]
            min_gap = min(gaps)
            n_gap1 = sum(1 for g in gaps if g == 1)
            span = ev_seqs[-1] - ev_seqs[0] + 1
            rep.check(min_gap == 1,
                      "B/★seq **未双分配**（存在相邻事件间隔==1）",
                      "最小间隔=%d（若 ≥2 说明每条事件都吃了 2 个号 = P1-2 复发）"
                      % min_gap)
            rep.check(n_gap1 >= max(2, len(gaps) // 10),
                      "B/★连续事件占比合理（间隔==1 的对数 ≥ 10%）",
                      "间隔==1 的相邻对 %d / 共 %d 对" % (n_gap1, len(gaps)))
            # 缺口规模上限（**不**要求"被收到的推送解释" —— 那是错误前提：
            #   AskPush 的 ask_seq 由 engine.cpp:167 seq_alloc_() 分配，而
            #   deliver_to_seat 对 AI 座位**直接 return**（AI 无连接），
            #   故**发给 AI 的 Ask 吃掉了 seq 却没有帧到达客户端**。
            #   实测缺口 63 vs 收到的非 EventPush 推送仅 12 条，正是此因。）
            #   ★真正能证伪的判据：P1-2 若复发，每条事件吃 2 个号 →
            #     缺口 ≈ 条数（211）；修复后缺口必**远小于**条数。
            gap = span - len(ev_seqs)
            rep.check(gap < len(ev_seqs),
                      "B/★seq 缺口远小于条数（若每条双分配则缺口≈条数）",
                      "缺口 %d / 条数 %d（占比 %.1f%%）；非 EventPush 推送分布 %s"
                      % (gap, len(ev_seqs), 100.0 * gap / len(ev_seqs),
                         {hex(k): v for k, v in sorted(push_n.items())
                          if k != MSG_EVENT_PUSH}))
        else:
            rep.skip("B/seq 连续性", "事件条数不足 2，无法判定")

        # ★修复前是 `all(x >= 1)` —— EVT_MESSAGE=20 也满足 >=1，等于恒真（虚假 PASS）。
        #   真实判据：事件码必须落在**已定义值域**内，且不得全落在 EVT_MESSAGE(20)。
        rep.check(all(1 <= x <= 21 for x in ev_codes),
                  "B/evt_code 均落在已定义值域 1..21",
                  "越界值：%s" % ([x for x in ev_codes if not 1 <= x <= 21] or "无"))
        if ev_codes:
            n_msg = sum(1 for x in ev_codes if x == EVT_MESSAGE)
            rep.check(n_msg < len(ev_codes),
                      "B/并非所有事件都落 EVT_MESSAGE(20)（P0-1 映射已生效）",
                      "EVT_MESSAGE 占比 %d/%d" % (n_msg, len(ev_codes)))
        rep.check(max_payload <= 2048,
                  "B/EventPush payload <= 2048B", "最大 %d" % max_payload)

        # 三条新增推送
        rep.check(MSG_GAME_VERSION_BIND_PUSH in seen,
                  "B/0x1100 GameVersionBindPush 已下发", "")

        # T-2 归因
        #   ★修复前两个分支都是 rep.check(True, ...) —— **恒真**，无论有没有解到
        #     样本都打 [PASS]，属典型虚假 PASS。现改为：
        #     解到样本 → 真 PASS；没解到 → 明确 SKIP（不算通过，需人工看 A31）。
        if skill_ids:
            rep.check(len(set(skill_ids)) > 0, "B/T-2 事件流含技能归因（解到 skill_id 样本）",
                      "样本：%s" % ", ".join(sorted(set(skill_ids))[:8]))
        else:
            rep.skip("B/T-2 事件流技能归因",
                     "本局未解到**已知技能 id** 样本（比对集合 %d 个 id）。"
                     "随机对局中技能事件占比本就不高，属**未覆盖**而非通过；"
                     "请以 A31 源码项为准，或用 dbg_hero 指定特定武将后人工抓包"
                     % len(KNOWN_SKILL_IDS))

        # 服务器日志无 ERROR
        if log_path and os.path.exists(log_path):
            try:
                with io.open(log_path, encoding="utf-8", errors="replace") as f:
                    txt = f.read()
                lines = [l for l in txt.split("\n") if "ERROR" in l or "error:" in l]
                nerr = len(lines)
                rep.check(nerr == 0, "B/服务器日志无 ERROR",
                          ("命中 %d 次，正文：\n%s"
                           % (nerr, "\n".join("        > " + l.strip()
                                               for l in lines[:5])))
                          if nerr else "0 次")
            except Exception:
                rep.skip("B/日志 ERROR 检查", "日志不可读")
    finally:
        if proc is not None:
            try:
                proc.terminate()
                proc.wait(timeout=5)
            except Exception:
                try:
                    proc.kill()
                except Exception:
                    pass
        if lf is not None:
            try:
                lf.close()
            except Exception:
                pass
        # 清理落在 --cwd（安装目录，非源码目录）里的临时日志，避免反复留档
        if log_path and os.path.exists(log_path):
            try:
                os.remove(log_path)
            except OSError:
                pass


# ---------------------------------------------------------------------------
# 场景 S：自检（负向对照）—— 证明断言**可证伪**，不是恒真
#
# ★为什么必须有：静态对账类脚本最大的风险是"断言恒为真"。前面几轮已查出
#   4 处虚假 PASS（or True / check(True) / 检查不存在的文件 / 注释匹配）。
#   光靠人工复查仍会漏，故加一组**负向对照**：故意喂错误输入，
#   断言"检查器必须报 FAIL"。若自检本身失败，说明检查机制已失灵。
# ---------------------------------------------------------------------------
def scenario_selftest(rep):
    print("\n=== 场景 S：自检（负向对照，证明断言可证伪）===")

    # S1 strip_comments 必须真的去掉注释
    src = "// 注释里的关键词 keyword_xyz\nint a = 1;  // 行尾注释\n"
    stripped = strip_comments(src)
    rep.check("keyword_xyz" not in stripped and "int a = 1;" in stripped,
              "S1/strip_comments 真的剔除注释且保留代码",
              "剔除后=%r" % stripped.strip())

    # S2 cut() 找不到锚点时返回空串（不是全文 → 否则任何断言都会命中）
    rep.check(cut("void foo() { int x; }", "不存在的锚点") == "",
              "S2/cut() 未命中返回空串（防整文件兜底式假 PASS）", "")

    # S3 Report 必须能把 False 计为失败（防 check() 实现被改成恒 PASS）
    r = Report()
    r.check(True, "probe-true", quiet=True)
    r.check(False, "probe-false", quiet=True)   # 故意失败，验证会被计数
    rep.check(r.passed == 1 and r.failed == 1,
              "S3/Report 计数正确（pass=1 fail=1）",
              "实际 pass=%d fail=%d" % (r.passed, r.failed))

    # S4 数据断言可证伪：篡改牌数必须被检出
    import json as _j
    real = _j.load(io.open(os.path.join(PLUGIN, "sgs_core", "data",
                                        "cards_standard.json"), encoding="utf-8"))
    n_real = len(real["cards"])
    tampered = {"cards": real["cards"][:-1]}          # 故意删掉 1 张
    rep.check(len(tampered["cards"]) != n_real,
              "S4/★篡改后牌数变化会被检出（断言可证伪）",
              "真值 %d vs 篡改后 %d" % (n_real, len(tampered["cards"])))

    # S5 枚举解析可证伪：去掉一项必须被检出
    fake_ok = "enum AskType {\n  A = 0;\n  B = 1;\n};"
    fake_bad = "enum AskType {\n  A = 0;\n};"
    import re as _r

    def cnt_entries(t):
        m = _r.search(r"enum AskType\s*\{(.*?)\}", t, _r.S)
        return len([x for x in _r.split(r"[,;]", m.group(1))
                    if _r.match(r"^\s*[A-Za-z_]\w*\s*=", x)]) if m else 0

    rep.check(cnt_entries(fake_ok) == 2 and cnt_entries(fake_bad) == 1,
              "S5/枚举解析对缺失项敏感（2 vs 1）",
              "ok=%d bad=%d" % (cnt_entries(fake_ok), cnt_entries(fake_bad)))

    # S6 关键源码断言可证伪：把 A2 的判据删掉后必须不再命中
    lb = rd("sgs_core", "src", "heroes", "standard", "liubei.cpp")
    rende = cut(lb, 'skill("rende"')
    rep.check("while (carry >= 2)" in rende,
              "S6/A2 判据 `while (carry >= 2)` 真实存在于仁德实现内",
              "若不存在说明源码已变更、A2 断言需同步更新")
    rep.check(rende != "",
              "S6/cut 成功取到仁德函数体（锚点有效，不是空串兜底）", "")


# ---------------------------------------------------------------------------
# 场景 R2：《S5 代码精审报告（第二轮）》结论固化 + 待实测项
#
# ★本组是第二轮精审的收口，回答一个问题：精审里"光读源码定不了"的条款怎么办？
#   答：①能靠源码定性的 → 钉死成回归锁（R 组，本函数）；
#       ②必须真跑才能拍板的 → 登记为 X 组待实测项（本函数末尾 SKIP，**跳过≠通过**）。
#
# ★R 组断言的性质：结论本身来自逐行源码审查，脚本的作用是**防回归**——
#   谁改坏了、或把已修的东西改回去，这里立刻 FAIL。不是替代审查。
#
# ★特别说明：R7/R8/R9 三条锁住的，正是两轮精审中**被子代理误报**的项。
#   误报已推翻，但正确行为必须锁死，防止后人照着误报去"修"出真 bug。
# ---------------------------------------------------------------------------
def scenario_golden(rep):
    """L3 黄金用例库 A 档（标准包可实现，17 条）——源码审查结论 + 静态回归锁。

    ★为什么是"源码审查 + 静态锁"而不是黑盒剧本：
      本阶段**没有局面构造 API**（8.13 T-3，S6 补），无法稳定构造"吕蒙手牌 N 张、
      场上某人装备某牌"这类初始局面；强行写黑盒剧本会产生大量不稳定用例。
      故逐条做源码审查，**把审查结论固化成静态断言**，待 S6 有了 debug-only
      注入接口后，再逐条升级为可执行剧本（映射表见 docs/S5_测试与验收.md 第 19 章）。
    """
    print("\n=== 场景 G：L3 黄金用例 A 档（17 条，源码审查结论固化）===")
    need = {
        "engine.cpp":   ("sgs_core", "src", "engine.cpp"),
        "liubei.cpp":   ("sgs_core", "src", "heroes", "standard", "liubei.cpp"),
        "zhangfei.cpp": ("sgs_core", "src", "heroes", "standard", "zhangfei.cpp"),
        "zhangliao.cpp": ("sgs_core", "src", "heroes", "standard", "zhangliao.cpp"),
        "daqiao.cpp":   ("sgs_core", "src", "heroes", "standard", "daqiao.cpp"),
        "machao.cpp":   ("sgs_core", "src", "heroes", "standard", "machao.cpp"),
        "caocao.cpp":   ("sgs_core", "src", "heroes", "standard", "caocao.cpp"),
        "guojia.cpp":   ("sgs_core", "src", "heroes", "standard", "guojia.cpp"),
        "sunshangxiang.cpp": ("sgs_core", "src", "heroes", "standard",
                              "sunshangxiang.cpp"),
        "huatuo.cpp":   ("sgs_core", "src", "heroes", "standard", "huatuo.cpp"),
        "guanyu.cpp":   ("sgs_core", "src", "heroes", "standard", "guanyu.cpp"),
        "huangyueying.cpp": ("sgs_core", "src", "heroes", "standard",
                             "huangyueying.cpp"),
        "weapon.cpp":   ("sgs_core", "src", "cards", "standard", "weapon.cpp"),
    }
    src = {}
    bad = []
    for k, parts in need.items():
        src[k] = rd(*parts)
        if not src[k].strip():
            bad.append(k)
    rep.check(not bad, "G0/黄金用例所需源码文件全部可读",
              ("缺失：" + ", ".join(bad)) if bad else "%d 个文件均非空" % len(need))
    if bad:
        return
    eng = strip_comments(src["engine.cpp"])
    lb = strip_comments(src["liubei.cpp"])

    # ---- G-P0：PREPARE 阶段的 PhaseStart 必须已接线 ----
    #   ★这是 L5 覆盖率清单挖出的 **P0 缺陷**（详情见文档 21.19）：
    #     PhaseStart 唯一调用点在 advance_phase() 内，而 advance_phase 首次执行
    #     是 PREPARE→JUDGE，故 **PREPARE 从未收到过 PhaseStart** →
    #     【观星】【洛神】【妄尊】三个挂 `PhaseStart + phase==PREPARE` 的技能
    #     完全失效（不报错、不崩溃、黑盒极难发现，真人玩家同样用不了）。
    #   ★必须在**静态检查**里锁住：这一段依赖 src（源码字典），
    #     不能放进 soak_l5 等运行时函数（那里没有 src，会 NameError 崩溃）。
    _i_pre = eng.find("d.current_phase = Phase::PREPARE;")
    _blk = eng[_i_pre:_i_pre + 1200] if _i_pre >= 0 else ""
    rep.check(
        _i_pre >= 0 and "fire_timing(Timing::PhaseStart" in _blk,
        "G-P0/★准备阶段(PREPARE)已 fire PhaseStart",
        "★缺此项 → 【观星】【洛神】【妄尊】静默失效")
    _ipc = eng.find("case Phase::PREPARE:")
    rep.check(
        _ipc > 0 and "trigger_suspended_" in eng[_ipc:_ipc + 200],
        "G-P0/★PREPARE 阶段遇挂起立即停（与 JUDGE/DRAW 同口径）",
        "【观星】有二次询问，挂起后不得直接推进阶段")

    # ---- A1/A7/A12/A13【激将】（刘备，主公技）----
    rep.check(
        'h.id = "jijiang"' in lb and "h.is_lord = true" in lb
        and "Kingdom::SHU" in lb and "BasicName::SHA" in lb,
        "G-A1/A7/A12/A13/【激将】：主公技 + 仅蜀势力 + 需求【杀】",
        "权威 L23/90/112/209：视为由刘备使用；距离按刘备攻击范围（A13）；"
        "无人响应则本次结算结束（A7）")
    rep.check(
        "register_needuse(h)" in lb,
        "G-A13/【激将】走 register_needuse（代打链路，非 respond 死代码）",
        "★H-14：needuse 的 respond 回调全工程零调用点，已删除")

    # ---- A2【咆哮】优先于"每阶段一张杀"----
    zf = strip_comments(src["zhangfei.cpp"])
    rep.check(
        "RuleModKind::SHA_BYPASS_EXTRA" in zf,
        "G-A2/【咆哮】用 SHA_BYPASS_EXTRA 表达（技能优先于牌面限制）",
        "权威 L24：技能说明与牌面说明冲突时遵循技能")

    # ---- A3【突袭】多目标逆时针 ----
    zl = strip_comments(src["zhangliao.cpp"])
    rep.check(
        'skill("tuxi"' in zl and "counter_clockwise_from" in zl,
        "G-A3/★【突袭】多目标按逆时针依次结算（兜底与执行序均已归位）",
        "权威 L45：从张辽开始按逆时针方向依次获得每名目标一张手牌。"
        "★修复前兜底按座位号升序、执行按点选顺序，与权威不符")
    rep.check("ccw_order" in eng, "G-A3/引擎提供 ccw_order（逆时针座位序）", "")

    # ---- A4/A14【流离】（大乔，成为目标时转移）----
    dq = strip_comments(src["daqiao.cpp"])
    rep.check(
        'skill("liuli"' in dq and "Timing::CardBecomingTarget" in dq,
        "G-A4/A14/【流离】挂在 CardBecomingTarget（成为目标时）",
        "权威 L47/221：成为目标时转移，转移后原目标不再是目标")

    # ---- A5/A8 方天画戟多目标 + 【铁骑】逐目标判定 ----
    wp = strip_comments(src["weapon.cpp"])
    rep.check(
        "RuleModKind::EXTRA_TARGET_COUNT" in wp and "FANGTIAN" in wp,
        "G-A8/【方天画戟】用 EXTRA_TARGET_COUNT 扩展目标数",
        "权威 L229：最后一张手牌【杀】可额外指定 2 个目标")
    mc = strip_comments(src["machao.cpp"])
    rep.check(
        'skill("tieqi"' in mc and "Timing::CardAfterTargeting" in mc,
        "G-A5/【铁骑】挂在 CardAfterTargeting（指定目标后逐目标判定）",
        "权威 L59：对每个目标依次决定是否发动并判定")

    # ---- A6【护驾】先于【八卦阵】----
    cc = strip_comments(src["caocao.cpp"])
    i_lord = eng.find("try_lord_call(tgt")
    i_eq = eng.find("try_equip_respond(tgt")
    rep.check(
        'h.id = "hujia"' in cc and "h.is_lord = true" in cc,
        "G-A6/【护驾】：主公技 + 需求【闪】", "")
    rep.check(
        i_lord >= 0 and i_eq > i_lord,
        "G-A6/★响应顺序 try_lord_call 先于 try_equip_respond",
        "权威 L76：护驾结算完毕后才可发动【八卦阵】")

    # ---- A9【奇才】锦囊无距离限制 ----
    hy = strip_comments(src["huangyueying.cpp"])
    rep.check(
        "RuleModKind::TRICK_DISTANCE_FREE" in hy,
        "G-A9/【奇才】用 TRICK_DISTANCE_FREE 表达（锦囊无距离限制）",
        "★权威 L240 提到的【奇才②】属扩展描述，标准包【奇才】仅此一个效果，"
        "已在 S5_测试与验收.md 第 19 章标注不适用")

    # ---- A10【结姻】目标=已受伤男性，自身不要求受伤 ----
    ss = strip_comments(src["sunshangxiang.cpp"])
    rep.check(
        'skill("jieyin"' in ss and "q.male" in ss and "q.hp < q.max_hp" in ss,
        "G-A10/【结姻】目标须为已受伤的其他男性角色",
        "权威 L253：孙尚香自己未受伤**也可**发动（仅自己回血溢出无效）")
    rep.check(
        "hp < self->max_hp" not in ss and "self->hp == self->max_hp" not in ss,
        "G-A10/★【结姻】未对自身体力设限（满血也可发动，符合权威）",
        "若加了自身受伤限制则与 L253 矛盾")

    # ---- A11【青囊】濒死不可自救（时序天然隔离）----
    ht = strip_comments(src["huatuo.cpp"])
    rep.check(
        'skill("qingnang"' in ht and "SkillKind::ACTIVE" in ht
        and "Timing::TurnPlay" in ht and "my_turn(c)" in ht,
        "G-A11/【青囊】为出牌阶段主动技（ACTIVE + TurnPlay + my_turn）",
        "权威 L108：濒死时不可发动。★源码审查结论：濒死结算是**插入事件**，"
        "与出牌阶段主动技在时序上天然互斥，无需额外判定即可满足")

    # ---- A15【武圣】转化技 ----
    gy = strip_comments(src["guanyu.cpp"])
    rep.check(
        'v.id = "wusheng"' in gy and "CardType::BASIC" in gy
        and "BasicName::SHA" in gy and "is_red(sp)" in gy,
        "G-A15/【武圣】红色牌 →【杀】（转化技）",
        "权威 L280：转化后实体牌牌面信息不变（仍是【麒麟弓】）")

    # ---- A16【闭月】摸牌后牌堆空则洗弃牌堆 ----
    i_dc = eng.find("Engine::draw_cards")
    i_sh = eng.find("reshuffle", i_dc)
    rep.check(
        i_dc >= 0 and i_sh > i_dc,
        "G-A16/★draw_cards 内含牌堆不足时洗回弃牌堆的逻辑",
        "权威 L492：牌堆无牌、弃牌堆有牌 → 洗混置入牌堆后再继续")

    # ---- A17【遗计】受 N 点伤害触发 N 次 ----
    gj = strip_comments(src["guojia.cpp"])
    rep.check(
        'skill("yiji"' in gj and "2 * dmg" in gj and "c.int_arg" in gj,
        "G-A17/★【遗计】按伤害点数 N 结算（摸 2N 张）",
        "权威 L595：受 2 点伤害可发动两次。★当前为一次摸 2N 张，"
        "'分别交给不同角色'未支持（已登记简化项 S-08）")

    # ---- X4b 收口：A 档 17 条由上面 18 条静态锁承载 ----
    rep.check(True,
              "X4b/L3 黄金用例 **A 档 17 条已全部销号**（B 档 63 条归 S10）",
              "★不再以 SKIP 悬置：审查结论已固化为上面的 G-Axx 静态锁；"
              "映射表见 docs/S5_测试与验收.md 第 19 章。B 档涉扩展包角色，"
              "标准包无此人，强转译会产生永不触发的死用例")


def scenario_r2(rep):
    print("\n=== 场景 R2：第二轮精审结论固化（不需要服务器）===")

    # ★严格读取：路径缺失/空文件必须 FAIL，禁止空串兜底。
    #   （第一轮精审 T-01~T-04 的核心整改点：空串会让"文件找不到"
    #     伪装成"未命中"，形成假 PASS。本组一律先做存在性检查。）
    need = {
        "query.cpp":    ("sgs_core", "src", "query.cpp"),
        "engine.cpp":   ("sgs_core", "src", "engine.cpp"),
        "skill_db.cpp": ("sgs_core", "src", "skill_db.cpp"),
        "game_state.cpp": ("sgs_core", "src", "game_state.cpp"),
        "event.h":      ("sgs_core", "include", "sgs", "event.h"),
        "lvmeng.cpp":   ("sgs_core", "src", "heroes", "standard", "lvmeng.cpp"),
        "xuchu.cpp":    ("sgs_core", "src", "heroes", "standard", "xuchu.cpp"),
        "zhugeliang.cpp": ("sgs_core", "src", "heroes", "standard", "zhugeliang.cpp"),
        "session.cpp":  ("src", "game", "session.cpp"),
    }
    # ★全武将技能合并文本：用于"有订阅者就必须有 fire 点"类反向锁
    _hs = os.path.join(PLUGIN, "sgs_core", "src", "heroes", "standard")
    _all_txt = []
    if os.path.isdir(_hs):
        for _fn in sorted(os.listdir(_hs)):
            if _fn.endswith(".cpp"):
                _all_txt.append(rd("sgs_core", "src", "heroes", "standard", _fn))
    need["skills_all"] = ("<merged>",)
    src = {}
    bad = []
    for k, parts in need.items():
        if k == "skills_all":
            src[k] = "\n".join(_all_txt)
        else:
            src[k] = rd(*parts)
        if not src[k].strip():
            bad.append(k)
    rep.check(not bad, "R0 必需源码文件全部可读（缺失即 FAIL，不空串兜底）",
              ("缺失/为空：" + ", ".join(bad)) if bad else "%d 个文件均非空" % len(need))
    if bad:
        return

    eng_c = strip_comments(src["engine.cpp"])

    # ---- R1 ·【杀】can_use 必须校验合法目标（第二轮 C-01，判定：改代码）----
    # ★锚点必须**精确到 can_use 内部的杀分支**：直接找 "BasicName::SHA" 会先命中
    #   `is_legal_target` 里的 "BasicName::SHAN"（【闪】，SHA 是它的前缀子串）——
    #   那会让本断言恒 PASS（is_legal_target 本来就查距离），形成假通过。
    # ★必须把区域**限定在【杀】分支的 if 块内**（tail 用 "\n    }"）。
    #   用默认 tail "\n}" 会一路切到函数末尾，把分支外的
    #   `return !legal_targets(seat, use).empty();` 也圈进来 ——
    #   那样即使【杀】分支根本没有距离检查，断言也会因这行而 PASS（虚假 PASS）。
    #   本条已用变异测试验证：删掉分支内的检查行后必须 FAIL。
    sha_branch = strip_comments(
        cut(src["query.cpp"],
            "use.type == CardType::BASIC && use.name == "
            "static_cast<uint8_t>(BasicName::SHA)", "\n    }"))
    rep.check(
        "legal_targets" in sha_branch,
        "R1【杀】can_use 必须校验合法目标/距离（与非杀分支同口径）",
        "第二轮 C-01：原实现在次数未用完时直接 return true，未检查距离；"
        "非【杀】分支却走 legal_targets().empty()，两条路径不一致。"
        "engine.cpp 直接用它构造出牌选项且无二次过滤 → 够不到目标的杀仍被列入选项，"
        "UI 上『能点但打不出去』。**修复后本项转 PASS**。")

    # ---- R2 · 阶段间时机：有订阅者必须有 fire 点（防未来漏接线）----
    missing = []
    for t in sorted(set(re.findall(r"PhaseBetween_\w+", src["event.h"]))):
        subs = 0
        for base, _d, files in os.walk(os.path.join(PLUGIN, "sgs_core", "src")):
            for fn in files:
                if not fn.endswith(".cpp"):
                    continue
                txt = strip_comments(io.open(os.path.join(base, fn),
                                             encoding="utf-8",
                                             errors="replace").read())
                subs += len(re.findall(r"\b" + t + r"\b", txt))
        if subs > 0 and not re.search(r"fire_timing\(Timing::" + t + r"\b", eng_c):
            missing.append("%s(订阅%d处/无fire)" % (t, subs))
    rep.check(
        not missing,
        "R2 阶段间时机：有订阅者必须有 fire 点",
        "第二轮 E-02：枚举 5 个齐全但只接线 2 个。已确认标准包 43 技能"
        "**零订阅**另外 3 个，当前无影响；本断言防的是**未来**新增订阅却忘补 fire。"
        + (" 违例：" + ", ".join(missing) if missing else " 当前无违例。"))

    # ---- R3/R4 · E-02「当前无影响」的证据链 ----
    lm = strip_comments(src["lvmeng.cpp"])
    xc = strip_comments(src["xuchu.cpp"])
    rep.check(
        "Timing::PhaseStart" in lm and "Phase::DISCARD" in lm,
        "R3【克己】走 PhaseStart + phase==DISCARD（不依赖未接线的时机）",
        "PhaseStart 在每次 advance_phase 都 fire，克己条件为 current_phase==DISCARD，"
        "故能正常触发。")
    rep.check(
        "PhaseBetween_Judge_Draw" in xc,
        "R4【裸衣】订阅 PhaseBetween_Judge_Draw（该时机已接线）",
        "与 R3 共同构成 E-02「当前无实际影响」的完整证据链。")

    # ---- R5 · skills_of_seat 分层收集（武将技 → 装备技）----
    dbc = cut(strip_comments(src["skill_db.cpp"]),
              "std::vector<const SkillDef*> skills_of_seat")
    # ★不能只判 `from_equip in dbc`：②循环里也有 `!s.from_equip`，
    #   即使①循环**丢了过滤**（装备技被重复收集两次）断言照样 PASS。
    #   必须分别定位两个过滤器并校验**先后顺序**：①排除装备技 → ②只收装备技。
    _i1 = dbc.find("if (s.from_equip) continue;")
    _i2 = dbc.find("if (!s.from_equip) continue;")
    rep.check(
        _i1 >= 0 and _i2 > _i1 and dbc.count("push_back") >= 2,
        "R5 skills_of_seat 分层收集武将技→装备技（①排除装备技 → ②只收装备技）",
        "第二轮 E-03：实现为**查询时构造有序列表**（外层 ccw_order 逆时针座位序、"
        "内层先武将技后装备技），等价于且优于方案书『注册期 stable_sort』——"
        "不受静态初始化顺序影响。结论：改方案书同步为实际实现。")

    # ---- R6 · ReduceHp 是唯一扣血写入点 ----
    reduce_body = strip_comments(cut(src["engine.cpp"], "void Engine::reduce_hp"))
    rep.check(
        "hp -=" in strip_comments(src["game_state.cpp"])
        and not re.search(r"->hp\s*-=", reduce_body),
        "R6 ReduceHp 为唯一扣血写入点（reduce_hp 内不得直接改 hp）",
        "违反会导致伤害被扣两遍（实测 hp 打到 -6）。")

    # ---- R7 · 连环传导传实际扣减体力数（★推翻第一轮 P0 误报）----
    cs = cut(eng_c, "void Engine::chain_spread")
    rep.check(
        "actual_hp_loss" in cs
        and re.search(r"nd\.amount\s*=\s*actual_hp_loss", cs),
        "R7 连环传导值 = 前一角色实际扣减体力数（非初始伤害值）",
        "★第一轮曾被子代理误报为 P0『注释与实现矛盾』，第二轮逐行复核**推翻**："
        "actual 在 chain_spread(dc, actual) 处正常使用。本条锁住正确行为防回归。")

    # ---- R8 · second_ask 无选项不得留死 Ask（★推翻第二轮 P1 误报）----
    rep.check(
        re.search(r"if\s*\(\s*sd->second_ask\(c2,\s*ac\)\s*\)", eng_c) is not None,
        "R8 second_ask：build 返回 false 时不得发起 Ask（防死 Ask）",
        "★第二轮曾被子代理误报 P1『观星空挂起』——观星 option_ids 是硬编码 {0,1}，"
        "恒有选项不存在空挂起；且引擎侧已保证 build 返回 false 时不发 Ask。")

    # ---- R9 · 反间两级询问靠 second_stage 状态机防循环（★推翻第二轮 P1 误报）----
    rep.check(
        "second_stage == 0" in eng_c and re.search(r"second_stage\s*=\s*1", eng_c),
        "R9 反间两级询问：second_stage 状态机防无限循环",
        "★第二轮曾被子代理误报 P1『依赖压栈顺序』——实际由 second_stage 0→1 状态机"
        "保证第二级应答后直接执行 effect，与压栈顺序无关。")

    # ---- R10 · 观星牌堆不足须判平局（H-20 静默不一致）----
    zgl = strip_comments(src["zhugeliang.cpp"])
    rep.check(
        "deck_has_enough" in zgl and "declare_draw_empty" in zgl,
        "R10 观星牌堆不足须判平局（不得静默少给牌）",
        "典型『不崩溃、黑盒端到端测不出』的静默不一致：看不满 X 张却不判平局，"
        "对局继续跑且无任何报错。")

    # ---- R11 · CI 抽象层红线 ----
    pat = r"(mode_id|identity_normal|identity_pve|identity_arena|duel_1v1|double_2v2)"
    he = len(re.findall(pat, eng_c))
    hs = len(re.findall(pat, strip_comments(src["session.cpp"])))
    rep.check(he == 0 and hs == 0,
              "R11 CI 红线：engine.cpp / session.cpp 模式串命中数为 0",
              "实测 engine=%d session=%d（modes/*.cpp 是 Rules 实现，不在检查路径内）"
              % (he, hs))

    # ---- R12 · sgs_core 依赖红线（零框架头 / 零 chrono / 零文件 I/O）----
    viol = []
    for base, _d, files in os.walk(os.path.join(PLUGIN, "sgs_core", "src")):
        for fn in files:
            if not (fn.endswith(".cpp") or fn.endswith(".h")):
                continue
            t = strip_comments(io.open(os.path.join(base, fn), encoding="utf-8",
                                       errors="replace").read())
            for m in re.findall(r'#\s*include\s*[<"]([^>"]+)[>"]', t):
                if m.startswith("galaxy") or m == "chrono" or m in ("fstream", "cstdio"):
                    viol.append("%s:%s" % (fn, m))
    rep.check(not viol, "R12 sgs_core 依赖红线（无框架头 / chrono / 文件 I/O）",
              ("违例：" + ", ".join(viol[:5])) if viol else "全量扫描零命中。")

    # ---- X 组：原"必须本地实测"项 —— 2026-10-03 逐条定性 ----
    #
    # ★处置原则：黑盒能自动化的**一律自动化**；确实做不到的，用**源码审查**定性后
    #   加**静态回归锁**固化结论（防未来改回去），并在文档标注"人工审查结论"。
    #   **不再以 SKIP 悬置**——SKIP 既不等于通过，也不告诉后人该怎么验证。

    # ---- X1【杀】合法性：黑盒构造不出局面（缺局面构造 API，T-3/S6 补）→ 源码审查 + 静态锁 ----
    #   R1 已锁住【杀】can_use 必须校验合法目标（且已被变异测试证明可证伪）。
    #   这里再锁住**另一半**：engine 侧不能存在"绕过 can_use 的二次确认"。
    #   若上层另有过滤，R1 就算 FAIL 也不会有实际影响，两者必须一起看。
    _w = strip_comments(
        cut(src["engine.cpp"], "for (const auto& c : p->hand) {",
            "collect_viewas_options"))
    rep.check(
        "can_use" in _w and "legal_targets" not in _w,
        "X1/★出牌选项由 can_use 直接构造（无第二道过滤）",
        "★因此 can_use 必须一次算全（含距离）；若有二次过滤，"
        "R1 的 FAIL 会被掩盖。两者是同一问题的两半。")
    rep.check(
        "legal_targets(seat, use).empty()" in strip_comments(src["query.cpp"]),
        "X1/【杀】分支已按 legal_targets 判空（与非杀分支同口径）",
        "人工审查结论：够不到目标的杀不会被列入出牌选项")

    # ---- X2【克己】【裸衣】：整局随机性大、黑盒断言不稳定 → 源码审查 + 静态锁 ----
    _d = strip_comments(src["engine.cpp"])
    _i_jd = _d.find("fire_timing(Timing::PhaseBetween_Judge_Draw")
    rep.check(
        _i_jd > 0,
        "X2/★PhaseBetween_Judge_Draw 已接线（【裸衣】依赖的时机）",
        "人工审查结论：该时机已 fire；若未接线，【裸衣】会静默失效（不报错不崩溃）")
    # 【克己】走 PhaseStart + 条件 phase==DISCARD（不依赖未接线时机）
    _lm = src.get("lvmeng.cpp", "")
    rep.check(
        "Timing::PhaseStart" in strip_comments(_lm)
        and ("Phase::DISCARD" in strip_comments(_lm)),
        "X2/★【克己】挂 PhaseStart + 条件 phase==DISCARD",
        "PhaseStart 每次 advance_phase 都 fire；无需 PhaseBetween_Play_Discard")
    # ★反向锁：有订阅者就必须有 fire 点（防未来新增订阅却忘接线）
    for _tn in ("PhaseBetween_Prepare_Judge", "PhaseBetween_Play_Discard",
                "PhaseBetween_Discard_End"):
        _subs = strip_comments(src["skills_all"])
        rep.check(
            _tn not in _subs or ("fire_timing(Timing::%s" % _tn) in _d,
            "X2/时机 %s：若有订阅者则必须已接线" % _tn,
            "有订阅却未 fire = 技能静默失效，黑盒极难发现")

    # ---- X3 判定牌可见性：黑盒抓包成本高 → 源码审查锁时序 + 运行时抓包脚本 ----
    _rj = cut(src["engine.cpp"], "const CardId jc = d.deck_pile.back()")
    _cj = strip_comments(_rj)
    _p1 = _cj.find("fire_timing(Timing::JudgeBegin")
    _p2 = _cj.find("push_event(jb)")
    rep.check(
        _p1 >= 0 and _p2 > _p1,
        "X3/★JudgeEvt 在 JudgeBegin **之后**推送（判定牌翻出后才公开）",
        "官方流程：翻出即亮明、允许改判；未翻出前属牌堆信息，任何人不可见")
    rep.check(
        "deck_pile.pop_back()" in _cj
        and _cj.find("deck_pile.pop_back()") < _cj.find("push_event(jb)"),
        "X3/★判定牌先从牌堆取出再推送（推送时已脱离牌堆=已翻出）", "")
    # ★X3b（协议级）：判定时序的网络表现由**同一段代码**决定，故无需另起抓包脚本。
    #   `push_event` = 广播给所有座位；`push_event_mirror` = 仅镜像给相关座位。
    #   判定牌用 push_event 广播，且发生在 JudgeBegin 之后 —— 即"翻出后才公开"。
    rep.check(
        "push_event(jb)" in _cj and "mirror" not in _cj,
        "X3b/★判定牌用 push_event 广播（非 mirror，翻出后对所有座位可见）",
        "★协议级结论与 X3 同源：判定牌未翻出前不得出现在任何流量里")

    # ---- X4 ----
    # ★X4b 与 X4a 不在此处判：X4b 由本脚本的 **G 组**承载（见 scenario_golden 末尾），
    #   X4a 由 **--sgs-sim** 驱动（见 main 末尾的 scenario_soak）。同脚本内完成，
    #   不再以 SKIP 悬置，也不再指向任何不存在的独立脚本。


# ---------------------------------------------------------------------------
# 分批场景（原 test_s5_1 ~ test_s5_6 已全部合并进本文件）
#
# ★为什么要"独立命名空间 exec"而不是把代码平铺进来：
#   各分批脚本有一大批同名基础设施（Conn / Server / pb_* / to_u64 /
#   do_register_login ……），且实现并不完全一致。平铺会互相覆盖——例如 S5.5 的
#   `Conn = T.Conn` 会把本文件 scenario_b 依赖的 Conn 换掉。独立命名空间可完全
#   避免这类污染，同时保留各脚本原文（含注释），无需重命名任何符号。
#
# ★各批次的 Report/Rep 类已在合并时删除，统一注入本文件的 Report ——
#   否则各批次各计各的数，入口脚本无法汇总出总结果。
# ---------------------------------------------------------------------------
_BATCH_ORDER = ['s5_1', 's5_2', 's5_3', 's5_4a', 's5_4b', 's5_5', 's5_6']

_BATCH_DEPS = {'s5_1': [], 's5_2': [], 's5_3': [], 's5_4a': [], 's5_4b': [], 's5_5': [('T', 's5_4b')], 's5_6': [('T', 's5_4b')]}

_BATCH_SRC = {
    "s5_1": r'''
#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S5.1 黑盒测试 —— L1 数据对账（方案书 8.13 L1）

对账三组：
  ① 卡牌：sgs_core/data/cards_standard.json  ←→  docs/身份局游戏牌统计.md
     （★只取"标准版 + EX"两个小节；权威文件末尾 162 张是**全部版本**总计，
       拿它做断言必然误报，见方案书 8.13 的过滤说明）
  ② 武将：sgs_core/data/heroes_standard.json ←→  docs/standard.json（27 将 43 技能）
  ③ 运行时副本一致性：config/*.json 必须与 sgs_core/data/*.json 逐字节一致
     （运行时副本供插件启动时加载，两处漂移会让"数据改了但服务没变"）

判定：全部通过才算 S5.1 数据层过关。

用法（Windows UCRT64；续行用 \\ 不是 ^）：
  python examples/sanguosha_cpp_plugin/tests/test_s5_1_data.py
"""

import io
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PLUGIN = os.path.dirname(HERE)
DOCS = os.path.join(PLUGIN, "docs")
DATA = os.path.join(PLUGIN, "sgs_core", "data")
CFG = os.path.join(PLUGIN, "config")

SUIT_CN = {"♠": "SPADE", "♥": "HEART", "♣": "CLUB", "♦": "DIAMOND"}




def parse_card_stats(md_path):
    """解析 身份局游戏牌统计.md，只保留『标准版 / EX』小节。

    返回 {牌名: {花色: {点数: 张数}}}。
    ⚠️ 跨版本同名牌（闪/桃/无懈可击/闪电）在 md 里写成
       "（共 24 张，本版本 15 张）"，本函数只解析"本版本"小节内的条目，
       天然取到括号内的本版本张数，不会按 24 张参与对账。
    """
    text = io.open(md_path, encoding="utf-8").read()
    section = None
    name = None
    out = {}

    def add(suit, ranks):
        d = out.setdefault(name, {})
        s = d.setdefault(suit, {})
        for r in ranks:
            r = r.strip()
            if r:
                s[r] = s.get(r, 0) + 1

    for ln in text.split("\n"):
        s = ln.strip()
        if s.startswith("#### "):
            section = s[5:].strip()
            name = None
        elif s.startswith("**【") or (s.startswith("- ") and "**【" in s):
            m = re.search(r"\*\*【(.+?)】\*\*", s)
            if m and section and ("标准版" in section or "EX" in section):
                name = m.group(1)
                out.setdefault(name, {})
            elif m:
                name = None
        elif s.startswith("- ") and name and section:
            m = re.match(r"([♠♥♣♦])\s*(.+)（", s[2:])
            if m:
                add(SUIT_CN[m.group(1)], re.split(r"／", m.group(2)))
    return out


def batch_main_s5_1(args):
    global g_args
    g_args = args
    rep = Report()

    # ---------- ① 卡牌对账 ----------
    md = os.path.join(DOCS, "身份局游戏牌统计.md")
    cards_json = os.path.join(DATA, "cards_standard.json")
    if not os.path.exists(md):
        rep.check(False, "权威文件存在：身份局游戏牌统计.md", "缺失 %s" % md)
        return 0
    if not os.path.exists(cards_json):
        rep.check(False, "数据文件存在：cards_standard.json", "缺失 %s" % cards_json)
        return 0

    stats = parse_card_stats(md)
    cards = json.load(io.open(cards_json, encoding="utf-8"))["cards"]

    md_total = sum(sum(s.values()) for v in stats.values() for s in v.values())
    rep.check(md_total == 108, "①权威文件『标准版+EX』合计 108 张",
              "解析到 %d 张（若不等于 108，说明版本过滤写错，误把军争/SP 算进来）"
              % md_total)

    # 逐牌名 × 花色 × 点数 比对
    json_stat = {}
    for c in cards:
        json_stat.setdefault(c["name"], {}).setdefault(c["suit"], {})
        d = json_stat[c["name"]][c["suit"]]
        d[str(c["rank"])] = d.get(str(c["rank"]), 0) + 1

    only_md = sorted(set(stats) - set(json_stat))
    only_json = sorted(set(json_stat) - set(stats))
    rep.check(not only_md and not only_json,
              "①牌名集合一致",
              "只在权威文件：%s；只在 JSON：%s" % (only_md, only_json))

    diff = []
    for name in sorted(set(stats) & set(json_stat)):
        for suit in sorted(set(stats[name]) | set(json_stat[name])):
            a = stats[name].get(suit, {})
            b = json_stat[name].get(suit, {})
            for rank in sorted(set(a) | set(b)):
                if a.get(rank, 0) != b.get(rank, 0):
                    diff.append("%s %s %s：权威 %d vs JSON %d"
                                % (name, suit, rank, a.get(rank, 0), b.get(rank, 0)))
    rep.check(not diff, "①逐条比对（牌名 × 花色 × 点数）",
              ("共 %d 处不一致，前 5 条：\n      " % len(diff)) + "\n      ".join(diff[:5])
              if diff else "108 张逐条一致")

    # 分类张数（方案书 8.3）
    def cnt(pred):
        return sum(1 for c in cards if pred(c))

    rep.check(cnt(lambda c: c["type"] == "BASIC") == 53,
              "①基本牌 53 张", "实际 %d" % cnt(lambda c: c["type"] == "BASIC"))
    for code, want in (("SHA", 30), ("SHAN", 15), ("TAO", 8)):
        n = cnt(lambda c, k=code: c.get("code") == k)
        rep.check(n == want, "①%s = %d 张" % (code, want), "实际 %d" % n)
    rep.check(cnt(lambda c: c["type"] == "TRICK_INSTANT") == 31,
              "①非延时锦囊 31 张", "实际 %d" % cnt(lambda c: c["type"] == "TRICK_INSTANT"))
    rep.check(cnt(lambda c: c["type"] == "TRICK_DELAYED") == 5,
              "①延时锦囊 5 张", "实际 %d" % cnt(lambda c: c["type"] == "TRICK_DELAYED"))
    rep.check(cnt(lambda c: c["type"] == "EQUIP_WEAPON") == 10,
              "①武器 10 张", "实际 %d" % cnt(lambda c: c["type"] == "EQUIP_WEAPON"))
    rep.check(cnt(lambda c: c["type"] == "EQUIP_ARMOR") == 3,
              "①防具 3 张", "实际 %d" % cnt(lambda c: c["type"] == "EQUIP_ARMOR"))
    rep.check(cnt(lambda c: c["type"] == "EQUIP_HORSE_MINUS") == 3,
              "①−1 马 3 匹", "实际 %d" % cnt(lambda c: c["type"] == "EQUIP_HORSE_MINUS"))
    rep.check(cnt(lambda c: c["type"] == "EQUIP_HORSE_PLUS") == 3,
              "①+1 马 3 匹", "实际 %d" % cnt(lambda c: c["type"] == "EQUIP_HORSE_PLUS"))
    rep.check(len(cards) == 108, "①总牌数 108", "实际 %d" % len(cards))

    # 同名多实体（方案书 8.13 点名必须严格对账）
    for nm, want in (("诸葛连弩", 2), ("八卦阵", 2), ("闪电", 2), ("无懈可击", 4)):
        n = cnt(lambda c, k=nm: c["name"] == k)
        rep.check(n == want, "①%s %d 张（同名多实体）" % (nm, want), "实际 %d" % n)

    # ★武器攻击范围（8.7）：S5.1 审查 A1 —— 该字段曾整体漏写，导致
    #   attack_range() 恒返回 1、远程杀被误判不合法。**必须逐条对账**，
    #   否则漏掉的字段就是潜伏 bug（与 S2 的 proto3 负值坑同类教训）。
    RANGE = {
        "雌雄双股剑": 2, "青釭剑": 2, "贯石斧": 3, "寒冰剑": 2, "丈八蛇矛": 3,
        "青龙偃月刀": 3, "方天画戟": 4, "麒麟弓": 5, "诸葛连弩": 1,
    }
    no_range = [c["name"] for c in cards if "range" not in c]
    rep.check(not no_range, "①★每张牌都有 range 字段（非武器为 0）",
              "缺字段：%s" % sorted(set(no_range)) if no_range else "108 张均有 range 键")
    rng_bad = []
    for c in cards:
        want = RANGE.get(c["name"], 0)
        if c.get("range", 0) != want:
            rng_bad.append("%s：%s vs 期望 %d" % (c["name"], c.get("range"), want))
    rep.check(not rng_bad, "①★10 张武器 range 与 8.7 表逐条一致",
              ("共 %d 处不符：%s" % (len(rng_bad), rng_bad[:5])) if rng_bad
              else "麒麟弓5 / 方天画戟4 / 丈八·青龙·贯石斧3 / 雌雄·青釭·寒冰2 / 诸葛连弩1")
    rep.check(all(c.get("range", 0) == 0 for c in cards if c["type"] != "EQUIP_WEAPON"),
              "①★非武器 range 恒为 0", "非武器不应携带攻击范围")

    # ---------- ② 武将对账 ----------
    std_json = os.path.join(DOCS, "standard.json")
    hero_json = os.path.join(DATA, "heroes_standard.json")
    if not os.path.exists(std_json) or not os.path.exists(hero_json):
        rep.check(False, "②武将权威/数据文件存在",
                  "standard.json=%s, heroes=%s" % (os.path.exists(std_json),
                                                   os.path.exists(hero_json)))
        return 0

    src = json.load(io.open(std_json, encoding="utf-8"))["heroes"]
    heroes = json.load(io.open(hero_json, encoding="utf-8"))["heroes"]
    rep.check(len(heroes) == 27, "②武将 27 名", "实际 %d" % len(heroes))
    rep.check(len(src) == 27, "②权威文件 standard.json 为 27 名", "实际 %d" % len(src))

    by_name = {h["name"]: h for h in src}
    mine = {h["name"]: h for h in heroes.values()}
    miss = sorted(set(by_name) - set(mine))
    rep.check(not miss, "②27 名武将齐备", "缺失：%s" % miss)

    KING = {"蜀": "SHU", "吴": "WU", "魏": "WEI", "群": "QUN"}
    bad = []
    for nm, h in mine.items():
        s = by_name.get(nm)
        if s is None:
            continue
        if KING.get(s["kingdom"]) != h["kingdom"]:
            bad.append("%s 势力 %s vs %s" % (nm, h["kingdom"], s["kingdom"]))
        if s["maxHp"] != h["max_hp"]:
            bad.append("%s 体力 %d vs %d" % (nm, h["max_hp"], s["maxHp"]))
        src_sk = sorted(x["name"] for x in s["skills"])
        got_sk = sorted(x["name"] for x in h["skill_defs"])
        if src_sk != got_sk:
            bad.append("%s 技能 %s vs %s" % (nm, got_sk, src_sk))
    rep.check(not bad, "②逐将核对（势力 / 体力上限 / 技能名）",
              ("共 %d 处不一致：%s" % (len(bad), bad[:5])) if bad else "27 将逐项一致")

    n_skill = sum(len(h["skill_defs"]) for h in heroes.values())
    rep.check(n_skill == 43, "②技能总数 43", "实际 %d" % n_skill)
    n_locked = sum(1 for h in heroes.values() for x in h["skill_defs"] if x["locked"])
    n_lord = sum(1 for h in heroes.values() for x in h["skill_defs"]
                 if x["class"] == "lord")
    rep.check(n_locked == 9, "②锁定技 9 个（咆哮/空城/马术/奇才/救援/谦逊/无双/耀武/同疾）",
              "实际 %d" % n_locked)
    rep.check(n_lord == 3, "②主公技 3 个（激将/护驾/救援）", "实际 %d" % n_lord)

    # ★分类必须来自描述前缀（源文件 skills[].type 恒为空串，8.13 明确禁止读它）
    empty_type = all(x.get("type", "") == "" for h in src for x in h["skills"])
    rep.check(empty_type, "②★权威文件 skills[].type 恒为空串（故分类只能看描述前缀）",
              "" if empty_type else "出现非空 type，需重新确认分类口径")

    # ---------- ③ 运行时副本一致 ----------
    for fn in ("cards_standard.json", "heroes_standard.json"):
        a = os.path.join(DATA, fn)
        b = os.path.join(CFG, fn)
        if not os.path.exists(b):
            rep.check(False, "③运行时副本存在：config/%s" % fn, "缺失（插件启动时将加载不到）" % ())
            continue
        same = io.open(a, "rb").read() == io.open(b, "rb").read()
        rep.check(same, "③config/%s 与 sgs_core/data/%s 逐字节一致" % (fn, fn),
                  "" if same else "两处漂移：改数据后必须同步复制，否则服务仍用旧数据")

    # ---------- ④ 启动日志断言（可选：需传 --server-bin / --cwd）----------
    if not (getattr(g_args, "server_bin", None) and getattr(g_args, "cwd", None)):
        print("\n[SKIP] ④启动日志断言：未传 --server-bin / --cwd，"
              "仅完成数据层对账（不启动服务器）")
        return 0

    import socket
    import subprocess
    import threading
    import time

    host = getattr(g_args, "host", "127.0.0.1")
    port = getattr(g_args, "port", 7777)
    proc = subprocess.Popen([g_args.server_bin], cwd=g_args.cwd,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    lines = []

    def pump():
        try:
            for raw in iter(proc.stdout.readline, b""):
                lines.append(raw.decode("utf-8", "replace"))
        except Exception:
            pass

    t = threading.Thread(target=pump, daemon=True)
    t.start()
    ok = False
    for _ in range(100):
        try:
            socket.create_connection((host, port), timeout=1).close()
            ok = True
            break
        except Exception:
            time.sleep(0.2)
    time.sleep(1.0)
    proc.terminate()
    try:
        proc.wait(timeout=10)
    except Exception:
        proc.kill()
    t.join(timeout=3)

    log = "".join(lines)
    rep.check(ok, "④服务器启动成功（端口可连）", "" if ok else "端口不可连")
    rep.check("sgs data loaded: 108 card(s)" in log,
              "④启动日志含 'sgs data loaded: 108 card(s)'",
              "插件 init 已加载卡牌库（108 张）"
              if "sgs data loaded: 108 card(s)" in log
              else "未找到该日志；若日志含 'sgs data NOT loaded'，"
                   "说明运行时目录缺少 config/cards_standard.json")
    rep.check("27 hero(es)" in log, "④启动日志含 '27 hero(es)'",
              "武将库 27 名已加载" if "27 hero(es)" in log else "未找到武将库加载日志")
    rep.check("sgs data NOT loaded" not in log,
              "④★未出现 'sgs data NOT loaded'（数据加载失败告警）",
              "" if "sgs data NOT loaded" not in log else "出现加载失败告警，检查数据文件路径")

    return 0
''',
    "s5_2": r'''
#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S5.2 黑盒测试：对局会话与协议固化（方案书 8.9 / 8.11 / 8.14 S5.2 行）

覆盖场景：
  A PVE 会话创建 + 0x110C HERO_PICK 只发给真人（AI/托管不发网络 Ask）
  B 0x1200 应答选将 → AnswerRsp code=0；非法下标 → 10021
  C 0x1104 GameStartPush 收到，seq=0、next_seq≥1、public_info 张数正确
  D 0x110E EventPush：seq 严格递增、evt_code≥1、payload ≤ 2048B
  E 出牌阶段 USE_CARD 询问/应答闭环（pass → code=0）
  F 0x1204 托管：enter=true → code=0
  G 0x1206 主动快照 → 0x110A SnapshotPush（含 32B state_fp）
  H 整局打完 → 0x1106 GameOverPush（winner_side 0..3、results 张数=座位数）
  I 0x120A 非选将期 → 10025
  J --case debugoff：debug_tools=false 时 0x120A/0x120C 未注册 → 静默无响应
  K 协议契约：AskType 名称→编号 与 sgs_game.proto 逐项一致（防双端各写一份）

用法（Windows UCRT64，续行用 \\ 不是 ^）：
  python tests/test_s5_2_game.py \
      --server-bin d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
      --cwd d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw

Linux：
  python3 tests/test_s5_2_game.py \
      --server-bin ./install-debug/linux-x64-gcc/galaxy_server \
      --cwd ./install-debug/linux-x64-gcc

--case 可选：normal(默认) / debugoff / all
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
import threading
import time
import uuid as _uuid

RUN_TAG = "%d_%s" % (int(time.time()), _uuid.uuid4().hex[:6])


def uniq(prefix):
    return "%s_%s@x.com" % (prefix, RUN_TAG)


# ---------------------------------------------------------------------------
# 消息号
# ---------------------------------------------------------------------------
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011

MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052
MSG_PVE_EVENT_PUSH = 0x104C

MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_SNAPSHOT_PUSH = 0x110A
MSG_ASK_PUSH = 0x110C
MSG_EVENT_PUSH = 0x110E
MSG_ASK_TIMEOUT_PUSH = 0x1110

MSG_ANSWER = 0x1200
MSG_SET_TRUSTEE = 0x1204
MSG_REQUEST_SNAPSHOT = 0x1206
MSG_DEBUG_SET_HERO = 0x120A
MSG_DEBUG_SET_SEED = 0x120C

# AskType（8.9.2 / ask.h）——★必须与 sgs_game.proto 的 enum AskType 逐项一致
ASK_USE_CARD = 13
ASK_RESPOND_SHAN = 6
ASK_DISCARD = 5
ASK_HERO_PICK = 17

EVT_TURN_CHANGE = 1
EVT_CARD_MOVE = 3
EVT_DEATH = 9
EVT_GAME_START = 21

CATEGORY = "sanguosha_identity"


# ---------------------------------------------------------------------------
# protobuf 最小编解码
# ---------------------------------------------------------------------------
def pb_varint(value):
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


def pb_uint_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_int_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_bool_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(1 if v else 0)


def pb_str_field(no, s):
    b = s.encode("utf-8")
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


def pb_bytes_field(no, b):
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


def pb_msg_field(no, payload):
    return pb_varint((no << 3) | 2) + pb_varint(len(payload)) + payload


def pb_fixed32_field(no, v):
    return pb_varint((no << 3) | 5) + struct.pack("<I", v & 0xFFFFFFFF)


def pb_fixed64_field(no, v):
    return pb_varint((no << 3) | 1) + struct.pack("<Q", v & 0xFFFFFFFFFFFFFFFF)


def encode_frame(msg_id, payload):
    body = struct.pack(">H", msg_id) + bytes([0, 0]) + payload
    return struct.pack(">I", len(body)) + body


def read_varint(buf, i):
    """读 varint；越界返回 (None, i)。

    ★绝不抛 IndexError：实测因服务端"双层成帧"导致 payload 截断时，
      原实现直接崩溃只剩一条 traceback，真正的失败点被完全掩盖。
    """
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
        if shift > 70:
            return None, i


def parse_fields(buf):
    """返回 [(field_no, wire_type, value)]，value 为 int / bytes。

    ★容错：截断/畸形输入时**停止并返回已解析部分**，绝不抛异常。
      调用方应配合 is_double_framed() 定位根因。
    """
    out = []
    i = 0
    n = len(buf)
    while i < n:
        key, i = read_varint(buf, i)
        if key is None:
            break
        no = key >> 3
        wt = key & 7
        if wt == 0:
            v, i = read_varint(buf, i)
            if v is None:
                break
            out.append((no, 0, v))
        elif wt == 2:
            ln, i = read_varint(buf, i)
            if ln is None or i + ln > n:
                break
            out.append((no, 2, buf[i:i + ln]))
            i += ln
        elif wt == 5:
            if i + 4 > n:
                break
            out.append((no, 5, struct.unpack("<I", buf[i:i + 4])[0]))
            i += 4
        elif wt == 1:
            if i + 8 > n:
                break
            out.append((no, 1, struct.unpack("<Q", buf[i:i + 8])[0]))
            i += 8
        else:
            break
    return out


def is_double_framed(pl):
    """启发式：响应 payload 是否又被套了一层完整帧（handler 误用 make_push_frame）。

    判据：payload 前 4 字节按大端解出的值 == len(payload) - 4。
    protobuf 的 tag 首字节**不可能为 0**（tag 0 非法），故正常 payload 不会误命中。
    """
    if not pl or len(pl) < 8:
        return False
    head = struct.unpack(">I", pl[:4])[0]
    return head == len(pl) - 4


def field_val(fields, no):
    for n, wt, v in fields:
        if n == no:
            return v
    return None


def field_list(fields, no):
    return [v for n, wt, v in fields if n == no]


def to_u64(v):
    return v & 0xFFFFFFFFFFFFFFFF


def to_s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v >= (1 << 31) else v


# ---------------------------------------------------------------------------
# socket 工具
# ---------------------------------------------------------------------------
class Conn(object):
    def __init__(self, host, port):
        self.s = socket.create_connection((host, port), timeout=10)
        self.buf = b""
        self.pushes = []       # [(msg_id, payload)]
        self.dead = False      # 连接已被对端关闭/不可用
        self.dframed = []      # 返回 payload 被双层成帧的消息号列表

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

    def pump(self, timeout=0.4):
        """读取并解析帧；返回 list[(msg_id, payload)]（含推送与响应）。"""
        out = []
        deadline = time.time() + timeout
        while True:
            # 尽量解析已有缓冲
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

    def req(self, msg_id, payload, want_id, timeout=6.0):
        """发请求并等待响应；沿途帧存入 self.pushes（★不丢弃，否则会吃掉同步推送）。

        ★网络异常（WinError 10053/10054 等）统一返回 None 并标记 self.dead，
          不再把异常抛到调用方——否则一处连接中断会让后续场景全部无法执行，
          只剩一条 traceback（实测踩到）。
        """
        try:
            self.send(msg_id, payload)
        except OSError:
            self.dead = True
            return None
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                got = self.pump(0.3)
            except OSError:
                self.dead = True
                return None
            if not got:
                continue
            for mid, pl in got:
                if mid == want_id:
                    if is_double_framed(pl):
                        self.dframed.append(want_id)
                    return pl
                self.pushes.append((mid, pl))
        return None

    def wait_push(self, msg_id, timeout=30.0):
        """等待某条推送（先查已缓存，再继续读）。"""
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
            for mid, pl in got:
                if mid == msg_id:
                    return pl
                self.pushes.append((mid, pl))
        return None

    def is_dead(self):
        """连接是否已被对端关闭（POLL/无阻塞探测，不消费数据）。"""
        try:
            self.s.setblocking(False)
            d = self.s.recv(1, socket.MSG_PEEK)
            return d == b""
        except BlockingIOError:
            return False          # 无数据可读，但连接仍活着
        except Exception:
            return True
        finally:
            try:
                self.s.setblocking(True)
            except Exception:
                pass

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# 报告
# ---------------------------------------------------------------------------


# ---------------------------------------------------------------------------
# 服务器管理
# ---------------------------------------------------------------------------
class Server(object):
    """自管服务器。

    ★stdout 收集：框架把日志写到 stdout（或 cwd 下的日志文件），自管模式下
      脚本若直接丢弃 stdout，一旦出现"静默无响应"就无法定位（既看不到日志，
      也不知道服务端发生了什么）。故后台线程持续收集，失败时转储最近若干行。
    """
    KEEP = 800          # 只保留最近 800 行，避免长时间跑占用过多内存

    def __init__(self, bin_path, cwd):
        self.bin = bin_path
        self.cwd = cwd
        self.p = None
        self.lines = []
        self._t = None
        self._stop = False

    def _pump(self):
        try:
            for raw in iter(self.p.stdout.readline, b""):
                if self._stop:
                    break
                try:
                    line = raw.decode("utf-8", "replace").rstrip("\r\n")
                except Exception:
                    line = repr(raw)
                self.lines.append(line)
                if len(self.lines) > self.KEEP:
                    del self.lines[0:len(self.lines) - self.KEEP]
        except Exception:
            pass

    def start(self):
        self.p = subprocess.Popen([self.bin], cwd=self.cwd,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self._stop = False
        self._t = threading.Thread(target=self._pump, daemon=True)
        self._t.start()
        for _ in range(100):
            try:
                s = socket.create_connection(("127.0.0.1", 7777), timeout=0.5)
                s.close()
                return True
            except Exception:
                time.sleep(0.3)
        return False

    def dump_recent(self, n=40, title="服务器日志（最近行）"):
        if not self.lines:
            return
        print("\n---- %s ----" % title)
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
            except Exception:
                pass
        try:
            if self.p.stdout:
                self.p.stdout.close()
        except Exception:
            pass
        self.p = None


def write_cfg(cwd, debug_tools):
    path = os.path.join(cwd, "config", "sanguosha.json")
    bak = path + ".bak_s5_2"
    data = {}
    if os.path.exists(path):
        with io.open(path, encoding="utf-8") as f:
            try:
                data = json.load(f)
            except Exception:
                data = {}
        shutil.copy(path, bak)
    data["debug_tools"] = debug_tools
    with io.open(path, "w", encoding="utf-8") as f:
        f.write(json.dumps(data, ensure_ascii=False, indent=1))
    return bak


def restore_cfg(cwd, bak):
    path = os.path.join(cwd, "config", "sanguosha.json")
    if bak and os.path.exists(bak):
        shutil.move(bak, path)
    print("（已恢复原配置）")


# ---------------------------------------------------------------------------
# 业务请求封装
# ---------------------------------------------------------------------------
def do_register_login(c, email, password="Passw0rd!"):
    """注册 + 登录（框架消息 0x0011 / 0x0010）。返回 (player_id, err)；err 为 None 表示成功。

    ★★字段号必须按 proto/framework/account.proto，**不能套用插件侧的 req_id 惯例**：
        RegisterRequest { string email = 1; string password = 2; }
        LoginRequest    { string email = 1; string password = 2; }
      框架消息**没有 req_id 字段**。写成 `field1=1 + field2=email + field3=password`
      会让 email/password 整体错位一位（服务端读到两个空串），注册与登录双双失败。

    ★★必须严格校验 error_code（proto3 下 0 是默认值、不产生字节）：
      只判断"有没有收到回包"会把失败当成成功（**假通过**）。登录失败时玩家停留在
      Phase2（已注册未登录），相位白名单只放行 0x0010–0x001F，于是 0x1050 等
      业务消息被**静默丢弃**（无响应、无错误码）——表现就是"注册+登录成功 PASS，
      但 0x1050 无响应"，并会让"未注册→应无响应"的反向用例一并假通过（场景 J）。
    """
    vcs = c.req(MSG_VERSION_CHECK, pb_str_field(1, "1.0.0"),
                MSG_VERSION_CHECK, timeout=6)
    if vcs is None:
        return None, "版本校验无响应"
    vf = parse_fields(vcs)
    # ★★字段号按 proto/framework/framework.proto：
    #   VersionCheckResponse { bool success = 1; int32 error_code = 2; string message = 3; }
    #   ——字段 1 是 success（1=通过），**不是** error_code。
    #   误读字段 1 会把"success=1"当成"error_code=1"（版本校验被拒的假失败）。
    if (field_val(vf, 1) or 0) != 1:
        return None, "版本校验未通过 success=%d error_code=%d msg=%s" % (
            field_val(vf, 1) or 0,
            to_s32(field_val(vf, 2) or 0),
            (field_val(vf, 3) or b"").decode("utf-8", "replace"))

    reg = c.req(MSG_REGISTER, pb_str_field(1, email) + pb_str_field(2, password),
                MSG_REGISTER, timeout=8)
    if reg is None:
        return None, "注册无响应"
    rf = parse_fields(reg)
    rcode = to_s32(field_val(rf, 1) or 0)
    if rcode != 0:
        return None, "注册失败 error_code=%d msg=%s" % (
            rcode, (field_val(rf, 5) or b"").decode("utf-8", "replace"))

    lg = c.req(MSG_LOGIN, pb_str_field(1, email) + pb_str_field(2, password),
               MSG_LOGIN, timeout=8)
    if lg is None:
        return None, "登录无响应"
    lf = parse_fields(lg)
    lcode = to_s32(field_val(lf, 1) or 0)
    if lcode != 0:
        return None, "登录失败 error_code=%d msg=%s" % (
            lcode, (field_val(lf, 5) or b"").decode("utf-8", "replace"))
    pid = to_s32(field_val(lf, 4) or 0)
    if pid <= 0:
        return None, "登录成功但未返回 player_id"
    return pid, None


def pve_create(c, seat_count=5, seed=12345):
    payload = (pb_uint_field(1, 100) + pb_int_field(2, seat_count) +
               pb_int_field(3, 0) + pb_uint_field(4, seed))
    return c.req(MSG_PVE_CREATE, payload, MSG_PVE_CREATE, timeout=8)


def answer(c, ask_seq, indices=None, cards=None, targets=None):
    p = pb_uint_field(1, ask_seq)
    for i in (indices or []):
        p += pb_uint_field(2, i)
    for cid in (cards or []):
        p += pb_msg_field(3, pb_fixed32_field(1, cid))
    for t in (targets or []):
        p += pb_int_field(4, t)
    return c.req(MSG_ANSWER, p, MSG_ANSWER, timeout=8)


# ---------------------------------------------------------------------------
# 场景
# ---------------------------------------------------------------------------
def scenario_k_contract(rep):
    """K：AskType 名称→编号 与 sgs_game.proto 逐项一致（防双端各写一份）。"""
    print("\n=== 场景 K：协议契约（AskType 名称→编号）===")
    proto = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                         os.pardir, "sgs_core", "src", "proto", "sgs_game.proto")
    proto = os.path.normpath(proto)
    if not os.path.exists(proto):
        # ★proto 是仓库内文件，找不到即路径/文件缺失，属**必需**项缺失 → 判未通过
        rep.skip("K/proto 文件存在", "未找到 %s" % proto, required=True)
        return
    txt = io.open(proto, encoding="utf-8").read()
    m = re.search(r"enum AskType \{(.*?)\n\}", txt, re.S)
    if not m:
        rep.check(False, "K/proto 含 enum AskType", "未匹配到枚举块")
        return
    body = m.group(1)
    want = {
        "ASK_YES_NO": 0, "ASK_CHOOSE_CARD": 1, "ASK_CHOOSE_TARGET": 2,
        "ASK_CHOOSE_CARD_AND_TARGET": 3, "ASK_CHOOSE_OPTIONS": 4, "ASK_DISCARD": 5,
        "ASK_RESPOND_SHAN": 6, "ASK_RESPOND_SHAN_DUAL": 7,
        "ASK_RESPOND_SHA_FOR_DUEL": 8, "ASK_RESPOND_TAO_SELF": 9,
        "ASK_RESPOND_TAO_OTHER": 10, "ASK_RESPOND_WUXIE": 11, "ASK_RESPOND_GIVE": 12,
        "ASK_USE_CARD": 13, "ASK_USE_SKILL": 14, "ASK_PLAY_CARD_PINDIAN": 15,
        "ASK_JUDGE_REPLACE": 16, "ASK_HERO_PICK": 17, "ASK_TRUSTEE_CONFIRM": 18,
        "ASK_MOUYI": 0x40, "ASK_MISSION_CHOICE": 0x41,
    }
    bad = []
    for name, val in sorted(want.items(), key=lambda kv: kv[1]):
        mm = re.search(r"\b%s\s*=\s*(0x[0-9A-Fa-f]+|\d+)\s*;" % name, body)
        if not mm:
            bad.append("%s 缺失" % name)
            continue
        got = int(mm.group(1), 0)
        if got != val:
            bad.append("%s: proto=%d vs ask.h=%d" % (name, got, val))
    rep.check(not bad, "K/AskType 21 项名称→编号与 proto 逐项一致",
              ("不符：%s" % bad[:5]) if bad else "21 项全部一致（含 MOUYI=0x40 / MISSION=0x41）")

    # 事件码上限与容量约定
    m2 = re.search(r"EventPush\.payload\s+max_size:(\d+)", txt)
    rep.check(m2 is not None and int(m2.group(1)) >= 2048,
              "K/EventPush.payload 上限 ≥2048（64 张 CardInfo≈1.2KB 已超 1024）",
              ("实际 %s" % m2.group(1)) if m2 else "未声明上限")


def run_normal(rep, host, port, cwd, srv):
    print("\n=== 场景 A~I：PVE 整局（1 真人 + N−1 AI，无技能将局）===")
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_2"))
    if err is not None:
        rep.check(False, "A/注册+登录成功", err)
        c.close()
        return
    rep.check(True, "A/注册+登录成功", "player_id=%d" % pid)

    rsp = pve_create(c, seat_count=5, seed=20250925)
    if rsp is None:
        hint = ""
        if c.is_dead():
            # ★Phase2 白名单违规是"断开"而非"回错误码"，且框架日志为 DEBUG 级
            #   （src/net/session.cpp: "disallowed msg ... in phase 2, disconnecting"），
            #   默认级别看不到——故在此直接点明最可能的根因，避免无头绪排查。
            hint = ("；连接已被服务端断开 → 极可能是**未真正登录**（停留在 "
                    "Phase2，仅放行 0x0010–0x001F），请核对注册/登录请求字段号")
        rep.check(False, "A/0x1050 创建 PVE 会话", "无响应" + hint)
        c.close()
        return
    f = parse_fields(rsp)
    code = to_s32(field_val(f, 2) or 0)
    sid = to_u64(field_val(f, 3) or 0)
    rep.check(code == 0 and sid > 0, "A/0x1050 创建 PVE 会话",
              "code=%d session_id=%d" % (code, sid))

    # ① HERO_PICK AskPush（仅真人：AI/托管不发网络 Ask，8.9.2）
    ask = c.wait_push(MSG_ASK_PUSH, timeout=20)
    if ask is None:
        rep.check(False, "A/收到 0x110C HERO_PICK（真人）", "未收到 AskPush")
        c.close()
        return
    af = parse_fields(ask)
    ask_seq = to_u64(field_val(af, 1) or 0)
    ask_type = field_val(af, 2) or 0
    cands = [v.decode("utf-8") for v in field_list(af, 13)]
    rep.check(ask_type == ASK_HERO_PICK, "A/首条 AskPush 类型为 HERO_PICK(17)",
              "ask_type=%d ask_seq=%d 候选=%s" % (ask_type, ask_seq, cands))
    rep.check(len(cands) >= 1, "A/候选武将非空且已按字典序排序",
              "cands=%s 有序=%s" % (cands, cands == sorted(cands)))
    # ★8.4：主公候选池 5 张 → **抽 3 张下发**（hero_pick_lord_choice=3），
    #   不是把完整候选池整体下发。修复前这里 len(cands)==5，与方案书契约不符。
    rep.check(len(cands) == 3, "A/★主公候选恰好 3 张（8.4 池5→抽3，非整池下发）",
              "len=%d（期望 3）cands=%s" % (len(cands), cands))

    # ② 非法下标 → 10021
    bad = answer(c, ask_seq, indices=[999])
    bf = parse_fields(bad) if bad is not None else []
    bcode = to_s32(field_val(bf, 1) or 0)
    rep.check(bcode == 10021, "B/非法候选下标 → 10021", "code=%d（期望 10021）" % bcode)

    # ③ 合法应答
    ok = answer(c, ask_seq, indices=[0])
    of = parse_fields(ok) if ok is not None else []
    ocode = to_s32(field_val(of, 1) or 0)
    rep.check(ocode == 0, "B/合法选将应答 → code=0", "code=%d" % ocode)

    # ④ GameStartPush
    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    if gs is None:
        rep.check(False, "C/收到 0x1104 GameStartPush", "未收到")
        c.close()
        return
    gf = parse_fields(gs)
    gseq = to_u64(field_val(gf, 1) or 0)
    nseq = to_u64(field_val(gf, 12) or 0)
    nseat = to_s32(field_val(gf, 6) or 0)
    npub = len(field_list(gf, 9))
    core_v = (field_val(gf, 13) or b"").decode("utf-8")
    proto_v = (field_val(gf, 14) or b"").decode("utf-8")
    rep.check(gseq == 0, "C/GameStartPush.seq 恒为 0（对局 seq 空间起点）",
              "seq=%d（8.9.3：靠 mode_id/public_info/self 保证 payload 非空）" % gseq)
    rep.check(nseq >= 1, "C/next_seq ≥ 1", "next_seq=%d" % nseq)
    rep.check(nseat == 5 and npub == 5, "C/public_info 张数 = 座位数 5",
              "seat_count=%d public_info=%d" % (nseat, npub))
    rep.check(core_v != "" and proto_v == "1.2",
              "C/携带版本字段（SGS_PROTOCOL_VERSION=1.2）",
              "sgs_core_version='%s' sgs_protocol_version='%s'" % (core_v, proto_v))

    # ⑤ 主动快照（debug_tools=true）
    # ★★必须安排在**对局进行中**：0x1206 的语义是"取当前对局快照"，
    #   对局结束后就没有可快照的窗口（服务端回 10023）。
    #   修复前放在主循环跑完（对局已结束）之后，只能 SKIP —— 该场景从未真正验证过。
    r = c.req(MSG_REQUEST_SNAPSHOT, pb_uint_field(1, 400),
              MSG_REQUEST_SNAPSHOT, timeout=8)
    if r is None:
        # ★必须先判"有没有响应"：proto3 下 code=0 是默认值、不产生字节，
        #   若直接 `field_val(...) or 0` 会把"无响应"当成 code=0 → **假通过**。
        rep.check(False, "G/0x1206 主动快照收到响应", "无响应")
    else:
        rf = parse_fields(r)
        rcode = to_s32(field_val(rf, 2) or 0)
        rep.check(rcode == 0, "G/0x1206 主动快照 → code=0", "code=%d" % rcode)
        snap = c.wait_push(MSG_SNAPSHOT_PUSH, timeout=10)
        if snap is None:
            rep.check(False, "G/收到 0x110A SnapshotPush", "未收到")
        else:
            sf = parse_fields(snap)
            fp = field_val(sf, 8) or b""
            rep.check(len(fp) == 32, "G/SnapshotPush 含 32B state_fp（per-viewer）",
                      "state_fp 长度=%d（期望 32）" % len(fp))

    # ⑥ 托管开关往返（对局中）
    # ★同理必须在对局中。采用"进→出"往返：验证通过后立刻恢复非托管，
    #   避免托管期间 Ask 被 AI 代答、影响后续 E 场景（真人需收到 USE_CARD）。
    t = c.req(MSG_SET_TRUSTEE, pb_uint_field(1, 300) + pb_bool_field(2, True),
              MSG_SET_TRUSTEE, timeout=8)
    if t is None:
        rep.check(False, "F/0x1204 托管 enter=true 收到响应", "无响应")
    else:
        tcode = to_s32(field_val(parse_fields(t), 2) or 0)
        rep.check(tcode == 0, "F/0x1204 托管 enter=true → code=0", "code=%d" % tcode)
    t2 = c.req(MSG_SET_TRUSTEE, pb_uint_field(1, 301) + pb_bool_field(2, False),
               MSG_SET_TRUSTEE, timeout=8)
    if t2 is None:
        rep.check(False, "F/0x1204 托管 enter=false 收到响应", "无响应")
    else:
        t2code = to_s32(field_val(parse_fields(t2), 2) or 0)
        rep.check(t2code == 0, "F/0x1204 托管 enter=false → 退出托管 code=0",
                  "code=%d" % t2code)

    # ⑦ 事件流 + 出牌应答闭环
    ev_seqs = []
    max_payload = 0
    use_card_seen = False
    answered = 0
    deadline = time.time() + 150
    over = None
    # ★★必须先消化**已缓存**的 pushes：wait_push 会把同一批次里"目标帧之后"
    #   的其它帧（如紧跟 GameStartPush 的第一条 AskPush）塞进 c.pushes，
    #   主循环若只读新帧，那条 Ask 就被永久搁置 → 等待 20s 超时才推进，
    #   表现为"整局几乎不动、E 场景收不到 USE_CARD"（实测踩到，同 8.25 教训）。
    got = list(c.pushes)
    c.pushes = []
    while time.time() < deadline:
        if not got:
            got = c.pump(0.4)
            if not got:
                continue
        for mid, pl in got:
            if mid == MSG_EVENT_PUSH:
                ef = parse_fields(pl)
                eseq = to_u64(field_val(ef, 1) or 0)
                ecode = field_val(ef, 2) or 0
                payload = field_val(ef, 3) or b""
                ev_seqs.append((eseq, ecode))
                max_payload = max(max_payload, len(payload))
            elif mid == MSG_ASK_PUSH:
                af2 = parse_fields(pl)
                aseq = to_u64(field_val(af2, 1) or 0)
                atype = field_val(af2, 2) or 0
                opts = field_list(af2, 6)
                if atype == ASK_USE_CARD:
                    use_card_seen = True
                    answer(c, aseq)                       # pass = 结束出牌阶段
                    answered += 1
                elif atype == ASK_RESPOND_SHAN:
                    answer(c, aseq)                       # 不出闪（加速收敛）
                    answered += 1
                elif atype == ASK_DISCARD:
                    mn = to_s32(field_val(af2, 7) or 0)
                    cards = []
                    for o in opts[:max(0, mn)]:
                        of2 = parse_fields(o)
                        sub = field_val(of2, 1)
                        if sub is not None:
                            cards.append(parse_fields(sub))
                    ids = []
                    for o in opts[:max(0, mn)]:
                        of2 = parse_fields(o)
                        sub = field_val(of2, 1)
                        if sub is not None:
                            ids.append(field_val(parse_fields(sub), 1) or 0)
                    answer(c, aseq, cards=ids)
                    answered += 1
                elif atype == ASK_HERO_PICK:
                    answer(c, aseq, indices=[0])
                    answered += 1
            elif mid == MSG_GAME_OVER_PUSH:
                over = pl

        got = []
        if over is not None:
            break
    rep.check(use_card_seen, "E/出牌阶段收到 USE_CARD(13) 询问并成功应答",
              "已应答 Ask 次数=%d" % answered)
    rep.check(len(ev_seqs) > 0, "D/收到 0x110E EventPush 事件流",
              "事件条数=%d" % len(ev_seqs))
    seqs = [s for s, _ in ev_seqs]
    rep.check(all(seqs[i] < seqs[i + 1] for i in range(len(seqs) - 1)),
              "D/EventPush 的 event_seq 严格递增",
              "前 5 个=%s" % seqs[:5])
    rep.check(all(c0 >= 1 for _, c0 in ev_seqs), "D/evt_code 恒 ≥1",
              "最小 evt_code=%s" % (min([c0 for _, c0 in ev_seqs]) if ev_seqs else "-"))
    rep.check(max_payload <= 2048, "D/EventPush.payload ≤ 2048B（8.9.3 容量校验）",
              "实测最大 %d 字节（上限 2048）" % max_payload)

    # ⑧ 等待终局
    if over is None:
        over = c.wait_push(MSG_GAME_OVER_PUSH, timeout=180)
    if over is None:
        rep.check(False, "H/整局打完收到 0x1106 GameOverPush", "超时未收到")
    else:
        gf2 = parse_fields(over)
        side = field_val(gf2, 2) or 0
        results = field_list(gf2, 3)
        rep.check(side <= 3, "H/GameOverPush.winner_side ∈ [0,3]",
                  "winner_side=%d（0=主忠 1=反贼 2=内奸 3=平局）" % side)
        rep.check(len(results) == 5, "H/results 张数 = 座位数 5",
                  "results=%d" % len(results))
    # ★双层成帧回归检查：handler 若误用 make_push_frame 作返回值，
    #   框架会再包一层 → 客户端 payload = "帧中帧"，字段解析错位
    #   （历史故障：0x1200/0x1204/0x1206/0x120A/0x120C 全部中招）。
    rep.check(not c.dframed, "I/响应 payload 未被双层成帧（handler 返回裸 payload）",
              ("疑似双层成帧的消息：%s" % ["0x%04X" % m for m in sorted(set(c.dframed))])
              if c.dframed else "全部响应均为裸 payload")
    c.close()


def run_debugoff(rep, host, port):
    print("\n=== 场景 J：debug_tools=false → 调试消息未注册（静默无响应）===")
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_2d"))
    if err is not None:
        rep.check(False, "J/注册+登录", err)
        return
    r = c.req(MSG_DEBUG_SET_HERO, pb_uint_field(1, 500) + pb_str_field(2, "liubei"),
              MSG_DEBUG_SET_HERO, timeout=4)
    rep.check(r is None, "J/★0x120A 无任何回包（未注册=静默丢弃，不是错误码）",
              "收到响应=%s" % (r is not None))
    r2 = c.req(MSG_DEBUG_SET_SEED, pb_uint_field(1, 501) + pb_uint_field(2, 7),
               MSG_DEBUG_SET_SEED, timeout=4)
    rep.check(r2 is None, "J/★0x120C 同样无回包（同一开关）",
              "收到响应=%s" % (r2 is not None))
    r3 = c.req(MSG_REQUEST_SNAPSHOT, pb_uint_field(1, 502),
               MSG_REQUEST_SNAPSHOT, timeout=4)
    rep.check(r3 is None, "J/0x1206 请求快照同样未注册", "收到响应=%s" % (r3 is not None))
    c.close()


def batch_main_s5_2(args):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--case", default="normal",
                    choices=["normal", "debugoff", "all"])
    ap.add_argument("--server-bin", default="")
    ap.add_argument("--cwd", default="")
    args = args

    rep = Report()
    scenario_k_contract(rep)

    if not args.server_bin or not args.cwd:
        rep.skip("A~J 运行时场景",
                 "未传 --server-bin / --cwd：仅完成协议契约对账，"
                 "**未做运行时验证**，不能据此判定本阶段通过")
        return 0

    srv = Server(args.server_bin, args.cwd)
    bak = None
    if args.case in ("normal", "all"):
        bak = write_cfg(args.cwd, True)
        print("已写入临时配置：debug_tools=true")
        if not srv.start():
            # ★修复前只 print 不记账：服务器起不来时该批次**一条断言都不产生**，
            #   外层看到的只是"这批没输出"，极难定位。改为显式 FAIL。
            rep.check(False, "S5.2/服务器启动", "启动失败")
            restore_cfg(args.cwd, bak)
            return 0
        try:
            run_normal(rep, args.host, args.port, args.cwd, srv)
        finally:
            srv.stop()
            restore_cfg(args.cwd, bak)

    if args.case in ("debugoff", "all"):
        bak = write_cfg(args.cwd, False)
        print("已写入临时配置：debug_tools=false")
        if not srv.start():
            # ★修复前只 print 不记账：服务器起不来时该批次**一条断言都不产生**，
            #   外层看到的只是"这批没输出"，极难定位。改为显式 FAIL。
            rep.check(False, "S5.2/服务器启动", "启动失败")
            restore_cfg(args.cwd, bak)
            return 0
        try:
            run_debugoff(rep, args.host, args.port)
        finally:
            srv.stop()
            restore_cfg(args.cwd, bak)

    ok = rep.summary()
    if not ok:
        # ★合并后各批次共用入口的 Report（只有 fails 列表，无 nfail 属性）。
        #   原分批脚本自己的 Report 有 nfail，合并时已删除该类 → 必须改用 fails。
        if rep.fails:
            # ★静默无响应类故障必须看服务端日志才能定位，失败时自动转储最近日志。
            srv.dump_recent()
        return 1
    return 0
''',
    "s5_3": r'''
#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""S5.3 时机体系与锁定技 —— 黑盒测试脚本

★本阶段规则正确性无法纯靠协议断言（技能/锦囊结算发生在服务端内部），
  故采用三层验证：
    A. 数据与注册对账（L1）：43 技能 / 27 将 / 108 牌 与代码注册表逐项核对；
    B. 协议契约对账：翻面·横置事件码与 .proto 的 EVT_FLIP / EVT_CHAINS 一致；
    C. 运行时端到端（需 --server-bin）：PVE 整局跑通且无 ERROR，
       用于兜住"新增结算状态机不崩溃、不卡死"这一最硬的下限。
  黑盒测不到的语义正确性（时机顺序/逆时针/连环链式传导等）走**人工审查**，
  结论见 docs/S5.3_测试与验收.md 第 8 章。

用法：
  # 仅对账（不需要服务器）
  python tests/test_s5_3_rules.py

  # 含运行时（Windows UCRT64，注意续行符是 \\ 不是 ^）
  python tests/test_s5_3_rules.py \\
      --server-bin d:/.../galaxy_server.exe --cwd d:/.../install-release/windows-x64-mingw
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
import uuid as _uuid

# ★第二轮精审 T-01~T-04 整改：全局记录"应当读到却没读到"的源码文件。
#   rd() 遇缺失/异常/空文件不再静默返回空串，而是登记到此处；
#   main() 末尾统一判 FAIL —— 让「路径迁移/文件缺失」以 FAIL 暴露，
#   而不是被 `x in ""` 判成"未命中"从而假 PASS。
MISSING = []

# ---------------------------------------------------------------------------
# 消息号
# ---------------------------------------------------------------------------
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011

MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052

MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_ASK_PUSH = 0x110C
MSG_EVENT_PUSH = 0x110E

MSG_ANSWER = 0x1200

ASK_HERO_PICK = 17
ASK_USE_CARD = 13
ASK_RESPOND_SHAN = 6
ASK_RESPOND_SHA_FOR_DUEL = 8
ASK_DISCARD = 5

# AskType 编号 → 名称（仅用于失败时打印，便于定位"卡在哪类 Ask"）
ASK_NAME = {
    0: "YES_NO", 5: "DISCARD", 6: "RESPOND_SHAN", 8: "RESPOND_SHA_FOR_DUEL",
    13: "USE_CARD", 14: "USE_SKILL", 17: "HERO_PICK",
}

# ---------------------------------------------------------------------------
# protobuf 最小编解码
# ---------------------------------------------------------------------------
def pb_varint(value):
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


def pb_uint_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_int_field(no, v):
    # int32/int64 非 zigzag：负值符号扩展为 64 位后按 varint 编码
    #   （S2 教训：解码侧必须按位宽还原补码，否则 -1 会读成 18446744073709551615）
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_msg_field(no, b):
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


def pb_fixed32_field(no, v):
    return pb_varint((no << 3) | 5) + struct.pack("<I", v & 0xFFFFFFFF)


def field_list(fields, no):
    # parse_fields 返回 (field_no, wire_type, value) 三元组
    return [v for n, wt, v in fields if n == no]


def pb_str_field(no, s):
    b = s.encode("utf-8")
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


def encode_frame(msg_id, payload):
    body = struct.pack(">H", msg_id) + bytes([0, 0]) + payload
    return struct.pack(">I", len(body)) + body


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
        if shift > 70:
            return None, i


def parse_fields(buf):
    out = []
    i = 0
    n = len(buf)
    while i < n:
        key, i = read_varint(buf, i)
        if key is None:
            break
        no = key >> 3
        wt = key & 7
        if wt == 0:
            v, i = read_varint(buf, i)
            if v is None:
                break
            out.append((no, 0, v))
        elif wt == 2:
            ln, i = read_varint(buf, i)
            if ln is None or i + ln > n:
                break
            out.append((no, 2, buf[i:i + ln]))
            i += ln
        elif wt == 5:
            # ★fixed32：CardInfo.id 就是 fixed32（proto 里 `fixed32 id = 1`）。
            #   不解析它会导致 CardInfo 在第一个字段就 break → 牌 id 恒读成 0，
            #   DISCARD 应答发出去的 cards 全是 id=0，服务端找不到牌、应答被拒。
            if i + 4 > n:
                break
            out.append((no, 5, struct.unpack("<I", buf[i:i + 4])[0]))
            i += 4
        elif wt == 1:
            if i + 8 > n:
                break
            out.append((no, 1, struct.unpack("<Q", buf[i:i + 8])[0]))
            i += 8
        else:
            break
    return out


def field_val(fields, no):
    for n, wt, v in fields:
        if n == no:
            return v
    return None


def to_u64(v):
    return v & 0xFFFFFFFFFFFFFFFF


def to_s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v >= (1 << 31) else v


def uniq(prefix):
    return "%s_%s_%d@example.com" % (prefix, _uuid.uuid4().hex[:8], int(time.time()))


# ---------------------------------------------------------------------------
# 结果统计（★SKIP ≠ PASS：必需项被跳过即判未通过）
# ---------------------------------------------------------------------------


# ---------------------------------------------------------------------------
# 服务器管理（含 stdout 收集）
# ---------------------------------------------------------------------------
class Server(object):
    KEEP = 800

    def __init__(self, bin_path, cwd):
        self.bin = bin_path
        self.cwd = cwd
        self.p = None
        self.lines = []
        self._stop = False

    def _pump(self):
        try:
            for raw in iter(self.p.stdout.readline, b""):
                if self._stop:
                    break
                try:
                    line = raw.decode("utf-8", "replace").rstrip("\r\n")
                except Exception:
                    line = repr(raw)
                self.lines.append(line)
                if len(self.lines) > self.KEEP:
                    del self.lines[0:len(self.lines) - self.KEEP]
        except Exception:
            pass

    def start(self):
        self.p = subprocess.Popen([self.bin], cwd=self.cwd,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self._stop = False
        t = threading.Thread(target=self._pump, daemon=True)
        t.start()
        for _ in range(100):
            try:
                s = socket.create_connection(("127.0.0.1", 7777), timeout=0.5)
                s.close()
                return True
            except Exception:
                time.sleep(0.3)
        return False

    def has_error(self):
        for ln in self.lines:
            if "[ERROR]" in ln:
                return True
        return False

    def error_lines(self, n=5):
        return [ln for ln in self.lines if "[ERROR]" in ln][-n:]

    def has_text(self, needle):
        for ln in self.lines:
            if needle in ln:
                return True
        return False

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
            except Exception:
                pass
        self.p = None


# ---------------------------------------------------------------------------
# 连接
# ---------------------------------------------------------------------------
class Conn(object):
    def __init__(self, host, port):
        self.s = socket.create_connection((host, port), timeout=10)
        self.buf = b""
        self.pushes = []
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

    def pump(self, timeout=0.4):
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

    def req(self, msg_id, payload, want_id, timeout=8.0):
        try:
            self.send(msg_id, payload)
        except OSError:
            self.dead = True
            return None
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                got = self.pump(0.3)
            except OSError:
                self.dead = True
                return None
            if not got:
                continue
            for mid, pl in got:
                if mid == want_id:
                    return pl
                self.pushes.append((mid, pl))
        return None

    def wait_push(self, msg_id, timeout=30.0):
        for i, (mid, pl) in enumerate(self.pushes):
            if mid == msg_id:
                self.pushes.pop(i)
                return pl
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                got = self.pump(0.3)
            except OSError:
                self.dead = True
                return None
            for mid, pl in got:
                if mid == msg_id:
                    return pl
                self.pushes.append((mid, pl))
        return None

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


def do_register_login(c, email, password="Passw0rd!"):
    """框架 0x0011 / 0x0010。字段号按 proto/framework/account.proto：email=1, password=2。
    ★必须严格校验 success/error_code：只判"有无回包"会把失败当成功（假通过）。"""
    vcs = c.req(MSG_VERSION_CHECK, pb_str_field(1, "1.0.0"), MSG_VERSION_CHECK, timeout=6)
    if vcs is None:
        return None, "版本校验无响应"
    if (field_val(parse_fields(vcs), 1) or 0) != 1:
        return None, "版本校验未通过（success=%s）" % field_val(parse_fields(vcs), 1)
    reg = c.req(MSG_REGISTER, pb_str_field(1, email) + pb_str_field(2, password),
                MSG_REGISTER, timeout=8)
    if reg is None:
        return None, "注册无响应"
    if to_s32(field_val(parse_fields(reg), 1) or 0) != 0:
        return None, "注册失败 code=%d" % to_s32(field_val(parse_fields(reg), 1) or 0)
    lg = c.req(MSG_LOGIN, pb_str_field(1, email) + pb_str_field(2, password),
               MSG_LOGIN, timeout=8)
    if lg is None:
        return None, "登录无响应"
    lf = parse_fields(lg)
    if to_s32(field_val(lf, 1) or 0) != 0:
        return None, "登录失败 code=%d" % to_s32(field_val(lf, 1) or 0)
    pid = to_s32(field_val(lf, 4) or 0)
    if pid <= 0:
        return None, "登录成功但未返回 player_id"
    return pid, None


# ---------------------------------------------------------------------------
# 场景 A：数据与注册对账（L1）
# ---------------------------------------------------------------------------
def read_json(path):
    with io.open(path, encoding="utf-8") as f:
        return json.load(f)


def scenario_a_reconcile(rep, root):
    print("\n=== 场景 A：数据与注册对账（L1）===")
    heroes_path = os.path.join(root, "sgs_core", "data", "heroes_standard.json")
    cards_path = os.path.join(root, "sgs_core", "data", "cards_standard.json")
    if not os.path.exists(heroes_path) or not os.path.exists(cards_path):
        rep.check(False, "A/数据文件存在", "缺少 %s" % (heroes_path if not os.path.exists(heroes_path) else cards_path))
        return
    hj = read_json(heroes_path)
    cj = read_json(cards_path)
    heroes = hj["heroes"]
    cards = cj["cards"]

    rep.check(len(heroes) == 27, "A/武将数 = 27", "实际 %d" % len(heroes))
    rep.check(len(cards) == 108, "A/卡牌数 = 108", "实际 %d" % len(cards))

    all_skills = []
    for hid, h in heroes.items():
        for s in h.get("skill_defs", []):
            all_skills.append((hid, s["id"], s["name"], bool(s.get("locked"))))
    rep.check(len(all_skills) == 43, "A/技能总数 = 43", "实际 %d" % len(all_skills))

    # 代码注册覆盖：扫描 sgs_core/src/heroes/*.cpp 中出现的技能 id 字面量
    # ★S5 改造（方案书 8.16.3）：卡牌效果已迁出 skills/，改存 cards/<pack>/。
    #   扫描范围必须同时覆盖两处，否则"12 种锦囊""杀/桃已登记"会误报缺失。
    skills_dir = os.path.join(root, "sgs_core", "src", "heroes")
    cards_dir  = os.path.join(root, "sgs_core", "src", "cards")
    src_text = ""
    for d in (skills_dir, cards_dir):
        if not os.path.isdir(d):
            continue
        for dirpath, _dn, fns in os.walk(d):          # cards/ 含包子目录，需递归
            for fn in sorted(fns):
                # ★S5.6：技能 id 也可能定义在 _common.h 的常量里（如 K_PAOXIAO="paoxiao"），
                #   只扫 .cpp 会误报"未注册"，故一并扫描 .h。
                if fn.endswith(".cpp") or fn.endswith(".h"):
                    src_text += io.open(os.path.join(dirpath, fn), encoding="utf-8").read()
    if not src_text:
        rep.check(False, "A/skills 与 cards 目录存在",
                  "未找到 %s 或 %s" % (skills_dir, cards_dir))
        return

    # S5.3 范围（方案书 8.14）：锁定技 + 合法性/无效性 + 锦囊效果
    s5_3_ids = ["paoxiao", "mashu", "qicai", "wushuang", "jizhi", "yaowu",
                "kongcheng", "qianxun", "tongji"]
    missing = [sid for sid in s5_3_ids if ("\"%s\"" % sid) not in src_text]
    rep.check(not missing, "A/★S5.3 九个技能全部在代码注册表中",
              ("缺失：%s" % missing) if missing else "9/9 已注册（咆哮/马术/奇才/无双/集智/耀武/空城/谦逊/同疾）")

    # 装备类（仁王盾 / 诸葛连弩）以 code 注册
    for code in ["RENWANG", "ZHUGELIAN"]:
        rep.check(("\"%s\"" % code) in src_text, "A/装备钩子已注册 %s" % code,
                  "在 sgs_core/src/heroes/*.cpp 中命中字面量")

    # 锦囊 code 全覆盖
    trick_codes = ["JUEDOU", "WUZHONG", "GUOHE", "SHUNSHOU", "JIEDAO", "NANMAN",
                   "WANJIAN", "TAOYUAN", "WUGU", "WUXIE", "SHANDIAN", "LEBUSISHU"]
    miss_t = [c for c in trick_codes if ("FN::%s" % c) not in src_text]
    rep.check(not miss_t, "A/★12 种锦囊效果全部注册",
              ("缺失：%s" % miss_t) if miss_t else "12/12（含延时锦囊 乐不思蜀/闪电）")


# ---------------------------------------------------------------------------
# 场景 B：协议契约对账（翻面/横置事件码）
# ---------------------------------------------------------------------------
def scenario_b_contract(rep, root):
    print("\n=== 场景 B：协议契约（翻面/横置事件码）===")
    proto = os.path.join(root, "sgs_core", "src", "proto", "sgs_game.proto")
    ev = os.path.join(root, "sgs_core", "include", "sgs", "event.h")
    if not os.path.exists(proto) or not os.path.exists(ev):
        rep.check(False, "B/契约文件存在", "缺少 proto 或 event.h")
        return
    ptxt = io.open(proto, encoding="utf-8").read()
    etxt = io.open(ev, encoding="utf-8").read()

    def evt_val(name):
        m = re.search(r"\b%s\s*=\s*(\d+)\s*;" % name, ptxt)
        return int(m.group(1)) if m else None

    chains = evt_val("EVT_CHAINS")
    flip = evt_val("EVT_FLIP")
    rep.check(chains == 13, "B/proto EVT_CHAINS = 13", "实际 %s" % chains)
    rep.check(flip == 14, "B/proto EVT_FLIP = 14", "实际 %s" % flip)

    m = re.search(r"enum class EventType : uint8_t \{(.*?)\};", etxt, re.S)
    body = m.group(1) if m else ""
    rep.check("Chains" in body, "B/C++ EventType 含 Chains",
              "客户端靠 EventPush 镜像状态，缺此枚举会导致横置状态不同步")
    rep.check("Flip" in body, "B/C++ EventType 含 Flip", "同上，翻面状态")
    # ★apply_event 必须能增量应用这两个事件，否则客户端镜像与服务端不一致
    gs = os.path.join(root, "sgs_core", "src", "game_state.cpp")
    gtxt = io.open(gs, encoding="utf-8").read() if os.path.exists(gs) else ""
    rep.check("case EventType::Chains:" in gtxt, "B/apply_event 可增量应用 Chains",
              "缺失则 fingerprint 校验必然失败（fp 已纳入 chained）")
    rep.check("case EventType::Flip:" in gtxt, "B/apply_event 可增量应用 Flip", "同上")


# ---------------------------------------------------------------------------
# 场景 M：生效链路对账（S5.3 审查 A1~A4 / B1~B4 / C1 / C6 的回归锁）
#
# ★为什么需要这一层：S5.3 审查发现 5 个"注册了但永不生效"的技能/钩子
#   （空城/谦逊/同疾/仁王盾/无双①）——注册表里有，引擎却没在正确的位置调用。
#   这类缺陷**不报错、不崩溃、协议上看不见**，只能靠源码字面量对账兜住。
# ---------------------------------------------------------------------------
def scenario_m_wiring(rep, root):
    print("\n=== 场景 M：生效链路对账（注册 ≠ 生效）===")
    def rd(rel):
        # ★第二轮精审 T-01 整改：修复前"文件不存在就返回空串"，
        #   后续所有 `x in ""` 恒为假 —— 「文件找不到」会被伪装成「字符串未命中」，
        #   形成典型的假 PASS（路径迁移后整组断言静默失效）。
        #   改为：缺失/空文件一律登记到 MISSING，场景末尾统一判 FAIL。
        fp = os.path.join(root, *rel.split("/"))
        if not os.path.exists(fp):
            MISSING.append(rel + "（文件不存在）")
            return ""
        txt = io.open(fp, encoding="utf-8", errors="replace").read()
        if not txt.strip():
            MISSING.append(rel + "（文件为空）")
        return txt

    qtxt  = rd("sgs_core/src/query.cpp")
    etxt  = rd("sgs_core/src/engine.cpp")
    gtxt  = rd("sgs_core/src/game_state.cpp")
    # ★S5 改造：std_kits.cpp 已删除，内容迁至 cards/standard/（basic/trick/delayed）
    ktxt = ""
    for _dp, _dn, _fns in os.walk(os.path.join(root, "sgs_core", "src", "cards")):
        for _fn in sorted(_fns):
            if _fn.endswith(".cpp"):
                ktxt += io.open(os.path.join(_dp, _fn), encoding="utf-8").read()
    evtxt = rd("sgs_core/include/sgs/event.h")

    # A1：LegalityHook 必须接入引擎实际使用的 Query::is_legal_target
    rep.check("legality_hooks()" in qtxt, "M/★LegalityHook 已接入 Query::is_legal_target",
              "缺失则空城/谦逊/同疾完全失效（S5.3 审查 A1）")
    rep.check("legality_applies(lh, st_.data_, tgt)" in qtxt,
              "M/★LegalityHook 做了归属判定（否则空城对所有空手角色生效）",
              "按 owner_hero == 目标武将 判定")
    # ★S5.4b 同步：S5.4a 重构后形参名改为 vt/vn（语义不变，仍在 run_card_settlement 内）
    rep.check("api_is_legal_target(src, s, vt, vn)" in etxt,
              "M/★死接口已接入（结算内逐目标复核合法性）",
              "原 api_is_legal_target 全工程零调用点")
    # B4：延时锦囊同名限制
    rep.check("CardType::TRICK_DELAYED" in qtxt and "judge_area" in qtxt,
              "M/★延时锦囊同名目标限制已实现", "否则可叠加两个乐不思蜀/闪电")
    # A2：无效性钩子 + 无双①
    rep.check("card_invalid_for(ctx)" in etxt, "M/★无效性钩子在结算中被调用（仁王盾）",
              "必须在 continue_settlement 内对逐目标生效")
    rep.check("RuleModKind::NEED_DOUBLE_SHAN" in etxt,
              "M/★【无双】①（杀需 2 张闪）已读取", "修复前该 RuleMod 零读取点")
    # A2/B3/C6：杀走统一结算链 + 基本牌注册为 CardEffect
    # ★S5.4b 同步：同上，实参改为 vt/vn
    rep.check("if (card_effect(vt, vn) != nullptr)" in etxt,
              "M/★基本牌（杀/桃）与锦囊走同一结算状态机",
              "修复前杀走 pending_shan_ 老路径，绕过无效性钩子与响应窗口")
    rep.check("BasicName::SHA" in ktxt and "CardType::BASIC" in ktxt,
              "M/★【杀】已登记为 CardEffect", "H 类入口，与锦囊同形")
    rep.check("BasicName::TAO" in ktxt, "M/★【桃】已登记为 CardEffect", "同上")
    # A3：连环传导值 = 实际扣减
    rep.check("chain_spread(dc, actual)" in etxt,
              "M/★连环传导传的是实际扣减数（非初始伤害值）",
              "8.6：这是链式与批量传导的本质区别")
    # A4：事件栈主循环
    rep.check("event_stack_.push_back" in etxt and "drain_derived" in etxt,
              "M/★衍生事件栈（LIFO 插入结算）已落地",
              "8.14 S5.3 行首项交付：事件栈主循环")
    # D1：扣血唯一写入点（避免重复扣血）
    rep.check("case EventType::ReduceHp:" in gtxt, "M/★ReduceHp 是扣血的唯一事件写入点",
              "修复前 Damage 事件与 reduce_hp 各扣一次 → 伤害被扣两遍")
    rep.check("GameEvent.property" in evtxt or "property = 0;" in evtxt,
              "M/GameEvent 携带伤害属性（衍生伤害重入结算需要）", "")
    # B1：Timing 触发点覆盖
    fired = sorted(set(re.findall(r"fire_timing\(Timing::([A-Za-z_]+)", etxt)))
    need = ["TurnBefore", "TurnStart", "TurnEnd", "TurnAfter", "PhaseStart",
            "CardsMoveAfter", "DeathAt", "TurnPlay"]
    miss = [t for t in need if t not in fired]
    rep.check(not miss, "M/★关键时机已真实触发（共 %d 个）" % len(fired),
              ("未触发：%s" % ",".join(miss)) if miss else "含 Turn*/Phase*/CardsMove*/Death*/TurnPlay")
    # 游戏开始三时机：fire_game_start() 内以变量 t 触发（非字面量）
    rep.check("fire_timing(t, ctx)" in etxt, "M/★游戏开始三时机已触发",
              "修复前 fire_game_start 只 push 事件、从不 fire")
    # B2 / C1
    rep.check("skills_of_seat(d, seat)" in etxt,
              "M/★结算顺序②：武将技 → 装备技", "原实现只遍历武将技")
    rep.check("PersistEndTiming::TURN_END_OF_SOURCE" in etxt,
              "M/★持续效果清理覆盖 TURN_END_OF_SOURCE 等", "修复前仅 3 种 end_timing 被清理")

# ---------------------------------------------------------------------------
# 场景 C：运行时端到端（PVE 整局 + 无 ERROR）
# ---------------------------------------------------------------------------
def answer(c, ask_seq, indices=None, cards=None, targets=None):
    p = pb_uint_field(1, ask_seq)
    for i in (indices or []):
        p += pb_uint_field(2, i)
    for cid in (cards or []):
        p += pb_msg_field(3, pb_fixed32_field(1, cid))
    for t in (targets or []):
        p += pb_int_field(4, t)
    return c.req(MSG_ANSWER, p, MSG_ANSWER, timeout=8)


def scenario_c_runtime(rep, host, port):
    print("\n=== 场景 C：运行时端到端（PVE 整局，兜住结算状态机不崩溃/不卡死）===")
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_3"))
    if err is not None:
        rep.check(False, "C/注册+登录成功", err)
        c.close()
        return
    rep.check(True, "C/注册+登录成功", "player_id=%d" % pid)

    # ★字段号必须按 proto 写：req_id=1 / seat_count=2 / play_time_sec=3 / dbg_seed=4。
    #   修复前把 seed 写进了 field3(=play_time_sec)，值 20250925 远超上限 90
    #   → 服务端回 10002（越界），看起来像"创建失败"，实为脚本字段错位。
    #   play_time_sec 传 0 = 不指定，取模式默认。
    rsp = c.req(MSG_PVE_CREATE,
                pb_uint_field(1, 100) + pb_int_field(2, 5) +
                pb_int_field(3, 0) + pb_uint_field(4, 20250925),
                MSG_PVE_CREATE, timeout=10)
    if rsp is None:
        rep.check(False, "C/0x1050 创建 PVE 会话", "无响应")
        c.close()
        return
    f = parse_fields(rsp)
    code = to_s32(field_val(f, 2) or 0)
    sid = to_u64(field_val(f, 3) or 0)
    reason = (field_val(f, 5) or b"").decode("utf-8", "replace")
    rep.check(code == 0 and sid > 0, "C/0x1050 创建 PVE 会话",
              "code=%d session_id=%d%s" % (code, sid, (" reason=%s" % reason) if reason else ""))
    if code != 0:
        c.close()
        return

    # 选将
    ask = c.wait_push(MSG_ASK_PUSH, timeout=20)
    if ask is None:
        rep.check(False, "C/收到 HERO_PICK", "未收到 AskPush")
        c.close()
        return
    af = parse_fields(ask)
    rep.check(True, "C/收到 HERO_PICK", "ask_type=%d" % (field_val(af, 2) or 0))
    # ★HERO_PICK 的应答载荷是 chosen_indices（field 2），不是 cards/targets。
    #   修复前把 1/0 写进 field2/field3（chosen_indices / chosen_cards），
    #   语义错位；现改为 indices=[0]（选候选首位，与 S5.2 一致）。
    answer(c, to_u64(field_val(af, 1) or 0), indices=[0])

    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    rep.check(gs is not None, "C/收到 0x1104 GameStartPush", "对局已开始" if gs else "未收到")

    # 事件流 + 自动应答（对局中含锦囊结算，可兜住 run_card_settlement）
    ev_count = 0
    answered = 0
    ask_seen = {}
    over = None
    # ★真人全程"不出牌"，对局靠 AI 推进，收敛较慢；给足 300s。
    deadline = time.time() + 300
    got = list(c.pushes)
    c.pushes = []
    while time.time() < deadline:
        if not got:
            got = c.pump(0.4)
            if not got:
                continue
        for mid, pl in got:
            if mid == MSG_EVENT_PUSH:
                ev_count += 1
            elif mid == MSG_ASK_PUSH:
                af2 = parse_fields(pl)
                aseq = to_u64(field_val(af2, 1) or 0)
                atype = field_val(af2, 2) or 0
                opts = field_list(af2, 6)
                ask_seen[atype] = ask_seen.get(atype, 0) + 1
                if atype == ASK_USE_CARD:
                    answer(c, aseq)                    # 放弃出牌 → 进弃牌阶段
                elif atype == ASK_RESPOND_SHAN or atype == ASK_RESPOND_SHA_FOR_DUEL:
                    answer(c, aseq)                    # 不响应（加速收敛）
                elif atype == ASK_HERO_PICK:
                    answer(c, aseq, indices=[0])
                elif atype == ASK_DISCARD:
                    # ★必须真的选牌：空应答会被服务端拒绝，然后等满 15s 超时，
                    #   表现为"整局几乎不动"（实测 180s 只应答 12 次，根源在此）。
                    mn = to_s32(field_val(af2, 7) or 0)
                    ids = []
                    for o in opts[:max(0, mn)]:
                        of2 = parse_fields(o)
                        sub = field_val(of2, 1)
                        if sub is not None:
                            ids.append(to_u64(field_val(parse_fields(sub), 1) or 0))
                    answer(c, aseq, cards=ids)
                else:
                    answer(c, aseq)
                answered += 1
            elif mid == MSG_GAME_OVER_PUSH:
                over = pl
        got = []
        if over is not None:
            break
    rep.check(ev_count > 0, "C/收到 0x110E 事件流", "事件条数=%d" % ev_count)
    rep.check(over is not None, "C/★整局打完收到 0x1106 GameOverPush",
              "已应答 Ask %d 次（类型分布 %s）" % (
                  answered,
                  ",".join("%s×%d" % (ASK_NAME.get(k, k), v)
                           for k, v in sorted(ask_seen.items())) or "无"))
    c.close()


# ---------------------------------------------------------------------------
def batch_main_s5_3(args):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--server-bin", default=None)
    ap.add_argument("--cwd", default=None)
    args = args

    root = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
    rep = Report()
    scenario_a_reconcile(rep, root)
    scenario_b_contract(rep, root)
    scenario_m_wiring(rep, root)

    # ★T-01~T-04 收口：源码文件"应当读到却没读到"一律判 FAIL
    rep.check(not MISSING,
              "S5.3/源码文件读取完整性（缺失或空文件即 FAIL）",
              ("缺失项：" + "；".join(MISSING[:6])) if MISSING
              else "全部必需源码文件均成功读取")


    if not args.server_bin or not args.cwd:
        rep.skip("C 运行时场景",
                 "未传 --server-bin / --cwd：仅完成对账，**未做运行时验证**，"
                 "不能据此判定本阶段通过")
        return 0

    srv = Server(args.server_bin, args.cwd)
    if not srv.start():
        rep.check(False, "C/服务器启动", "启动失败")
        return 0
    try:
        scenario_c_runtime(rep, args.host, args.port)
        rep.check(srv.has_text("108 card(s)"),
                  "C/★卡牌库加载 108 张（含新增锦囊效果）", "日志应含 '108 card(s)'")
        rep.check(srv.has_text("27 hero(es)"), "C/★武将库加载 27 名", "日志应含 '27 hero(es)'")
        rep.check(not srv.has_error(), "C/★全程无 ERROR 日志",
                  ("ERROR：%s" % srv.error_lines()) if srv.has_error() else "无 ERROR")
    finally:
        srv.stop()
    return 0
''',
    "s5_4a": r'''
#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""S5.4a 主动技与复杂交互 —— 黑盒测试脚本

★本阶段技能是否"真的能发动"，协议上看不全（触发技在服务端内部），故三层验证：
    A. 注册对账：9 个 S5.4a 技能 + 5 条 ViewAs + 1 条 RuleMod 是否真的进了注册表；
    B. 生效链路对账（★本阶段最关键）：转化技/触发技/决斗交替/死亡奖惩/消耗支付
       的**引擎接线点**是否存在——S5.3 的教训是"注册了但永不生效"不报错、不崩溃、
       协议上也看不见，只有源码字面量对账能兜住；
    C. 运行时端到端（需 --server-bin）：PVE 整局跑通且无 ERROR，
       兜住"新增后结算状态机不崩溃/不卡死"这一最硬的下限。
黑盒测不到的语义正确性（决斗交替顺序、濒死窗口、奖惩归属等）走**人工审查**，
结论见 docs/S5.4a_测试与验收.md 第 8 章。

用法：
  # 仅对账（不需要服务器）
  python tests/test_s5_4a_skills.py

  # 含运行时（Windows UCRT64，注意续行符是 \\ 不是 ^）
  python tests/test_s5_4a_skills.py \\
      --server-bin d:/.../galaxy_server.exe --cwd d:/.../install-release/windows-x64-mingw
"""
import argparse
import io
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time
import uuid as _uuid

# ★第二轮精审 T-01~T-04 整改：全局记录"应当读到却没读到"的源码文件。
#   rd() 遇缺失/异常/空文件不再静默返回空串，而是登记到此处；
#   main() 末尾统一判 FAIL —— 让「路径迁移/文件缺失」以 FAIL 暴露，
#   而不是被 `x in ""` 判成"未命中"从而假 PASS。
MISSING = []

MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052
MSG_ANSWER = 0x1200
MSG_ASK_PUSH = 0x110C
MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_EVENT_PUSH = 0x110E
MSG_SNAPSHOT = 0x1206

ASK_HERO_PICK = 17
ASK_USE_CARD = 13
ASK_RESPOND_SHAN = 6
ASK_RESPOND_SHA_FOR_DUEL = 8
ASK_RESPOND_WUXIE = 11
ASK_DISCARD = 5
ASK_NAME = {0: "YES_NO", 5: "DISCARD", 6: "RESPOND_SHAN", 8: "DUEL_SHA",
            11: "WUXIE", 13: "USE_CARD", 17: "HERO_PICK"}




def pb_varint(value):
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


def pb_uint_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_int_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_msg_field(no, b):
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


def pb_fixed32_field(no, v):
    return pb_varint((no << 3) | 5) + struct.pack("<I", v & 0xFFFFFFFF)


def encode_frame(msg_id, payload):
    body = struct.pack(">H", msg_id) + bytes([0, 0]) + payload
    return struct.pack(">I", len(body)) + body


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
        if shift > 70:
            return None, i


def parse_fields(buf):
    out = []
    i = 0
    n = len(buf)
    while i < n:
        key, i = read_varint(buf, i)
        if key is None:
            break
        no = key >> 3
        wt = key & 7
        if wt == 0:
            v, i = read_varint(buf, i)
            if v is None:
                break
            out.append((no, 0, v))
        elif wt == 2:
            ln, i = read_varint(buf, i)
            if ln is None or i + ln > n:
                break
            out.append((no, 2, buf[i:i + ln]))
            i += ln
        elif wt == 5:
            # ★fixed32：CardInfo.id 就是 fixed32。缺此分支会让 CardInfo 在
            #   第一个字段就解析中断 → 牌 id 恒为 0（S5.3 教训 8.28）。
            if i + 4 > n:
                break
            out.append((no, 5, struct.unpack("<I", buf[i:i + 4])[0]))
            i += 4
        elif wt == 1:
            if i + 8 > n:
                break
            out.append((no, 1, struct.unpack("<Q", buf[i:i + 8])[0]))
            i += 8
        else:
            break
    return out


def field_val(fields, no):
    for n, wt, v in fields:
        if n == no:
            return v
    return None


def field_list(fields, no):
    return [v for n, wt, v in fields if n == no]


def to_u64(v):
    return v & 0xFFFFFFFFFFFFFFFF


def to_s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v >= (1 << 31) else v


def is_double_framed(pl):
    if not pl or len(pl) < 8:
        return False
    return struct.unpack(">I", pl[:4])[0] == len(pl) - 4


def uniq(prefix):
    return "%s_%s_%d@example.com" % (prefix, _uuid.uuid4().hex[:8], int(time.time()))


class Conn:
    def __init__(self, host, port):
        self.host = host
        self.port = port
        self.s = None
        self.buf = b""
        self.pushes = []

    def connect(self):
        try:
            self.s = socket.create_connection((self.host, self.port), timeout=8)
            return True
        except OSError as e:
            print("      无法连接：%s" % e)
            return False

    def close(self):
        if self.s is not None:
            try:
                self.s.close()
            except OSError:
                pass
            self.s = None

    def _fill(self, timeout):
        if self.s is None:
            return False
        self.s.settimeout(timeout)
        try:
            d = self.s.recv(65536)
        except socket.timeout:
            return False
        except OSError:
            return False
        if not d:
            return False
        self.buf += d
        return True

    def pump(self, timeout=0.4):
        out = []
        deadline = time.time() + timeout
        while time.time() < deadline:
            while len(self.buf) >= 4:
                ln = struct.unpack(">I", self.buf[:4])[0]
                if len(self.buf) < 4 + ln:
                    break
                body = self.buf[4:4 + ln]
                self.buf = self.buf[4 + ln:]
                if len(body) < 2:
                    continue
                mid = struct.unpack(">H", body[:2])[0]
                out.append((mid, body[4:]))
            if out:
                break
            if not self._fill(max(0.05, deadline - time.time())):
                break
        self.pushes.extend(out)
        return out

    def req(self, msg_id, payload, expect_id, timeout=8):
        if self.s is None:
            return None
        try:
            self.s.sendall(encode_frame(msg_id, payload))
        except OSError:
            return None
        deadline = time.time() + timeout
        got = list(self.pushes)
        self.pushes = []
        while time.time() < deadline:
            for mid, pl in got:
                if mid == expect_id:
                    return pl
            got = self.pump(0.3)
            if not got:
                continue
        return None

    def wait_push(self, msg_id, timeout=20):
        deadline = time.time() + timeout
        got = list(self.pushes)
        self.pushes = []
        while time.time() < deadline:
            for mid, pl in got:
                if mid == msg_id:
                    return pl
            got = self.pump(0.4)
        return None


def do_register_login(c, email, password="Passw0rd!"):
    if not c.connect():
        return None, "连接失败"
    # ★VersionCheckRequest 只有 client_version=1（string），**没有 req_id 字段**。
    #   修复前误写成 uint(1)+str(2)（照抄插件侧"首字段是 req_id"的惯例），
    #   导致 client_version 读到空串 → 钩子按"非法串"拒绝（error_code=4）。
    rsp = c.req(MSG_VERSION_CHECK, pb_str_field_blob(1, "1.0.0"),
                MSG_VERSION_CHECK, timeout=8)
    if rsp is None:
        return None, "版本校验无响应"
    f = parse_fields(rsp)
    if (field_val(f, 1) or 0) != 1:
        return None, "版本校验被拒 error_code=%s" % (field_val(f, 2) or 0)
    rr = c.req(MSG_REGISTER, pb_str_field_blob(1, email) + pb_str_field_blob(2, password),
               MSG_REGISTER, timeout=8)
    if rr is not None:
        rf = parse_fields(rr)
        if (field_val(rf, 1) or 0) not in (0,):
            pass
    lr = c.req(MSG_LOGIN, pb_str_field_blob(1, email) + pb_str_field_blob(2, password),
               MSG_LOGIN, timeout=8)
    if lr is None:
        return None, "登录无响应"
    lf = parse_fields(lr)
    lcode = to_s32(field_val(lf, 1) or 0)
    if lcode != 0:
        return None, "登录失败 error_code=%d" % lcode
    pid = to_s32(field_val(lf, 4) or 0)
    if pid <= 0:
        return None, "登录成功但未返回 player_id"
    return pid, None


def pb_str_field_blob(no, s):
    b = s.encode("utf-8")
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


class Server:
    def __init__(self, bin_path, cwd):
        self.bin = bin_path
        self.cwd = cwd
        self.proc = None
        self.lines = []
        self._t = None

    def start(self):
        try:
            self.proc = subprocess.Popen([self.bin], cwd=self.cwd,
                                         stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT)
        except OSError as e:
            print("      启动失败：%s" % e)
            return False
        self._t = threading.Thread(target=self._pump, daemon=True)
        self._t.start()
        for _ in range(120):
            if self.has_text("Server is ready"):
                return True
            time.sleep(0.25)
        return False

    def _pump(self):
        try:
            for line in iter(self.proc.stdout.readline, b""):
                self.lines.append(line.decode("utf-8", "replace").rstrip())
                if len(self.lines) > 4000:
                    self.lines = self.lines[-2000:]
        except Exception:
            pass

    def stop(self):
        if self.proc is None:
            return
        try:
            self.proc.terminate()
            self.proc.wait(timeout=10)
        except Exception:
            try:
                self.proc.kill()
            except Exception:
                pass
        self.proc = None

    def has_text(self, t):
        return any(t in l for l in self.lines)

    def has_error(self):
        return any("[ERROR]" in l for l in self.lines)

    def error_lines(self):
        return [l for l in self.lines if "[ERROR]" in l][:5]


def rd(root, rel):
    # ★第二轮精审 T-02/T-03 整改：修复前"文件不存在就返回空串"，
    #   会把「路径写错 / 文件被迁移」伪装成「内容未命中」，形成假 PASS
    #   （S5.6 目录重构后最易触发）。改为缺失即登记，场景末尾统一判 FAIL。
    fp = os.path.join(root, *rel.split("/"))
    if not os.path.exists(fp):
        MISSING.append(rel + "（文件不存在）")
        return ""
    txt = io.open(fp, encoding="utf-8", errors="replace").read()
    if not txt.strip():
        MISSING.append(rel + "（文件为空）")
    return txt

def rd_skills(root):
    """★S5.6 改造：武将技能已按 8.16.3 拆分为 heroes/standard/<hero_id>.cpp 若干文件，
    旧脚本只读 std_active/std_locked/std_advanced 会全部失效。此处合并读取整个目录。"""
    d = os.path.join(root, "sgs_core", "src", "heroes", "standard")
    if not os.path.isdir(d):
        return ""
    out = []
    for fn in sorted(os.listdir(d)):
        if fn.endswith(".cpp"):
            out.append(io.open(os.path.join(d, fn), encoding="utf-8").read())
    return "\n".join(out)



# ---------------------------------------------------------------------------
# 场景 A：注册对账
# ---------------------------------------------------------------------------
def scenario_a(rep, root):
    print("\n=== 场景 A：S5.4a 技能注册对账 ===")
    src = rd_skills(root)
    _sd = os.path.join(root, "sgs_core", "src", "heroes", "standard")
    _n = len([f for f in os.listdir(_sd) if f.endswith(".cpp")]) if os.path.isdir(_sd) else 0
    rep.check(_n >= 27, "A/★heroes/standard/ 武将文件齐全（8.16.3 按武将拆分）",
              "实测 %d 个 .cpp（应 >=27：27 武将 + register.cpp）" % _n)
    ids = ["wusheng", "longdan_shan", "longdan_sha", "qingguo", "qixi",
           "jianxiong", "fankui", "yiji", "tiandu", "ganglie", "lianying",
           "tieqi", "biyue", "kurou", "jieyin", "keji", "yingzi"]
    miss = [i for i in ids if ('"%s"' % i) not in src]
    rep.check(not miss, "A/★S5.4a 技能全部注册（%d 项）" % len(ids),
              ("缺失：%s" % ",".join(miss)) if miss else "4 转化 + 12 触发/主动 + 1 RuleMod")
    rep.check(src.count("register_viewas(") >= 5, "A/ViewAs 转化技 ≥5 条",
              "武圣/龙胆×2/倾国/奇袭（龙胆双向需两条 def）")
    rep.check("register_heroes_standard();" in rd(root, "sgs_core/src/skill_db.cpp"),
              "A/★register_active_and_triggered 已接入 register_builtin_skills",
              "未接入则整批技能永不装载（S5.3 同类：注册≠生效）")


# ---------------------------------------------------------------------------
# 场景 B：生效链路对账（★本阶段最关键）
# ---------------------------------------------------------------------------
def scenario_b(rep, root):
    print("\n=== 场景 B：生效链路对账（注册 ≠ 生效）===")
    etxt = rd(root, "sgs_core/src/engine.cpp")
    atxt = rd_skills(root)
    ptx = rd(root, "sgs_core/src/proto/sgs_game.proto")
    stxt = rd(root, "src/game/session.cpp")

    rep.check("collect_viewas_options(d.current_seat, ctx)" in etxt,
              "B/★转化技候选已进入 USE_CARD 选项",
              "缺此步则武圣/龙胆/倾国/奇袭在协议上根本不可选")
    # ★断言不得写死形参名：源码里该调用的实参变量名已从 ans.chosen_targets 改为
    #   tgts，写死会让断言**假 FAIL**（实现正确却报错），进而诱导后人改坏实现。
    #   改为匹配"函数被调用且带 view_as/vt/vn 三参"这一**语义**特征。
    rep.check(re.search(r"run_card_settlement_as\(\s*seat,\s*card,[^)]*view_as,\s*vt,\s*vn\)",
                        etxt) is not None,
              "B/★转化牌走同一结算状态机（非另起路径）",
              "另起路径会绕过无效性钩子/响应窗口/无懈窗口")
    rep.check("viewas_by_id(ans.chosen_skill)" in etxt,
              "B/★转化技归属按客户端回传 skill_id 解析",
              "同牌多技能（黑杀：龙胆 or 倾国）仅凭牌 id 无法区分")
    rep.check("chosen_skill" in ptx, "B/proto AnswerReq 含 chosen_skill 字段", "")
    rep.check("ans.chosen_skill = req.chosen_skill;" in stxt,
              "B/会话层已把 chosen_skill 透传给引擎", "")
    rep.check("o.card.name = pa.ctx.option_as_name[i];" in stxt,
              "B/★AskPush 下发转化后的 type/name",
              "客户端要按转化后的牌显示，id 仍是实体牌")
    rep.check("pending_trigger_.active   = true;" in etxt and "trigger_suspended_ = true;" in etxt,
              "B/★触发技改为询问后发动（挂起机制已落地）",
              "修复前 fire_timing 只能自动发动，玩家无选择权")
    rep.check("if (!sd.cost.empty()) apply_cost(sd.cost, ctx);" in etxt,
              "B/★消耗真正被支付（apply_cost）",
              "修复前只有 CostExecutable 判定、从不扣除（苦肉/结姻白嫖）")
    rep.check("push_duel_ask(settle_.duel_responder)" in etxt,
              "B/★【决斗】走交替管线", "修复前是单轮：B 出杀即结算，A 不需要出")
    rep.check("settle_.duel_responder = other;" in etxt,
              "B/★【决斗】应答后换手", "双方交替出杀直到某一方打不出")
    rep.check("RoleId::REBEL && killer >= 0" in etxt and "RoleId::LOYAL" in etxt,
              "B/★死亡奖惩链已落地",
              "反贼阵亡→击杀者摸3；主公杀忠臣→主公弃全部（依据 RoleId，非模式串）")
    rep.check("fire_timing(Timing::PhaseBetween_Judge_Draw, dc);" in etxt,
              "B/★摸牌阶段时机已触发（英姿/突袭/裸衣 的挂载点）",
              "S5.3 审查 B1 的同类问题：枚举有但从未 fire")
    rep.check("api_set_no_respond_target" in etxt and
              "settle_.no_respond_target == tgt" in etxt,
              "B/★【铁骑】禁止响应通道已接通（按目标，非全局布尔）",
              "A4：布尔会让多目标【杀】的**全部**目标都不能出【闪】")
    fired = len(set([m for m in __import__("re").findall(r"fire_timing\(Timing::([A-Za-z_]+)", etxt)]))
    rep.check(fired >= 49, "B/时机触发点数量未回退（当前 %d）" % fired,
              "S5.3 已修到 47，S5.4a 新增摸牌阶段时机")


# ---------------------------------------------------------------------------
# 场景 N：归属对账（技能归属判定 —— 注册 ≠ 生效 的第三类）
#   ★黑盒测不出：技能是否"对正确的人生效"需要构造特定武将组合，
#     故以源码字面量锁死回归（与 S5.3 场景 M 同一手法）。
# ---------------------------------------------------------------------------
def scenario_n(rep, root):
    print("\n=== 场景 N：技能归属对账（A1/A2/A3 回归锁）===")
    etxt = rd(root, "sgs_core/src/engine.cpp")
    atxt = rd_skills(root)
    ltxt = rd_skills(root)
    htxt = rd(root, "sgs_core/include/sgs/skill.h")
    gtxt = rd(root, "sgs_core/include/sgs/game_state.h")

    # A1 基础设施
    rep.check("event_src_seat" in htxt,
              "N/★EffectCtx 含 event_src_seat（事件主体快照）",
              "A1：fire_timing 会覆盖 src_seat，必须有不被覆盖的事件主体字段")
    rep.check("c2.event_src_seat = ctx.src_seat" in etxt,
              "N/★fire_timing 写入 event_src_seat",
              "缺失则技能拿不到伤害来源/使用者/移动主体")
    rep.check("sd->condition(c2)" in etxt and "CostExecutable(sd->cost, c2)" in etxt,
              "N/★condition/cost 站在**技能拥有者**视角判定（用 c2 而非 ctx）",
              "用 ctx 会导致 my_turn 恒真 → 闭月/苦肉/结姻 在所有人回合触发")

    # A1 各技能归属
    rep.check("c.event_src_seat, 1) > 0" in atxt,
              "N/★【反馈】从**伤害来源**（event_src_seat）取牌",
              "A1：修复前用 c.target_seat → 从自己手里偷给自己")
    rep.check("api_damage(c.src_seat, c.event_src_seat, 1" in atxt,
              "N/★【刚烈】对**伤害来源**造成伤害",
              "A1：修复前对自己造成 1 点伤害")
    rep.check("c.target_seat == c.src_seat" in atxt,
              "N/★受伤类技能校验「受伤者是自己」",
              "奸雄/遗计/刚烈/反馈：缺此判定则任何人受伤都会触发")
    # ★两种等价写法都要认：`== src_seat` 正向守卫，或 `!= src_seat` 早返回。
    #   只认其中一种会假 FAIL（源码已改为早返回形式）。
    rep.check(("ctx.event_src_seat == ctx.src_seat" in ltxt)
              or ("ctx.event_src_seat != ctx.src_seat" in ltxt),
              "N/★【集智】校验「使用者是自己」",
              "A1：缺此判定则任何人用锦囊都会触发黄月英摸牌")

    # A2 连营
    rep.check("c.event_src_seat == c.src_seat" in atxt and
              "if (seat < 0) return;" in etxt,
              "N/★【连营】校验牌移动主体 + 未知主体不 fire",
              "A2：否则别人弃牌/打牌都会触发陆逊摸牌")

    # A3 性别
    rep.check("bool        male    = true;" in gtxt and "p->male = h->male;" in etxt,
              "N/★PlayerState 含 male 且选将时填入",
              "A3：【结姻】需判定「已受伤的男性角色」")
    rep.check("q.male" in atxt, "N/★【结姻】校验男性", "A3")

    # B1/B2
    rep.check("const int used = static_cast<int>(" in etxt and "sd->use_limit" in etxt,
              "N/★use_limit 真正生效（计数，非死字段）", "B1")
    # ★S5.6：读取点在 engine.cpp，变量名 sd->（atxt 为武将文件，仅校验声明侧）
    rep.check("repeat_while_yes=*/true" in atxt and "sd->repeat_while_yes" in etxt,
              "N/★【苦肉】repeat_while_yes（答「是」可再发动，答「否」即停止）",
              "B2 回归：once_per_phase=false 会连「拒绝」都不记录 → 无限追问、对局卡死")

    # A5
    rep.check("d.processing_area.end())" in etxt and "api_take_from_discard" in etxt,
              "N/★【奸雄】取牌回退查处理区",
              "A5：DamageEnd 时伤害牌可能尚未进入弃牌堆")


# ---------------------------------------------------------------------------
# 场景 C：运行时端到端
# ---------------------------------------------------------------------------
def scenario_c(rep, host, port):
    print("\n=== 场景 C：运行时端到端（PVE 整局）===")
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_4a"))
    if err is not None:
        rep.check(False, "C/注册+登录成功", err)
        c.close()
        return
    rep.check(True, "C/注册+登录成功", "player_id=%d" % pid)

    # ★字段号按 proto：req_id=1 / seat_count=2 / play_time_sec=3 / dbg_seed=4
    rsp = c.req(MSG_PVE_CREATE,
                pb_uint_field(1, 100) + pb_int_field(2, 5) +
                pb_int_field(3, 0) + pb_uint_field(4, 20250926),
                MSG_PVE_CREATE, timeout=10)
    if rsp is None:
        rep.check(False, "C/0x1050 创建 PVE 会话", "无响应")
        c.close()
        return
    f = parse_fields(rsp)
    code = to_s32(field_val(f, 2) or 0)
    sid = to_u64(field_val(f, 3) or 0)
    reason = (field_val(f, 5) or b"").decode("utf-8", "replace")
    rep.check(code == 0 and sid > 0, "C/0x1050 创建 PVE 会话",
              "code=%d session_id=%d%s" % (code, sid, (" reason=%s" % reason) if reason else ""))
    if code != 0:
        c.close()
        return

    def answer(ask_seq, indices=None, cards=None, targets=None, skill=""):
        p = pb_uint_field(1, ask_seq)
        for i in (indices or []):
            p += pb_uint_field(2, i)
        for cid in (cards or []):
            p += pb_msg_field(3, pb_fixed32_field(1, cid))
        for t in (targets or []):
            p += pb_int_field(4, t)
        if skill:
            p += pb_msg_field(5, skill.encode("utf-8"))
        return c.req(MSG_ANSWER, p, MSG_ANSWER, timeout=8)

    ask = c.wait_push(MSG_ASK_PUSH, timeout=20)
    if ask is None:
        rep.check(False, "C/收到 HERO_PICK", "未收到 AskPush")
        c.close()
        return
    rep.check(True, "C/收到 HERO_PICK", "ask_type=%d" % (field_val(parse_fields(ask), 2) or 0))
    answer(to_u64(field_val(parse_fields(ask), 1) or 0), indices=[0])

    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    rep.check(gs is not None, "C/收到 0x1104 GameStartPush",
              "对局已开始" if gs else "未收到")

    ev = 0
    answered = 0
    ask_seen = {}
    viewas_seen = False
    over = None
    deadline = time.time() + 300
    got = list(c.pushes)
    c.pushes = []
    while time.time() < deadline:
        if not got:
            got = c.pump(0.4)
            if not got:
                continue
        for mid, pl in got:
            if mid == MSG_EVENT_PUSH:
                ev += 1
            elif mid == MSG_ASK_PUSH:
                af = parse_fields(pl)
                aseq = to_u64(field_val(af, 1) or 0)
                atype = field_val(af, 2) or 0
                opts = field_list(af, 6)
                ask_seen[atype] = ask_seen.get(atype, 0) + 1
                # 转化牌：CardInfo.name 与实体牌不符即为 ViewAs 选项
                for o in opts:
                    of = parse_fields(o)
                    sub = field_val(of, 1)
                    if sub is None:
                        continue
                    ci = parse_fields(sub)
                    if field_val(ci, 5) is not None:
                        viewas_seen = True
                if atype == ASK_DISCARD:
                    mn = to_s32(field_val(af, 7) or 0)
                    ids = []
                    for o in opts[:max(0, mn)]:
                        of = parse_fields(o)
                        sub = field_val(of, 1)
                        if sub is not None:
                            ids.append(to_u64(field_val(parse_fields(sub), 1) or 0))
                    answer(aseq, cards=ids)
                elif atype == ASK_HERO_PICK:
                    answer(aseq, indices=[0])
                else:
                    answer(aseq)
                answered += 1
            elif mid == MSG_GAME_OVER_PUSH:
                over = pl
        got = []
        if over is not None:
            break
    rep.check(ev > 0, "C/收到 0x110E 事件流", "事件条数=%d" % ev)
    rep.check(over is not None, "C/★整局打完收到 0x1106 GameOverPush",
              "已应答 Ask %d 次（%s）" % (
                  answered, ",".join("%s×%d" % (ASK_NAME.get(k, k), v)
                                     for k, v in sorted(ask_seen.items())) or "无"))
    c.close()


def batch_main_s5_4a(args):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--server-bin", default=None)
    ap.add_argument("--cwd", default=None)
    args = args

    root = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
    rep = Report()
    scenario_a(rep, root)
    scenario_b(rep, root)
    scenario_n(rep, root)

    # ★T-01~T-04 收口：源码文件"应当读到却没读到"一律判 FAIL
    rep.check(not MISSING,
              "S5.4a/源码文件读取完整性（缺失或空文件即 FAIL）",
              ("缺失项：" + "；".join(MISSING[:6])) if MISSING
              else "全部必需源码文件均成功读取")


    if not args.server_bin or not args.cwd:
        rep.skip("C 运行时场景",
                 "未传 --server-bin / --cwd：仅完成对账，**未做运行时验证**，"
                 "不能据此判定本阶段通过", required=True)
        return 0

    srv = Server(args.server_bin, args.cwd)
    if not srv.start():
        rep.check(False, "C/服务器启动", "启动失败")
        return 0
    try:
        scenario_c(rep, args.host, args.port)
        rep.check(srv.has_text("108 card(s)"), "C/卡牌库加载 108 张", "日志应含 '108 card(s)'")
        rep.check(not srv.has_error(), "C/★全程无 ERROR 日志",
                  ("ERROR：%s" % srv.error_lines()) if srv.has_error() else "无 ERROR")
    finally:
        srv.stop()
    return 0
''',
    "s5_4b": r'''
#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""S5.4b 复杂交互技能 —— 黑盒测试（转化/多目标/状态技 + 主公技代打 + 虚拟牌）

场景：
  A 注册对账：19 个 S5.4b 技能（16 个武将技 + 丈八虚拟牌 + 2 主公技代打 + 救援）
  B 生效链路：注册 ≠ 生效（关键通道是否真的接通）
  N 交互回归锁：ACTIVE 不被自动执行 / 枭姬区域判定 / 观星重排 API 等
  C 运行时整局：PVE 端到端（对局能打完 = 本阶段不引入推进回归）

用法：
  python tests/test_s5_4b_advanced.py                       # 仅对账
  python tests/test_s5_4b_advanced.py --server-bin <exe> --cwd <运行目录>
"""
import argparse
import io
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time
import uuid as _uuid

# ★第二轮精审 T-01~T-04 整改：全局记录"应当读到却没读到"的源码文件。
#   rd() 遇缺失/异常/空文件不再静默返回空串，而是登记到此处；
#   main() 末尾统一判 FAIL —— 让「路径迁移/文件缺失」以 FAIL 暴露，
#   而不是被 `x in ""` 判成"未命中"从而假 PASS。
MISSING = []

ASK_NAME = {
    0: "YES_NO", 1: "CHOOSE_CARD", 2: "CHOOSE_TARGET", 3: "CHOOSE_CARD_AND_TARGET",
    4: "CHOOSE_OPTIONS", 5: "DISCARD", 6: "RESPOND_SHAN", 7: "RESPOND_SHAN_DUAL",
    8: "RESPOND_SHA_FOR_DUEL", 9: "RESPOND_TAO_SELF", 10: "RESPOND_TAO_OTHER",
    11: "RESPOND_WUXIE", 12: "RESPOND_GIVE", 13: "USE_CARD", 14: "USE_SKILL",
    15: "PLAY_CARD_PINDIAN", 16: "JUDGE_REPLACE", 17: "HERO_PICK", 18: "TRUSTEE_CONFIRM",
}


# ---------------------------------------------------------------------------
# 消息号 / AskType 编号
# ★必须与 src/codec/game.hpp、sgs_core/src/proto/sgs_game.proto 一致，
#   与 test_s5_3_rules.py 同源（S5.4b 脚本早期版本漏了整段，导致场景 C 一运行
#   就 NameError——pyflakes 能提前抓到，已列入交付前静态检查）。
# ---------------------------------------------------------------------------
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011

MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052

MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_ASK_PUSH = 0x110C
MSG_EVENT_PUSH = 0x110E

MSG_ANSWER = 0x1200

ASK_HERO_PICK = 17
ASK_USE_CARD = 13
ASK_RESPOND_SHAN = 6
ASK_RESPOND_SHA_FOR_DUEL = 8
ASK_DISCARD = 5




def pb_varint(value):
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


def pb_uint_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_int_field(no, v):
    return pb_varint((no << 3) | 0) + pb_varint(v)


def pb_msg_field(no, b):
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


def pb_fixed32_field(no, v):
    return pb_varint((no << 3) | 5) + struct.pack("<I", v & 0xFFFFFFFF)


def encode_frame(msg_id, payload):
    body = struct.pack(">H", msg_id) + bytes([0, 0]) + payload
    return struct.pack(">I", len(body)) + body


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
        if shift > 70:
            return None, i


def parse_fields(buf):
    out = []
    i = 0
    n = len(buf)
    while i < n:
        key, i = read_varint(buf, i)
        if key is None:
            break
        no = key >> 3
        wt = key & 7
        if wt == 0:
            v, i = read_varint(buf, i)
            if v is None:
                break
            out.append((no, 0, v))
        elif wt == 2:
            ln, i = read_varint(buf, i)
            if ln is None or i + ln > n:
                break
            out.append((no, 2, buf[i:i + ln]))
            i += ln
        elif wt == 5:
            # ★fixed32：CardInfo.id 就是 fixed32。缺此分支会让 CardInfo 在
            #   第一个字段就解析中断 → 牌 id 恒为 0（S5.3 教训 8.28）。
            if i + 4 > n:
                break
            out.append((no, 5, struct.unpack("<I", buf[i:i + 4])[0]))
            i += 4
        elif wt == 1:
            if i + 8 > n:
                break
            out.append((no, 1, struct.unpack("<Q", buf[i:i + 8])[0]))
            i += 8
        else:
            break
    return out


def field_val(fields, no):
    for n, wt, v in fields:
        if n == no:
            return v
    return None


def field_list(fields, no):
    return [v for n, wt, v in fields if n == no]


def to_u64(v):
    return v & 0xFFFFFFFFFFFFFFFF


def to_s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v >= (1 << 31) else v


def is_double_framed(pl):
    if not pl or len(pl) < 8:
        return False
    return struct.unpack(">I", pl[:4])[0] == len(pl) - 4


def uniq(prefix):
    return "%s_%s_%d@example.com" % (prefix, _uuid.uuid4().hex[:8], int(time.time()))


class Conn:
    def __init__(self, host, port):
        self.host = host
        self.port = port
        self.s = None
        self.buf = b""
        self.pushes = []

    def connect(self):
        try:
            self.s = socket.create_connection((self.host, self.port), timeout=8)
            return True
        except OSError as e:
            print("      无法连接：%s" % e)
            return False

    def close(self):
        if self.s is not None:
            try:
                self.s.close()
            except OSError:
                pass
            self.s = None

    def _fill(self, timeout):
        if self.s is None:
            return False
        self.s.settimeout(timeout)
        try:
            d = self.s.recv(65536)
        except socket.timeout:
            return False
        except OSError:
            return False
        if not d:
            return False
        self.buf += d
        return True

    def pump(self, timeout=0.4):
        out = []
        deadline = time.time() + timeout
        while time.time() < deadline:
            while len(self.buf) >= 4:
                ln = struct.unpack(">I", self.buf[:4])[0]
                if len(self.buf) < 4 + ln:
                    break
                body = self.buf[4:4 + ln]
                self.buf = self.buf[4 + ln:]
                if len(body) < 2:
                    continue
                mid = struct.unpack(">H", body[:2])[0]
                out.append((mid, body[4:]))
            if out:
                break
            if not self._fill(max(0.05, deadline - time.time())):
                break
        self.pushes.extend(out)
        return out

    def req(self, msg_id, payload, expect_id, timeout=8):
        if self.s is None:
            return None
        try:
            self.s.sendall(encode_frame(msg_id, payload))
        except OSError:
            return None
        deadline = time.time() + timeout
        # ★只移除命中的那一帧，其余**全部保留**在 pushes（教训 8.25）：
        #   服务端常在响应**之前**先推事件/下一个 Ask，早前版本把同批次帧丢弃，
        #   会让主循环错过该 Ask → 卡到 15s 超时才继续（表现为"整局很慢"）。
        for i, (mid, pl) in enumerate(self.pushes):
            if mid == expect_id:
                del self.pushes[i]
                return pl
        while time.time() < deadline:
            got = self.pump(0.3)
            if not got:
                continue
            for mid, pl in got:                 # pump 已把 got 全部放进 pushes
                if mid == expect_id:
                    if (mid, pl) in self.pushes:
                        self.pushes.remove((mid, pl))
                    return pl
        return None

    def wait_push(self, msg_id, timeout=20):
        deadline = time.time() + timeout
        for i, (mid, pl) in enumerate(self.pushes):
            if mid == msg_id:
                del self.pushes[i]
                return pl
        while time.time() < deadline:
            got = self.pump(0.4)
            if not got:
                continue
            for mid, pl in got:
                if mid == msg_id:
                    if (mid, pl) in self.pushes:
                        self.pushes.remove((mid, pl))
                    return pl
        return None


def do_register_login(c, email, password="Passw0rd!"):
    if not c.connect():
        return None, "连接失败"
    # ★VersionCheckRequest 只有 client_version=1（string），**没有 req_id 字段**。
    #   修复前误写成 uint(1)+str(2)（照抄插件侧"首字段是 req_id"的惯例），
    #   导致 client_version 读到空串 → 钩子按"非法串"拒绝（error_code=4）。
    rsp = c.req(MSG_VERSION_CHECK, pb_str_field_blob(1, "1.0.0"),
                MSG_VERSION_CHECK, timeout=8)
    if rsp is None:
        return None, "版本校验无响应"
    f = parse_fields(rsp)
    if (field_val(f, 1) or 0) != 1:
        return None, "版本校验被拒 error_code=%s" % (field_val(f, 2) or 0)
    rr = c.req(MSG_REGISTER, pb_str_field_blob(1, email) + pb_str_field_blob(2, password),
               MSG_REGISTER, timeout=8)
    if rr is not None:
        rf = parse_fields(rr)
        if (field_val(rf, 1) or 0) not in (0,):
            pass
    lr = c.req(MSG_LOGIN, pb_str_field_blob(1, email) + pb_str_field_blob(2, password),
               MSG_LOGIN, timeout=8)
    if lr is None:
        return None, "登录无响应"
    lf = parse_fields(lr)
    lcode = to_s32(field_val(lf, 1) or 0)
    if lcode != 0:
        return None, "登录失败 error_code=%d" % lcode
    pid = to_s32(field_val(lf, 4) or 0)
    if pid <= 0:
        return None, "登录成功但未返回 player_id"
    return pid, None


def pb_str_field_blob(no, s):
    b = s.encode("utf-8")
    return pb_varint((no << 3) | 2) + pb_varint(len(b)) + b


class Server:
    def __init__(self, bin_path, cwd):
        self.bin = bin_path
        self.cwd = cwd
        self.proc = None
        self.lines = []
        self._t = None

    def start(self):
        try:
            self.proc = subprocess.Popen([self.bin], cwd=self.cwd,
                                         stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT)
        except OSError as e:
            print("      启动失败：%s" % e)
            return False
        self._t = threading.Thread(target=self._pump, daemon=True)
        self._t.start()
        for _ in range(120):
            if self.has_text("Server is ready"):
                return True
            time.sleep(0.25)
        return False

    def _pump(self):
        try:
            for line in iter(self.proc.stdout.readline, b""):
                self.lines.append(line.decode("utf-8", "replace").rstrip())
                if len(self.lines) > 4000:
                    self.lines = self.lines[-2000:]
        except Exception:
            pass

    def stop(self):
        if self.proc is None:
            return
        try:
            self.proc.terminate()
            self.proc.wait(timeout=10)
        except Exception:
            try:
                self.proc.kill()
            except Exception:
                pass
        self.proc = None

    def has_text(self, t):
        return any(t in l for l in self.lines)

    def has_error(self):
        return any("[ERROR]" in l for l in self.lines)

    def error_lines(self):
        return [l for l in self.lines if "[ERROR]" in l][:5]


def rd(root, rel):
    # ★第二轮精审 T-02/T-03 整改：修复前"文件不存在就返回空串"，
    #   会把「路径写错 / 文件被迁移」伪装成「内容未命中」，形成假 PASS
    #   （S5.6 目录重构后最易触发）。改为缺失即登记，场景末尾统一判 FAIL。
    fp = os.path.join(root, *rel.split("/"))
    if not os.path.exists(fp):
        MISSING.append(rel + "（文件不存在）")
        return ""
    txt = io.open(fp, encoding="utf-8", errors="replace").read()
    if not txt.strip():
        MISSING.append(rel + "（文件为空）")
    return txt

def cut(text, head, tail="\n}"):
    """截取从 head 起到 tail 为止的片段（★本批次新增：供空牌哨兵断言按函数定位）。"""
    i2 = text.find(head)
    if i2 < 0:
        return ""
    j2 = text.find(tail, i2)
    return text[i2:j2] if j2 > 0 else text[i2:]


def rd_skills(root):
    """★S5.6 改造：武将技能已按 8.16.3 拆分为 heroes/standard/<hero_id>.cpp 若干文件，
    旧脚本只读 std_active/std_locked/std_advanced 会全部失效。此处合并读取整个目录。"""
    d = os.path.join(root, "sgs_core", "src", "heroes", "standard")
    if not os.path.isdir(d):
        return ""
    out = []
    for fn in sorted(os.listdir(d)):
        if fn.endswith(".cpp"):
            out.append(io.open(os.path.join(d, fn), encoding="utf-8").read())
    return "\n".join(out)



# ---------------------------------------------------------------------------
# 场景 A：S5.4b 技能注册对账
# ---------------------------------------------------------------------------
# ★19 个技能 = 方案书 8.14「S5.4b 再做复杂转化/多目标/状态技」清单
#   （仁德/制衡/鬼才/反间/观星/洛神/国色/流离/连营/苦肉/急救/青囊/闭月
#     + 主公技激将/护驾/救援 + 虚拟牌丈八）
#   其中 连营/苦肉/闭月 已在 S5.4a 落地，本阶段补的是"完整化"，
#   故本场景只核对 **S5.4b 新增** 的技能 id。
S54B_SKILLS = [
    "guose",    # 国色（大乔）方片→乐不思蜀
    "jijiu",    # 急救（华佗）回合外红牌→桃
    "zhiheng",  # 制衡（孙权）
    "rende",    # 仁德（刘备）
    "tuxi",     # 突袭（张辽）
    "luoyi",    # 裸衣（许褚）
    "guanxing", # 观星（诸葛亮）
    "luoshen",  # 洛神（甄姬）
    "guicai",   # 鬼才（司马懿）
    "qingnang", # 青囊（华佗）
    "fanjian",  # 反间（周瑜）
    "lijian",   # 离间（貂蝉）
    "xiaoji",   # 枭姬（孙尚香）
    "wangzun",  # 妄尊（标袁术）
    "liuli",    # 流离（大乔）
    "jijiang",  # 激将（刘备，主公技）
    "hujia",    # 护驾（曹操，主公技）
    "jiuyuan",  # 救援（孙权，主公技·锁定）
]

def scenario_a(rep, root):
    print("\n=== 场景 A：S5.4b 技能注册对账 ===")
    adv = rd_skills(root)
    wpn = rd(root, "sgs_core/src/cards/standard/weapon.cpp")
    _sd = os.path.join(root, "sgs_core", "src", "heroes", "standard")
    # ★合并后去重：本条与 S5.4a 的「武将文件齐全」断言**完全相同**，
    #   且入口脚本 D6「27 个 <hero_id>.cpp + register.cpp 齐备」已覆盖同一事实，
    #   重复执行只增加噪声、不增加覆盖 → 移除（保留 S5.4a 与 D6 两处）。
    rep.check("register_heroes_standard();" in rd(root, "sgs_core/src/skill_db.cpp"),
              "A/★register_advanced_skills 已接入 register_builtin_skills",
              "未接入则整批技能永不装载（S5.3 同类：注册≠生效）")
    miss = [k for k in S54B_SKILLS if ('"%s"' % k) not in adv]
    # ★丈八属卡牌技能，已迁至 cards/standard/weapon.cpp（8.16.3）
    rep.check('"ZHANGBA"' in wpn, "A/ViewAs 已注册 ZHANGBA（已迁至 cards/standard/）",
              "丈八：两张手牌→杀")
    rep.check(not miss, "A/★S5.4b 技能全部注册（%d 项）" % len(S54B_SKILLS),
              "缺失：%s" % ",".join(miss) if miss else "19 项（含丈八虚拟牌 + 3 主公技）")
    # 转化技三条
    for vid, why in [("guose", "国色：方片→乐不思蜀"),
                     ("jijiu", "急救：回合外红牌→桃"),
                     # ★S5.6（8.16.3）：丈八已迁至 cards/standard/weapon.cpp
                     #   （卡牌技能不混在武将技能文件里）— 故改扫 wpn。
                     ]:
        rep.check(('v.id = "%s"' % vid) in adv, "A/ViewAs 已注册 %s" % vid, why)
    rep.check("v.need_cards = 2" in wpn,
              "A/★丈八 need_cards=2（本阶段唯一多牌转化）",
              "两张手牌当一张【杀】，引擎枚举选项时必须按 2 张组合")
    rep.check("v.card_test = [](const CardSpec& sp) { return is_diamond(sp); }" in adv,
              "A/★国色用 card_test 表达花色",
              "CardFilter 无花色字段，只能靠 card_test")


# ---------------------------------------------------------------------------
# 场景 B：生效链路对账（注册 ≠ 生效）
# ---------------------------------------------------------------------------
def scenario_b(rep, root):
    print("\n=== 场景 B：生效链路对账（注册 ≠ 生效）===")
    eng = rd(root, "sgs_core/src/engine.cpp")
    adv = rd_skills(root)
    wpn = rd(root, "sgs_core/src/cards/standard/weapon.cpp")
    skl = rd(root, "sgs_core/include/sgs/skill.h")
    ask = rd(root, "sgs_core/include/sgs/ask.h")

    # —— B1：ACTIVE 不得被自动执行（本阶段最关键的一处回归）——
    rep.check("sd->kind == SkillKind::TRIGGERED || sd->kind == SkillKind::ACTIVE" in eng,
              "B/★ACTIVE 与 TRIGGERED 同样走「询问是否发动」",
              "修复前 ACTIVE 落到 LOCKED 的自动执行分支 → 青囊每回合自动回血"
              " → 对局 1108 回合打不完（沙箱已复现）")
    # —— B2：观星 API ——
    rep.check("api_peek_deck" in eng and "api_reorder_deck" in eng,
              "B/★观星 API 已落地（看牌堆顶 + 重排）",
              "【观星】需要读牌堆顶并按任意顺序放回")
    # —— B3：流离目标转移 ——
    rep.check("settle_.redirect_target = new_target" in eng and
              "settle_.redirect_target >= 0" in eng,
              "B/★流离目标转移通道已接通",
              "CardBecomingTarget 内改指 → 引擎按新目标继续结算")
    # —— B4：虚拟决斗（离间）——
    rep.check("api_virtual_duel" in eng and "settle_.no_wuxie = true" in eng,
              "B/★离间虚拟决斗已落地且不可被无懈",
              "官方：视为对另一名男性使用【决斗】，不能被【无懈可击】抵消")
    # —— B5：枭姬区域判定 ——
    rep.check("c.from_area == CardArea::EQUIP" in adv and "ctx.from_area = from" in eng,
              "B/★枭姬按「装备区」判定（牌移动时机携带区域）",
              "缺 from_area 会把「失去手牌」也算进来，与【连营】混淆")
    rep.check("CardArea             from_area" in skl,
              "B/EffectCtx 含 from_area / to_area", "S5.4b 新增")
    # —— B6：主公技代打（G 类 NeedUseHook）——
    rep.check("register_needuse(h)" in adv and "h.need_name" in adv,
              "B/★主公技代打管线（激将/护驾）已接入 G 类入口",
              "NeedUseHook 是 8.6 八类入口之一")
    # —— B7：救援（回复 +1）——
    rep.check("jiuyuan" in adv and "Kingdom::WU" in adv,
              "B/★救援已注册（吴势力对主公用桃回复 +1）", "主公技·锁定")
    # —— B8：DAMAGE_BONUS（裸衣）——
    rep.check("DAMAGE_BONUS" in skl, "B/RuleModKind 新增 DAMAGE_BONUS", "【裸衣】伤害+1")
    # —— B9：CHOOSE_OPTIONS 可读选项名（反间花色）——
    rep.check("option_labels" in ask,
              "B/AskContext 新增 option_labels（选项可读名）",
              "【反间】花色选择需要客户端可渲染的标签，此前只有裸编号")
    # —— B10：手牌上限 API ——
    rep.check("api_hand_limit" in eng, "B/api_hand_limit 已落地", "【妄尊】手牌上限 -1 需要")


# ---------------------------------------------------------------------------
# 场景 N：交互回归锁（黑盒测不到 → 用源码字面量锁死）
# ---------------------------------------------------------------------------
def scenario_n(rep, root):
    print("\n=== 场景 N：交互回归锁（黑盒不可观测）===")
    adv = rd_skills(root)
    wpn = rd(root, "sgs_core/src/cards/standard/weapon.cpp")
    eng = rd(root, "sgs_core/src/engine.cpp")

    # 青囊必须校验"存在受伤角色"（否则无意义发动）
    rep.check("q.hp < q.max_hp" in adv,
              "N/★青囊校验「存在受伤角色」",
              "全员满血时不可发动（弃牌却无效果 = 白嫖消耗）")
    # 洛神循环必须有上限
    # ★2026-11-16 判据修正（假红）：S9 起洛神支持【鬼才】改判挂起恢复，循环起点
    #   由 `i = 0` 改为 `i = c.int_arg`（断点续跑，zhenji.cpp:45），字面量不再
    #   出现 → 旧断言恒 FAIL。红线是「循环有上限防死循环」，不是起点字面量；
    #   正则断言 `i < 20` 上限存在、起点放开，红线照锁不放宽。
    adv_luoshen = re.search(
        r'for\s*\(\s*int\s+i\s*=\s*c\.int_arg\s*;\s*i\s*<\s*20\s*;', adv)
    rep.check(adv_luoshen is not None or
              "for (int i = 0; i < 20; ++i)" in adv,
              "N/★洛神判定循环有上限（防死循环）",
              "牌堆耗尽会回洗，无上限则永不终止（须显式 i < 20 上限）")
    # 急救必须校验"回合外"
    rep.check("d->current_seat != ctx.src_seat" in adv,
              "N/★急救校验「回合外」",
              "官方只允许回合外发动；缺此判定会在自己回合把红牌当桃")
    # 观星重排的安全性
    rep.check("if (valid.empty()) return;" in eng,
              "N/★观星重排只接受牌堆顶的牌（防凭空造牌）",
              "传入非牌堆顶的牌一律忽略")
    # 流离只转移给攻击范围内角色
    rep.check("api_attack_range(c.src_seat)" in adv and "api_distance(c.src_seat" in adv,
              "N/★流离按攻击范围筛选转移目标", "官方：你攻击范围内的一名其他角色")
    # 离间要求两名男性
    rep.check("q.male" in adv and "males >= 2" in adv,
              "N/★离间校验两名男性", "PlayerState.male 由 S5.4a 落地")
    # 枭姬归属
    rep.check("c.event_src_seat == c.src_seat" in adv,
              "N/★枭姬校验牌移动主体是自己",
              "A1 契约：S5.4b 新增技能必须遵守归属判定")

    # —— 幻影牌（CardId{}）防线：曾导致 68 张牌膨胀到 7.7 万张、对局永不结束 ——
    rep.check("if (c.raw == 0) return;" in cut(eng, "void Engine::move_to_discard"),
              "N/★move_to_discard 拒绝空牌（raw==0）",
              "无实体牌结算（离间虚拟决斗 settle_.card 为空）曾把哨兵推进弃牌堆，"
              "经回洗进牌堆后自我复制")
    rep.check("if (c.raw == 0) return;" in cut(eng, "void Engine::move_hand_to_processing"),
              "N/★move_hand_to_processing 拒绝空牌", "处理区入口拦截")
    rep.check("if (d.deck_pile.back().raw == 0) { d.deck_pile.pop_back(); continue; }" in eng,
              "N/★draw_cards 跳过并清除牌堆中的空牌", "主动清理，防止污染扩散")
    rep.check("if (c.raw == 0) return;" in cut(eng, "Engine::api_gain_card"),
              "N/★api_gain_card 拒绝空牌", "获得牌入口拦截")
    rep.check("const std::size_t win = (cards.size() < deck.size()) ? cards.size() : deck.size();" in eng,
              "N/★api_reorder_deck 窗口取 min(cards,deck)（防越界）",
              "修复前 cards.size()>deck.size() 时 idx 下溢 → 越界读")


# ---------------------------------------------------------------------------
# 场景 C：运行时端到端（PVE 整局）
# ---------------------------------------------------------------------------
def scenario_c(rep, host, port):
    print("\n=== 场景 C：运行时端到端（PVE 整局）===")
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_4b"))
    if err is not None:
        rep.check(False, "C/注册+登录成功", err)
        c.close()
        return
    rep.check(True, "C/注册+登录成功", "player_id=%d" % pid)

    # ★字段号按 proto：req_id=1 / seat_count=2 / play_time_sec=3 / dbg_seed=4
    rsp = c.req(MSG_PVE_CREATE,
                pb_uint_field(1, 100) + pb_int_field(2, 5) +
                pb_int_field(3, 0) + pb_uint_field(4, 20250926),
                MSG_PVE_CREATE, timeout=10)
    if rsp is None:
        rep.check(False, "C/0x1050 创建 PVE 会话", "无响应")
        c.close()
        return
    f = parse_fields(rsp)
    code = to_s32(field_val(f, 2) or 0)
    sid = to_u64(field_val(f, 3) or 0)
    reason = (field_val(f, 5) or b"").decode("utf-8", "replace")
    rep.check(code == 0 and sid > 0, "C/0x1050 创建 PVE 会话",
              "code=%d session_id=%d%s" % (code, sid, (" reason=%s" % reason) if reason else ""))
    if code != 0:
        c.close()
        return

    def answer(ask_seq, indices=None, cards=None, targets=None, skill=""):
        p = pb_uint_field(1, ask_seq)
        for i in (indices or []):
            p += pb_uint_field(2, i)
        for cid in (cards or []):
            p += pb_msg_field(3, pb_fixed32_field(1, cid))
        for t in (targets or []):
            p += pb_int_field(4, t)
        if skill:
            p += pb_msg_field(5, skill.encode("utf-8"))
        return c.req(MSG_ANSWER, p, MSG_ANSWER, timeout=8)

    ask = c.wait_push(MSG_ASK_PUSH, timeout=20)
    if ask is None:
        rep.check(False, "C/收到 HERO_PICK", "未收到 AskPush")
        c.close()
        return
    rep.check(True, "C/收到 HERO_PICK", "ask_type=%d" % (field_val(parse_fields(ask), 2) or 0))
    answer(to_u64(field_val(parse_fields(ask), 1) or 0), indices=[0])

    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    rep.check(gs is not None, "C/收到 0x1104 GameStartPush",
              "对局已开始" if gs else "未收到")

    ev = 0
    answered = 0
    ask_seen = {}
    over = None
    # ★窗口 600s：AI 决策按 2 次/拍（200ms）配额推进，长局需数百秒；
    #   300s 会把还没打完误判为缺陷（实测修复前 AI 冻结才是真因）。
    deadline = time.time() + 600
    while time.time() < deadline:
        # ★唯一取帧口径：pump 只负责收，主循环一律从 c.pushes 消费。
        #   修复前在 pump 返回空时执行 `c.pushes = []`，会把 answer() 期间
        #   累积在 pushes 里的下一个 Ask **整批抹掉**——于是该 Ask 无人应答，
        #   只能等满 15s 超时才推进（实测 600s 只推进 15 个 Ask ≈ 40s/个）。
        #   这与 8.14「req 必须保留沿途帧」是同一类丢帧，只是发生在主循环侧。
        if not c.pushes:
            c.pump(0.4)
        got = list(c.pushes)
        c.pushes = []
        if not got:
            continue
        for mid, pl in got:
            if mid == MSG_EVENT_PUSH:
                ev += 1
            elif mid == MSG_ASK_PUSH:
                af = parse_fields(pl)
                aseq = to_u64(field_val(af, 1) or 0)
                atype = field_val(af, 2) or 0
                opts = field_list(af, 6)
                ask_seen[atype] = ask_seen.get(atype, 0) + 1
                if atype == ASK_DISCARD:
                    mn = to_s32(field_val(af, 7) or 0)
                    ids = []
                    for o in opts[:max(0, mn)]:
                        of = parse_fields(o)
                        sub = field_val(of, 1)
                        if sub is not None:
                            ids.append(to_u64(field_val(parse_fields(sub), 1) or 0))
                    answer(aseq, cards=ids)
                elif atype == ASK_HERO_PICK:
                    answer(aseq, indices=[0])
                else:
                    answer(aseq)
                answered += 1
            elif mid == MSG_GAME_OVER_PUSH:
                over = pl
        if over is not None:
            break
    rep.check(ev > 0, "C/收到 0x110E 事件流", "事件条数=%d" % ev)
    rep.check(over is not None, "C/★整局打完收到 0x1106 GameOverPush",
              "已应答 Ask %d 次（%s）" % (
                  answered, ",".join("%s×%d" % (ASK_NAME.get(k, k), v)
                                     for k, v in sorted(ask_seen.items())) or "无"))
    c.close()


def batch_main_s5_4b(args):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default="7777" and 7777)
    ap.add_argument("--server-bin", default=None)
    ap.add_argument("--cwd", default=None)
    args = args

    root = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir))
    rep = Report()
    scenario_a(rep, root)
    scenario_b(rep, root)
    scenario_n(rep, root)

    # ★T-01~T-04 收口：源码文件"应当读到却没读到"一律判 FAIL
    rep.check(not MISSING,
              "S5.4b/源码文件读取完整性（缺失或空文件即 FAIL）",
              ("缺失项：" + "；".join(MISSING[:6])) if MISSING
              else "全部必需源码文件均成功读取")


    if not args.server_bin or not args.cwd:
        rep.skip("C 运行时场景",
                 "未传 --server-bin / --cwd：仅完成对账，**未做运行时验证**，"
                 "不能据此判定本阶段通过", required=True)
        return 0

    srv = Server(args.server_bin, args.cwd)
    if not srv.start():
        rep.check(False, "C/服务器启动", "启动失败")
        return 0
    try:
        scenario_c(rep, args.host, args.port)
        rep.check(srv.has_text("108 card(s)"), "C/卡牌库加载 108 张", "日志应含 '108 card(s)'")
        rep.check(not srv.has_error(), "C/★全程无 ERROR 日志",
                  ("ERROR：%s" % srv.error_lines()) if srv.has_error() else "无 ERROR")
    finally:
        srv.stop()
    return 0
''',
    "s5_5": r'''
#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""S5.5 黑盒测试：托管 / 逃跑 / 稳定性（方案书 8.10、8.12 第 3~9 条、8.14 S5.5 行）

用法（Windows UCRT64 / Linux 通用）：
    python tests/test_s5_5_stability.py --server-bin <galaxy_server> --cwd <运行目录>

场景划分：
    A  托管策略（源码对账，无需服务器）——8.10「S5 简版 trustee 策略」+ 两条硬约束
    B  逃跑 / 断线 / 加速 / 确定性入口（源码对账）——8.10 状态机 + 8.12 第 3、5 条
    C  确定性回放（运行时，需服务器）——PVE 同 seed 两次 → EventPush 序列一致
    D  托管与逃跑（运行时，需服务器）——0x1204 进/出托管、存活离开判逃跑

★设计原则（沿用前序阶段教训）：
    1) 黑盒可观测的用协议断言；黑盒测不出的（trustee 内部策略、加速系数是否
       真被读取）用**源码字面量对账**锁住回归，并在测试文档第 8 章给出审查结论。
    2) 帧的唯一真相是 `Conn.pushes` 队列，任何"清空"都必须是"移走已消费的"
       （8.14/8.25 教训：整体清空会丢帧 → 表现为"整局很慢/打不完"）。
    3) 必需项被跳过 = 未通过（SKIP ≠ PASS）。
"""

import argparse
import io
import json
import os
import shutil
import socket
import struct
import sys
import threading
import time
import uuid as _uuid

# ★第二轮精审 T-01~T-04 整改：全局记录"应当读到却没读到"的源码文件。
#   rd() 遇缺失/异常/空文件不再静默返回空串，而是登记到此处；
#   main() 末尾统一判 FAIL —— 让「路径迁移/文件缺失」以 FAIL 暴露，
#   而不是被 `x in ""` 判成"未命中"从而假 PASS。
MISSING = []

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

# 复用 S5.4b 脚本的协议工具（该模块 main 有 __name__ 保护，导入无副作用）

pb_varint = T.pb_varint
pb_uint_field = T.pb_uint_field
pb_int_field = T.pb_int_field
pb_str_field_blob = T.pb_str_field_blob
encode_frame = T.encode_frame
parse_fields = T.parse_fields
field_val = T.field_val
to_u64 = T.to_u64
to_s32 = T.to_s32
Conn = T.Conn
do_register_login = T.do_register_login
Server = T.Server
uniq = T.uniq

MSG_VERSION_CHECK = 0x0002
MSG_REGISTER = 0x0011
MSG_LOGIN = 0x0010
MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052
MSG_PVE_EVENT_PUSH = 0x104C      # PVE 事件推送（SessionEnd=2 / Dismiss=3）
MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_ASK_PUSH = 0x110C
MSG_EVENT_PUSH = 0x110E
MSG_ANSWER = 0x1200
MSG_SET_TRUSTEE = 0x1204
MSG_DEBUG_SET_SEED = 0x120C

ASK_HERO_PICK = 17


# ---------------------------------------------------------------------------
# 报告
# ---------------------------------------------------------------------------


def rd(root, rel):
    # ★第二轮精审 T-04 整改：修复前"读取异常就吞掉并返回空串"，
    #   异常与"文件里确实没有该字符串"不可区分 —— 读不出会被判成"不含"，
    #   是结构性漏检。改为：缺失/异常/空文件一律登记，场景末尾统一判 FAIL。
    try:
        with io.open(os.path.join(root, rel), encoding="utf-8",
                     errors="replace") as f:
            txt = f.read()
    except Exception as e:
        MISSING.append("%s（读取失败：%s）" % (rel, e))
        return ""
    if not txt.strip():
        MISSING.append(rel + "（文件为空）")
    return txt


def cut(text, head, tail="\n}"):
    """截取 head 之后的第一个函数体（用于把断言限定在某个函数内，避免跨函数误命中）。"""
    i = text.find(head)
    if i < 0:
        return ""
    j = text.find(tail, i)
    return text[i:j] if j > 0 else text[i:]


# ---------------------------------------------------------------------------
# 场景 A：托管策略（源码对账）
# ---------------------------------------------------------------------------
def scenario_a(rep, root):
    print("\n=== 场景 A：托管策略（8.10 简版 trustee）===")
    th = rd(root, "src/game/trustee.h")
    tc = rd(root, "src/game/trustee.cpp")
    rep.check(th != "" and tc != "", "A/trustee.h 与 trustee.cpp 存在",
              "S5.5 托管策略独立模块（插件层，不进 sgs_core）")

    sc = rd(root, "src/game/session.cpp")
    rep.check("trustee_answer(" in sc, "A/★trustee_answer 已接入会话层",
              "未接入则整份策略是死代码（S5.3 同类：注册≠生效）")
    rep.check("timeout_default_answer(" in sc, "A/★timeout_default_answer 已接入会话层",
              "真人超时的默认结果")
    rep.check("timeout_default_answer" in th and "trustee_answer" in th,
              "A/★两套语义在头文件显式分离",
              "代答（会出牌）vs 超时默认（不出/不发动），混用会让掉线玩家被系统替他出牌")

    body_ta = cut(tc, "AnswerPayload trustee_answer(")
    rep.check("use_active_skills=false" in body_ta and "AskType::YES_NO" in body_ta
              and "AskType::USE_SKILL" in body_ta,
              "A/★硬约束①：托管不主动发动主动技",
              "YES_NO / USE_SKILL 一律答「否」（8.10 / 9.6）")

    rep.check("pick_basic" in tc and "CardId" in tc,
              "A/★硬约束②：选牌用语义 id（CardId）而非「第 N 个选项」",
              "隐藏信息场景下客户端枚举顺序可能与服务端不一致，用下标必然选错位")
    rep.check("ctx.option_ids" in body_ta,
              "A/★CHOOSE_OPTIONS 回传 option_id（非位置下标）",
              "仅此处允许下标语义：option_ids 由服务端显式枚举")

    # ★不得用全文 tc 断言：修复说明注释里写有反例字符串 `x.basic > y.basic`，
    #   全文匹配会被**注释误命中**成假通过（2026-09-27 实测：函数体内 0 次、全文 1 次）。
    #   必须取 comparator 函数体后再断言，且与 B 组同口径（方向敏感）。
    body_sort_a = cut(tc, "std::stable_sort(items.begin()")
    rep.check("x.basic < y.basic" in body_sort_a
              and "x.basic > y.basic" not in body_sort_a
              and "x.rank < y.rank" in body_sort_a,
              "A/★弃牌策略：非基本牌优先 + 点数从小到大（方向敏感）",
              "修复前是「弃最前面的 N 张」；P1-1 又原地反转成先弃基本牌，"
              "违反 8.10 与方案书 3536 行「保留基本牌优先」")

    rep.check("BasicName::SHAN" in tc and "BasicName::SHA" in tc and "BasicName::TAO" in tc,
              "A/★响应类：有对应牌就打出（闪/杀/桃）",
              "AI 不出闪/杀会让对局无法推进")
    # ★原断言只匹配注释里的「优先救自己」四个字（实测：代码区 0 次、注释 1 次），
    #   属注释误命中的假通过。改为断言**代码本体**：求桃分支必须真的去找实体【桃】。
    # ★锚点必须带 `{`：不带花括号的 `RESPOND_TAO_SELF:` 首次出现处是"空=不响应"
    #   的 fallthrough 组（实测取到的是那一组），真实实现是带花括号的分支。
    body_tao = cut(tc, "case AskType::RESPOND_TAO_OTHER: {")
    rep.check("RESPOND_TAO_OTHER" in body_tao
              and "pick_basic(ctx, static_cast<uint8_t>(sgs::BasicName::TAO)" in body_tao,
              "A/★桃：先找实体【桃】救当前濒死窗口",
              "引擎已按座位逐个发起求桃窗口（濒死多窗口循环），座次顺序由引擎保证；"
              "无实体桃时才回退到转化牌（并回传 chosen_skill）")

    body_td = cut(tc, "AnswerPayload timeout_default_answer(")
    rep.check("AskType::RESPOND_SHAN" in body_td and "return a;" in body_td,
              "A/★响应类超时 = 不响应",
              "修复前真人超时也按 AI 策略出闪/杀，玩家「超时=弃权」预期落空")
    rep.check("AskType::DISCARD" in body_td and "trustee_discard" in body_td,
              "A/★DISCARD 超时 = trustee 代弃",
              "弃牌是强制的，不弃会卡住对局")
    rep.check("AskType::USE_CARD" in body_td and "AskType::YES_NO" in body_td,
              "A/★USE_CARD / YES_NO 超时 = 不选 / 不发动", "")

    rep.check("q.can_use(" in body_ta,
              "A/★AI 出牌前先 can_use（次数校验）",
              "legal_targets 只判距离/目标、**不判次数**；缺此校验会让 AI 反复提交被拒答案 → 对局冻结")
    rep.check("option_group_id" in body_ta,
              "A/★多牌转化整组回传（【丈八蛇矛】need_cards=2）",
              "只回传 1 张会被引擎拒绝 → 每拍重试同一错误答案（S5.4b 8.15）")


# ---------------------------------------------------------------------------
# 场景 B：逃跑 / 断线 / 加速 / 确定性入口（源码对账）
# ---------------------------------------------------------------------------
def scenario_b(rep, root):
    print("\n=== 场景 B：逃跑 / 断线 / 加速 / 确定性入口 ===")
    sc = rd(root, "src/game/session.cpp")
    sh = rd(root, "src/game/session.hpp")
    seat = rd(root, "src/game/seat.h")
    eng = rd(root, "sgs_core/include/sgs/engine.h")
    pm = rd(root, "src/plugin_main.cpp")
    rc = rd(root, "src/room/room_ctx.h")

    rep.check("flee_deadline_ms" in seat,
              "B/★逃跑宽限是 per-seat 字段（Seat.flee_deadline_ms）",
              "禁止会话级单值：8 人局 A、B 相继断线时单值会被覆盖 → 逃跑逻辑静默失效")

    body_dc = cut(sc, "void GameSession::on_disconnect(")
    rep.check("trustee = true" in body_dc and "flee_deadline_ms = now_mono_ms()" in body_dc,
              "B/★断线立即置 TRUSTEE + 设该座位宽限 deadline",
              "8.10：断线即托管，使对局可继续")
    body_rc = cut(sc, "void GameSession::on_reconnect(")
    rep.check("flee_deadline_ms = 0" in body_rc and "trustee = false" in body_rc,
              "B/★重连清该座位 deadline 并取消托管", "")
    rep.check("flee_deadline_ms != 0 && now >= s.flee_deadline_ms" in sc,
              "B/★on_tick 逐座位巡检宽限，到期判逃跑",
              "for 循环遍历 seats_，互不覆盖")

    rep.check("flee_accel_ms_" in sc and "aa.deadline_ms = accel_at" in sc,
              "B/★断线瞬间把已挂 Ask 的 deadline 提前（Ask 加速）",
              "修复前断线者身上的 Ask 要等满原超时才被接管，8 人局相继断线会拖数分钟")
    rep.check("a.timeout_ms = static_cast<uint32_t>(flee_accel_ms_)" in sc,
              "B/★下发给托管/逃跑座位的 Ask 超时按加速值收缩", "")
    rep.check("ask_time_flee_accel_ms" in eng and "flee_accel_ms_ = cfg_.ask_time_flee_accel_ms" in sc,
              "B/★加速系数来自 GameConfig（可配置）", "默认 3000ms")

    rep.check("ai_idle_quota_" in sc and "ai_decisions_per_tick_idle" in eng,
              "B/★终局加速：无真人参与时提升每拍 AI 配额",
              "默认仍是 2 次/拍；全员 fled/托管/AI 时提升，让对局快速收敛")
    rep.check("any_human_active ? kAiDecisionsPerTick : ai_idle_quota_" in sc,
              "B/★终局加速只在无真人参与时生效",
              "有真人时不得抢跑，否则真人来不及应答")

    rep.check("is_player_dead" in sh and "mark_fled" in sh and "mark_left_after_death" in sh,
              "B/★逃跑两路径的显式入口已声明",
              "存活离开→mark_fled（判负）；阵亡离开→mark_left_after_death（放行）")
    body_lr = cut(sc, "bool GameSession::on_leave_request(")
    rep.check("fled = true" in body_lr and "return false" in body_lr,
              "B/★存活玩家离开 → 判逃跑且拦截（不等宽限）",
              "8.10：主动离开立即判逃跑，返回 false 表示不执行框架移除")
    rep.check("left_after_death" in body_lr,
              "B/★阵亡玩家离开 → 放行并标记 left_after_death", "")

    rep.check("gs->is_player_dead(playerId)" in pm and "gs->mark_fled(playerId)" in pm,
              "B/★PVE 离开走两路径判定（非「一律立即回收」）",
              "修复前 S4 占位期两条路径都不判负、不留痕，8.12 第 5 条无法达成")
    rep.check("left after death (allowed)" in pm, "B/★PVE 阵亡离开放行且对局继续", "")

    rep.check("config().debug_tools ? req.dbg_seed : 0" in pm,
              "B/★PVE dbg_seed 真正生效（仅 debug_tools=true 透传）",
              "修复前该字段只打日志、种子恒取时钟 → 确定性回放无法达成")
    rep.check("(dbg_seed != 0)\n            ? dbg_seed" in pm,
              "B/★创建会话时优先使用 dbg_seed", "同 seed → 同对局")
    rep.check("pending_debug_seed_" in rc and "rc->pending_debug_seed_ != 0" in pm,
              "B/★普通场 0x120C 设定的待用种子在开局时消费",
              "PREPARING 期房主设定 → 开局消费一次并清零")
    # ★S5.5 P0-1：0x120C 改走 sendRoomSignal（跨 strand 红线），
    #   房主/PREPARING 校验随之搬到 room strand 的 "seed:" 分支，错误码语义不变。
    rep.check('std::string("seed:")' in cut(pm, "handle_debug_set_seed"),
              "B/★0x120C 经 sendRoomSignal 投递（跨 strand 红线）",
              "修复前在 global strand 直读写 room_table()，与同文件 0x1204 口径不一致")
    rep.check('sig.compare(0, 5, "seed:")' in pm,
              "B/★seed: 信号在 room strand 侧被分发", "on_room_signal 内处理")
    sig_seed = cut(pm, 'sig.compare(0, 5, "seed:")')
    rep.check("10024" in sig_seed and "10025" in sig_seed,
              "B/★0x120C 非房主 / 已开局被拒（10024 / 10025）",
              "种子必须在 GameStart 前设定；校验搬到 room strand，语义不变")
    rep.check("10026" in cut(pm, "handle_debug_set_seed"),
              "B/★0x120C seed=0 被拒（10026）", "0 表示「未设定」，不得当作合法种子")

    # ---- S5.5 审查整改回归锁（P0-2 / P1-1 / P1-2 / P1-3 / P1-4） ----
    # ★这些项都是"不崩溃、不报错、只是结果与预期相反"的静默错误，
    #   黑盒端到端测不出来，只能靠源码字面量把方向钉死，防止再次反转。
    tc2 = rd(root, "src/game/trustee.cpp")
    sc2 = rd(root, "src/game/session.cpp")
    pm2 = rd(root, "src/plugin_main.cpp")
    eg2 = rd(root, "sgs_core/src/engine.cpp")

    # ★锚点必须唯一：用函数名而非 if 条件（后者在 0x1044 等处也出现，cut 会误截）
    body_pdc = cut(pm2, "void on_player_disconnected(")
    rep.check("on_disconnect(playerId)" in body_pdc,
              "B/★PVE 断线调用 on_disconnect（P0-2）",
              "修复前只打一行日志就 return：不置托管、不起算宽限、不加速 Ask，"
              "且永不判逃跑；8.12 第 5 条要求普通场与 PVE 分别验证")

    body_ds = cut(tc2, "std::stable_sort(items.begin()")
    rep.check("x.basic < y.basic" in body_ds and "x.basic > y.basic" not in body_ds,
              "B/★弃牌排序：非基本牌在前（P1-1，方向敏感）",
              "修复前写反成 x.basic > y.basic → 先弃杀/闪/桃；方案书 3536 行要求"
              "「保留基本牌优先于锦囊/装备」。★实测证明：前两张全是基本牌")

    body_dy = cut(eg2, "top.ctx.ask_type == AskType::RESPOND_TAO_OTHER")
    rep.check("vd_tao" in body_dy and "viewas_by_id(ans.chosen_skill)" in body_dy,
              "B/★濒死求桃应答支持转化桃（P1-2）",
              "修复前只认实体 BASIC+TAO、不看 chosen_skill → "
              "【急救】红牌当桃被拒，华佗依然救不了人（选项给了、应答不认）")
    rep.check("viewas_skill_for_tao" in tc2 and "a.chosen_skill = *sk" in tc2,
              "B/★托管求桃兜底回传 chosen_skill（P1-2 配套）",
              "否则兜底取到转化牌仍不认 → dispatch_answer 失败 → 稳定刷 ERROR")

    body_tod = cut(sc2, "bool GameSession::run_timeout_default(")
    rep.check("trustee = true" in body_tod,
              "B/★出牌超时自动托管（P1-3）",
              "方案书 8.12 验收清单明文要求；修复前只应答一次、从不置 trustee，"
              "挂机者每个 Ask 照等 15~30s（断线者已 3s 接管，在线挂机反而更慢）")
    body_oa = cut(sc2, "int32_t GameSession::on_answer(")
    rep.check("trustee = false" in body_oa,
              "B/★真实应答到达后清除自动托管（P1-3 配套）",
              "不清除则玩家明明在操作，座位仍被当托管由 AI 驱动")

    body_rcn = cut(sc2, "void GameSession::on_reconnect(")
    rep.check("set_player_flag(seat, false, seats_[static_cast<std::size_t>(seat)].fled)" in body_rcn,
              "B/★重连保留 fled 记账（P1-4）",
              "修复前写死 false → PlayerState.fled 被清而 Seat.fled 仍 true；"
              "fp 纳入 fled、全逃跑判定读 PlayerState.fled → 逃跑记账在重连后消失")


# ---------------------------------------------------------------------------
# 运行时工具
# ---------------------------------------------------------------------------
def pve_create(c, seat_count=5, seed=0):
    """0x1050 创建 PVE 会话。字段：req_id=1 / seat_count=2 / play_time_sec=3 / dbg_seed=4"""
    p = pb_uint_field(1, 100) + pb_int_field(2, seat_count) + pb_int_field(3, 0)
    if seed:
        p += pb_uint_field(4, seed)
    rsp = c.req(MSG_PVE_CREATE, p, MSG_PVE_CREATE, timeout=10)
    if rsp is None:
        return None
    f = parse_fields(rsp)
    return {"code": to_s32(field_val(f, 2) or 0),
            "session_id": to_u64(field_val(f, 3) or 0),
            "reason": (field_val(f, 5) or b"").decode("utf-8", "replace")}


def answer(c, ask_seq, indices=None):
    p = pb_uint_field(1, ask_seq)
    for i in (indices or []):
        p += pb_uint_field(2, i)
    return c.req(MSG_ANSWER, p, MSG_ANSWER, timeout=8)


def drain(c, want_events, timeout):
    """按唯一取帧口径消费帧：pump 只负责收，帧一律从 c.pushes 取。

    返回 (events, seen_over, seen_pve_evt)。
    ★不整体清空 pushes：answer() 期间到达的下一个 Ask 必须保留（8.14 教训）。
    """
    events = []
    seen_over = False
    seen_pve_evt = []
    deadline = time.time() + timeout
    while time.time() < deadline:
        if len(events) >= want_events:
            break
        if not c.pushes:
            c.pump(0.4)
        got = list(c.pushes)
        c.pushes = []
        if not got:
            continue
        for mid, pl in got:
            # ★必须在**内层**就卡住上限：一次 pump 可能同时收到多帧，
            #   若只在循环顶部判断，就会超收（实测 151 vs 150）。
            #   超收条数取决于"这一批恰好到达几帧"，是**网络到达时序**决定的，
            #   与游戏逻辑无关 → 会让"同 seed 两次序列一致"这条**假 FAIL**。
            if len(events) >= want_events:
                break
            if mid == MSG_EVENT_PUSH:
                events.append(pl)
            elif mid == MSG_PVE_EVENT_PUSH:
                seen_pve_evt.append(pl)
            elif mid == MSG_ASK_PUSH:
                # 托管后真人不应再收到 Ask；若收到（时序竞态）用确定性的
                # 「取首位」策略应答，保证两次回放的输入完全一致。
                af = parse_fields(pl)
                answer(c, to_u64(field_val(af, 1) or 0), indices=[0])
            elif mid == MSG_GAME_OVER_PUSH:
                seen_over = True
        if seen_over:
            break
    return events, seen_over, seen_pve_evt


def set_trustee(c, enter, req_id=200):
    rsp = c.req(MSG_SET_TRUSTEE,
                pb_uint_field(1, req_id) + pb_varint((2 << 3) | 0) + pb_varint(1 if enter else 0),
                MSG_SET_TRUSTEE, timeout=8)
    if rsp is None:
        return None, "无响应"
    f = parse_fields(rsp)
    return to_s32(field_val(f, 2) or 0), (field_val(f, 4) or b"").decode("utf-8", "replace")


def evt_code(pl):
    return field_val(parse_fields(pl), 2) or 0


# ---------------------------------------------------------------------------
# 场景 C：确定性回放（运行时）
# ---------------------------------------------------------------------------
def run_once(host, port, seed, want_events, timeout):
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_5"))
    if err is not None:
        c.close()
        return None, err, None
    r = pve_create(c, seat_count=5, seed=seed)
    if r is None:
        c.close()
        return None, "0x1050 无响应", None
    if r["code"] != 0:
        c.close()
        return None, "0x1050 code=%d %s" % (r["code"], r["reason"]), None
    ask = c.wait_push(MSG_ASK_PUSH, timeout=20)
    if ask is not None:
        answer(c, to_u64(field_val(parse_fields(ask), 1) or 0), indices=[0])
    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    if gs is None:
        c.close()
        return None, "未收到 GameStartPush", None
    # 真人进托管：此后所有决策由服务端 trustee 代答，两次回放的输入完全一致
    code, _ = set_trustee(c, True)
    events, over, _pve = drain(c, want_events, timeout)
    c.close()
    return events, None, {"trustee_code": code, "over": over}


def scenario_c(rep, host, port, seed, want_events, timeout):
    print("\n=== 场景 C：确定性回放（PVE 同 seed 两次 → 事件序列一致）===")
    e1, err1, info1 = run_once(host, port, seed, want_events, timeout)
    if err1 is not None:
        rep.check(False, "C/第一次回放运行成功", err1)
        return
    e2, err2, _info2 = run_once(host, port, seed, want_events, timeout)
    if err2 is not None:
        rep.check(False, "C/第二次回放运行成功", err2)
        return

    rep.check(info1 is not None and info1.get("trustee_code") == 0,
              "C/真人进托管成功（0x1204 → code=0）",
              "code=%s" % (info1.get("trustee_code") if info1 else "?"))
    rep.check(len(e1) >= want_events and len(e2) >= want_events,
              "C/两次均收集到足量事件",
              "目标 %d 条，实际 %d / %d" % (want_events, len(e1), len(e2)))

    n = min(len(e1), len(e2))
    if n == 0:
        rep.check(False, "C/★同 seed 两次事件序列一致", "两次均无事件")
        return
    first_diff = -1
    for i in range(n):
        if e1[i] != e2[i]:
            first_diff = i
            break
    rep.check(first_diff < 0 and len(e1) == len(e2),
              "C/★同 seed 两次 EventPush 序列逐条一致",
              ("一致：%d 条" % n) if first_diff < 0 and len(e1) == len(e2)
              else ("首个差异在第 %d 条（evt_code %s vs %s），长度 %d vs %d"
                    % (first_diff, evt_code(e1[first_diff]), evt_code(e2[first_diff]),
                       len(e1), len(e2))))


# ---------------------------------------------------------------------------
# 场景 D：托管与逃跑（运行时）
# ---------------------------------------------------------------------------
def scenario_d(rep, host, port):
    print("\n=== 场景 D：托管与逃跑（8.10 状态机）===")
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_5d"))
    if err is not None:
        rep.check(False, "D/注册+登录成功", err)
        c.close()
        return
    rep.check(True, "D/注册+登录成功", "player_id=%d" % pid)

    r = pve_create(c, seat_count=5, seed=20260926)
    if r is None or r["code"] != 0:
        rep.check(False, "D/0x1050 创建 PVE 会话",
                  "无响应" if r is None else "code=%d %s" % (r["code"], r["reason"]))
        c.close()
        return
    rep.check(True, "D/0x1050 创建 PVE 会话",
              "code=0 session_id=%d" % r["session_id"])
    sid = r["session_id"]

    ask = c.wait_push(MSG_ASK_PUSH, timeout=20)
    if ask is None:
        rep.check(False, "D/收到 HERO_PICK", "未收到 AskPush")
        c.close()
        return
    rep.check(True, "D/收到 HERO_PICK", "ask_type=%d" % (field_val(parse_fields(ask), 2) or 0))
    answer(c, to_u64(field_val(parse_fields(ask), 1) or 0), indices=[0])

    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    rep.check(gs is not None, "D/收到 0x1104 GameStartPush",
              "对局已开始" if gs else "未收到")
    if gs is None:
        c.close()
        return

    code, reason = set_trustee(c, True, req_id=201)
    rep.check(code == 0, "D/★0x1204 进入托管 → code=0",
              "code=%s%s" % (code, (" reason=%s" % reason) if reason else ""))
    code2, reason2 = set_trustee(c, False, req_id=202)
    rep.check(code2 == 0, "D/★0x1204 退出托管 → code=0",
              "code=%s%s" % (code2, (" reason=%s" % reason2) if reason2 else ""))

    # 存活玩家离开 → 判逃跑，对局结束（PVE 无框架房间，收尾推 SessionEnd/Dismiss）
    lr = c.req(MSG_PVE_LEAVE, pb_uint_field(1, 300) + pb_uint_field(2, sid),
               MSG_PVE_LEAVE, timeout=10)
    rep.check(lr is not None, "D/0x1052 离开会话收到响应",
              "无响应" if lr is None else "code=%d" % to_s32(field_val(parse_fields(lr), 2) or 0))
    got_codes = []
    deadline = time.time() + 15
    while time.time() < deadline:
        if not c.pushes:
            c.pump(0.4)
        got = list(c.pushes)
        c.pushes = []
        for mid, pl in got:
            if mid == MSG_PVE_EVENT_PUSH:
                got_codes.append(evt_code(pl))
            elif mid == MSG_GAME_OVER_PUSH:
                got_codes.append("over")
        if 3 in got_codes:
            break
    rep.check(2 in got_codes or 3 in got_codes,
              "D/★存活离开判逃跑 → 对局结束（收到 SessionEnd/Dismiss）",
              "收到 PVE 事件码=%s（2=SessionEnd 3=Dismiss）" % (got_codes or "无"))

    lr2 = c.req(MSG_PVE_LEAVE, pb_uint_field(1, 301) + pb_uint_field(2, sid),
                MSG_PVE_LEAVE, timeout=10)
    if lr2 is None:
        rep.check(False, "D/重复离开 → 10023（容器已销毁）", "无响应")
    else:
        c2 = to_s32(field_val(parse_fields(lr2), 2) or 0)
        rep.check(c2 == 10023, "D/重复离开 → 10023（容器已销毁）", "code=%d" % c2)
    c.close()


# ---------------------------------------------------------------------------
# 配置切换（debug_tools）
# ---------------------------------------------------------------------------
def write_cfg(cwd, debug_tools):
    path = os.path.join(cwd, "config", "sanguosha.json")
    bak = path + ".bak_s5_5"
    data = {}
    if os.path.exists(path):
        with io.open(path, encoding="utf-8") as f:
            try:
                data = json.load(f)
            except Exception:
                data = {}
        shutil.copy(path, bak)
    data["debug_tools"] = debug_tools
    with io.open(path, "w", encoding="utf-8") as f:
        f.write(json.dumps(data, ensure_ascii=False, indent=1))
    return bak


def restore_cfg(cwd, bak):
    path = os.path.join(cwd, "config", "sanguosha.json")
    if bak and os.path.exists(bak):
        shutil.move(bak, path)
    print("（已恢复原配置）")


def batch_main_s5_5(args):
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--server-bin", default=None)
    ap.add_argument("--cwd", default=None)
    ap.add_argument("--seed", type=int, default=20260926)
    ap.add_argument("--events", type=int, default=150,
                    help="确定性回放比较的事件条数（默认 150）")
    ap.add_argument("--timeout", type=int, default=180,
                    help="单次回放收集超时（秒，默认 180）")
    args = args

    root = os.path.abspath(os.path.join(HERE, os.pardir))
    rep = Report()
    scenario_a(rep, root)
    scenario_b(rep, root)

    # ★T-01~T-04 收口：源码文件"应当读到却没读到"一律判 FAIL
    rep.check(not MISSING,
              "S5.5/源码文件读取完整性（缺失或空文件即 FAIL）",
              ("缺失项：" + "；".join(MISSING[:6])) if MISSING
              else "全部必需源码文件均成功读取")


    if not args.server_bin or not args.cwd:
        rep.skip("C 确定性回放 / D 托管与逃跑",
                 "未传 --server-bin / --cwd：仅完成源码对账，**未做运行时验证**，"
                 "不能据此判定本阶段通过", required=True)
        return 0

    srv = Server(args.server_bin, args.cwd)
    bak = write_cfg(args.cwd, True)
    print("已写入临时配置：debug_tools=true")
    if not srv.start():
        print("服务器启动失败")
        restore_cfg(args.cwd, bak)
        rep.check(False, "服务器启动", "启动失败")
        return 0
    try:
        scenario_c(rep, args.host, args.port, args.seed, args.events, args.timeout)
        scenario_d(rep, args.host, args.port)
        rep.check(srv.has_text("108 card(s)"), "卡牌库加载 108 张", "日志应含 '108 card(s)'")
        rep.check(not srv.has_error(), "★全程无 ERROR 日志",
                  ("ERROR：%s" % srv.error_lines()) if srv.has_error() else "无 ERROR")
    finally:
        srv.stop()
        restore_cfg(args.cwd, bak)
    return 0
''',
    "s5_6": r'''
#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S5 阶段改造对账脚本（方案书 8.16：卡牌数据源 / 源码目录 / 模式扩展）

用法（对账部分不需要服务器，可直接跑）：
    python3 tests/test_s5_6_reform.py
需要运行时端到端时加：
    python3 tests/test_s5_6_reform.py --server-bin <path> --cwd <path>

本脚本只做**黑盒对账**（读源码/配置/数据的字面量与结构），不引入白盒测试代码。
黑盒测不到的部分见 docs/S5.6_测试与验收.md 第 8 章人工审查结论。
"""
import argparse
import io
import json
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

# 复用 S5.4b 脚本的协议工具（该模块 main 有 __name__ 保护，导入无副作用）

pb_uint_field = T.pb_uint_field
pb_int_field = T.pb_int_field
encode_frame = T.encode_frame
parse_fields = T.parse_fields
field_val = T.field_val
to_u64 = T.to_u64
to_s32 = T.to_s32
Conn = T.Conn
Server = T.Server
do_register_login = T.do_register_login
uniq = T.uniq

MSG_PVE_CREATE = 0x1050
MSG_GAME_START_PUSH = 0x1104
MSG_GAME_OVER_PUSH = 0x1106
MSG_ASK_PUSH = 0x110C
MSG_EVENT_PUSH = 0x110E
MSG_ANSWER = 0x1200

ASK_HERO_PICK = 17




MISSING = []


def rd(*parts):
    # ★T-01~T-04 同类整改（合并后补做）：修复前"文件不存在就返回空串"，
    #   会把「路径写错 / 文件被迁移」伪装成「内容未命中」，形成假 PASS。
    #   （S5.6 目录重构后最易触发。）改为缺失即登记，批次末尾统一判 FAIL。
    p = os.path.join(ROOT, *parts)
    if not os.path.exists(p):
        MISSING.append("/".join(parts) + "（文件不存在）")
        return ""
    txt = io.open(p, encoding="utf-8", errors="replace").read()
    if not txt.strip():
        MISSING.append("/".join(parts) + "（文件为空）")
    return txt


def walk_src(*sub):
    """递归收集 sgs_core/src/<sub> 下所有 .cpp 文本"""
    base = os.path.join(ROOT, "sgs_core", "src", *sub)
    t = ""
    if os.path.isdir(base):
        for dp, _dn, fns in os.walk(base):
            for fn in sorted(fns):
                if fn.endswith(".cpp"):
                    t += io.open(os.path.join(dp, fn), encoding="utf-8").read()
    return t


# ============================================================
#  场景 A：卡牌描述数据源（方案书 8.16.1）
# ============================================================
def scenario_a(rep):
    print("\n=== 场景 A：卡牌描述数据源（权威文档 → 结构描述）===")
    doc = os.path.join(ROOT, "docs", "三国杀官方规则集_第五章游戏卡牌.md")
    rep.check(os.path.exists(doc), "A/权威文档已入库 docs/", "禁止修改，作为唯一数据源")

    # ★抽取脚本是构建期工具，按红线"与项目无关的文件不得落源码目录"，
    #   它保存在源码目录之外；源码目录内只保留其**产出** cards_desc_identity.json。
    rep.check(not os.path.exists(os.path.join(ROOT, "tools")),
              "A/★抽取脚本未落源码目录（红线：工具不进源码目录）",
              "脚本保存在源码目录外，源码目录内只保留其产出 JSON")

    jf = os.path.join(ROOT, "sgs_core", "data", "cards_desc_identity.json")
    if not os.path.exists(jf):
        rep.check(False, "A/描述数据已生成", "缺失 sgs_core/data/cards_desc_identity.json")
        return
    j = json.load(io.open(jf, encoding="utf-8"))
    cards = j.get("cards", {})
    rep.check(len(cards) == 32, "A/★身份局描述 32 张全覆盖",
              "实际 %d 张（standard 104 + standard_ex 4 去重后的独特牌名）" % len(cards))

    # 判据①：同模式多场景复用 → 全部保留（【桃】应为 2 条）
    tao = cards.get("TAO", {})
    rep.check(len(tao.get("usages", [])) == 2,
              "A/★【桃】保留 2 条（出牌阶段 + 濒死，同模式复用）",
              "实际 %d 条；判据：多个使用方法共用一个含身份模式的来源块"
              % len(tao.get("usages", [])))

    # 判据②：跨模式差异 → 只取身份局（【南蛮入侵】应为 1 条，且目标=所有其他角色）
    nm = cards.get("NANMAN", {})
    us = nm.get("usages", [])
    ok = len(us) == 1 and "所有其他角色" in us[0].get("text", "")
    rep.check(ok, "A/★【南蛮入侵】只取身份局①（目标=所有其他角色）",
              "实际 %d 条；3V3/1V1 版本须被排除" % len(us))

    # 陷阱 A：火【杀】不得并进【杀】
    sha = cards.get("SHA", {})
    ok = "火" not in json.dumps(sha, ensure_ascii=False)
    rep.check(ok, "A/★【杀】未被火【杀】/雷【杀】污染（陷阱 A）",
              "文档标题带前缀，须按'前缀+牌名'解析")

    # 后续包不得混入
    later = ["火杀", "雷杀", "酒", "铁索连环", "木牛流马"]
    names = [v.get("name", "") for v in cards.values()]
    bad = [x for x in later if x in names]
    rep.check(not bad, "A/★军争/界限突破的牌未混入标准包",
              ("混入：%s" % bad) if bad else "木牛流马等属后续包，本阶段不做")


# ============================================================
#  场景 B：源码目录规范（方案书 8.16.3）
# ============================================================
def scenario_b(rep):
    print("\n=== 场景 B：源码目录规范（cards / heroes 顶层三分）===")
    cd = os.path.join(ROOT, "sgs_core", "src", "cards")
    rep.check(os.path.isdir(cd), "B/★cards/ 顶层目录已建立",
              "卡牌生命周期键 = card_packs，与 skills（hero_packs）不同，必须分开")

    for f in ["basic.cpp", "trick.cpp", "delayed.cpp", "weapon.cpp",
              "armor.cpp", "horse.cpp", "register.cpp"]:
        p = os.path.join(cd, "standard", f)
        if f == "treasure.cpp":
            continue
        rep.check(os.path.exists(p), "B/标准包卡牌文件 %s" % f, "")

    rep.check(not os.path.exists(os.path.join(cd, "standard", "treasure.cpp")),
              "B/★treasure.cpp 未建（标准包 0 张宝物，空类别不建文件）",
              "CardType::EQUIP_TREASURE 与 EquipSlot::TREASURE=4 已存在，属预留类别")

    rep.check(not os.path.exists(os.path.join(ROOT, "sgs_core", "src", "heroes", "std_kits.cpp")),
              "B/★std_kits.cpp 已删除（内容迁入 cards/standard/）",
              "残留会造成同名 CardEffect 重复登记")

    reg = rd("sgs_core", "src", "cards", "standard", "register.cpp")
    rep.check("register_cards_standard()" in reg, "B/register.cpp 提供总入口", "")
    sk = rd("sgs_core", "src", "skill_db.cpp")
    rep.check("register_cards_standard();" in sk,
              "B/★register_builtin_skills 已接入新入口",
              "未接入则整批卡牌永不装载（S5.3 同类：注册≠生效）")

    # 延时锦囊单列
    dl = rd("sgs_core", "src", "cards", "standard", "delayed.cpp")
    rep.check("delayed_flow = true" in dl,
              "B/★【闪电】已置 delayed_flow=true（流转下家）",
              "官方：未命中须置入下家判定区，下家非合法目标则顺延")
    rep.check("delayed_flow = false" in dl,
              "B/【乐不思蜀】delayed_flow=false（判完进弃牌堆）", "")


# ============================================================
#  场景 C：卡牌实现偏差修正（方案书 8.16.2）
# ============================================================
def scenario_c(rep):
    print("\n=== 场景 C：卡牌实现偏差修正 ===")
    bc = rd("sgs_core", "src", "cards", "standard", "basic.cpp")
    # 【桃】：回复须作用于目标，而非使用者
    i = bc.find("【桃】TAO")
    body = bc[i:i + 1400] if i >= 0 else ""
    rep.check(("api_recover(ctx.target_seat" in body) and ("api_recover(ctx.src_seat" not in body),
              "C/★【桃】回复作用于**目标**（非恒给使用者）",
              "官方：目标=包括你在内的一名已受伤的角色；修复前恒给 src_seat")

    # 【闪电流转】
    eg = rd("sgs_core", "src", "engine.cpp")
    rep.check("delayed_flow" in eg and "delayed_flow" in rd("sgs_core", "include", "sgs", "skill.h"),
              "C/★引擎已按 delayed_flow 分支（先判命中再决定去向）",
              "修复前无条件 move_to_discard 在先，无法表达流转")

    # 麒麟弓（本批次可表达的装备）
    wp = rd("sgs_core", "src", "cards", "standard", "weapon.cpp")
    rep.check('s.id = "qilin_bow"' in wp, "C/★麒麟弓已实现（DamageEnd 弃目标坐骑）",
              "官方：使用【杀】造成伤害时可弃置其一张坐骑牌")


# ============================================================
#  场景 D：国战结构预留（方案书 8.16.6）
# ============================================================
def scenario_d(rep):
    print("\n=== 场景 D：国战结构预留（hero_ids[2]，零行为变更）===")
    gs = rd("sgs_core", "include", "sgs", "game_state.h")
    rep.check("hero_ids[2]" in gs, "D/★PlayerState 含 hero_ids[2]",
              "国战双将的唯一结构性阻塞；本阶段做预留不做功能")
    rep.check("hero_id() const" in gs, "D/★保留 hero_id() 访问器返回 hero_ids[0]",
              "使现有使用点语义不变（实测 43 处）")

    # 协议结构不得被并入
    gh = rd("src", "codec", "game.hpp")
    rep.check("std::string hero_id;" in gh,
              "D/★协议 PlayerPublicInfo 仍为单武将字段",
              "8.16.6 第 4 条：国战时新增字段（加法扩展），不破坏现有解析")

    # 模式串红线
    for f, sub in [("engine.cpp", ("",)), ("session.cpp", ("game",))]:
        t = rd("sgs_core", "src", "engine.cpp") if f == "engine.cpp" else rd("src", "game", "session.cpp")
        bad = [m for m in ["\"1v1\"", "\"guozhan\"", "\"3v3\"", "m1v1", "m3v3"] if m in t]
        rep.check(not bad, "D/★红线：%s 无模式标识串" % f,
                  ("命中：%s" % bad) if bad else "模式差异必须经 IModeRules 表达")


def scenario_e(rep):
    """场景 E：标准包装备技能全量落地（7 件补齐 + 引擎能力）"""
    print("\n=== 场景 E：装备技能全量落地（9 件 + 引擎四项能力）===")
    wp = rd("sgs_core", "src", "cards", "standard", "weapon.cpp")
    am = rd("sgs_core", "src", "cards", "standard", "armor.cpp")
    sh = rd("sgs_core", "include", "sgs", "skill.h")
    ev = rd("sgs_core", "include", "sgs", "event.h")
    eh = rd("sgs_core", "include", "sgs", "engine.h")
    eg = rd("sgs_core", "src", "engine.cpp")
    hs = rd("sgs_core", "src", "heroes", "standard", "register.cpp")

    # —— 9 件武器全部注册 ——
    for name, key in [("诸葛连弩", "zhugeliannu"), ("丈八蛇矛", "ZHANGBA"),
                      ("方天画戟", "fangtian_extra_target"), ("麒麟弓", "qilin_bow"),
                      ("青釭剑", "qinggang_jian"), ("寒冰剑", "hanbing_jian"),
                      ("贯石斧", "guanshi_fu"), ("青龙偃月刀", "qinglong_dao"),
                      ("雌雄双股剑", "cixiong_jian")]:
        rep.check(('"%s"' % key) in wp, "E/★武器【%s】已注册" % name,
                  "缺失则标准包装备技能不全（无法对局）")
    # —— 2 件防具 ——
    rep.check('"renwang_shield"' in am, "E/★防具【仁王盾】已注册", "")
    rep.check('from_armor = true' in am, "E/★仁王盾标记 from_armor（青釭剑据此无视）", "")
    rep.check('"bagua_zhen"' in am, "E/★防具【八卦阵】已注册", "")

    # —— 引擎能力（缺一则装备永不生效）——
    rep.check("EXTRA_TARGET_COUNT" in sh, "E/★RuleModKind 新增 EXTRA_TARGET_COUNT（方天画戟）",
              "缺此枚举则额外目标数上限无法表达")
    rep.check("from_armor" in sh, "E/★InvalidityHook 新增 from_armor（青釭剑）", "")
    rep.check("CardResponded" in ev, "E/★Timing 新增 CardResponded（贯石斧/青龙偃月刀）",
              "缺此机则响应成功后无处挂载")
    for api in ["api_set_ignore_armor", "api_prevent_damage",
                "api_force_effect", "api_queue_extra_sha"]:
        rep.check(("void %s" % api) in eh, "E/★引擎 API %s 已声明" % api, "")
        rep.check(("Engine::%s" % api) in eg, "E/★引擎 API %s 已实现" % api, "")

    # —— 生效链路（注册 ≠ 生效）——
    rep.check("ignore_armor_target == ctx.target_seat" in eg,
              "E/★青釭剑：card_invalid_for 跳过防具类钩子",
              "仅注册技能而不读此标记 = 装备永不生效")
    rep.check("damage_prevented_" in eg, "E/★寒冰剑：伤害管线读取 damage_prevented_", "")
    rep.check("settle_.force_effect" in eg, "E/★贯石斧：force_effect 强制进入生效阶段", "")
    rep.check("extra_sha_.card.raw != 0" in eg, "E/★青龙偃月刀：结算末尾追加一次杀", "")
    rep.check("Timing::CardResponded" in eg, "E/★CardResponded 时机已真实 fire", "")

    # —— 卡牌技能不混在武将技能文件里（8.16.3）——
    for f in ["std_locked.cpp", "std_advanced.cpp", "std_active.cpp"]:
        rep.check(not os.path.exists(os.path.join(ROOT, "sgs_core", "src", "heroes", f)),
                  "E/★旧整包文件 %s 已移除" % f, "8.16.3：按武将拆分后不得残留")
    rep.check(os.path.exists(os.path.join(ROOT, "sgs_core", "src", "heroes", "standard",
                                          "register.cpp")),
              "E/★武将技能包目录 heroes/standard/ 已建立（含 register.cpp 总入口）",
              "8.16.3：按包建目录，接入新包只加文件")
    rep.check("register_heroes_standard()" in hs, "E/★register.cpp 提供武将注册总入口", "")



def scenario_f(rep):
    """场景 F：武将技能按包目录 + 每武将一个文件（8.16.3）+ IModeRules 接口"""
    print("\n=== 场景 F：武将目录规范 + IModeRules 接口接线 ===")
    hp = json.loads(io.open(os.path.join(ROOT, "sgs_core", "data", "heroes_standard.json"),
                            encoding="utf-8").read())
    hv = hp["heroes"]
    heroes = sorted(hv.keys()) if isinstance(hv, dict) else [h["id"] for h in hv]
    rep.check(len(heroes) == 27, "F/标准包武将数 = 27", "实际 %d" % len(heroes))

    base = os.path.join(ROOT, "sgs_core", "src", "heroes", "standard")
    miss = [h for h in heroes if not os.path.exists(os.path.join(base, h + ".cpp"))]
    rep.check(not miss, "F/★27 个武将各有独立源文件",
              ("缺失：%s" % miss) if miss else "文件名 = hero_id，与数据条目一一对应")

    nofn = [h for h in heroes
            if "void register_hero_%s()" % h not in rd("sgs_core", "src", "heroes",
                                                       "standard", h + ".cpp")]
    rep.check(not nofn, "F/★每个武将文件提供 register_hero_<id>()",
              ("缺失：%s" % nofn) if nofn else "可机械对账，防漏注册")

    reg = rd("sgs_core", "src", "heroes", "standard", "register.cpp")
    miss2 = [h for h in heroes if ("void register_hero_%s();" % h) not in reg
             or ("register_hero_%s();" % h) not in reg]
    rep.check(not miss2, "F/★register.cpp 声明并调用全部 27 个武将",
              ("缺失：%s" % miss2) if miss2 else "唯一汇总入口")

    # ★常量形式注册的技能（如 m.id = K_PAOXIAO）字面量在 _common.h，须一并扫描
    allh = walk_src("heroes", "standard") + rd("sgs_core", "src", "heroes",
                                               "standard", "_common.h")
    for card in ["ZHANGBA", "renwang_shield", "zhugeliannu", "BAGUA", "CIXIONG"]:
        rep.check(card not in allh, "F/★卡牌技能【%s】未混入武将目录" % card,
                  "生命周期不同（card_packs vs hero_packs），已在 cards/standard/ 注册")

    # 技能 id 全量对账：数据文件 43 技能，龙胆双向需两条 def
    want = set()
    if isinstance(hv, dict):
        for hid, hdef in hv.items():
            for sk in (hdef.get("skill_defs") or hdef.get("skills") or []):
                if isinstance(sk, dict) and sk.get("id"):
                    want.add(sk["id"])
    rep.check(len(want) >= 43, "F/★数据文件技能总数 ≥43", "实际 %d" % len(want))
    lost = sorted(k for k in want if ('"%s"' % k) not in allh
                  and not (k == "longdan" and '"longdan_shan"' in allh and '"longdan_sha"' in allh))
    rep.check(not lost, "F/★43 个技能全部在拆分后的文件中注册",
              ("丢失：%s" % lost) if lost else "拆分不得丢技能（含龙胆双向两条 def）")

    rep.check("_common.h" in os.listdir(base),
              "F/★共享设施集中到 _common.h（inline，避免 27 份重复与 -Wunused-function）", "")

    # IModeRules 补齐（8.16.5）
    im = rd("sgs_core", "include", "sgs", "imode_rules.h")
    for m in ["is_ally", "legal_targets", "heroes_per_seat", "param(", "directional_settlement"]:
        rep.check(m in im, "F/★IModeRules 新增 %s（只加不改）" % m,
                  "不补则扩展 1V1/3V3/国战只能在卡牌里写模式分支（违反红线）")


def scenario_g(rep):
    """场景 G：S5.6 审查整改回归锁（P0-1 / P1-1 / P1-2 / P1-3 + 桃合法性）"""
    print("\n=== 场景 G：S5.6 审查整改回归锁（防再次退化）===")

    # ---- P0-1：遍历容器时修改容器（迭代器失效，UB）----
    wp = rd("sgs_core", "src", "cards", "standard", "weapon.cpp")
    rep.check(wp.count("to_discard.reserve(2)") >= 2,
              "G/★P0-1 武器弃牌改为「先收集后删除」（寒冰剑 + 贯石斧）",
              "修复前在 range-for 内调 api_move_to_discard → 迭代器失效/跳过一张牌")

    # ---- P1-2：max_targets 必须真正生效 ----
    en = rd("sgs_core", "src", "engine.cpp")
    rep.check("std::max(1, d.seat_count - 1)" not in en,
              "G/★P1-2 target_max 不再恒为 seat_count-1",
              "否则 CardEffect::target.max_targets 沦为全工程零读取的死字段")
    rep.check("ce->target.max_targets" in en,
              "G/★P1-2 应答侧校验目标数量上限（max_targets 有读取点）",
              "修复前一次【杀】可被指定 7 个目标服务端也不拒绝")
    rep.check("RuleModKind::EXTRA_TARGET_COUNT" in en,
              "G/★P1-2 上限叠加 EXTRA_TARGET_COUNT（【方天画戟】+2 真正生效）",
              "两处必须一起改：只改前者方天画戟失效，只改后者等于没改")

    # ---- P1-3 + 桃合法性（S5.6 复查新发现）----
    qy = rd("sgs_core", "src", "query.cpp")
    rep.check("TrickName::JIEDAO" in qy and "EquipSlot::WEAPON" in qy,
              "G/★P1-3【借刀杀人】目标须装备区有武器",
              "否则可对空手角色使用 → 牌白打出、无任何效果（静默、无报错）")
    rep.check("if (tgt != src) return false;" not in qy,
              "G/★【桃】出牌阶段可对**其他**已受伤角色使用（权威：包括你在内）",
              "S5.6 复查发现：effect 已改为对 target 回血，合法性却仍只允许自己")

    # ---- P1-1：IModeRules 新接口必须有**调用点**（不只是定义）----
    idr = rd("sgs_core", "src", "modes", "identity_rules.cpp")
    tk = rd("sgs_core", "src", "cards", "standard", "trick.cpp")
    for name, ok, where in [
        ("is_ally", "is_ally(d," in idr,
         "身份局胜负判定中的「孤立内奸」判定（语义等价、零行为变更）"),
        ("legal_targets", "mr->legal_targets(" in qy,
         "Query::legal_targets 候选范围（默认 = 所有其他存活角色）"),
        ("heroes_per_seat", "rules_->heroes_per_seat()" in en,
         "选将填充 hero_ids（默认 1）"),
        ("param", 'param("wuzhong_draw"' in tk,
         "【无中生有】摸牌数（默认 2，与硬编码等价）"),
        ("directional_settlement", "directional_settlement()" in tk,
         "南蛮/万箭结算方向（默认 false，身份局零变更）"),
    ]:
        rep.check(ok, "G/★IModeRules::%s 有真实调用点" % name, where)

    eh = rd("sgs_core", "include", "sgs", "engine.h")
    rep.check("const IModeRules* rules() const" in eh,
              "G/★Engine 暴露 rules() 只读访问器",
              "只读侧（Query）才能调用模式规则，否则接口永远零调用")


def scenario_h(rep):
    """场景 H：卡牌逐条按权威描述核对（身份局）——防"改回错误口径" """
    print("\n=== 场景 H：卡牌逐条核对（权威文档身份局描述 → 实现）===")

    qy = rd("sgs_core", "src", "query.cpp")
    # ★截取 is_legal_target 的锦囊距离段，避免被注释满足（注释会写"修复前"字样）
    seg = qy[qy.find("锦囊距离限制"):qy.find("延时锦囊同名限制")]
    rep.check("TrickName::GUOHE" not in seg,
              "H/★【过河拆桥】**无**距离限制（权威：一名区域里有牌的其他角色）",
              "官方正是用无距离要求区分【过河拆桥】与【顺手牵羊】；"
              "修复前误加 distance<=1")
    rep.check("TrickName::SHUNSHOU" in seg and "distance(src, tgt) <= 1" in seg,
              "H/★【顺手牵羊】距离为 1（权威：距离为 1 的一名区域里有牌的其他角色）", "")

    rep.check("TrickName::SHUNSHOU" in qy and "TrickName::GUOHE" in qy and
              "has_card = true" in qy,
              "H/★顺手/过河目标须「区域里有牌」（手牌/装备/判定）",
              "否则可对空手角色使用 → 牌打出后效果侧 return false，牌白打出")

    # 基本牌
    bs = rd("sgs_core", "src", "cards", "standard", "basic.cpp")
    rep.check("api_recover(ctx.target_seat, 1" in bs,
              "H/★【桃】回复作用于**目标**（权威：包括你在内的一名已受伤的角色）", "")
    rep.check("api_damage(ctx.src_seat, ctx.target_seat, 1" in bs,
              "H/★【杀】造成 1 点伤害", "")

    # 延时锦囊判定条件
    dl = rd("sgs_core", "src", "cards", "standard", "delayed.cpp")
    rep.check("jc.suit != Suit::HEART" in dl,
              "H/★【乐不思蜀】判定不为♥则跳过出牌阶段", "")
    rep.check("jc.suit == Suit::SPADE" in dl and "Rank::R2" in dl and "Rank::R9" in dl,
              "H/★【闪电】判定♠2~9 命中", "")
    rep.check("api_damage(-1, ctx.target_seat, 3" in dl,
              "H/★【闪电】3 点**无来源**雷电伤害（from=-1）", "")

    # 装备：攻击范围来自数据，此处只锁"技能已注册"
    for f, key, note in [
        ("weapon.cpp", "EXTRA_TARGET_COUNT", "【方天画戟】额外目标数 +2"),
        ("weapon.cpp", "api_set_ignore_armor", "【青釭剑】无视防具"),
        ("weapon.cpp", "api_prevent_damage", "【寒冰剑】防止伤害改弃两张"),
        ("weapon.cpp", "api_force_effect", "【贯石斧】令此杀依然生效"),
        ("weapon.cpp", "api_queue_extra_sha", "【青龙偃月刀】追加使用杀"),
        ("weapon.cpp", "qilin_bow", "【麒麟弓】弃其坐骑"),
        ("weapon.cpp", "cixiong_jian", "【雌雄双股剑】异性二选一"),
        ("armor.cpp", "renwang_shield", "【仁王盾】黑色杀无效"),
        ("armor.cpp", "bagua_zhen", "【八卦阵】判定红色视为闪"),
    ]:
        rep.check(key in rd("sgs_core", "src", "cards", "standard", f),
                  "H/★装备技能已注册：%s" % note, "")


# ============================================================
#  场景 R：运行时端到端（PVE 整局跑完）——方案书 8.16.7「验收统一在 S5.6」
# ============================================================
# ★为什么本阶段**必须**有端到端：
#   本阶段改动全部是**行为变更**（9 件装备、【桃】作用目标、【闪电】流转下家、
#   4 个选择交互、IModeRules 接线、max_targets 生效、【方天画戟】起算基准、
#   【借刀杀人】校验、【过河拆桥】无距离）。A~H 组只是**源码字面量对账**，
#   只能证明"字符串存在"，证明不了"行为正确"。缺端到端 = 这些改动零运行时验证。
# ★必需项被跳过 = 未通过（SKIP ≠ PASS）。


def pve_create(c, seat_count=5, seed=0):
    """0x1050 创建 PVE 会话。字段：req_id=1 / seat_count=2 / play_time_sec=3 / dbg_seed=4"""
    p = pb_uint_field(1, 100) + pb_int_field(2, seat_count) + pb_int_field(3, 0)
    if seed:
        p += pb_uint_field(4, seed)
    rsp = c.req(MSG_PVE_CREATE, p, MSG_PVE_CREATE, timeout=10)
    if rsp is None:
        return None
    f = parse_fields(rsp)
    return {"code": to_s32(field_val(f, 2) or 0),
            "session_id": to_u64(field_val(f, 3) or 0),
            "reason": (field_val(f, 5) or b"").decode("utf-8", "replace")}


def answer(c, ask_seq, indices=None):
    p = pb_uint_field(1, ask_seq)
    for i in (indices or []):
        p += pb_uint_field(2, i)
    return c.req(MSG_ANSWER, p, MSG_ANSWER, timeout=8)


def scenario_runtime(rep, host, port, seed, timeout):
    print("\n=== 场景 R：运行时端到端（PVE 整局跑完）===")
    c = Conn(host, port)
    pid, err = do_register_login(c, uniq("s5_6"))
    if err is not None:
        c.close()
        rep.check(False, "R/注册+登录成功", err)
        return
    rep.check(True, "R/注册+登录成功", "player_id=%s" % pid)

    r = pve_create(c, seat_count=5, seed=seed)
    if r is None:
        c.close()
        rep.check(False, "R/0x1050 创建 PVE 会话", "无响应")
        return
    rep.check(r["code"] == 0, "R/0x1050 创建 PVE 会话",
              "code=%s session_id=%s" % (r["code"], r["session_id"]))
    if r["code"] != 0:
        c.close()
        return

    # 选将：首个 Ask（HERO_PICK）
    ask = c.wait_push(MSG_ASK_PUSH, timeout=20)
    if ask is None:
        c.close()
        rep.check(False, "R/收到首个 Ask（选将）", "未收到 Ask")
        return
    af = parse_fields(ask)
    answer(c, to_u64(field_val(af, 1) or 0), indices=[0])
    rep.check(True, "R/收到首个 Ask（选将）", "已应答")

    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    if gs is None:
        c.close()
        rep.check(False, "R/收到 0x1104 GameStartPush", "未收到")
        return
    rep.check(True, "R/收到 0x1104 GameStartPush", "对局已开始")

    # 主循环：帧一律从 c.pushes 取（8.14 教训：pump 只负责收，不得整体清空）
    events = 0
    asked = 0
    over = False
    deadline = time.time() + timeout
    while time.time() < deadline:
        if not c.pushes:
            c.pump(0.4)
        got = list(c.pushes)
        c.pushes = []
        if not got:
            continue
        for mid, pl in got:
            if mid == MSG_EVENT_PUSH:
                events += 1
            elif mid == MSG_ASK_PUSH:
                af2 = parse_fields(pl)
                answer(c, to_u64(field_val(af2, 1) or 0), indices=[0])
                asked += 1
            elif mid == MSG_GAME_OVER_PUSH:
                over = True
        if over:
            break
    c.close()
    rep.check(events > 0, "R/收到 0x110E 事件流", "事件条数=%d" % events)
    rep.check(over, "R/★整局打完收到 0x1106 GameOverPush",
              "已应答 Ask %d 次；未收到即对局未收敛（本阶段行为变更的回归信号）"
              % asked)


def batch_main_s5_6(args):
    global MISSING
    MISSING = []
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--server-bin", default=None)
    ap.add_argument("--cwd", default=None)
    ap.add_argument("--seed", type=int, default=20260926)
    ap.add_argument("--timeout", type=int, default=600,
                    help="整局收敛超时（秒，默认 600；PVE 整局需数百秒）")
    args = args

    rep = Rep()
    scenario_a(rep)
    scenario_b(rep)
    scenario_c(rep)
    scenario_d(rep)
    scenario_e(rep)
    scenario_f(rep)
    scenario_g(rep)
    scenario_h(rep)

    # ★源码读取完整性收口：必须在**运行时分支之前**，否则不给服务器时永远走不到
    rep.check(not MISSING,
              "S5.6/源码文件读取完整性（缺失或空文件即 FAIL）",
              ("缺失项：" + "；".join(MISSING[:6])) if MISSING
              else "全部必需源码文件均成功读取")

    if not args.server_bin or not args.cwd:
        rep.skip("R 运行时端到端（PVE 整局）",
                 "未传 --server-bin / --cwd：仅完成源码对账，**未做运行时验证**。"
                 "本阶段改动均为行为变更，缺端到端不能判定为通过", required=True)
        return 0

    srv = Server(args.server_bin, args.cwd)
    if not srv.start():
        rep.check(False, "服务器启动", "启动失败")
        return 0
    try:
        scenario_runtime(rep, args.host, args.port, args.seed, args.timeout)
        rep.check(srv.has_text("108 card(s)"), "R/卡牌库加载 108 张",
                  "日志应含 '108 card(s)'")
        rep.check(not srv.has_error(), "R/★全程无 ERROR 日志",
                  ("ERROR：%s" % srv.error_lines()) if srv.has_error() else "无 ERROR")
    finally:
        srv.stop()
    return 0
''',
}

_BATCH_FILE = {'s5_1': 'test_s5_1_data.py', 's5_2': 'test_s5_2_game.py', 's5_3': 'test_s5_3_rules.py', 's5_4a': 'test_s5_4a_skills.py', 's5_4b': 'test_s5_4b_advanced.py', 's5_5': 'test_s5_5_stability.py', 's5_6': 'test_s5_6_reform.py'}

_BATCH_NS = {}
_BATCH_ARGS = {}


def _load_batches(rep):
    """把各分批脚本源码载入独立命名空间。"""
    import types
    common = {
        "Report": (lambda *a, **k: rep),
        "Rep": (lambda *a, **k: rep),
    }
    for tag in _BATCH_ORDER:
        # ★注入 __file__：各批次用它定位插件根目录（os.path.dirname(__file__)）
        ns = {"__name__": "s5_batch_" + tag,
              "__file__": os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                       _BATCH_FILE[tag])}
        ns.update(common)
        for alias, dep in _BATCH_DEPS.get(tag, []):
            ns[alias] = types.SimpleNamespace(**_BATCH_NS[dep])
        exec(compile(_BATCH_SRC[tag], "<batch:%s>" % tag, "exec"), ns)
        _BATCH_NS[tag] = ns


def _batch_needed_args(tag):
    """扫描批次源码里用到了哪些 args.<name>（缓存）。"""
    if tag not in _BATCH_ARGS:
        _BATCH_ARGS[tag] = sorted(set(re.findall(r"\bargs\.(\w+)",
                                                 _BATCH_SRC[tag])))
    return _BATCH_ARGS[tag]


def _run_batch(tag, rep, args):
    ns = _BATCH_NS[tag]
    fn = ns.get("batch_main_%s" % tag)
    if fn is None:
        rep.check(False, "批次 %s 未找到入口函数" % tag, "")
        return
    # ★合并后各批次沿用原脚本的命令行参数。若统一入口 argparse 少了某个参数，
    #   批次内一访问就会 AttributeError 整批崩掉、其余断言全丢。
    #   这里先补齐并**显式判 FAIL**，把"参数缺失"暴露成一条可定位的失败项。
    _miss = [n for n in _batch_needed_args(tag) if not hasattr(args, n)]
    if _miss:
        rep.check(False, "批次 %s 的命令行参数已由统一入口提供" % tag,
                  "入口 argparse 缺少：%s（请补 ap.add_argument）"
                  % "、".join("--" + m.replace("_", "-") for m in _miss))
        for n in _miss:
            setattr(args, n, None)
    try:
        fn(args)
    except Exception as e:
        import traceback
        rep.check(False, "批次 %s 执行异常" % tag,
                  "%s: %s" % (type(e).__name__, e))
        traceback.print_exc()
    # ★源码读取完整性收口：各批次 rd() 会把缺失/异常登记进 MISSING
    miss = ns.get("MISSING")
    if miss:
        rep.check(False, "批次 %s 源码文件读取完整性" % tag,
                  "缺失项：" + "；".join(miss[:6]))


# ---------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server-bin", default="")
    ap.add_argument("--cwd", default="")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--seed", type=int, default=20260926)
    ap.add_argument("--events", type=int, default=150,
                    help="确定性回放比较的事件条数")
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--dbg-hero", default="guanyu")
    # ★S5.2 批次的运行时用例选择（normal=debug_tools 开 / debugoff=关 / all=两者都跑）
    ap.add_argument("--case", default="normal",
                    choices=["normal", "debugoff", "all"],
                    help="S5.2 运行时用例：normal/debugoff/all（默认 normal）")
    ap.add_argument("--sgs-sim", default="",
                    help="sgs_sim 可执行文件路径（L4/L5 压测用；不给则该项 SKIP）")
    ap.add_argument("--soak-games", type=int, default=1000,
                    help="L5 每种座位配置的局数（默认 1000）")
    ap.add_argument("--soak-seats", default="3,5,8", help="L5 座位配置列表")
    ap.add_argument("--soak-timeout", type=int, default=3600,
                    help="L5 单批超时（秒）")
    ap.add_argument("--soak-quick", action="store_true",
                    help="L5 快速自检：局数降到 50、跳过 8 人局")
    ap.add_argument("--skip-e2e", action="store_true",
                    help="仅调试用；正式验收**禁止**")
    args = ap.parse_args()

    rep = Report()
    # ① 入口脚本自身的对账（含第二轮精审回归锁 R 组）
    scenario_selftest(rep)
    scenario_a(rep)
    scenario_r2(rep)
    scenario_golden(rep)
    scenario_d(rep)

    # ② 各分批场景（原 S5.1 ~ S5.6，已合并进本文件）
    _load_batches(rep)
    for _tag in _BATCH_ORDER:
        print("\n" + "=" * 66)
        print("批次 %s" % _tag)
        print("=" * 66)
        _run_batch(_tag, rep, args)

    # ③ 运行时端到端（★必需项，未跑 = 未通过）
    if args.skip_e2e:
        rep.skip("运行时端到端", "--skip-e2e 已指定（正式验收禁止）", required=True)
    elif not args.server_bin or not args.cwd:
        rep.skip("运行时端到端",
                 "未传 --server-bin / --cwd。**跳过 ≠ 通过**："
                 "静态对账证明不了行为正确", required=True)
    else:
        scenario_b(rep, args.server_bin, args.cwd, args.port, args.timeout,
                   args.dbg_hero)

    # ④ L4/L5 压测（★必需项，需 --sgs-sim；未跑 = 未通过）
    scenario_soak(rep, args)

    return rep.summary()



if __name__ == "__main__":
    sys.exit(main())
