#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""S6 黑盒测试：AI 系统（方案书 9.1~9.7、8.14 S6a/S6b 行）

用法（Windows UCRT64 / Linux 通用）：
    # ① 只做源码与数据对账（不需要服务器、不需要 sgs_sim）
    python tests/test_s6_ai.py

    # ② 加离线压测（需先构建出 sgs_sim 可执行）
    python tests/test_s6_ai.py --sim-bin <build 目录>/sgs_sim

    # ③ 全量（加人机房在线验证，需服务器）
    python tests/test_s6_ai.py --sim-bin <...>/sgs_sim \
        --server-bin <install 目录>/galaxy_server --cwd <install 目录>

场景划分：
    A  AI 数据与配置对账（无需服务器）——9.3 权重表 / 9.4 配合库 / 9.2 命名 / 构建登记
    B  ★AI 决策核心的**代码级回归锁**（无需服务器）——黑盒测不出、只能靠审查的缺陷
    C  离线压测 sgs_sim（需 --sim-bin）——9.7 第 3/4/5 条：千局稳定 + 耗时 + 两档差异
    D  在线人机房验证（需 --server-bin/--cwd）——9.7 第 1/6/7 条：命名 / 无 ERROR / 不崩

★设计原则（沿用前序阶段教训）：
    1) 黑盒可观测的用协议断言；黑盒测不出的（身份推测是否跨房污染、给牌方向、
       降级 deadline 是否"从现在起"）用**源码字面量对账**锁住回归，
       并在 docs/S6_测试与验收.md 第 8 章给出审查结论。
    2) 帧的唯一真相是 `Conn.pushes` 队列，任何"清空"都必须是"移走已消费的"。
    3) 必需项被跳过 = 未通过（SKIP ≠ PASS）。
"""

import argparse
import io
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

# 复用 S5.4b 脚本的协议工具（该模块 main 有 __name__ 保护，导入无副作用）
import test_s5_4b_advanced as T  # noqa: E402

encode_frame = T.encode_frame
parse_fields = T.parse_fields
field_val = T.field_val
field_list = T.field_list
to_u64 = T.to_u64
to_s32 = T.to_s32
Conn = T.Conn
do_register_login = T.do_register_login


# ★S6 实测修复：uniq() 返回的是**完整邮箱**（"%s_xxx_ts@example.com"），
#   D 组却又拼了一次 "@test.local" → 变成 "xxx@example.com@test.local" 的
#   **非法邮箱** → 注册被框架拒绝；而 T.do_register_login 对注册结果只写
#   `pass`（静默忽略），于是错误一路传到登录，表现为 error_code=1001，
#   看不出是邮箱的问题。
#   本包装：① email 直接用 uniq()；② 注册失败**显式报出**，不再静默。
def s6_register_login(c, email, password="Passw0rd!"):
    if not c.connect():
        return None, "连接失败"
    rsp = c.req(T.MSG_VERSION_CHECK, T.pb_str_field_blob(1, "1.0.0"),
                T.MSG_VERSION_CHECK, timeout=8)
    if rsp is None:
        return None, "版本校验无响应"
    f = T.parse_fields(rsp)
    if (T.field_val(f, 1) or 0) != 1:
        return None, "版本校验被拒 error_code=%s" % (T.field_val(f, 2) or 0)
    rr = c.req(T.MSG_REGISTER,
               T.pb_str_field_blob(1, email) + T.pb_str_field_blob(2, password),
               T.MSG_REGISTER, timeout=8)
    if rr is None:
        return None, "注册无响应"
    rf = T.parse_fields(rr)
    rcode = T.to_s32(T.field_val(rf, 1) or 0)
    # ★注册码非 0 立即报出（含 10001+ 业务码），杜绝"注册失败被静默吞掉"
    if rcode != 0:
        return None, "注册失败 error_code=%d（email=%s）" % (rcode, email)
    lr = c.req(T.MSG_LOGIN,
               T.pb_str_field_blob(1, email) + T.pb_str_field_blob(2, password),
               T.MSG_LOGIN, timeout=8)
    if lr is None:
        return None, "登录无响应"
    lf = T.parse_fields(lr)
    lcode = T.to_s32(T.field_val(lf, 1) or 0)
    if lcode != 0:
        return None, "登录失败 error_code=%d（email=%s）" % (lcode, email)
    pid = T.to_s32(T.field_val(lf, 4) or 0)
    if pid <= 0:
        return None, "登录成功但未返回 player_id"
    return pid, None
Server = T.Server
uniq = T.uniq

MSG_PVE_CREATE = 0x1050
MSG_GAME_START_PUSH = 0x1104
# ★D2 用：事件推送（EventPush）。此前只定义了 GameStartPush，
#   D2 断言"AI 持续推进"时引用了未定义的 MSG_EVENT_PUSH → NameError 直接崩，
#   把已 PASS 的座位/命名断言结果也一并丢失（脚本级别故障，非产品缺陷）。
MSG_EVENT_PUSH = T.MSG_EVENT_PUSH

GREEK = ["Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta", "Eta", "Theta",
         "Iota", "Kappa", "Lambda", "Mu", "Nu", "Xi", "Omicron", "Pi",
         "Rho", "Sigma", "Tau", "Upsilon", "Phi", "Chi", "Psi", "Omega"]

# 方案书 9.7 的耗时口径（微秒）
AVG_LIMIT_US = 10000      # 平均 < 10ms
P95_LIMIT_US = 25000      # P95 < 25ms
MAX_LIMIT_US = 50000      # 单拍（2 个决策）总耗时 ≤ 50ms


# ---------------------------------------------------------------------------
# 报告
# ---------------------------------------------------------------------------
class Report(object):
    def __init__(self):
        self.p = self.f = self.s = 0
        self.required_skipped = []

    def check(self, ok, name, note=""):
        if ok:
            self.p += 1
            print("[PASS] %s" % name)
        else:
            self.f += 1
            print("[FAIL] %s" % name)
        if note:
            print("      %s" % note)

    def skip(self, name, why, required=False):
        self.s += 1
        if required:
            self.required_skipped.append(name)
        print("[SKIP] %s" % name)
        print("      %s" % why)

    def summary(self):
        print("\n" + "=" * 60)
        print("结果：%d/%d 通过（跳过 %d）" % (self.p, self.p + self.f, self.s))
        if self.f == 0 and not self.required_skipped:
            print("S6 黑盒测试通过。")
            return True
        if self.f:
            print("存在失败用例，请检查上方 FAIL 项。")
        if self.required_skipped:
            print("必需项被跳过（**跳过 ≠ 通过**）：%s" % "、".join(self.required_skipped))
        return False


def rd(root, rel):
    fp = os.path.join(root, *rel.split("/"))
    try:
        return io.open(fp, encoding="utf-8").read() if os.path.exists(fp) else ""
    except Exception:
        return ""


def noc(text):
    """去掉 C++ 注释后再做字面量断言。

    ★通用准则（S5.5 教训）：源码字面量断言**不得被注释满足**——本次 B8 曾把
      "禁止直连 AiDecider::decide"这句**注释**判成"真的调用了"，属假通过。
    """
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def cut(text, head, tail="\n}"):
    """截取 head 之后的第一个函数体（把断言限定在函数内，避免被注释误命中）。"""
    i = text.find(head)
    if i < 0:
        return ""
    j = text.find(tail, i)
    return text[i:j] if j > 0 else text[i:]


# ---------------------------------------------------------------------------
# A 组：AI 数据与配置对账
# ---------------------------------------------------------------------------
def scenario_a(rep, root):
    print("\n--- A 组：AI 数据与配置对账 ---")

    # A1 两个数据文件都存在且 JSON 合法（忽略注释）
    for name in ("ai_weights.json", "ai_cooperation.json"):
        p1 = os.path.join(root, "sgs_core", "data", name)
        p2 = os.path.join(root, "config", name)
        rep.check(os.path.exists(p1), "A/%s 权威副本存在（sgs_core/data/）" % name, p1)
        rep.check(os.path.exists(p2), "A/%s 运行时副本存在（config/）" % name, p2)
        if os.path.exists(p1) and os.path.exists(p2):
            b1 = io.open(p1, "rb").read()
            b2 = io.open(p2, "rb").read()
            rep.check(b1 == b2, "A/%s 两份副本逐字节一致" % name,
                      "运行时副本供插件启动时加载；两处漂移会让数据改了但服务没变")

    txt = rd(root, "config/ai_weights.json")
    try:
        w = json.loads(re.sub(r"//.*", "", txt))
        ok_json = True
    except Exception as e:
        w = {}
        ok_json = False
        print("      JSON 解析失败：%s" % e)
    rep.check(ok_json, "A/ai_weights.json 可被解析（允许 // 注释）")

    # A2 weights 键与 kWeightKeys 一一对应（12 个）
    src = rd(root, "src/ai/core/decider.cpp")
    m = re.search(r"kWeightKeys\[kWeightCount\] = \{(.*?)\};", src, re.S)
    keys = re.findall(r'"([a-z_]+)"', m.group(1)) if m else []
    rep.check(len(keys) == 12, "A/权重键共 12 个", "实际 %d 个：%s" % (len(keys), keys))
    wsec = w.get("weights", {})
    missing = [k for k in keys if k not in wsec]
    rep.check(not missing, "A/ai_weights.json 覆盖全部权重键", "缺：%s" % missing)
    unknown = [k for k in wsec if k not in keys]
    rep.check(not unknown, "A/ai_weights.json 无未知权重键", "多：%s" % unknown)

    # A3 card_value 的键必须是真实卡牌 code
    cards_txt = rd(root, "sgs_core/data/cards_standard.json")
    try:
        codes = set(c["code"] for c in json.loads(re.sub(r"//.*", "", cards_txt))["cards"])
    except Exception:
        codes = set()
    cv = w.get("card_value", {})
    bad = [k for k in cv if k not in codes]
    rep.check(not bad, "A/card_value 键均为合法卡牌 code", "非法：%s" % bad)
    rep.check(len(cv) >= 20, "A/card_value 覆盖主要牌种（≥20）", "实际 %d 个" % len(cv))

    # A4 配合库：when/prefer 字段齐全，且 prefer 均为已登记值
    ctxt = rd(root, "config/ai_cooperation.json")
    try:
        coop = json.loads(re.sub(r"//.*", "", ctxt))
        ok_c = True
    except Exception as e:
        coop = {}
        ok_c = False
        print("      解析失败：%s" % e)
    rep.check(ok_c, "A/ai_cooperation.json 可被解析")
    known_prefer = ("give_priority:", "yiji_target:", "qingnang_target:")
    bad_rule = []
    for hero, rules in coop.items():
        for r in rules:
            if not isinstance(r, dict) or "when" not in r or "prefer" not in r:
                bad_rule.append(hero)
            elif not r["prefer"].startswith(known_prefer):
                bad_rule.append("%s/%s" % (hero, r["prefer"]))
    rep.check(not bad_rule, "A/配合库规则字段齐全且 prefer 已登记", "异常：%s" % bad_rule)
    rep.check("liubei" in coop and "guojia" in coop and "huatuo" in coop,
              "A/配合库含方案书 9.4 三条基线（刘备/郭嘉/华佗）")

    # A5 配置项登记（数值由配置驱动，禁止硬编码 —— 2.5 第 4 条）
    cfg = rd(root, "src/plugin_config.hpp")
    rep.check("struct AiConfig" in cfg, "A/AiConfig 已定义（plugin_config.hpp）")
    cfgc = rd(root, "src/plugin_config.cpp")
    body = cut(cfgc, 'root.find("ai")')
    rep.check('ai_it->find("weights_file")' in body and
              'ai_it->find("cooperation_file")' in body and
              'ai_it->find("decision_budget_ms")' in body,
              "A/ai 三键均被读取（weights_file/cooperation_file/decision_budget_ms）")
    try:
        sj = json.loads(re.sub(r"//.*", "", rd(root, "config/sanguosha.json")))
    except Exception:
        sj = {}
    rep.check("ai" in sj and sj.get("ai", {}).get("decision_budget_ms") == 25,
              "A/config/sanguosha.json 的 ai.decision_budget_ms=25",
              "实际：%s" % sj.get("ai"))

    # A6 构建登记（★插件目标用显式清单，新增 .cpp 必须手动登记，否则链接期 undefined reference）
    cm = rd(root, "CMakeLists.txt")
    need = ["src/ai/data_loader.cpp", "src/ai/core/decider.cpp",
            "src/ai/core/conservative.cpp", "src/ai/core/decide_with_budget.cpp",
            "src/ai/core/sim_game.cpp", "src/ai/seat/ai_runtime.cpp",
            "src/ai/seat/ai_session.cpp", "src/ai/sim/sgs_sim.cpp"]
    miss = [n for n in need if n not in cm]
    rep.check(not miss, "A/新增源文件已全部登记进 CMakeLists", "缺：%s" % miss)
    rep.check("add_executable(sgs_sim" in cm, "A/sgs_sim 目标已登记")

    # A7 AI 命名规则（9.2）
    pm = rd(root, "src/plugin_main.cpp")
    names = re.findall(r'"(Alpha|Beta|Gamma|Delta|Epsilon|Zeta|Eta|Theta|Iota|Kappa|'
                       r'Lambda|Mu|Nu|Xi|Omicron|Pi|Rho|Sigma|Tau|Upsilon|Phi|Chi|Psi|Omega)"', pm)
    uniq_names = []
    for n in names:
        if n not in uniq_names:
            uniq_names.append(n)
    rep.check(uniq_names == GREEK, "A/希腊字母序列完整且顺序正确（24 个）",
              "实际 %d 个：%s" % (len(uniq_names), uniq_names[:5]))
    rep.check("s.player_id = 0;" in pm and "s.is_ai = true;" in pm,
              "A/PVE AI 座位 player_id=0 且 is_ai=true（9.7 第 1 条）")


    # A8 ★AI 只出现在人机房（9.1 红线 / 9.7 负向用例）
    #   9.7 要求"普通场/竞技场全链路回归确认无任何 AI 座位（负向用例：
    #   无法通过任何路径注入 AI）"。黑盒无法穷举所有建场路径，故用**赋值点穷举**
    #   反向锁定：`is_ai = true` 只允许出现在 PVE 会话构造与离线压测两处。
    hits = []
    for dirpath, _dn, fns in os.walk(os.path.join(root, "src")):
        for fn in fns:
            if not fn.endswith((".cpp", ".hpp")):
                continue
            fp = os.path.join(dirpath, fn)
            try:
                t = noc(io.open(fp, encoding="utf-8").read())
            except Exception:
                continue
            for i, line in enumerate(t.split("\n"), 1):
                if re.search(r"is_ai\s*=\s*true", line):
                    hits.append("%s:%d" % (os.path.relpath(fp, root).replace("\\", "/"), i))
    allowed = {"src/plugin_main.cpp", "src/ai/core/sim_game.cpp"}
    bad = [h for h in hits if h.rsplit(":", 1)[0] not in allowed]
    rep.check(bool(hits) and not bad,
              "A/★is_ai=true 赋值点仅限 PVE 会话与离线压测（普通场/竞技场无 AI 注入路径）",
              "全部命中：%s；越界：%s" % (hits, bad))

    # A9 ★AI 名称不进昵称注册表（9.2：仅房间内有效、跨房间可重名）
    pmn = noc(pm)
    blk = cut(pmn, "s.is_ai = true;", "\n        }")
    rep.check(bool(blk) and "g_registry" not in blk,
              "A/★AI 座位构造不触碰昵称注册表（9.2：AI 名可跨房重名）",
              "若 AI 名进注册表，第二个人机房的同名 AI 会被判重复、建房失败")
    bad_rl = [l.strip() for l in pmn.split("\n")
              if "try_claim" in l and "ai_name" in l]
    rep.check(not bad_rl, "A/★AI 名不作为昵称被 try_claim", str(bad_rl[:2]))


# ---------------------------------------------------------------------------
# B 组：★代码级回归锁（黑盒测不出，只能靠审查发现的缺陷）
# ---------------------------------------------------------------------------
def scenario_b(rep, root):
    print("\n--- B 组：AI 决策核心代码级回归锁 ---")

    sess_h = rd(root, "src/game/session.hpp")
    sess_c = rd(root, "src/game/session.cpp")

    # B1 ★身份推测表不得跨房共享（S6 审查发现并修复）
    rep.check("std::shared_ptr<sgs_ai::AiSession> ai_;" in sess_h,
              "B/★每场对局持有独立 AI 实例（AiSession 成员）",
              "修复前身份推测表挂在进程级单例上：A 房的伤害事件会污染 B 房的 AI 判断，"
              "不崩溃、不报错、黑盒端到端也测不出来")
    ctor = cut(sess_c, "GameSession::GameSession(")
    rep.check("create_session()" in ctor, "B/★构造期派生 AI 实例")
    pe = cut(sess_c, "void GameSession::push_event(")
    rep.check("AiRuntime::instance().observe_event" not in pe and "ai_->observe_event" in pe,
              "B/★事件只喂给本场 AI 实例（不进全局单例）")

    # B2 ★C ABI 异常红线：降级必须"重新给 deadline"且再包 try/catch（9.7 第 7 条）
    dwb = rd(root, "src/ai/core/decide_with_budget.cpp")
    rep.check("DecisionTimeout" in dwb and dwb.count("catch (const DecisionTimeout&)") >= 2,
              "B/★降级调用再包一层 try/catch（≥2 处）",
              "修复前原样传入已过期的 deadline → trustee 档入口检查立即再抛 → "
              "异常逃出 room strand 的 C ABI 边界 → 进程终止")
    rep.check("clock::now() + std::chrono::milliseconds(kTrusteeGraceMs)" in dwb,
              "B/★降级用的是「从现在起」的宽限窗口，不是已过期的原 deadline")
    rep.check("catch (const std::exception&)" in dwb and "catch (...)" in dwb,
              "B/★最外层 catch(...) 兜底（绝不逃逸异常）")

    # B3 ★同一份降级实现被在线与离线共用（漂移测不出来）
    rt = rd(root, "src/ai/seat/ai_session.cpp")
    rep.check("decide_with_budget(" in rt and "decide_with_budget.h" in rt,
              "B/★在线层复用 decide_with_budget（与 sgs_sim 同一份实现）")
    rep.check("decide_with_budget(" in rd(root, "src/ai/core/sim_game.cpp"),
              "B/★离线层复用 decide_with_budget")

    # B4 ★给牌方向（【仁德】【遗计】：给价值最低的牌，且只给友方）
    dc = rd(root, "src/ai/core/decider.cpp")
    rep.check("bool is_give_prompt(" in dc, "B/★给牌类 prompt 已单独识别（rende/yiji）")
    body = cut(dc, "ScoredAction AiDecider::score_choose_(")
    rep.check("is_give_prompt(ask.prompt)" in body and "sc = -card_value_(w, *sp)" in body,
              "B/★给牌时取**价值最低**的牌（方向不可反）",
              "修复前默认取 card_value 最高者 —— 等于把【桃】【无懈】送人")
    rep.check("if (!e.ally) {\n                            sc = -5.0;" in body or
              "!e.ally" in body and "sc = -5.0" in body,
              "B/★给牌目标为敌方时重罚（不得资敌）",
              "修复前 e.threat>0：威胁越大的敌人越\"该给牌\"，方向完全反了")

    # B5 ★配合库谓词必须读真实状态（不是"有队友就成立"）
    wh = cut(dc, "bool AiDecider::when_holds_(")
    rep.check("hero_id().rfind(id, 0) == 0" in wh,
              "B/★ally_has/enemy_has 按真实 hero_id 判定",
              "修复前只要存在任意队友就返回 true —— 配合库规则形同虚设")
    rep.check("p->hp < n" in wh and "me->hand.size()) > n" in wh,
              "B/★ally_hp_below/self_hand_above 按真实体力与手牌数判定")

    # B6 三档 Profile（9.6）
    rep.check("kProfileTrustee = {Profile::Level::Trustee, false, 0, false" in dc,
              "B/trustee 档：use_active_skills=false、lookahead=0")
    rep.check("kProfilePve     = {Profile::Level::Pve,     true,  1, false" in dc,
              "B/pve 档：use_active_skills=true、lookahead=1")
    body_decide = cut(dc, "sgs::AnswerPayload AiDecider::decide(")
    rep.check("prof.level == Profile::Level::Trustee || !prof.use_active_skills" in body_decide
              and "conservative_answer(ask, view, eng_)" in body_decide,
              "B/★trustee 档走保守档（不发主动技）")

    # B7 二次询问 prompt（AI 才能区分场景）
    tk = rd(root, "sgs_core/src/cards/standard/trick.cpp")
    for p in ("wugu", "guohe", "shunshou", "jiedao"):
        rep.check('"%s"' % p in noc(tk), "B/锦囊二次询问已设 prompt=%s" % p)

    # B8 白盒禁令：sgs_sim 不得直连 AiDecider 内部函数（1.5 第 5 条）
    sim = noc(rd(root, "src/ai/sim/sgs_sim.cpp"))
    rep.check("AiDecider" not in sim and ".decide(" not in sim and "run_one_game(" in sim,
              "B/★sgs_sim 只调 POD 入口 run_one_game（白盒禁令）",
              "禁止 include 内部头直接调 AiDecider::decide")

    # B10 ★过河拆桥「解队友乐」（S6 精审修复，方向敏感断言）
    tk = noc(rd(root, "sgs_core/src/cards/standard/trick.cpp"))
    rep.check("ac.actor_seat   = ctx.target_seat;" in tk,
              "B/★过河/顺手二次询问携带牌的归属者（actor_seat=target_seat）",
              "修复前 actor_seat 恒 -1（系统）→ 决策器分不清在拆谁的牌")
    body = cut(noc(dc), "} else if (ask.prompt == \"guohe\") {")
    rep.check("owner_is_ally" in body and
              "sp->type == CardType::TRICK_DELAYED) ? 3.0" in body and
              "EQUIP_WEAPON) sc = 2.2" in body,
              "B/★过河拆桥：队友→判定区最高分；敌人→武器>防具>马>手牌",
              "修复前不区分归属者、统一给判定区 0.4（最低）→ "
              "AI 会去拆有【乐】的队友的**武器**，与方案书 9.5 第一条完全相反")

    # B11 配合库未登记的 prefer 必须**记 WARN**（9.4）
    dl = noc(rd(root, "src/ai/data_loader.cpp"))
    rep.check("prefer_is_registered(cr.prefer)" in dl and
              "prefer 未登记（已忽略）" in dl,
              "B/★配合库未登记 prefer 记 WARN 并忽略（9.4）",
              "修复前只登记不校验 → 配置写错时静默失效，不报错、黑盒测不出")

    # B12 kWeightCount 的编译期护栏（9.3「CI 静态断言数量一致」）
    dcn = noc(rd(root, "src/ai/core/decider.cpp"))
    rep.check(dcn.count("static_assert") >= 3 and
              "kWeightKeys 与 kWeightCount 数量不一致" in dcn,
              "B/★权重键/缺省值/Profile.weights 与 kWeightCount 有编译期断言",
              "修复前缺此断言：只改 kWeightCount 而漏改键名表会静默错位")

    # B13 ★【桃】自救（S6 二轮精审修复，方向/可达性断言）
    body_uc = cut(noc(dc), "std::vector<int> targets = q.legal_targets(self, u);", "\n        }")
    rep.check("BasicName::TAO" in body_uc and "q.is_legal_target(self, u, self)" in body_uc,
              "B/★【桃】的合法目标补回自己（legal_targets 候选范围排除自己）",
              "修复前：AI 残血时想自救只能走兜底分支，而兜底又不回传目标 → "
              "桃被消耗、无人回血（不报错、不崩溃、黑盒看不出）")
    # ★千局压测反馈后二次修正：上面那条"非装备牌一律回传"会让
    #   【无中生有】等自身类锦囊把 self 回传 → 引擎 is_legal_target 对锦囊走
    #   `tgt != src` → 整条 Answer 被拒（rejected 3.4%~7.4%）。
    #   最终形态：回传**一律以引擎 Query::is_legal_target 裁决为准**。
    rep.check("q.is_legal_target(self, u, t)" in noc(dc) and "no_target" in noc(dc),
              "B/★目标回传前经引擎 is_legal_target 复核（杜绝回传非法目标）",
              "①【桃】自救合法→回传自己；②自身类锦囊（无中生有）self 非法→不回传，"
              "由引擎 must_include_self 覆盖；③装备 self 非法→不回传。"
              "回传任一非法目标会让引擎拒绝**整条 Answer**")
    rep.check("no_target = true;" in noc(dc) and
              "BasicName::TAO)) continue;" in noc(dc),
              "B/★无合法目标时【桃】直接跳过，其余自身类锦囊不回传目标",
              "无人受伤时打桃纯属浪费（不回传目标会让桃被消耗却无人回血）")

    # B14 ★【遗计】给"最缺牌者"（9.4，方向敏感）
    body_ct = cut(noc(dc), '} else if (ask.prompt == "yiji") {', "\n                        }")
    rep.check("3.0 - static_cast<double>(hand) * 0.6" in noc(dc),
              "B/★【遗计】目标=友方最缺牌者（手牌越少分越高）",
              "修复前取 `e.value * assist`，而 value 对友方 = hp比 + 手牌×0.25 "
              "→ 手牌越多分越高，等于稳定给**手牌最多**的队友，与 9.4 相反")
    rep.check("coop_ally_hero_" in noc(dc),
              "B/★给牌目标支持配合库定向（when=ally_has:<hero_id>）",
              "9.4「刘备+孙尚香」既定了给什么牌、也定了给谁；修复前只影响选牌不影响选人")

    # B15 ★12 个权重不得"配了不生效"（9.3 评分函数核心要素）
    dcn2 = noc(rd(root, "src/ai/core/decider.cpp"))
    rep.check("WeightKey::kHandDiff" in dcn2 and "w.v[iHand]" in dcn2,
              "B/★hand_diff（手牌差）权重已参与评分",
              "修复前 ai_weights.json 配了 0.6 但全代码零读取 —— 9.3 明列的五项核心要素之一缺失")
    rep.check("w.v[iTmp] * 0.3" in dcn2,
              "B/★tempo（节奏）权重已参与评分（残局降低保留惩罚）",
              "修复前只被 tune_weights_ 乘算、从未被评分读取，等于配了不生效")

    # B16 ★残局「反贼斩首」（9.5）
    rep.check('sit_.self_role == kRdRebel && t == sit_.lord_seat' in dcn2,
              "B/★残局策略：反贼对主公加权（斩首）",
              "9.5「反贼斩首（直扑主公）」修复前未落地，反贼对主公与其他敌人一视同仁")

    # B17 ★red_or_tao 必须真实生效（三轮精审：原只在死代码分支里被解释）
    dcn3 = noc(rd(root, "src/ai/core/decider.cpp"))
    rep.check("coop_prefer_bonus_(pf, *sp)" in dcn3 and
              dcn3.count("coop_prefer_bonus_") >= 3,
              "B/★give_priority:red_or_tao 在真实给牌分支生效（9.4 第三条）",
              "修复前 red_or_tao 只写在 RESPOND_GIVE 分支，而该 AskType 引擎从未 push（死代码）；"
              "真正的仁德/遗计走 CHOOSE_CARD_AND_TARGET，其 prefers 循环只写了 equip/trick → "
              "9.4「刘备+华佗→优先红牌/桃」完全未生效。现抽为共享实现，两分支一致")

    # B18 ★【制衡】弃牌方向（三轮精审发现，方向敏感）
    rep.check("is_discard_prompt(ask.prompt)" in dcn3 and
              "prompt == \"zhiheng\"" in dcn3,
              "B/★【制衡】弃牌取**价值最低**的牌（与拿牌方向相反）",
              "制衡=弃牌换牌；修复前走 else 的 card_value 并取最高分 → "
              "把手里最值钱的牌弃掉，与官方收益模型相反")

    # B19 ★在线 trustee 选将与离线同口径（三轮精审）
    ses = noc(rd(root, "src/game/session.cpp"))
    sim = noc(rd(root, "src/ai/core/sim_game.cpp"))
    rep.check("is_ai_seat" in ses and "pick = cit->second.front();" in ses,
              "B/★在线：AI 座位用 pick_hero、真人托管座位取候选首位",
              "修复前在线对 trustee 也调 pick_hero，与离线 sim_game 的 trustee 分支不一致，"
              "导致离线压测结论对线上失效，且与 9.6 保守档语义相悖")
    rep.check("use_trustee" in sim and "it->second.front()" in sim,
              "B/★离线：trustee 档选将取候选首位（与在线同口径）")

    # B20 ★AI 侧 Query 必须带引擎指针（千局压测 rejected 根因）
    rep.check("sgs::Query q(*view_, eng_);" in dcn3,
              "B/★AI 的 Query 透传了 Engine 指针（LegalityHook 不得被放行）",
              "修复前 `Query q(view)`（eng=nullptr），而 Query 注释写明『无引擎时 "
              "LegalityHook 内需要引擎的判定会放行』——【同疾】钩子首行即 "
              "`if (ctx.eng == nullptr) return false;` → AI 认为合法、引擎判非法 "
              "→ 整条 Answer 被拒（千局 rejected 3.4%~7.4%）")
    rep.check("const sgs::Engine* eng" in noc(rd(root, "src/ai/core/decide_with_budget.h")) and
              "engine_.get()" in ses,
              "B/★decide_with_budget / AiSession / 在线调用点均已透传 Engine",
              "只改 decider 不改调用链等于没改（eng 恒为 nullptr）")
    rep.check("sgs::Query q(st, eng);" in noc(rd(root, "src/game/trustee.cpp")),
              "B/★保守档 trustee_answer 同样透传 Engine",
              "降级/托管路径走 trustee_answer，漏改则降级答案仍会被拒")

    # B21 ★兜底答案必须满足 min_choose（千局压测：降级反而制造 rejected）
    dwb = noc(rd(root, "src/ai/core/decide_with_budget.cpp"))
    rep.check("minimal_valid_answer" in dcn3 and dwb.count("minimal_valid_answer") >= 5,
              "B/★超时/降级兜底返回**最小合法 Answer**（非空的空 Answer）",
              "修复前 5 处兜底一律 `AnswerPayload{}`，而 min_choose>0 的 Ask "
              "（耀武二选一/仁德给牌/制衡弃牌/DISCARD）会把空 Answer 判非法并拒绝 "
              "→ 降级路径反而制造 rejected")
    rep.check("minimal_valid_answer(pa->ctx)" in noc(rd(root, "src/ai/core/sim_game.cpp")),
              "B/★离线压测的被拒兜底同样用最小合法 Answer")

    # B22 ★孤儿 Ask 防护（耀武 CHOOSE_OPTIONS 被拒的根因）
    eng_src = noc(rd(root, "sgs_core/src/engine.cpp"))
    rep.check("if (pending_trigger_.active) break;" in eng_src,
              "B/★fire_timing 不得覆盖已挂起的 pending_trigger_（防孤儿 Ask）",
              "覆盖后先前的 Ask 应答时找不到匹配分支 → 落到末尾 pop_ask+return false "
              "→ 整条 Answer 被拒。【耀武】CHOOSE_OPTIONS 被拒即由此而来")

    # B23 ★【耀武】类二次询问：挂起即登记 resolved（千局第三轮根因）
    eng2 = noc(rd(root, "sgs_core/src/engine.cpp"))
    blk = cut(eng2, "if (sd.second_ask(ctx, ac)) {", "\n            return true;")
    rep.check(bool(blk) and "resolved_triggers_.push_back(rk)" in blk,
              "B/★二次询问挂起时同步登记 resolved（杜绝同一时机重复压 Ask）",
              "修复前只有「应答后」才登记，LOCKED 分支 return false 不登记 → "
              "同一 DamageEnd 反复重入 → 多个同名 Ask 叠栈 → 前者应答后后者成孤儿")
    # ★注意：eng2 已去注释，故只能断言**代码字面量**，不能断言注释文字
    rep.check("top.ctx.ask_type == AskType::CHOOSE_CARD ||" in eng2 and
              "!pending_trigger_.active || !pending_trigger_.awaiting_second" in eng2 and
              "pop_ask();" in eng2,
              "B/★孤儿二次询问有兜底（不得落到末尾 return false）",
              "落到末尾 return false → 调用方用同一答案无限重试 → 对局冻结 "
              "（deadloop=200000 steps，日志无 ERROR，黑盒只表现为「整局打不完」）")

    # B24 ★最小合法 Answer 必须按 AskType 分别填充（C4 rejected 根因）
    mv = cut(dcn3, "sgs::AnswerPayload AiDecider::minimal_valid_answer(", "\n}\n")
    rep.check(bool(mv) and "is_cat" in mv and
              "ask.ask_type == sgs::AskType::CHOOSE_CARD_AND_TARGET" in mv,
              "B/★CHOOSE_CARD_AND_TARGET 的最小答案同时给牌与目标",
              "修复前『填了牌就不再填目标』→ 仁德/遗计的最小答案无目标 → "
              "引擎按 target_min 校验失败 → 降级用例 rejected=3")

    # B25 ★选将失败必须跳出主循环（deadloop 无 ERROR 的根因）
    sim2 = noc(rd(root, "src/ai/core/sim_game.cpp"))
    rep.check("hp_failed" in sim2 and "if (hp_failed) break;" in sim2,
              "B/★选将失败/候选为空时跳出主循环",
              "修复前只记 error 却 continue → 该座位永留 hero_pick_pending_ → "
              "step() 每拍返回 HERO_PICK（不进 pending_stack_，top_ask 恒空）→ "
              "空转到 max_steps → 表现为『deadloop without pending ask』且无 ERROR")
    rep.check("hero_pending=" in sim2 and "alive=" in sim2,
              "B/★deadloop 诊断输出引擎状态（阶段/回合/选将待答/存活数）",
              "只报『无 pending ask』无法定位，需 dump 关键状态")

    # B26 ★回合上限（liveness 保证，8.8 新增条款；deadloop 根因）
    engh = noc(rd(root, "sgs_core/include/sgs/engine.h"))
    rep.check("max_rounds = 100;" in engh,
              "B/★GameConfig 有回合上限字段（默认 100，配置驱动）")
    rep.check("round_limit" in eng2 and "declare_draw_empty(\"round_limit\")" in eng2,
              "B/★超过回合上限判平局（保证对局必然终止）",
              "8.8 原只有『牌堆+弃牌堆耗尽→平局』，但**总牌数守恒**，该条件在残局"
              "僵持时永远触发不了 → round=6757 的僵局空转到 max_steps")
    rep.check("cfg.max_rounds = opt.max_rounds;" in sim2 and
              "config().room.max_rounds" in noc(rd(root, "src/plugin_main.cpp")),
              "B/★离线与在线都接入回合上限（同口径）")
    try:
        sj2 = json.loads(re.sub(r"//.*", "", rd(root, "config/sanguosha.json")))
        rep.check(sj2.get("room", {}).get("max_rounds") == 100,
                  "B/★config/sanguosha.json 的 room.max_rounds=100",
                  "实际：%s" % sj2.get("room"))
    except Exception:
        rep.check(False, "B/sanguosha.json 可解析")

    # B27 ★保守档（trustee_answer）的答案也要满足 min_choose
    #   ★上一轮只在 catch(DecisionTimeout) 里加了 minimal_valid_answer，但
    #     保守档**正常返回、不抛异常**，那条兜底根本不会执行 → C4 rejected=3 残留。
    rep.check("ensure_minimal_(ask, conservative_answer(ask, view, eng_))" in dcn3,
              "B/★保守档答案过一遍最小合法性补齐（two 处：trustee 分支 + best 无效兜底）",
              "trustee_answer 按 AskType 手写，存在『返回不满足 min_choose/target_min "
              "的答案』的形态（如 option_cards 为空的 CHOOSE_CARD、未回传目标的 "
              "CHOOSE_CARD_AND_TARGET）→ 被引擎整条拒绝 → 对局卡住")

    # B28 ★响应窗口的兜底牌必须匹配"该窗口要求的牌种"
    tr = noc(rd(root, "src/game/trustee.cpp"))
    rep.check("BasicName::SHAN))\n                    got.push_back" in tr or
              "is_tao || sk != nullptr" in tr,
              "B/★响应兜底只回传匹配牌种的牌（闪/杀/桃），否则按放弃处理",
              "修复前无条件 push option_cards.front()：首项不是该窗口要的牌种时，"
              "等于回传了一张引擎根本不收的牌；放弃响应在所有响应窗口都合法"
              "（min_choose=0），回错牌种才会走非法分支")

    # B29 ★C4 必须打印诊断（此前 quiet=True 把 ERROR 行全吞了）
    rep.check("budget=0, quiet=False" in rd(root, "tests/test_s6_ai.py"),
              "B/★降级用例以非 quiet 运行（否则看不到被拒的 Ask 诊断）",
              "sgs_sim 只在 !quiet 时打印 [sgs_sim] ERROR；修复前 C4 默认 quiet=True "
              "→ 只能看到光秃秃的 rejected=3，这是前几轮只能靠猜的直接原因")

    # B30 ★USE_CARD 的非法目标：过滤 + 降级（结构性根因）
    rep.check("std::vector<int> tgts;" in eng2 and
              "if (q.is_legal_target(seat, u, t)) tgts.push_back(t);" in eng2,
              "B/★USE_CARD 过滤非法目标而非整条拒绝",
              "结构性根因：AI/托管只能看 view_for(seat)（他人手牌替换为 CardId{0}），"
              "引擎用完整 state_ 校验——同一套 Query、**输入不同**，低频必然不一致。"
              "修复前 return false → 上层同答案反复重试 → 对局卡住")
    rep.check("run_card_settlement_as(seat, card, tgts, view_as, vt, vn);" in eng2 and
              "apply_card_effect(seat, card, tgts);" in eng2,
              "B/★结算走过滤后的目标（不是原样 ans.chosen_targets）",
              "只过滤不换用 = 白改")
    # ★注意：本条**不得**写成 `... or True` 之类的恒真式——那正是虚假 pass。
    rep.check("if (!q.can_use(seat, u)) return false;" in eng2 and
              "if (static_cast<int>(tgts.size()) > hi) return false;" in eng2,
              "B/★真正的非法（超次数/阶段、超目标上限）仍然拒绝",
              "过滤只针对『目标非法』这一项，不放宽防作弊校验")

    # ------------------------------------------------------------------
    # B31~B42：★第四轮精审（14 项）新增回归锁
    #   ★原则与前面各条一致：只锁**代码本体**（dcn3/eng2/tr 等均已去注释），
    #     且每条都必须是"改回错误写法就会 FAIL"的**方向敏感**断言，
    #     不得写成 `... or True` 之类的恒真式（那正是虚假 pass）。
    #   ★本轮 14 项里有 11 项是**黑盒测不到**的（不报错、不崩溃、端到端看不出
    #     差异，或只在低频分支触发），故全部以代码回归锁 + 第 8.34 节人工审查
    #     结论覆盖，符合 1.5 第 5 条口径。
    # ------------------------------------------------------------------
    sims = noc(rd(root, "src/ai/sim/sgs_sim.cpp"))
    doc9 = rd(root, "docs/三国杀卡牌游戏总体开发方案书.md")

    # B31 ★pve 档求桃必须能识别转化桃（【急救】红牌当桃）
    rep.check("sgs::view_as_defs()" in dcn3 and
              "const std::string sk = tao_skill_of(*sp);" in dcn3 and
              "tao_skill = sk;" in dcn3 and
              "viewas_skill_for_tao" in tr,
              "B/★pve 档求桃按 skill_db 自查转化技（与保守档同口径）",
              "修复前判据只认 `ask.option_viewas_skill[i]` 非空，而引擎求桃 Ask "
              "**只填 option_cards**（view_for 又把 skill 数组 resize 成等长空串）"
              "→ 该条件恒 false → pve 档无实体【桃】时**放弃救人**，而 trustee 档"
              "（自查 viewas_skill_for_tao）却能救 → 『档位越高越弱』的倒挂")

    # B32 ★响应窗口必须纳入转化技选项（【倾国】【龙胆】），应答侧也要认
    rep.check("collect_respond_basic_options(state_.data_, tgt, CardType::BASIC, want," in eng2 and
              "ac.option_viewas_skill = std::move(resp_skills);" in eng2 and
              eng2.count("respond_card_matches(state_.data_, seat, c, ans.chosen_skill,") >= 2,
              "B/★响应窗口（闪/决斗杀）纳入转化牌，且应答侧认转化技",
              "修复前 find_in_hand 只找**实体**牌，找不到就直接 apply_miss_impl "
              "判未响应、**连 Ask 都不发起** → 甄姬【倾国】/赵云【龙胆】在响应"
              "【杀】时完全失效（影响所有玩家，不只 AI）")
    rep.check("find_in_hand(*tp, CardType::BASIC, want)" not in eng2,
              "B/★响应窗口不得再用『只找实体牌』的旧判据（反向锁）",
              "该写法会让转化技重新失效；留着它等于本条修复随时可被改回去")

    # B33 ★保守档会用转化牌响应（与 B32 配套：引擎通了路、应答侧也要会用）
    rep.check("pick_respond_basic(ctx, static_cast<uint8_t>(sgs::BasicName::SHAN), got, need," in tr and
              "pick_respond_basic(ctx, static_cast<uint8_t>(sgs::BasicName::SHA), got, 1," in tr and
              tr.count("if (!rskill.empty()) a.chosen_skill = rskill;") == 2,
              "B/★保守档响应窗口支持转化牌并回传 chosen_skill",
              "引擎侧给了转化选项、应答侧只看实体牌名 → 选项与应答不同口径，"
              "等于『给了但用不了』（与 S5.5 P1-2 求桃窗口同型问题）")

    # B34 ★9.5「杀目标」第三项：技能联动
    rep.check("sc += target_skill_synergy(view, t);" in dcn3 and
              "if (retaliate_skills().count(sk.id) != 0) adj -= 0.6;" in dcn3 and
              "if (high_value_target_skills().count(sk.id) != 0) adj += 0.25;" in dcn3,
              "B/★杀目标含『技能联动』修正（反伤目标下调、高价值目标上调）",
              "9.5 明列三项『集火 > 距离近 > 技能联动』，前两项早已落地、第三项缺失。"
              "缺失时 AI 会无差别地【杀】夏侯惇【刚烈】/司马懿【反馈】这类"
              "挨打反伤的目标。★按**技能 id** 判定而非硬编码武将名（配置驱动）")

    # B35 ★9.3 ② / 9.5「内奸：残局转攻主公」
    rep.check("sit_.self_role == kRdSpy && t == sit_.lord_seat" in dcn3 and
              "sit_.alive_count <= 2) sc += 2.0;" in dcn3,
              "B/★内奸残局转攻主公（存活 ≤2 时对主公加权）",
              "内奸唯一胜利条件是『最后与主公单挑』；修复前只有通用权重"
              "（atk×0.7/def×1.35/ast×0.5），无任何残局行为项 → 控场控到输")

    # B36 ★9.5「主忠保核」不再只停留在权重层
    rep.check("sit_.dying_pressure && te->threat > 0.0) sc += 0.5;" in dcn3,
              "B/★主忠保核：己方濒死压力存在时对威胁源加权",
              "修复前只有 lord: def×1.2/ast×1.15 这类通用权重，无具体行为项"
              "（对比反贼斩首有具体 +0.6，形成不对称）")

    # B37 ★9.4 两条 *_target prefer 必须被真正解释（数据驱动）
    ctb = cut(dcn3, "std::optional<double> AiDecider::coop_target_bonus_(", "\n}\n")
    rep.check(bool(ctb) and
              'if (prefer == "yiji_target:least_cards_ally") {' in ctb and
              'if (prefer == "qingnang_target:most_hp_lost_ally") {' in ctb and
              "return std::nullopt;" in ctb and
              dcn3.count("coop_target_bonus_(pf, t)") >= 2,
              "B/★配合库 yiji_target / qingnang_target 真正被解释（未识别值回退）",
              "修复前这两条 prefer **只匹配、不解释**（恒返回 0），行为由硬编码给出"
              "→ 改配置不改行为，架空 9.4『数据驱动』立意、违反 2.5 第 4 条。"
              "★未识别值返回 nullopt 回退硬编码 = 配错不会让 AI 决策异常（9.4）")

    # B38 ★降级链路三处都必须传 Engine 指针
    rep.check(dwb.count("kProfileTrustee, eng") == 3 and
              "trustee_answer(ctx, view, engine_.get())" in ses,
              "B/★主调用 + 两处降级 + 在线未就绪兜底全部透传 Engine",
              "修复前只有主调用传了 eng，两处降级调用与 session.cpp 的"
              "『AI 未就绪』兜底漏传 → 保守档内部 Query 无引擎 → 需要引擎的 "
              "LegalityHook 被放行 → 兜底路径自己制造 rejected"
              "（与 B20 同一根因，只是修主路径时漏了降级路径；--budget-ms 0 必现）")

    # B39 ★--max-rounds 必须真正生效
    rep.check("so.max_rounds = opt.max_rounds;" in sims,
              "B/★sgs_sim 的 --max-rounds 写入 SimOptions",
              "修复前只解析命令行、从不赋值给 SimOptions → 恒用默认 100。"
              "usage() 宣称支持，实际静默失效（想用别的回合上限做残局压测拿不到）")

    # B40 ★转化【闪】兜底必须先核对牌种再回传
    rep.check("if (shan_card.raw == 0) return best;" in dcn3 and
              "got.push_back(ask.option_cards[idx0]);" not in dcn3,
              "B/★decider 的转化闪兜底先核对再回传（不再无条件塞首张牌）",
              "修复前无条件 `got.push_back(ask.option_cards[0])`：既不核对牌种、"
              "也不核对是否真是转化闪 → 回传一张响应窗口根本不收的牌 → rejected。"
              "★B32 补齐转化选项后这段代码立即从死代码变成新的 rejected 源")

    # B41 ★权重显式配置 0 必须可表达
    rep.check("if (!weights_.present[i]) weights_.w[i] = kWeightDefaults[i];" in dcn3 and
              "if (prof.weights_present[i]) w.v[i] = prof.weights[i];" in dcn3 and
              "w.present[i] = true;" in dl and
              "if (!weights.present[i])" in sims,
              "B/★权重按『键是否存在』判定缺省（0 值可表达）",
              "修复前用 `w[i] == 0.0` 判定未配置 → 配置里显式写 0（想禁用某项收益）"
              "被当成没配并取回缺省值，0 这个值**永远无法表达**。"
              "★与 B17 的『red_or_tao 原为 0 生效』属同一类根因")
    rep.check("weights_.w[i] == 0.0" not in dcn3,
              "B/★旧的『==0 即未配置』判据不得残留（反向锁）",
              "残留即代表某条回填路径还没改，0 值仍会被吞掉")

    # B42 ★方案书 9.3 骨架的 P0 反例与签名漂移已消除（文档也是交付物）
    bad_lines = [l for l in doc9.split("\n")
                 if l.strip().startswith("ans = trustee_decider_->decide(view, ctx, t0")]
    rep.check(doc9.count("std::chrono::steady_clock::now() + 5ms, kProfileTrustee, /*eng=*/eng)") >= 2 and
              not bad_lines and
              "prof, /*eng=*/eng)" in doc9,
              "B/★方案书 9.3 骨架不得保留 P0 反例（过期 deadline + 不在 try 块内）",
              "方案书自己把该缺陷标为『本章唯一可能直接搞挂服务端进程』，"
              "示例代码却仍保留错误形态 → 照抄者必然写出 crash。"
              "★只锁**非注释行**（修复说明里会引用旧写法原文，故不能用全文 not in）")
    rep.check("B-7）口径登记" in doc9,
              "B/★方案书已登记 pve 档弃牌口径（8.10 点数口径仅约束 trustee/超时）",
              "pve 档按 card_value 弃牌优于按点数（保留【桃】【无懈】远胜保留小点数"
              "废牌）；二者服务对象不同、不是分歧，登记以免后续审查再判为不一致")

    # B9 数据缺失不阻断启动（9.4）
    # ★本条原为**虚假 pass**：`"return false" in b_init` 是泛用字面量，
    #   init 里只要有任意一处 return false 就恒真——哪怕把"数据缺失"路径改成
    #   "直接 return false（整体不可用）"也照样 PASS，抓不住 9.4 的实质要求。
    #   改为**路径级**断言：① 加载失败分支只记 ERROR/WARN 不 return；
    #   ② `ready_ = true;` 必须在 try/catch 兜底**之后**无条件置位。
    rc = noc(rd(root, "src/ai/seat/ai_runtime.cpp"))
    b_init = cut(rc, "bool AiRuntime::init(", "\n}\n")
    rep.check(bool(b_init) and "log_error" in b_init and "log_warn" in b_init,
              "B/数据缺失时记 ERROR/WARN 日志（可观测）")
    rep.check(b_init.rfind("ready_ = true;") > b_init.rfind("catch (const std::exception&"),
              "B/★数据缺失不阻断启动：ready_=true 在 try/catch 兜底之后无条件置位",
              "若写在 catch 之前，加载失败会让 AI 整体不可用（违反 9.4）")
    rep.check(b_init.count("return false") <= 1,
              "B/★init 的 return false 至多 1 处（仅兜底构造失败）",
              "多处 return false = 存在『数据一出错就整体不可用』的路径")


# ---------------------------------------------------------------------------
# C 组：离线压测（sgs_sim）
# ---------------------------------------------------------------------------
def _dll_dir_for(sim_bin, cwd=None):
    """找 UCRT64 运行库（libstdc++-6.dll）所在目录，用于注入子进程 PATH。

    ★sgs_sim 是 UCRT64 产物，动态依赖 libstdc++-6/libgcc_s_seh-1/libwinpthread-1。
      裸 PowerShell 下这仨不在 DLL 搜索路径 → 进程直接 rc=-1073741515
      （STATUS_DLL_NOT_FOUND），stdout 恒空，把"没跑起来"伪装成"输出解析
      失败"（2026-11-16 实测：C 组 8 条全挂、细节全空）。
      s5 的 soak 是靠 cwd=运行目录（部署了这些 DLL）借「当前目录进搜索序」
      才起得来；这里显式扫 PATH/cwd 定位后注入，两种启动环境都稳。
    """
    candidates = []
    if cwd:
        candidates.append(os.path.abspath(cwd))
    candidates.append(os.path.dirname(os.path.abspath(sim_bin)))
    for d in os.environ.get("PATH", "").split(os.pathsep):
        if d:
            candidates.append(d)
    for d in candidates:
        if os.path.exists(os.path.join(d, "libstdc++-6.dll")):
            return d
    return None


def run_sim(sim_bin, root, seats, games, profile, seed=20261001, budget=25,
            extra=None, quiet=True, cwd=None):
    # ★quiet 的语义（易踩坑）：sgs_sim 只在 **!quiet** 时逐局打印 `fp=<state hash>`。
    #   C1 跑 1000 局必须 quiet（否则刷屏）；但 C2/C3 要靠 fp 做断言，
    #   若也 quiet 则 fps 恒为空列表 → `a["fps"] and b["fps"]` 恒假 → **稳定 FAIL**。
    #   修复前本函数固定传 --quiet，C2/C3 从未被真正执行过，故该 bug 一直未暴露。
    cmd = [sim_bin,
           "--cards", os.path.join(root, "config", "cards_standard.json"),
           "--heroes", os.path.join(root, "config", "heroes_standard.json"),
           "--weights", os.path.join(root, "config", "ai_weights.json"),
           "--coop", os.path.join(root, "config", "ai_cooperation.json"),
           "--games", str(games), "--seats", str(seats),
           "--profile", profile, "--seed", str(seed),
           "--budget-ms", str(budget)] + (["--quiet"] if quiet else [])
    if extra:
        cmd += extra
    t0 = time.time()
    env = os.environ.copy()
    dirs = [os.path.dirname(os.path.abspath(sim_bin))]
    dll_dir = _dll_dir_for(sim_bin, cwd)
    if dll_dir:
        dirs.append(dll_dir)
    env["PATH"] = os.pathsep.join(dirs + [env.get("PATH", "")])
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       env=env, cwd=cwd)
    out = p.stdout.decode("utf-8", "replace")
    m = re.search(r"\[sgs_sim\] RESULT (.*)", out)
    d = {}
    if m:
        for kv in m.group(1).split():
            if "=" in kv:
                k, v = kv.split("=", 1)
                d[k] = v
    fps = re.findall(r"fp=(\d+)", out)
    return {"rc": p.returncode, "kv": d, "fps": fps, "out": out, "sec": time.time() - t0}


def diag(out):
    """抽取 sgs_sim 的 ERROR 诊断行（被拒/死循环时记录的是具体 Ask）。

    ★千局压测只给 rejected/deadloop 计数是**无法定位**的；sgs_sim 现在会输出
      `(seat=N ASK_XXX prompt=xxx ...)`，直接照抄到报告里即可定位到具体牌/技能。
    """
    lines = [l for l in out.split("\n") if "[sgs_sim] ERROR" in l]
    if not lines:
        return ""
    return "\n      ★诊断：" + "\n      ".join(lines[:6])


def scenario_c(rep, root, sim_bin, games, perf=True, cwd=None):
    print("\n--- C 组：离线压测 sgs_sim ---")
    if not sim_bin or not os.path.exists(sim_bin):
        rep.skip("C 离线压测", "未传 --sim-bin 或文件不存在：未跑千局压测，"
                 "9.7 第 3/4/5 条不能判定通过", required=True)
        return
    if games < 1000:
        print("      ⚠ 本次 --games=%d < 1000：结果仅供参考，**不满足 9.7 验收口径**" % games)

    # C1 三种座位数 × N 局：全部正常终局、无死锁、无应答被拒
    for seats in (3, 5, 8):
        r = run_sim(sim_bin, root, seats, games, "pve", cwd=cwd)
        kv = r["kv"]
        if not kv:
            rep.check(False, "C/%d 人局 × %d 局：sgs_sim 输出可解析" % (seats, games),
                      r["out"][-500:])
            continue
        fin = int(kv.get("finished", 0))
        dl = int(kv.get("deadloop", 0))
        rj = int(kv.get("rejected", 0))
        rep.check(fin == games, "C/%d 人局 × %d 局全部正常终局" % (seats, games),
                  "finished=%d deadloop=%d rejected=%d%s"
                  % (fin, dl, rj, diag(r["out"])))
        rep.check(dl == 0, "C/%d 人局无死锁/死循环" % seats, "deadloop=%d" % dl)
        rep.check(rj == 0, "C/%d 人局无应答被拒" % seats, "rejected=%d" % rj)

        avg = float(kv.get("avg_us", 0))
        p95 = float(kv.get("p95_us", 0))
        mx = float(kv.get("max_us", 0))
        if not perf:
            rep.skip("C/%d 人局耗时三条（avg/P95/峰��）" % seats,
                     "--no-perf：已跳过耗时判定（实测 avg=%.1fus p95=%.0fus max=%.0fus）。"
                     "**耗时三条未验收**，必须用 Release 构建的 sgs_sim 补跑一次"
                     % (avg, p95, mx))
        else:
            rep.check(avg < AVG_LIMIT_US, "C/%d 人局平均决策耗时 < 10ms" % seats,
                      "avg=%.1fus（★仅对 Release 构建判定；Debug 会显著偏慢）" % avg)
            rep.check(p95 < P95_LIMIT_US, "C/%d 人局 P95 决策耗时 < 25ms" % seats,
                      "p95=%.0fus" % p95)
            rep.check(mx <= MAX_LIMIT_US, "C/%d 人局峰值决策耗时 ≤ 50ms" % seats,
                      "max=%.0fus（9.7 口径说明：含降级调用本身，故峰值可略超 25ms）" % mx)
        rep.check(int(kv.get("decisions", 0)) > 0, "C/%d 人局确实产生了 AI 决策" % seats,
                  "decisions=%s" % kv.get("decisions"))

    # C2 同 seed 两次跑 → 终局 fp 一致（9.6 test 档确定性）
    a = run_sim(sim_bin, root, 5, 1, "test", seed=424242, quiet=False, cwd=cwd)
    b = run_sim(sim_bin, root, 5, 1, "test", seed=424242, quiet=False, cwd=cwd)
    rep.check(a["fps"] and b["fps"] and a["fps"] == b["fps"],
              "C/★同 seed 两次离线对局终局状态一致（确定性）",
              "fp_a=%s fp_b=%s" % (a["fps"][:1], b["fps"][:1]))

    # C3 trustee 档与 pve 档都能打完整局（且行为不同）
    tp = run_sim(sim_bin, root, 5, 30, "trustee", seed=777, quiet=False, cwd=cwd)
    pp = run_sim(sim_bin, root, 5, 30, "pve", seed=777, quiet=False, cwd=cwd)
    rep.check(int(tp["kv"].get("finished", 0)) == 30,
              "C/trustee 档 30 局全部终局", tp["kv"].get("finished"))
    rep.check(pp["fps"] and tp["fps"] and pp["fps"] != tp["fps"],
              "C/★同 seed 下 pve 档与 trustee 档对局走向不同（两档确有差异）",
              "若完全一致说明档位没生效（trustee 应不发主动技）")

    # C4 ★25ms 硬预算的**降级路径**必须有用例覆盖（9.7 第 4 条）
    #   ★修复前 C 组只断言"耗时不超标"，从未让降级真的发生——
    #     降级分支（抛 DecisionTimeout → 5ms 宽限切 trustee → 仍超时则空 Answer）
    #     在千局压测里**一次都不会执行**，等于 9.7 第 4 条完全没验收。
    #   做法：把预算压到 1ms，强制每次决策都超时，断言仍能全部终局且无应答被拒。
    dg_games = 50
    # ★预算必须给 **0** 才能触发降级：实测 AI 决策是微秒级（avg≈4~7us），
    #   1ms 都绰绰有余。且旧实现 `(budget_ms > 0) ? budget_ms : 25` 会把 0 回退成
    #   25ms，导致降级分支**永远测不到**——已一并修复（现 0 = 必降级）。
    # ★必须 quiet=False：sgs_sim 只在 !quiet 时打印 `[sgs_sim] ERROR ...`。
    #   修复前本用例默认 quiet=True → 被拒的 Ask 诊断**一行都打印不出来**，
    #   只能看到一个光秃秃的 `rejected=3`，无从下手（这是前几轮反复猜的根因）。
    r = run_sim(sim_bin, root, 5, dg_games, "pve", seed=999, budget=0,
                quiet=False, cwd=cwd)
    kvd = r["kv"]
    if not kvd:
        rep.check(False, "C/1ms 预算降级用例：sgs_sim 输出可解析", r["out"][-500:])
    else:
        to = int(kvd.get("timeouts", 0))
        dgr = int(kvd.get("degraded", 0))
        rep.check(to > 0 or dgr > 0,
                  "C/★1ms 预算下确实触发了降级路径（9.7 第 4 条）",
                  "timeouts=%d degraded=%d —— 两者皆 0 说明预算没生效，"
                  "降级分支未被覆盖" % (to, dgr))
        rep.check(int(kvd.get("finished", 0)) == dg_games,
                  "C/★降级后仍全部正常终局（返回合法 Answer）",
                  "finished=%s/%d%s" % (kvd.get("finished"), dg_games, diag(r["out"])))
        rep.check(int(kvd.get("rejected", 0)) == 0,
                  "C/★降级后无应答被拒（空 Answer 亦应被引擎接受）",
                  "rejected=%s%s" % (kvd.get("rejected"), diag(r["out"])))

    # C5 能力触达清单（9.8 S6a：替代 gcov 覆盖率指标）
    try:
        import tempfile
        tf = tempfile.NamedTemporaryFile(suffix=".txt", delete=False)
        tf.close()
        r2 = run_sim(sim_bin, root, 8, 30, "pve", seed=31337,
                     extra=["--touch-out", tf.name], cwd=cwd)
        touch = io.open(tf.name, encoding="utf-8").read().strip()
        os.unlink(tf.name)
        lines = [l for l in touch.split("\n") if l.strip()]
        rep.check(len(lines) > 0, "C/能力触达清单非空（8 人局 × 30 局）",
                  "触达条目 %d 条；示例：%s" % (len(lines), lines[:3]))
    except Exception as e:
        rep.check(False, "C/能力触达清单可产出", str(e))


# ---------------------------------------------------------------------------
# D 组：在线人机房验证
# ---------------------------------------------------------------------------
def parse_game_start(pl):
    """解析 0x1104 GameStartPush：field 9 = public_info（seat/player_id/nickname/is_ai）"""
    f = parse_fields(pl)
    seats = []
    for blk in field_list(f, 9):
        sf = parse_fields(blk)
        seats.append({
            "seat": to_s32(field_val(sf, 1) or 0),
            "player_id": to_s32(field_val(sf, 2) or 0),
            "nickname": (field_val(sf, 3) or b"").decode("utf-8", "replace"),
            "is_ai": bool(field_val(sf, 4) or 0),
        })
    return {"seat_count": to_s32(field_val(f, 6) or 0), "seats": seats}


def pve_create(c, seat_count=5):
    p = T.pb_uint_field(1, 100) + T.pb_int_field(2, seat_count) + T.pb_int_field(3, 0)
    rsp = c.req(MSG_PVE_CREATE, p, MSG_PVE_CREATE, timeout=10)
    if rsp is None:
        return None
    f = parse_fields(rsp)
    return {"code": to_s32(field_val(f, 2) or 0),
            "session_id": to_u64(field_val(f, 3) or 0)}


def scenario_d(rep, host, port, seat_count, srv=None, progress_sec=25):
    print("\n--- D 组：在线人机房验证（%d 人局）---" % seat_count)
    # ★启动自检：本函数引用的消息号必须都已定义。
    #   修复前 MSG_EVENT_PUSH 未定义 → 跑到 D2 才 NameError 崩溃，
    #   此前已 PASS 的断言结果全部丢失。宁可早失败，不要晚崩溃。
    for _n in ("MSG_PVE_CREATE", "MSG_GAME_START_PUSH", "MSG_EVENT_PUSH"):
        if _n not in globals():
            rep.check(False, "D/测试脚本自检：消息号 %s 已定义" % _n,
                      "未定义 → 后续断言会 NameError 崩溃")
            return
    email = uniq("s6ai")          # ★uniq() 已是完整邮箱，不得再拼 @domain
    c = Conn(host, port)
    pid, err = s6_register_login(c, email)
    if pid is None:
        rep.check(False, "D/注册登录", err or "失败")
        return
    r = pve_create(c, seat_count)
    if r is None or r["code"] != 0:
        rep.check(False, "D/PVE 创建会话", "rsp=%s" % r)
        c.close()
        return
    gs = c.wait_push(MSG_GAME_START_PUSH, timeout=40)
    if gs is None:
        rep.check(False, "D/收到 GameStartPush（0x1104）", "超时未收到")
        c.close()
        return
    g = parse_game_start(gs)
    seats = sorted(g["seats"], key=lambda s: s["seat"])
    rep.check(len(seats) == seat_count,
              "D/座位表人数 = %d" % seat_count, "实际 %d" % len(seats))

    # D1 9.2 命名规则：seat 0 = 真人，seat 1..N-1 = Alpha、Beta、…
    rep.check(seats and seats[0]["seat"] == 0 and not seats[0]["is_ai"]
              and seats[0]["player_id"] == pid,
              "D/★seat 0 是真人本人（is_ai=false，player_id=本人）",
              "seat0=%s" % (seats[0] if seats else None))
    expect = GREEK[:seat_count - 1]
    got_ai = [s for s in seats if s["is_ai"]]
    rep.check(len(got_ai) == seat_count - 1, "D/★AI 座位数 = N-1",
              "实际 %d" % len(got_ai))
    rep.check(all(s["player_id"] == 0 for s in got_ai),
              "D/★AI 座位 player_id 全为 0", str([s["player_id"] for s in got_ai]))
    names = [s["nickname"] for s in got_ai]
    rep.check(names == expect, "D/★AI 命名按座位序 = %s" % expect, "实际：%s" % names)

    # D2 ★AI 必须真的在推进对局（AI 决策管线在线跑通，不冻结）
    #   ★修复前 D 组只看"收到了 GameStartPush"，之后立刻 close ——
    #     AI 决策根本没被执行过一次就判定通过，属**覆盖空洞**：
    #     "AI 决策死循环 / 应答被拒导致对局冻结"这类缺陷完全测不出来。
    #   做法：真人侧**故意不应答**（模拟挂机 → 超时转托管），让 AI 自行推进，
    #         断言仍能持续收到 EventPush（事件序列推进）。
    ev = 0
    t_end = time.time() + progress_sec
    while time.time() < t_end and ev < 30:
        if c.wait_push(MSG_EVENT_PUSH, timeout=3) is None:
            continue
        ev += 1
    rep.check(ev > 0, "D/★AI 持续推进对局：收到 EventPush（%d 条 / %ds）" % (ev, progress_sec),
              "0 条说明 AI 决策管线冻结（应答被拒或死循环），服务端不报错、黑盒只能这样抓")

    # D3 ★进程存活（9.7 第 7 条 C ABI 红线的在线兜底）
    #     异常逃出 room strand 会直接 terminate 进程；此处断言它没发生。
    if srv is not None and srv.proc is not None:
        rep.check(srv.proc.poll() is None,
                  "D/★服务端进程在对局期间未退出（无异常逃逸 C ABI）",
                  "进程已退出（returncode=%s）——9.7 第 7 条回归失败" % srv.proc.poll())
    c.close()
    return ev


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--server-bin", default=None)
    ap.add_argument("--cwd", default=None)
    ap.add_argument("--sim-bin", default=None)
    ap.add_argument("--games", type=int, default=1000,
                    help="每种座位数的离线压测局数（9.7 验收口径 = 1000）")
    ap.add_argument("--seats", type=int, default=5, help="在线 PVE 局座位数（3~8）")
    ap.add_argument("--no-perf", action="store_true",
                    help="跳过耗时三条断言（仅在 Debug 构建下使用，此时耗时未验收）")
    args = ap.parse_args()

    root = os.path.abspath(os.path.join(HERE, os.pardir))
    rep = Report()
    scenario_a(rep, root)
    scenario_b(rep, root)
    scenario_c(rep, root, args.sim_bin, args.games, perf=not args.no_perf,
               cwd=args.cwd)

    if not args.server_bin or not args.cwd:
        rep.skip("D 在线人机房验证", "未传 --server-bin / --cwd：仅完成源码对账与离线压测，"
                 "**未做运行时验证**，不能据此判定本阶段通过", required=True)
        return 0 if rep.summary() else 1

    srv = Server(args.server_bin, args.cwd)
    if not srv.start():
        rep.check(False, "服务器启动", "启动失败")
        return 0 if rep.summary() else 1
    try:
        rep.check(srv.has_text("[ai] runtime ready"),
                  "D/★启动日志含 [ai] runtime ready（权重与配合库已加载）",
                  "缺失说明 ai_weights.json / ai_cooperation.json 未加载成功")
        # 9.7 第 1 条明文要求 3 人局与 5 人局两个边界，故两种都跑
        for sc in (3, args.seats if args.seats != 3 else 5):
            scenario_d(rep, args.host, args.port, sc, srv=srv)
        time.sleep(2)
        rep.check(not srv.has_error(), "D/★全程无 ERROR 日志",
                  ("ERROR：%s" % srv.error_lines()) if srv.has_error() else "无 ERROR")
    finally:
        srv.stop()
    return 0 if rep.summary() else 1


if __name__ == "__main__":
    sys.exit(main())
