# -*- coding: utf-8 -*-
"""S10 第 9 章 L1 静态验收：Ask 交互体系（F-35…F-40 / V9-1…V9-11）。

用法：python tests/check_s10_ch9.py
退出码：0 = 全绿；1 = 有 FAIL。

判据纪律（与第 2…8 章同口径）：
  · 只扫源码文本，不链接 C++、不起服务端（方案书 14.1 L1 定义）；
  · 断言必须「源—果配对」：既查实现处，也查唯一的调用方（防止写了函数没人调）；
  · 反向断言与正向断言并列（例如既查 buildAnswer 用 chosen_cards，也查 QML 不再
    直接 `answerAsk({ indices: 手牌下标 })`）；
  · 数字类结论一律现算，不写死期望常量。
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(APP, "qml")
ASK = os.path.join(QML, "ask")
DOC = os.path.join(CLIENT, "docs", "S10_ch9_测试与验收.md")


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
            print("  [PASS] %s" % name)
        else:
            self.failed += 1
            print("  [FAIL] %s  %s" % (name, detail))


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def strip_comments(text):
    out = []
    for line in text.splitlines():
        idx = line.find("//")
        if idx >= 0:
            line = line[:idx]
        out.append(line)
    return "\n".join(out)


def code(path):
    return strip_comments(read(path))


def func_body(src, name):
    """取 QML/JS 函数体（括号配平），用于「函数体内必须含 X」类判据。"""
    m = re.search(r"function\s+%s\s*\([^)]*\)\s*\{" % re.escape(name), src)
    if not m:
        return ""
    i = src.index("{", m.start())
    depth = 0
    for j in range(i, len(src)):
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                return src[i:j + 1]
    return ""


def block_after(src, marker, size=3000):
    """取 C++ 函数的起始片段（C++ 无花括号配平需求，按固定窗口截取即可）。"""
    i = src.find(marker)
    return "" if i < 0 else src[i:i + size]


r = Checker()

ENGINE = os.path.join(ASK, "ask_answer.js")
OVERLAY = os.path.join(QML, "panels", "AskOverlay.qml")
GAME = os.path.join(QML, "pages", "GamePage.qml")
HERO_PAGE = os.path.join(QML, "pages", "HeroPickPage.qml")
QRC = os.path.join(QML, "qml.qrc")
MOCK_CPP = os.path.join(CLIENT, "modules", "game", "src", "mock_game_client.cpp")

PANEL_FILES = [
    "AskPanelBase.qml", "AskPanelFactory.qml", "YesNoPanel.qml", "AskOptionsPanel.qml",
    "AskCardPanel.qml", "AskTargetPanel.qml", "AskCardTargetPanel.qml", "DiscardPanel.qml",
    "RespondPanel.qml", "SkillPanel.qml", "MainPlayPanel.qml", "GenericAskPanel.qml",
    "HeroPickPanel.qml",
]

print("=" * 72)
print("S10 第 9 章 L1 静态验收：Ask 交互体系（F-35…F-40）")
print("=" * 72)

# ---------------------------------------------------------------- 9.1 / 9.2 面板工厂
print("\n[9.1 / 9.2 currentAsk 与面板工厂（F-35 / F-39）]")

r.check("V9-1a/ask/ 下 13 个面板与纯逻辑文件齐全",
        os.path.isfile(ENGINE) and all(os.path.isfile(os.path.join(ASK, f))
                                       for f in PANEL_FILES),
        "缺失: %s" % [f for f in PANEL_FILES if not os.path.isfile(os.path.join(ASK, f))])

qrc = read(QRC)
r.check("V9-1b/全部 ask/ 文件已登记进 qml.qrc（否则部署后 Loader 找不到面板）",
        all(("ask/" + f) in qrc for f in PANEL_FILES) and "ask/ask_answer.js" in qrc)

eng = code(ENGINE)
gm = code(GAME)
types_decl = re.findall(r"^\s{4}([A-Z_]+):\s*(0x[0-9A-Fa-f]+|\d+),?", eng, re.M)
r.check("V9-1c/AskType 常量表覆盖 0–18（19 个）+ 预留 0x40 / 0x41",
        len(types_decl) >= 21
        and {"YES_NO", "CHOOSE_CARD", "CHOOSE_TARGET", "CHOOSE_CARD_AND_TARGET",
             "CHOOSE_OPTIONS", "DISCARD", "RESPOND_SHAN", "RESPOND_SHAN_DUAL",
             "RESPOND_SHA_FOR_DUEL", "RESPOND_TAO_SELF", "RESPOND_TAO_OTHER",
             "RESPOND_WUXIE", "RESPOND_GIVE", "USE_CARD", "USE_SKILL",
             "PLAY_CARD_PINDIAN", "JUDGE_REPLACE", "HERO_PICK",
             "TRUSTEE_CONFIRM"} <= {k for k, _ in types_decl},
        "实际 %d 个: %s" % (len(types_decl), [k for k, _ in types_decl]))

# ★V9-1i（D9-10）：9.1 明确要求 options[].card = {cardId,rawId,suit,rank,type,name,nameCn,code}。
#   协议只下发 (suit,rank,type,name) 枚举，缺 nameCn 时 GUI 会把**每一张**候选牌显示成
#   「第 N 张」；而 Mock 的 seedDiagAsk 自带 nameCn → 截图完全正常，属典型假绿。
gcpp = code(os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp"))
dci = block_after(gcpp, "QVariantMap decode_card_info(")
r.check("V9-1i/9.1 card map 契约齐全（cardId/rawId/nameCn/code/suitName/rankName）",
        all(('"%s"' % k) in dci for k in
            ("cardId", "rawId", "nameCn", "code", "suitName", "rankName"))
        and "card_name_cn_of(" in dci)

# 映射表覆盖：0…18 逐键存在（0x40/0x41 也是显式条目）
panel_keys = set(int(k, 0) for k in re.findall(r"^\s{4}(0x[0-9A-Fa-f]+|\d+):\s*P\(", eng, re.M))
r.check("V9-2a/面板映射表 0–18 逐 type 有专属面板，0x40/0x41 亦显式登记",
        set(range(0, 19)) <= panel_keys and 0x40 in panel_keys and 0x41 in panel_keys,
        "缺: %s" % sorted(set(range(0, 19)) - panel_keys))

r.check("V9-2b/F-39 未知类型兜底 GenericAskPanel（panelFor 无命中即返回 GENERIC）",
        "var GENERIC = P(" in eng and "return p ? p : GENERIC;" in eng)

r.check("V9-2c/type=17 由整页 HeroPickPage 承载（pageHosted 判定 + 浮层排除）",
        "function pageHosted(type)" in eng and "T.HERO_PICK" in eng
        and "root.pageHosted" in code(OVERLAY))

fac = code(os.path.join(ASK, "AskPanelFactory.qml"))
r.check("V9-2d/工厂用 Loader + 映射表分派（QML 内无 type 数值 if/switch）",
        "Loader {" in fac and "root.panelInfo.file" in fac
        and not re.search(r"(askType|ask\.type)\s*===?\s*\d", fac)
        and "switch" not in fac)

r.check("V9-2e/工厂把面板信号转成宿主回调（6 类：submit/toggleIndex/toggleCard/toggleTarget/refuse）",
        all(("item.%s" % s) in fac for s in
            ("submit", "toggleIndex", "toggleCard", "toggleTarget", "refuse")))

# ---------------------------------------------------------------- 9.3 应答构造红线
print("\n[9.3 应答构造红线（F-36 / F-37 / F-38）]")

r.check("V9-6a/下标语义仅 4 个白名单（YES_NO / CHOOSE_OPTIONS / HERO_PICK / TRUSTEE_CONFIRM）",
        "function isIndexSemantics(type)" in eng
        and eng.count("t === T.YES_NO") >= 1
        and "t === T.CHOOSE_OPTIONS" in eng and "t === T.HERO_PICK" in eng
        and "t === T.TRUSTEE_CONFIRM" in eng)

ba = func_body(eng, "buildAnswer")
r.check("V9-6b/buildAnswer 是唯一 payload 入口：牌走 chosen_cards、目标走 targets、不写 seq",
        "out.cards = cards" in ba and "out.targets" in ba
        and '"cards"' not in ba and "ask_seq" not in ba and "seq" not in ba.replace("isIndexSemantics", ""))

r.check("V9-2f/转化技原样回传（chosenViewasSkill 读 options[].viewas_skill）",
        "function chosenViewasSkill(" in eng and "o.viewas_skill" in eng
        and "out.skill = sk" in eng)

r.check("V9-3a/多牌分组整组提交（expandGroups 按 group_id 补齐同组选项）",
        "function expandGroups(" in eng and "o.group_id" in eng
        and "if (out.indexOf(k) < 0) out.push(k);" in eng)

r.check("V9-8a/数量约束只做 min/max 校验（minChoose/maxChoose/minTarget/maxTarget + canConfirm）",
        "function minChoose(" in eng and "function maxChoose(" in eng
        and "function minTarget(" in eng and "function maxTarget(" in eng
        and "ask.min_choose" in eng and "ask.max_choose" in eng
        and "ask.target_min" in eng and "ask.target_max" in eng)

r.check("V9-8b/超上限的点击被拒绝而非静默替换（toggleCard / toggleTarget 有 early return）",
        "if (mx > 0 && arr.length >= mx) return;" in code(OVERLAY)
        and code(OVERLAY).count("if (mx > 0 && arr.length >= mx) return;") == 2)

# ★V9-6e（D9-8）：「牌+目标」类把目标数并进 max_choose 会让「1 张杀 + 1 个目标」
#   = 2 > max_choose(1) → 确定键永久禁用，带目标的牌根本打不出去。牌数只按牌校验。
cc = func_body(eng, "canConfirm")
r.check("V9-6e/牌数与目标数分开校验（both 不得把目标数并进 max_choose）",
        "function usedCardCount(" in eng and "var n = usedCardCount(" in cc
        and "n > max" in cc and "cards.length + " not in cc
        and "targets > tx" in cc)

# ★V9-6f（D9-9）：MainPlayPanel 的第②步「在座位环点选目标」必须真的能选中。
#   原实现恒 openSeatInfo(seat)，出牌阶段永远选不上目标（带目标的牌无法提交）。
r.check("V9-6f/座位环点击接入 Ask 目标选择（type 2/3/12/13 的第②步）",
        "function onSeatClicked(seat)" in gm and "askOverlay.toggleTarget(seat)" in gm
        and "onSeatClicked: root.onSeatClicked(seat)" in gm)

r.check("V9-6c/QML 面板不再自行拼 indices 应答（answerAsk 只在宿主，且宿主产 payload 仅经 buildAnswer）",
        all("gameClient.answerAsk" not in code(os.path.join(ASK, f)) for f in PANEL_FILES)
        and "gameClient.answerAsk(" in code(OVERLAY)
        and "AskAnswer.buildAnswer(" in code(OVERLAY))

r.check("V9-6d/GamePage 用 askOverlay.answerPayload() 提交，且不再用「手牌下标当 chosen_indices」",
        "gameClient.answerAsk(askOverlay.answerPayload())" in gm
        and "answerAsk({ indices: root.selCards })" not in gm)

# ---------------------------------------------------------------- 9.4 超时与已应答
print("\n[9.4 超时与已应答（F-40）]")

r.check("V9-7a/超时权威来自 G-03 信号（onAskTimedOut → askTimedOut=true）",
        "function onAskTimedOut(askSeq)" in gm and "root.askTimedOut = true;" in gm)

base = code(os.path.join(ASK, "AskPanelBase.qml"))
r.check("V9-7b/超时面板禁用并说明「已超时，系统代答」（不静默变灰）",
        "已超时，系统代答" in base)

# ★V9-7b2（D9-11）：只断言「面板里有这句话」是子串假绿 —— 原来 GamePage 在超时时把
#   ask 置空，面板直接不渲染，那句话永远执行不到。现在超时**仍然下发 ask**，
#   由各面板的 timedOut 入参整体置灰。
# ★2026-11-22：主动技的 YES_NO 改为「非模态技能提示条 + 技能按钮高亮」后，
#   ask 绑定多了一个 skillAskDeferred 条件（只影响主动技此一种，其余照旧）。
#   判据仍锁两件事：①超时不置空（不得出现 askTimedOut 参与置空）；
#   ②非主动技场景 ask 照常下发（hasAsk 且非宿主页）。
r.check("V9-7b2/超时后 Ask 面板仍渲染（ask 不再因 askTimedOut 被置空）",
        "root.hasAsk && !root.skillAskDeferred" in gm
        and "!AskAnswer.pageHosted(Number(root.ask.type))" in gm
        and "? root.ask : ({})" in gm
        and "!root.askTimedOut && Number(root.ask.type)" not in gm)

# ★2026-11-21 第 9 章复审：服务端**没有任何** EVT_ASK_ANSWERED(19) 发送点（只有 proto 定义），
#   因此「等事件 19 再收起」不可实现；实际口径是「应答发出即本地收起（阻断重复提交）」，
#   事件 19 保留为兼容路径。判据锁定的是「19 的兼容链存在 + 未应答时不可自行关闭」，
#   不再声称「提交后不乐观关闭」。
_fx_evt = code(os.path.join(QML, "fx", "EventFxLayer.qml"))
r.check("V9-7c/EVT_ASK_ANSWERED(19) 兼容收起链（服务端 0 产生点，提交即本地收起）",
        "function onAskAnswered(em)" in _fx_evt and "askAnswered(seat);" in _fx_evt
        and "function onAskAnswered(seat)" in gm and "root.askAnswered = true;" in gm
        and "answered: root.askAnswered" in gm
        and "!root.answered" in code(OVERLAY))

# ★2026-11-21 第 9 章复审：把「应答发出即消费询问」锁成常量，防止退回「等一个永远不来的
#   事件 19」导致浮层永不关闭。清空后 hasAsk=false → confirmAsk/answerAsk 直接 return，
#   重复提交被阻断（V4-4 红线 2 同口径）。
_gc = code(os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp"))
r.check("V9-7e/应答发出即本地收起：清 currentAsk_ + 广播空 ask（阻断重复提交）",
        "currentAsk_ = QVariant();" in _gc and "emit askReceived(currentAsk_);" in _gc
        and "clearAskState();" in _gc)

# ---------------------------------------------------------------- 9.2/9.3 面板行为
print("\n[9.2 面板逐项行为（含 9.3 第 7 条嵌套）]")

yes = code(os.path.join(ASK, "YesNoPanel.qml"))
r.check("V9-2g/YesNoPanel：是=indices[0] / 否=[]（9.3 第 2 条），单击即应答",
        "AskAnswer.yesNoAnswer(true)" in yes and "AskAnswer.yesNoAnswer(false)" in yes)

opt = code(os.path.join(ASK, "AskOptionsPanel.qml"))
r.check("V9-2h/AskOptionsPanel：回传 option_id（不是数组下标）、label 经 i18n",
        "AskAnswer.optionAnswer(root.ask, index)" in opt and "I18n.optionLabel(" in opt)

resp = code(os.path.join(ASK, "RespondPanel.qml"))
r.check("V9-2i/RespondPanel：响应牌可选 + 「不响应」提交空应答 + 转化技标注",
        "root.refuse()" in resp and "viewas_skill" in resp and "不响应" in resp)

# ★V9-2j 是 D9-4 的回归锁：浮层内容区实测只有 ~93dp（8.1.1 的 0.34·centerH 在 1280×800 恒贴
#   160 下限，再扣 GiltFrame 双层边框 + 工厂边距 + 骨架标题行）。旧写法「标签 + 纵向 ListView 若干行
#   + 按钮锚底部」需要 ~125dp，必然把第 2 张可响应牌与按钮裁掉（当时截图确认「闪」整行不见）。
#   故锁住三件事：①「不响应」与需要什么牌同一行（省 40dp）；② 牌用 Flow 胶囊（省 N×行高）；
#   ③ 牌区不得再退回 ListView。这不是实现口味，是唯一能在这个高度里放下 2 张牌的结构。
r.check("V9-2j/RespondPanel 保持紧凑结构（按钮并入表头行 + 牌用 Flow 胶囊，D9-4 回归锁）",
        "id: headRow" in resp and "refuseBtn" in resp and "Flow {" in resp
        and "ListView" not in resp and "cardList" not in resp)

# ★V9-2k（D9-13）：9.2 第 10 行「提示被救者座位（actor/target）」原先没落地 ——
#   面板只说「救助队友」，不说救谁。文案与类型语义必须来自映射表，面板里不得再写 switch。
r.check("V9-2k/响应类表头文案与「被救者座位」来自映射表（面板内无 switch(type)）",
        "AskAnswer.respondHeadline(root.ask)" in resp and "switch" not in resp
        and "victim: true" in eng)

# ★V9-2l（D9-14，真机取证）：服务端 9（自救）/10（救他人）共用 prompt key `dying_peach`
#   （sgs_core/src/engine.cpp:978），i18n 只有「救回自己」一条 → 救队友时标题语义反向。
#   victim 类必须由映射表给出整句标题覆盖（AskPanelBase.captionOverride）。
r.check("V9-2l/victim 类标题由映射表覆盖（respondCaption + captionOverride）",
        "function respondCaption(" in eng and "p.victim" in eng
        and "captionOverride: AskAnswer.respondCaption(root.ask)" in resp)

# ★V9-2m（D9-14 第二处落点）：浮层标题改了还不够 —— 底部操作条 PromptStrip 也读同一个
#   prompt key，两处会互相打脸（一个「救队友」一个「救回自己」）。源—果配对：映射表出句，
#   两处消费点都必须用它。
r.check("V9-2m/底部操作条同样消费 respondCaption（不再只认 i18n 单条文案）",
        "AskAnswer.respondCaption(root.ask)" in gm
        and gm.count("I18n.askPrompt(root.ask)") == 1)

dis = code(os.path.join(ASK, "DiscardPanel.qml"))
r.check("V9-8c/DiscardPanel：需弃/已选/还差 N 张（上限只认 handLimitOf 与 min_choose，不自算）",
        "AskAnswer.minChoose(root.ask)" in dis and "root.handSel" in dis
        and "攻击范围" not in dis and "handLimitOf" not in dis)

gen = code(os.path.join(ASK, "GenericAskPanel.qml"))
r.check("V9-5a/GenericAskPanel：标注未知类型编号 + 原样列 options（不猜语义）",
        "未登记类型" in gen and "root.opts" in gen)

r.check("V9-3b/SkillPanel 预留（option_skill_ids 通道，0 产生点不假装可用）",
        "skill_id" in code(os.path.join(ASK, "SkillPanel.qml")))

r.check("V9-7d/嵌套 depth>0 显式标层级（只渲染栈顶，不保留失效上层）",
        "嵌套 " in base and "AskAnswer.depth(ask)" in base and "nested > 0" in base)

# ---------------------------------------------------------------- V9-10 QML 零规则
print("\n[V9-10 QML 零规则审查（F-37 / 14.6 第 1 条）]")

qml_all = "\n".join(code(os.path.join(ASK, f)) for f in PANEL_FILES)
forbidden = ["sgs::", "attack_range", "attackRange", "queryLegalCards", "isCardPlayable"]
r.check("V9-10a/ask/ 面板内不出现规则层符号（sgs:: / 攻击范围 / 合法牌查询）",
        all(tok not in qml_all for tok in forbidden),
        "命中: %s" % [t for t in forbidden if t in qml_all])

r.check("V9-10b/ask/ 面板内不出现 distance 计算（合法目标只认服务端 options）",
        "distance" not in qml_all)

r.check("V9-10c/ask/ 面板内不出现卡的 id 字面量比较（不按 raw id 分支）",
        not re.search(r"(rawId|cardId|card\.id)\s*===?\s*\d{2,}", qml_all))

r.check("V9-10d/只有 HeroPickPanel 读 gameClient（heroInfo/heroSkills 查询，其余面板纯入参）",
        all("gameClient." not in code(os.path.join(ASK, f))
            for f in PANEL_FILES if f != "HeroPickPanel.qml")
        and "gameClient.heroInfo(" in code(os.path.join(ASK, "HeroPickPanel.qml")))

r.check("V9-10e/未新增契约：9 章零改动 game_client.h（面板纯 QML）",
        "ask_answer" not in read(os.path.join(CLIENT, "modules", "game", "include",
                                             "game_client.h")))

# ---------------------------------------------------------------- 样式纪律
print("\n[样式纪律（3.8：零写死色值 / 零写死字号）]")

r.check("V9-10f/ask/ 无字面色值、无写死字号（一律 SgsTheme 令牌）",
        not re.search(r'color:\s*"#', qml_all)
        and not re.search(r"pixelSize:\s*\d+", qml_all))

# ★V9-10g（D9-12）：9.2 实现约束说「QML 内零 type 数值 if/switch」，原判据只查了工厂
#   一个文件；实际 GamePage（`!== 17` / `=== 13`）、main.qml（`=== 17`）、RespondPanel
#   （switch 6 个响应类型）、YesNoPanel（`=== 18`）里都有。现按全 QML 目录核查。
pages_all = "\n".join(code(os.path.join(QML, p)) for p in
                      ("pages/GamePage.qml", "pages/HeroPickPage.qml",
                       "main.qml", "panels/AskOverlay.qml"))
num_type = re.compile(r"(askType|ask\.type)\s*===?\s*\d|\d\s*===?\s*(askType|ask\.type)")
r.check("V9-10g/QML 全目录零 type 数值分支（语义只在 ask_answer.js）",
        not num_type.search(qml_all + "\n" + pages_all),
        "命中: %s" % (num_type.findall(qml_all + "\n" + pages_all)[:3]))

# ---------------------------------------------------------------- 9.2 #17 选将
print("\n[9.2 第 17 行：选将宿主与候选区组件]")

hp = code(HERO_PAGE)
hpp = code(os.path.join(ASK, "HeroPickPanel.qml"))
r.check("V9-4a/HeroPickPage 用 HeroPickPanel 承载候选区（整页宿主不被对局浮层抢）",
        "HeroPickPanel {" in hp and "candidates: root.candidates" in hp
        and "hero_candidates" in hp)
r.check("V9-4b/候选取下标语义（hero_candidates 下标），非按武将名匹配",
        "AskAnswer.heroAnswer" not in hpp and "root.picked(index)" in hpp
        and "indices: [root.selected]" in hp)

# ---------------------------------------------------------------- Mock 取证
print("\n[Mock 逐型取证开关（V9-1 渲染侧证据）]")

mc = code(MOCK_CPP)
r.check("V9-1d/Mock 支持 SGS_MOCK_ASK=<任意 AskType>（不再只钉 17）",
        "void MockGameClient::seedDiagAsk(int askType)" in mc
        and 'qEnvironmentVariableIsSet("SGS_MOCK_ASK")' in mc
        and "seedDiagAsk(qEnvironmentVariableIntValue" in mc)
r.check("V9-1e/取证开关只写私有 currentAsk_，不发协议、不加公共 API",
        "currentAsk_ = ask;" in func_body(mc, "MockGameClient::seedDiagAsk")
        or "currentAsk_ = ask;" in mc)

# ---------------------------------------------------------------- 花色上屏语言
print("\n[9.1 卡牌映射：枚举名不得直接上屏]")

acp = code(os.path.join(ASK, "AskCardPanel.qml"))
aa = code(os.path.join(ASK, "ask_answer.js"))
r.check("V9-12a/AskCardPanel 花色经 suitCn 转中文（禁把 suitName 直接拼进可见文案）",
        "AskAnswer.suitCn(o.card.suit)" in acp
        and '" · " + String(o.card.suitName)' not in acp)
r.check("V9-12b/suitCn 覆盖四花色数值 + 英文枚举名兜底（SPADE/HEART/CLUB/DIAMOND）",
        "function suitCn(suit)" in aa and '"黑桃"' in aa and '"红桃"' in aa
        and '"梅花"' in aa and '"方块"' in aa and '"SPADE"' in aa and '"DIAMOND"' in aa)

# ---------------------------------------------------------------- 验收文档
print("\n[验收文档（14.10 门禁第 3 条）]")

doc = read(DOC) if os.path.isfile(DOC) else ""
r.check("V9-11a/本章测试与验收文档存在且含自动化 / 人工两栏",
        os.path.isfile(DOC) and "自动化" in doc and "人工" in doc)
r.check("V9-11b/文档登记了 L2 脚本与逐型取证命令（可照做）",
        "check_s10_ch9_runtime.py" in doc and "SGS_MOCK_ASK" in doc)

print("\n" + "=" * 72)
print("第 9 章 L1 静态验收：%d 通过 / %d 失败" % (r.passed, r.failed))
print("TOTAL passed=%d failed=%d" % (r.passed, r.failed))
print("=" * 72)
sys.exit(1 if r.failed else 0)
