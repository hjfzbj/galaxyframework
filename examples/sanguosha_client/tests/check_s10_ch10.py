# -*- coding: utf-8 -*-
"""S10 第 10 章 L1 静态验收：事件表现与战报（F-41…F-43 / 10.1…10.5）。

用法：python tests/check_s10_ch10.py
退出码：0 = 全绿；1 = 有 FAIL。

判据纪律（与第 2…9 章同口径）：
  · 只扫源码文本，不链接 C++、不起服务端（方案书 14.1 L1 定义）；
  · 断言语义「源—果配对」：既查实现处，也查唯一调用方（防止写了没人调）；
  · 反向断言与正向断言并列（例如既查 fx 层用注册表分派，也查 GamePage 不再写
    `if (code === …)` 事件分支）；
  · 扫描前一律去注释（本文件 strip_comments 保留 `://`，避免把 `image://sgs/` 当注释切掉），
    否则注释里"零 Glow / 不用 PathAnimation"这类**反面说明**会被误判成违规；
  · 数字类结论一律现算，不写死期望常量（21 个事件码从源码里数出来再比）。
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(APP, "qml")
FX = os.path.join(QML, "fx")
JS = os.path.join(QML, "js")
DOC = os.path.join(CLIENT, "docs", "S10_ch10_测试与验收.md")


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
    with io.open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def strip_comments(text):
    """去 // 行注释与 /* */ 块注释；`://` 不算注释（image://sgs/ 等 URL 要保留）。"""
    out = []
    i, n = 0, len(text)
    in_block = False
    while i < n:
        if in_block:
            j = text.find("*/", i)
            if j < 0:
                break
            i = j + 2
            in_block = False
            continue
        if text.startswith("/*", i):
            in_block = True
            i += 2
            continue
        if text.startswith("//", i) and (i == 0 or text[i - 1] != ":"):
            j = text.find("\n", i)
            if j < 0:
                break
            i = j
            continue
        out.append(text[i])
        i += 1
    return "".join(out)


def code(path):
    return strip_comments(read(path))


def func_body(src, name):
    """取 QML/JS 函数体（括号配平），用于「函数体内必须含 X / 不得含 Y」类判据。"""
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


r = Checker()

GAME = os.path.join(QML, "pages", "GamePage.qml")
MAIN = os.path.join(QML, "main.qml")
QRC = os.path.join(QML, "qml.qrc")
EVTFX = os.path.join(FX, "EventFxLayer.qml")
REGISTRY = os.path.join(FX, "FxRegistry.qml")
STAGE_MODEL = os.path.join(FX, "StageModel.qml")
STAGE_SCENE = os.path.join(FX, "StageScene.qml")
PROC_CARD = os.path.join(FX, "ProcessingCard.qml")
DAMAGE = os.path.join(FX, "DamageFx.qml")
FLOATSLOT = os.path.join(FX, "FxFloatSlot.qml")
TURNBANNER = os.path.join(FX, "TurnBannerFx.qml")
FONTFX = os.path.join(FX, "FontFx.qml")
AUDIO_MAP = os.path.join(JS, "audio_map.js")
I18N = os.path.join(JS, "i18n.js")
MOCK_CPP = os.path.join(CLIENT, "modules", "game", "src", "mock_game_client.cpp")
GAME_CPP = os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp")
MAIN_CPP = os.path.join(APP, "main.cpp")

# 10.3.3 文件落位：本章新增 + 既有的 fx 组件（全量，缺一个部署后 Loader 就找不到）
FX_FILES = [
    "EventFxLayer.qml", "FxRegistry.qml", "TurnFx.qml", "PhaseFx.qml", "TurnBannerFx.qml",
    "CardFlyAnim.qml", "CardMoveFx.qml", "CardUseFx.qml", "CardShownFx.qml", "DamageFx.qml",
    "DeathFx.qml", "JudgeFx.qml", "PindianFx.qml", "SkillFx.qml", "EquipFx.qml", "ChainsFx.qml",
    "DyingTaoFx.qml", "HeroRevealFx.qml", "ProcessingCard.qml", "StageScene.qml", "StageModel.qml",
    "FxFloatSlot.qml", "FxCardSlot.qml", "FxSeatFlash.qml", "TargetLineLayer.qml", "AoeFx.qml",
    "FontFx.qml",
]
# 10.1 表：21 类事件码 → 处理函数名
EVT_HANDLERS = {
    1: "onTurnChange", 2: "onPhaseChange", 3: "onCardMove", 4: "onCardUse",
    5: "onDamage", 6: "onHpChange", 7: "onRecover", 8: "onDying", 9: "onDeath",
    10: "onJudge", 11: "onPindian", 12: "onSkillFire", 13: "onChains", 14: "onFlip",
    15: "onMarkChange", 16: "onEquipChange", 17: "onKingdomChange", 18: "onCardShown",
    19: "onAskAnswered", 20: "onMessage", 21: "onGameStart",
}
# 10.3.2 第 3 条：表现层交给 EventFxLayer 的子组件（一律 anchors.fill: parent，
# 只有 TurnBannerFx 自己按 host.bannerRect() 算宽高）
FX_CHILDREN = [
    "TurnFx", "PhaseFx", "CardMoveFx", "CardUseFx", "DamageFx", "DeathFx", "JudgeFx",
    "PindianFx", "SkillFx", "EquipFx", "CardShownFx", "ChainsFx", "DyingTaoFx", "HeroRevealFx",
]

print("=" * 72)
print("S10 第 10 章 L1 静态验收：事件表现与战报（F-41…F-43）")
print("=" * 72)

# ============================================================ 10.3.3 文件落位
print("\n[10.3.3 文件落位与 qrc 登记]")

missing = [f for f in FX_FILES if not os.path.isfile(os.path.join(FX, f))]
r.check("C10-1a/qml/fx/ 下 10.3.3 全部 %d 个组件齐全" % len(FX_FILES),
        not missing, "缺失: %s" % missing)

qrc = read(QRC)
not_in_qrc = [f for f in FX_FILES if ("fx/" + f) not in qrc]
r.check("C10-1b/全部 fx/ 组件已登记进 qml.qrc（否则部署后 Loader 找不到）",
        (not not_in_qrc) and "js/audio_map.js" in qrc,
        "未登记: %s / audio_map=%s" % (not_in_qrc, "js/audio_map.js" in qrc))

evt = code(EVTFX)
gm = code(GAME)

r.check("C10-1c/本人回合横幅落在 fx/TurnBannerFx.qml（10.3.3 落位）且 GamePage 不再内联",
        "sgs.turnBanner" in evt or "sgs.turnBanner" in read(TURNBANNER),
        "TurnBannerFx 无 objectName")
tb = code(TURNBANNER)
r.check("C10-1d/TurnBannerFx 文案「你的回合」在 fx 层，GamePage 已无该字面量",
        "你的回合" in tb and "你的回合" not in gm,
        "fx=%d gp(代码)=%d" % (read(TURNBANNER).count("你的回合"), gm.count("你的回合")))

# ============================================================ 10.1 / 10.3.2 映射表驱动
print("\n[10.1 事件→表现映射表（F-41）/ 10.3.2 第 2 条]")

reg_src = code(REGISTRY)
table = dict((int(k), v) for k, v in re.findall(r"^\s*(\d+)\s*:\s*root\.(\w+)", evt, re.M))
r.check("C10-2a/注册表覆盖 10.1 表全部 21 个事件码（现算：源码里数出 %d 项）" % len(table),
        len(table) == 21 and set(table) == set(EVT_HANDLERS),
        "实际: %s" % sorted(table))
r.check("C10-2b/每个事件码登记到与 10.1 表一致的处理函数",
        all(table.get(k) == v for k, v in EVT_HANDLERS.items()),
        "不一致: %s" % [(k, table.get(k), v) for k, v in EVT_HANDLERS.items()
                        if table.get(k) != v])
r.check("C10-2c/每个登记的处理函数在 EventFxLayer 内真实存在（源—果配对）",
        all(("function %s(em)" % fn) in evt for fn in EVT_HANDLERS.values()),
        "缺: %s" % [fn for fn in EVT_HANDLERS.values()
                    if ("function %s(em)" % fn) not in evt])

r.check("C10-2d/分派走注册表（registry.dispatch），不是 switch/if 链",
        "registry.dispatch(code, em)" in evt
        and "switch (code)" not in evt and "switch (Number(em.evt))" not in evt,
        "未见 registry.dispatch 或仍有 switch(code)")

# ★这一条是防回归：曾把签名写成 function(host, em) + fn(host, em)，handler 拿到的是
#   host → Number(em.seat) 恒 NaN → 零报错但什么都不画（最难发现的假绿）。
r.check("C10-2e/FxRegistry 分派签名严格为 dispatch(code, em) → fn(em)（防 host/em 错位假绿）",
        "function dispatch(code, em)" in reg_src
        and re.search(r"fn\(em\)", reg_src) is not None
        and "fn(host, em)" not in reg_src and "fn(host," not in reg_src,
        "dispatch 签名不符")

r.check("C10-2f/未登记码：dispatch 返回 false、不抛错、不 console.warn/error",
        "return false" in func_body(reg_src, "dispatch")
        and "console.warn" not in reg_src and "console.error" not in reg_src,
        "dispatch 未返回 false 或有告警输出")
r.check("C10-2g/未登记码只计 ignoredCount（10.3.2 第 2 条：忽略且不报错）",
        "ignoredCount += 1" in evt and "ignoredCount" in evt,
        "未计 ignoredCount")

# ★10.3.2 第 2 条的反面：页面不得再写事件分支
on_game_event = func_body(gm, "onGameEvent")
r.check("C10-2h/GamePage.onGameEvent 只做转交（无 evt/code 数值分支）",
        on_game_event != ""
        and re.search(r"\bcode\b", on_game_event) is None
        and re.search(r"em\.evt\s*===?", on_game_event) is None
        and "fxLayer.onEvent(em)" in on_game_event
        and "stageScene.onEvent(em" in on_game_event,
        "函数体: %s" % on_game_event.replace("\n", " ")[:160])

# ============================================================ 10.3.2 红线
print("\n[10.3.2 五条解耦红线]")

MOCK_FREE_SRC = {f: code(os.path.join(FX, f)) for f in FX_FILES}
bad_client = [f for f, s in MOCK_FREE_SRC.items() if "gameClient" in s]
r.check("C10-3a/红线①：fx/ 内零 gameClient 调用（不读 state_、不调 Query）",
        not bad_client, "违规: %s" % bad_client)
bad_query = [f for f, s in MOCK_FREE_SRC.items()
             if re.search(r"\b(state_|queryLegal|query[A-Z]\w+|isCardPlayable)\b", s)]
r.check("C10-3b/红线①：fx/ 内零规则 Query（queryXxx / state_ / isCardPlayable）",
        not bad_query, "违规: %s" % bad_query)

r.check("C10-4a/红线③：表现层 enabled:false 不吃鼠标、z=19（低于 AskOverlay 30）",
        "enabled: false" in evt and re.search(r"^\s*z:\s*19\s*$", evt, re.M) is not None,
        "未见 enabled:false 或 z:19")
bad_mouse = [f for f, s in MOCK_FREE_SRC.items() if "MouseArea" in s]
r.check("C10-4b/红线③：fx/ 内零 MouseArea（表现层绝不抢交互）",
        not bad_mouse, "违规: %s" % bad_mouse)

r.check("C10-5a/红线④：事件队列上限 32 且超出丢最旧（shift）",
        re.search(r"queueLimit:\s*32", evt) is not None
        and re.search(r"while\s*\(a\.length\s*>=\s*root\.queueLimit\)[^;]*shift", evt) is not None,
        "未见 queueLimit:32 + shift")
r.check("C10-5b/红线④：丢弃有计数（droppedCount，判据可读）",
        "droppedCount += 1" in evt, "未计 droppedCount")
r.check("C10-5c/红线④：中央处理区牌位队列同口径上限 32 + 丢最旧",
        "queueLimit: 32" in code(STAGE_MODEL)
        and re.search(r"while\s*\(a\.length\s*>=\s*root\.queueLimit\)\s*a\.shift", code(STAGE_MODEL))
        is not None,
        "StageModel 未见上限/丢最旧")

r.check("C10-5d/红线⑥：音频与动画共用同一条队列（_play 内串行调用，不另起 Timer）",
        "_writeBattleLog(em)" in evt and "_playAudio(em)" in evt
        and re.search(r"function _play\(em\)[\s\S]{0,900}?_playAudio\(em\)", evt) is not None,
        "音频未在 _play 内串行")

# ============================================================ 10.3.2 第 5 条 reduceMotion
print("\n[10.3.2 第 5 条 reduceMotion 覆盖]")

no_rm = [f for f in FX_CHILDREN
         if "property bool reduceMotion" not in MOCK_FREE_SRC[f + ".qml"]]
r.check("C10-6a/全部 %d 个表现组件都有 reduceMotion 入参" % len(FX_CHILDREN),
        not no_rm, "缺: %s" % no_rm)
# 源—果配对：属性写了但 EventFxLayer 没下传 = 假绿（组件永远走动画分支）
n_pass = evt.count("reduceMotion: root.reduceMotion")
r.check("C10-6b/EventFxLayer 把 reduceMotion 逐个下传（%d 个组件 + 横幅）" % len(FX_CHILDREN),
        n_pass >= len(FX_CHILDREN),
        "实际下传次数=%d" % n_pass)

font_src = code(FONTFX)
r.check("C10-6c/FontFx 在 reduceMotion 时直接跳终态（字仍可读，3.7.3 ②）",
        "SgsTheme.reduceMotion" in font_src and "label.opacity = 1.0" in font_src,
        "FontFx 未见 reduceMotion 分支")
r.check("C10-6d/StageModel 在 reduceMotion 时跳过 ENTER/RESOLVED 动画态",
        "if (root.reduceMotion) root._setPhase" in code(STAGE_MODEL),
        "StageModel 未见 reduceMotion 分支")
r.check("C10-6e/EventFxLayer 的节拍在 reduceMotion 时不等待（直接连播）",
        re.search(r"if\s*\(root\.reduceMotion\)\s*\{\s*_pump\(\);\s*return;\s*\}", evt) is not None,
        "未见 reduceMotion 连播分支")

# ============================================================ 10.1 第 5/6/7/15 行：飘字
print("\n[10.1 第 5/6/7/15 行：座位飘字（C10-7）]")

dmg_src = code(DAMAGE)
r.check("C10-7a/DamageFx 覆盖伤害/回复/体力/标记四类飘字入口",
        all(("function %s(em)" % f) in dmg_src
            for f in ("playDamage", "playRecover", "playHp", "playMark")),
        "入口不全")
r.check("C10-7b/伤害按 damage_property 换色相（火/雷 → judge，其余 → sha）",
        re.search(r"prop\s*===\s*2\)\s*\?\s*\"judge\"\s*:\s*\"sha\"", dmg_src) is not None,
        "未见属性染色")
r.check("C10-7c/固定 4 个飘字槽位轮转（不动态建树，10.3.4 C）",
        dmg_src.count("FxFloatSlot {") == 4 and "nextSlot % root.slots.length" in dmg_src,
        "槽位数=%d" % dmg_src.count("FxFloatSlot {"))
slot_src = code(FLOATSLOT)
# ★实测缺陷：槽位曾写死 1×1，FontFx 只是"恰好没被裁"才可见；上层一加 clip 就静默消失。
r.check("C10-7d/飘字槽位尺寸由 FontFx 隐式尺寸撑开（反断言 width/height 写死为 1）",
        "width: fx.implicitWidth" in slot_src and "height: fx.implicitHeight" in slot_src
        and re.search(r"^\s*width:\s*1\s*$", slot_src, re.M) is None,
        "槽位尺寸仍是写死值")
r.check("C10-7e/飘字落点取座位卡矩形（拿不到几何就不飘，不猜坐标）",
        "host.seatRect" in dmg_src and "if (p === null) return" in dmg_src,
        "未见 seatRect 回落")

# ============================================================ 10.3.4 C 性能白名单
print("\n[10.3.4 C 性能白名单（零位图 / 零 Shader / 零逐帧重绘）]")

BANNED = ["ShaderEffect", "DropShadow", "Glow", "Blur", "PathAnimation",
          "Particles", "Emitter", "Image", "AnimatedImage", "BorderImage"]
viol = {}
for f, s in MOCK_FREE_SRC.items():
    hit = [b for b in BANNED if b in s]
    if hit:
        viol[f] = hit
r.check("C10-8a/fx/ 内零 ShaderEffect/Glow/Blur/DropShadow/PathAnimation/粒子/位图",
        not viol, "违规: %s" % viol)

rep = dict((f, s.count("Repeater {")) for f, s in MOCK_FREE_SRC.items() if "Repeater {" in s)
r.check("C10-8b/Repeater 仅用于固定小集合（阶段段/牌位/逐字 4 段），且总数 ≤ 4",
        sum(rep.values()) <= 4 and set(rep) <= {"AoeFx.qml", "FontFx.qml", "StageScene.qml"},
        "实际: %s" % rep)

canvas_files = [f for f, s in MOCK_FREE_SRC.items() if "Canvas {" in s]
r.check("C10-8c/Canvas 只用于指示线/牌飞线（静态路径只算一次），允许存在",
        set(canvas_files) <= {"CardMoveFx.qml", "SkillFx.qml", "TargetLineLayer.qml"},
        "实际: %s" % canvas_files)
per_frame = []
for f, s in MOCK_FREE_SRC.items():
    for line in s.splitlines():
        if "requestPaint" in line and ("onTriggered" in line or "interval" in line):
            per_frame.append((f, line.strip()))
r.check("C10-8d/禁止 Canvas 每帧重绘：requestPaint 只在几何/数据变化时触发",
        not per_frame, "违规: %s" % per_frame)

# ============================================================ 10.3.5 中央处理区五态
print("\n[10.3.5 中央处理区牌位生命周期（F-81）]")

sm = code(STAGE_MODEL)
states = ["IDLE", "ENTER", "ACTIVE", "RESPONSE", "RESOLVED", "DISCARD"]
r.check("C10-9a/五态齐全（IDLE/ENTER/ACTIVE/RESPONSE/RESOLVED/DISCARD）",
        all(('"%s"' % s) in sm for s in states),
        "缺: %s" % [s for s in states if ('"%s"' % s) not in sm])
r.check("C10-9b/强制清空兜底：回合切换（evt=1）直接 clear()",
        re.search(r"if\s*\(code\s*===\s*1\)\s*\{\s*root\.clear\(\);\s*return;", sm) is not None,
        "未见 evt=1 → clear()")
# ★判据换落点（未放宽）：原断言锁 `if (code === 4 && root.cards.length > 0`。
#   审查后 ENTER 变成「code 4 或 CARD_MOVE(reason=use_card)」双判据（真机主路径是后者），
#   字面量消失但语义不变 → 改为断言「isEnter 且已有牌位 → 先 clear()」，三条并列。
r.check("C10-9c/强制清空兜底：新一张「使用牌」到来时先清残留牌位",
        re.search(r"var\s+isEnter\s*=", sm) is not None
        and "isEnter && root.cards.length > 0" in sm
        and re.search(r"if\s*\(isEnter\s*&&\s*root\.cards\.length\s*>\s*0[\s\S]{0,140}root\.clear\(\)", sm) is not None,
        "未见使用牌入区时的残留清理")
r.check("C10-9d/批量收尾用 em.count 判定（不用恒为 0 的 em.value）",
        "Number(em.count) > 1" in sm and "em.value > 1" not in sm,
        "仍用 em.value 判批量")
r.check("C10-9e/牌名查不到回落「?」，绝不编造牌名",
        'nameCn: "?"' in sm,
        "未见 ? 兜底")

scene = code(STAGE_SCENE)
r.check("C10-9f/StageScene 消费 StageModel 且复用 ProcessingCard/FxCardSlot 渲染牌位",
        "ProcessingCard {" in scene or "FxCardSlot {" in scene,
        "StageScene 未用牌位组件")
pc = code(PROC_CARD)
r.check("C10-9g/ProcessingCard 三要素齐全：变暗（fx.dim 覆盖层）+ opacity→0.45 + 下沉 8dp",
        "SgsTheme.fx.dim" in pc and "0.45" in pc
        and re.search(r"y:\s*root\.resolved\s*\?\s*SgsTheme\.dp\(8\)\s*:\s*0", pc) is not None,
        "缺: dim=%s opacity45=%s sink=%s" % (
            "SgsTheme.fx.dim" in pc, "0.45" in pc,
            re.search(r"dp\(8\)", pc) is not None))

# ============================================================ 10.2 战报
print("\n[10.2 战报（F-42）：文案唯一出处 + 同批折叠]")

i18n = code(I18N)
r.check("C10-10a/战报文案唯一出处 i18n.battleLine，fx 层只调用它",
        "function battleLine(" in i18n and "I18n.battleLine(em" in evt,
        "未见 battleLine 定义/调用")
log_body = func_body(evt, "_writeBattleLog")
r.check("C10-10b/fx 层不自己拼中文（战报函数体内零「使用【」类硬编码文案）",
        log_body != "" and "【" not in log_body and "号位" not in log_body,
        "函数体疑似自带文案: %s" % log_body.replace("\n", " ")[:160])
r.check("C10-10c/死亡奖惩同批折叠（punish 闸门，避免 N 张牌刷 N 行）",
        'reason === "punish"' in evt and "punishOpen" in evt,
        "未见 punish 折叠")
r.check("C10-10d/战报写入页面唯一入口 appendBattleLog（与 0x1112 同一模型）",
        "appendBattleLog" in gm and "onBattleLog" in gm,
        "GamePage 未接 battleLog")
r.check("C10-10e/本地战报同时计 battleCount（否则「暂无战报」空态永不消失）",
        re.search(r"function onBattleLog\(text\)[\s\S]{0,400}?root\.battleCount \+= 1", gm)
        is not None,
        "onBattleLog 未计数")

# ============================================================ 10.5 音频
print("\n[10.5 音频插入点（A/B/C/D 四表）]")

am = code(AUDIO_MAP)
r.check("C10-11a/A 表：15 个页面路由 + @game/@result 两处按上下文展开",
        len(re.findall(r'"[A-Za-z]+Page\.qml"\s*:', am)) >= 13
        and '"@game"' in am and '"@result"' in am,
        "页面项=%d" % len(re.findall(r'"[A-Za-z]+Page\.qml"\s*:', am)))
r.check("C10-11b/A 表：平局/未知不猜归属（selfWon 返回 -1 → 静音）",
        "return -1" in func_body(am, "selfWon") and "won === -1" not in am,
        "selfWon 未见 -1 兜底")
r.check("C10-11c/B 表：B1–B10 + C20–C26 共 15 个语义键",
        len(re.findall(r"^\s{4}(\w+):\s*\"sfx_", am, re.M)) >= 15,
        "语义键=%d" % len(re.findall(r"^\s{4}(\w+):\s*\"sfx_", am, re.M)))
r.check("C10-11d/C 表：forEvent 覆盖 1–21（未登记的显式 return null）",
        len(re.findall(r"case\s+(\d+):", func_body(am, "forEvent"))) >= 18,
        "case 数=%d" % len(re.findall(r"case\s+(\d+):", func_body(am, "forEvent"))))
r.check("C10-11e/D 表：voiceId 四类模板（skill/death/win/enter）",
        all(('"voice_" + h + "__%s"' % k) in am for k in ("death", "win", "enter"))
        and '"skill_" + h + "__" + s' in am,
        "台词模板不全")
r.check("C10-11f/音频只走 SgsAudio.play(id, group)，fx 层不出现音频 id 字面量",
        "SgsAudio.play(a.id, a.group)" in evt
        and not re.search(r'"(sfx|voice|bgm)_\w+"', evt),
        "fx 层出现音频 id 字面量")

audio_try = re.search(r"try\s*\{\s*_playAudio\(em\);\s*\}\s*catch[^\n]*", evt)
r.check("C10-11g/10.3.2 第 6 条：音频/战报失败只记日志，不得吞掉事件",
        audio_try is not None and "fx.audio.error" in evt and "fx.battleLog.error" in evt,
        "未见 try/catch + 错误日志")

btn = code(os.path.join(QML, "controls", "GiltButton.qml"))
ibtn = code(os.path.join(QML, "controls", "GiltIconButton.qml"))
tab = code(os.path.join(QML, "controls", "SgsTabBar.qml"))
toast = code(os.path.join(QML, "panels", "ToastLayer.qml"))
r.check("C10-11h/B1 任意按钮点击：两个按钮控件统一 sfxKind + playSfx（含键盘回车/空格）",
        "property string sfxKind" in btn and "property string sfxKind" in ibtn
        and btn.count("root.playSfx()") >= 2 and ibtn.count("root.playSfx()") >= 2,
        "按钮音效点缺失")
r.check("C10-11i/B2 Tab 切换音在 SgsTabBar（唯一 tab 控件）",
        "AudioMap.uiSfx(\"tab\")" in tab, "SgsTabBar 未接 tab 音")
r.check("C10-11j/B10 Toast 告警音在 ToastLayer（唯一提示出口）",
        "uiSfx(\"warning\")" in toast, "ToastLayer 未接 warning 音")
room = code(os.path.join(QML, "pages", "RoomPage.qml"))
lobby = code(os.path.join(QML, "pages", "ModeLobbyPage.qml"))
r.check("C10-11k/B4 准备、B5 进入房间：落点分别指向 ready / enterRoom",
        'sfxKind: "ready"' in room and 'sfxKind: "enterRoom"' in lobby,
        "ready=%s enterRoom=%s" % ('sfxKind: "ready"' in room,
                                   'sfxKind: "enterRoom"' in lobby))

main_src = code(MAIN)
r.check("C10-11l/A 表由路由驱动：main.qml applyBgm + onSourceChanged + 启动补一次",
        "function applyBgm" in main_src and "win.applyBgm(String(source))" in main_src
        and "Qt.callLater" in main_src,
        "BGM 路由未接")
r.check("C10-11m/A 表同曲不重启：applyBgm 内 bgmCurrent 相等即 return",
        re.search(r"id === win\.bgmCurrent\)\s*return;", main_src) is not None,
        "未见同曲短路")
r.check("C10-11n/D3 胜利台词：onGameOver 里按 selfWon === 1 播 voice_<hero>__win",
        'voiceId("win"' in main_src and "SgsAudio.play" in main_src,
        "胜利台词未接")
r.check("C10-11o/Sgs.Core 模块在每个用到 SgsAudio 的 QML 文件里 import（否则 is not defined）",
        all("import Sgs.Core 1.0" in read(p) for p in
            (MAIN, EVTFX, os.path.join(QML, "controls", "GiltButton.qml"),
             os.path.join(QML, "controls", "GiltIconButton.qml"),
             os.path.join(QML, "controls", "SgsTabBar.qml"),
             os.path.join(QML, "panels", "ToastLayer.qml"))),
        "缺 import 的文件: %s" % [os.path.basename(p) for p in
                                   (MAIN, EVTFX) if "import Sgs.Core 1.0" not in read(p)])

# ============================================================ 10.4 软告警
print("\n[10.4 提示告警（F-43）：软告警不阻断]")

soft = func_body(main_src, "softWarn")
r.check("C10-12a/软告警只写日志，不弹模态、不改业务（sgsDebug 才给一行 Toast）",
        soft != "" and "console.log" in soft and "sgsDebug" in soft
        and "AppUi.toast" in soft,
        "函数体: %s" % soft.replace("\n", " ")[:160])
r.check("C10-12b/两条软告警信号已接入（ask 一致性 / 快照指纹）",
        "onAskConsistencyWarning" in main_src and "onSnapshotFpMismatched" in main_src,
        "信号未接")
mock_cpp = code(MOCK_CPP)
r.check("C10-12c/Mock 取证开关 SGS_MOCK_SOFTWARN 注入两条软告警（只发信号、不发协议）",
        "SGS_MOCK_SOFTWARN" in mock_cpp
        and "askConsistencyWarning" in mock_cpp and "snapshotFpMismatched" in mock_cpp,
        "Mock 未提供软告警开关")

# ============================================================ 表现态信号契约
print("\n[表现态回填：fx 层 → 页面（单一真相）]")

SIGNALS = ["dyingChanged", "roundChanged", "stageChanged", "skillFired", "aoeStarted",
           "aoeAnswered", "aoeDamaged", "aoeCleared", "battleLog", "askAnswered",
           "lineRequested"]
missing_signals = [s for s in SIGNALS if ("signal %s(" % s) not in evt]
r.check("C10-13a/11 条表现态信号齐全",
        not missing_signals, "缺: %s" % missing_signals)
missing_slots = [s for s in SIGNALS
                 if ("function on%s(" % (s[0].upper() + s[1:])) not in gm]
r.check("C10-13b/页面 Connections 对端齐全（写了信号没人接 = 表现丢失）",
        not missing_slots, "缺: %s" % missing_slots)
r.check("C10-13c/10.3.4 A：指示线语义（来源/目标/反向/求桃）由 fx 层判定后下发",
        'variant = (reason === "steal" || reason === "gain") ? "steal"' in evt
        and 'lineRequested(from, targets, variant)' in evt,
        "语义判定不在 fx 层")
dcl = func_body(gm, "drawConfirmLines")
r.check("C10-13d/页面只按座位中心连线（不读 em.reason、不自己判语义）",
        dcl != "" and "em.reason" not in dcl and "lineRequested" not in dcl
        and "targetLines.lines = arr" in dcl,
        "函数体: %s" % dcl.replace("\n", " ")[:200])

# ============================================================ 布局契约
print("\n[布局契约：表现子层尺寸]")

fills = evt.count("anchors.fill: parent")
r.check("C10-14a/%d 个表现组件一律 anchors.fill: parent（根 Item 0×0 会让文字跑到左上角）"
        % len(FX_CHILDREN),
        fills >= len(FX_CHILDREN),
        "实际 anchors.fill 次数=%d" % fills)
r.check("C10-14b/TurnBannerFx 例外：自己按 host.bannerRect() 算宽高（不再 fill）",
        "bannerRect()" in code(TURNBANNER),
        "TurnBannerFx 未用 bannerRect")
ph = code(os.path.join(FX, "PhaseFx.qml"))
r.check("C10-14c/阶段提示用显式 x/y 绑定舞台顶边（不再 anchors.horizontalCenter: parent）",
        "stageTopCenter()" in ph and "anchorCx" in ph,
        "PhaseFx 未见 stageTopCenter")

# ============================================================ 诊断开关登记
print("\n[诊断/取证开关登记（Mock 与客户端）]")

r.check("C10-15a/Mock SGS_MOCK_EVENT_MS 压缩事件节拍（qBound 50…60000）",
        "SGS_MOCK_EVENT_MS" in mock_cpp and "qBound(50, " in mock_cpp,
        "未见节拍开关")
r.check("C10-15b/Mock SGS_MOCK_EVT 钉住事件码（C10-2 未知码忽略）",
        "SGS_MOCK_EVT" in mock_cpp and "diagEvtCode_" in mock_cpp,
        "未见事件码钉住开关")
main_cpp = code(MAIN_CPP)
theme_src = code(os.path.join(QML, "theme", "SgsTheme.qml"))
r.check("C10-15c/客户端 --shot-hold-fx 慢放全部动效（600ms 特效否则采不到图）",
        "--shot-hold-fx" in main_cpp and "sgsFxHold" in main_cpp
        and "holdScale" in theme_src
        and re.search(r'if \(root\.reduceMotion\) return 0;\s*return root\._int\("anim\." \+ name, 0\) \* root\.holdScale;',
                      theme_src) is not None,
        "未见慢放开关或 dur() 未乘 holdScale")
r.check("C10-15e/慢放开关由真实页面转写进 SgsTheme（pragma Singleton 读不到 context 属性）",
        "SgsTheme.holdScale = 8" in main_src and "typeof sgsFxHold" in main_src,
        "main.qml 未转写 holdScale")
r.check("C10-15d/SGS_DEBUG 逐事件打点 fx.play evt=..（L2 断言每个码真进过分派）",
        "traceEvents" in evt and "fx.play evt=" in evt,
        "未见逐事件打点")

# ============================================================ 数据契约（C++ 展示层）
print("\n[数据契约：em 字段由 C++ 展示层补齐（第 10 章新增键）]")

gcpp = code(GAME_CPP)
r.check("C10-16a/CARD_MOVE 透出 count（10.3.5 批量收尾判据）",
        'em[QStringLiteral("count")] = e.count;' in gcpp,
        "未见 count 键")
r.check("C10-16b/出牌/判定/装备补 cardCode + cardNameCn（10.5 C7 按牌名出音）",
        'em[QStringLiteral("cardCode")] = cc;' in gcpp
        and 'em[QStringLiteral("cardNameCn")] = cn;' in gcpp,
        "未见 cardCode/cardNameCn")
r.check("C10-16c/EVT_MESSAGE 透出 msgId + args（8.11.9 轮次 / 10.2 播报）",
        'em[QStringLiteral("msgId")] = fld_str(payload, 1);' in gcpp,
        "未见 msgId")
r.check("C10-16d/分叉指示线数据来源：EVT_CARD_USE 透出 targets[]",
        'em[QStringLiteral("targets")] = targets;' in gcpp,
        "未见 targets 键")

# ============================================================ 18. 方案书逐条落地复核（2026-11-17 审查补齐）
print("\n[方案书 10.1/10.3.1/10.3.4/10.3.5 逐条落地复核]")

# ★本组为什么存在：上一轮 L1 只验证了"框架在"（注册表/队列/五态/音频），
#   但方案书逐行写明的**可感知表现**有 8 处没落地（红闪/逐张飞/逐牌类字效/
#   新牌高亮/胜利条件/武将翻亮/技能中文名/入场错位/濒死座位描边+碎裂）。
#   这些都不报错、不影响门禁，纯靠人眼才看得出 —— 属最容易被"脚本全绿"掩盖的一类。
#   故补成静态判据：既查实现处，也查调用方（防"写了没人调"）。

# C10-18a：EVT_DAMAGE(5) 的「目标红闪」（10.1 第 5 行）
dmg_src = code(os.path.join(FX, "DamageFx.qml"))
r.check("C10-18a/伤害事件给目标座位一次描边红闪（10.1 第 5 行「目标红闪」）",
        "FxSeatFlash {" in dmg_src
        and "seatFlash.flash(" in dmg_src
        and dmg_src.index("seatFlash.flash(") > dmg_src.index("function playDamage"),
        "DamageFx 未在 playDamage 内调用 FxSeatFlash")

# C10-18b：摸牌/弃牌「逐张」飞行 + 60ms 错位（10.3.1 摸牌 ②）
cm_src = code(os.path.join(FX, "CardMoveFx.qml"))
r.check("C10-18b/本人摸牌逐张飞行（60ms 错位，最多 3 张）",
        "pendingFly" in cm_src
        and "_queueFly(" in cm_src
        and re.search(r"interval:\s*60\b", cm_src) is not None
        and "Math.min(3," in cm_src
        and cm_src.count("flyAnim.fly(") == 1,   # 唯一飞入点，防止又回到"直接 fly 一次"
        "CardMoveFx 未实现多张排队飞行")

# C10-18c：逐牌类字效（10.3.4 B 表：闪=斜掠 / 桃酒=上浮 / 无懈=横排）
cu_src = code(os.path.join(FX, "CardUseFx.qml"))
r.check("C10-18c/逐牌类字效档位（B 表：闪 slide / 桃酒 floatUp / 无懈 wave）",
        "function _modeOf(" in cu_src
        and 'return "slide"' in cu_src
        and 'return "floatUp"' in cu_src
        and 'return "wave"' in cu_src
        and "nameFx.mode = _modeOf(" in cu_src,
        "CardUseFx 仍对所有牌用同一 mode")

# C10-18d：手牌区新牌 200ms 高亮描边（10.3.1 摸牌 ②）
ha_src = code(os.path.join(QML, "components", "HandArea.qml"))
r.check("C10-18d/手牌区新牌 200ms 高亮描边（只对新牌、不重播老牌）",
        "property int newFrom" in ha_src
        and "newFlash" in ha_src
        and "maybeFlashNew" in ha_src
        and re.search(r"NumberAnimation\s*\{\s*id:\s*newFlash[\s\S]{0,200}duration:\s*200", ha_src) is not None
        and "index < root.newFrom" in ha_src,
        "HandArea 未实现新牌高亮")

# C10-18e：开局揭晓补「胜利条件 + 武将逐个翻亮」（10.1 第 21 行 / 4.5.8 第 6 条）
hr_src = code(os.path.join(FX, "HeroRevealFx.qml"))
r.check("C10-18e/开局揭晓含胜利条件与武将逐个翻亮（4.5.8 第 6 条）",
        "I18n.winCondition(" in hr_src
        and 'objectName: "sgs.fx.winCondition"' in hr_src
        and "heroName(" in hr_src
        and "revealTimer" in hr_src,
        "HeroRevealFx 缺胜利条件或武将逐个翻亮")

# C10-18f：中央区技能角标必须中文名，不得把英文 id 打上屏（10.1 第 12 行 / 2.5）
sm_src = code(os.path.join(FX, "StageModel.qml"))
r.check("C10-18f/中央区技能名经 skillName 查中文（禁止英文 id 上屏）",
        "function onEvent(em, resolve, skillName)" in sm_src
        and "skillName(sid)" in sm_src
        and 'String(em.skill ? em.skill : "") + " 发动"' not in sm_src,
        "StageModel 仍直接拼 em.skill")

# C10-18g：同批多张按序错位 60ms（10.3.5 ENTER）
ss_src = code(os.path.join(FX, "StageScene.qml"))
r.check("C10-18g/处理区同批多张按序错位 60ms（10.3.5 ENTER）",
        "pushBase" in sm_src
        and "pushBase" in ss_src
        and "enterDelay" in ss_src
        and re.search(r"enterDelay\.interval\s*=\s*60\s*\*\s*Math\.max", ss_src) is not None,
        "StageScene 未实现同批错位入场")

# C10-18h：濒死座位描边呼吸 + 放弃时桃形碎裂（10.1 第 8 行 / 10.3.1 ⑤）
dt_src = code(os.path.join(FX, "DyingTaoFx.qml"))
ef_src = code(os.path.join(FX, "EventFxLayer.qml"))
r.check("C10-18h/濒死座位描边呼吸 + 放弃求桃桃形碎裂（10.3.1 五步之⑤）",
        "seatRing" in dt_src and "seatBreath" in dt_src
        and "shatterAnim" in dt_src and "function stopWith(" in dt_src
        and "dyingTaoFx.stopWith(true)" in ef_src,
        "DyingTaoFx 缺座位描边或碎裂/未由 onDeath 触发")

# C10-18i：胜利条件文案表覆盖四身份（4.5.8 / 10.1 第 21 行）
i18n_src = code(os.path.join(JS, "i18n.js"))
wc_block = re.search(r"var winConditionMap = \{(.*?)\};", i18n_src, re.S)
wc_keys = re.findall(r"^\s*([0-3]):", wc_block.group(1), re.M) if wc_block else []
r.check("C10-18i/胜利条件表覆盖 4 个身份（主公/忠臣/反贼/内奸）",
        wc_block is not None and len(wc_keys) == 4
        and "function winCondition(" in i18n_src
        and wc_keys == ["0", "1", "2", "3"],
        "winConditionMap 缺失或不足 4 项：%s" % wc_keys)

# ============================================================ 19. 真机出牌主路径（服务端产生点对拍）
print("\n[真机出牌主路径：EVT_CARD_USE(4) 只在流离产生，主路径是 CARD_MOVE(reason=use_card)]")

# ★这一组是本轮审查最关键的发现：服务端 `evt_code_of()` 的 switch 里**没有**
#   `case EventType::UseCard`（落到 default → EVT_MESSAGE），而 UseCard 本身只在
#   【流离】改指时构造（engine.cpp:4022）。真机上「使用牌」走的是
#   move_hand_to_processing(..., "use_card") → CARD_MOVE(HAND→PROCESSING)。
#   只认 code===4 的实现会让 10.3.5 五态机在真机**恒 IDLE**、出牌字效/战报/音效全丢，
#   而 Mock 每 21 条推一次 code=4，门禁全绿 —— 典型的一类假绿。
SEG = os.path.join(os.path.dirname(CLIENT), "sanguosha_cpp_plugin")
SESS = os.path.join(SEG, "src", "game", "session.cpp")
ENG = os.path.join(SEG, "sgs_core", "src", "engine.cpp")

sess_src = code(SESS) if os.path.isfile(SESS) else ""
r.check("C10-18k/服务端 evt_code_of 确实没有 UseCard→EVT_CARD_USE（前提核对）",
        "case EventType::UseCard" not in sess_src
        and "default:" in sess_src,
        "服务端已补 UseCard 映射：本节前提变化，需重估真机路径")

eng_src = code(ENG) if os.path.isfile(ENG) else ""
r.check("C10-18l/出牌入区调用点 reason=use_card（真机路径锚点）",
        'move_hand_to_processing(seat, cc, "use_card")' in eng_src
        and 'move_hand_to_processing(seat, c, "play_shan")' in eng_src,
        "未找到 use_card/play_shan 调用点")

r.check("C10-18m/StageModel 的 ENTER 兼容 CARD_MOVE(reason=use_card)（真机五态可启动）",
        'reason === "use_card"' in sm_src
        and "toProcessing" in sm_src
        and "var isEnter" in sm_src,
        "StageModel 仍只认 evt=4")

r.check("C10-18n/EventFxLayer 在 CARD_MOVE 回填 stageChanged 并出牌名字效",
        "cardUseFx.playName(em)" in ef_src
        and "Number(em.fromArea) === 3 && Number(em.toArea) === 2" in ef_src,
        "真机出牌无 stage 回填或无字效")

r.check("C10-18o/战报与音效都接 use_card（真机「使用【杀】」+ sfx_card_<code>）",
        'rsn === "use_card"' in i18n_src
        and 'reason === "use_card"' in code(os.path.join(JS, "audio_map.js")),
        "战报或音效未接 use_card")

r.check("C10-18p/CARD_MOVE 也补 cardCode/cardNameCn（处理区牌面不显「?」）",
        "code == 3 || code == 4 || code == 10 || code == 16" in gcpp,
        "C++ 仅对 4/10/16 补牌面键")

# C10-18q：开局揭晓面板底色必须不透明（原 0.88 实测座位牌的 hero id 透上来，
#   与「主公 · 一号位」咬在一起，见 S10_ch10 §4 的截图取证）。
hr_src = code(os.path.join(QML, "fx", "HeroRevealFx.qml"))
r.check("C10-18q/开局揭晓面板底色不透明（背景不得再写 <1 的 opacity）",
        "color: SgsTheme.color.bgPanel" in hr_src
        and "opacity: 1.0" in hr_src
        and re.search(r"color:\s*SgsTheme\.color\.bgPanel\s*\n\s*opacity:\s*1\.0", hr_src) is not None,
        "揭晓面板底色仍半透明，背后座位牌会透上来")

# C10-18r/s：10.3.5「中央处理区牌位显示牌面（牌名 + 花色 + 点数）」。
#   ★原实现花色点数只靠页面 resolveStageCard()（**只查本人手牌**）——
#     别人打出的牌不在我手里 → 花色点数恒缺，查不到时整张退化成「?」。
#   修法：C++ 从静态牌库补 cardSuit/cardRank/cardType，StageModel 消费；
#        Mock 镜像同键名（否则 Mock 侧永远「?」，门禁全绿但无证明力）。
r.check("C10-18r/C++ 补 cardSuit/cardRank/cardType，StageModel 消费（牌面含花色点数）",
        "cardSuit" in gcpp and "cardRank" in gcpp
        and "em.cardSuit" in sm_src and "em.cardRank" in sm_src,
        "牌面只有牌名、没有花色点数（或 QML 未消费）")

mgcpp = code(os.path.join(CLIENT, "modules", "game", "src", "mock_game_client.cpp"))
r.check("C10-18s/Mock 假事件镜像真实 em 的牌面键（cardCode/cardNameCn/cardSuit…）",
        "mockCardRaw" in mgcpp
        and '"cardNameCn"' in mgcpp and '"cardSuit"' in mgcpp
        and "200 + eventSeq_" not in mgcpp,
        "Mock 仍填自造牌 id → 处理区牌位恒显「?」")

# C10-18j：方案书 10.3.1 表不得再引用仓库里不存在的落位路径
PLAN = os.path.join(os.path.dirname(CLIENT), "sanguosha_cpp_plugin",
                    "docs", "三国杀客户端UI开发方案书.md")
if os.path.isfile(PLAN):
    plan = read(PLAN)
    pi = plan.find("\n## 10. ")
    pj = plan.find("\n## 11. ")
    plan10 = plan[pi:pj] if pi >= 0 and pj > pi else ""
    stale = []
    for bad in ("`panels/asks/", "`TargetLine.qml`", "`components/SeatTurnStrip.qml`"):
        if bad in plan10:
            stale.append(bad)
    r.check("C10-18j/方案书第 10 章不引用不存在的落位路径",
            plan10 != "" and not stale,
            "残留过时路径：%s" % stale)
else:
    r.check("C10-18j/方案书第 10 章不引用不存在的落位路径", False, "缺方案书：%s" % PLAN)

# ============================================================ 2026-11-21 收尾复审补齐
print("\n[10.3.5 / 10.3.4 收尾复审]")

ROLE_BADGE = os.path.join(QML, "components", "RoleBadge.qml")
REPLAY_PAGE = os.path.join(QML, "pages", "ReplayPage.qml")
AUDIO_CPP = os.path.join(APP, "audio", "SgsAudioProvider.cpp")
STAGE_SRC = code(STAGE_SCENE)
PROC_SRC = code(PROC_CARD)
ROLE_SRC = code(ROLE_BADGE) if os.path.isfile(ROLE_BADGE) else ""
GAME_SRC = code(GAME)
MAIN_SRC = code(MAIN_CPP)
REPLAY_SRC = code(REPLAY_PAGE) if os.path.isfile(REPLAY_PAGE) else ""
AUDIO_SRC = code(AUDIO_CPP) if os.path.isfile(AUDIO_CPP) else ""

# 10.3.5 ENTER「牌位从来源座位 / 手牌区平移飞入」：既查 fx 层真的用 Translate 飞行，
#   也查页面真的把来源几何换算并传下来（源—果配对）；reduceMotion 必须直接落位。
r.check("C10-19a/StageScene 入场飞行（Translate + sourcePoint + reduceMotion 落位）",
        "property point sourcePoint" in STAGE_SRC
        and "root.sourcePoint.x - c.x" in STAGE_SRC
        and "mapToItem(root" in STAGE_SRC
        and "flyIn.restart()" in STAGE_SRC
        and "root.reduceMotion || root.sourcePoint.x < 0" in STAGE_SRC,
        "缺 sourcePoint / flight / reduceMotion 任一")
r.check("C10-19b/GamePage 换算来源座位几何并传入 StageScene",
        "function stageEnterPoint" in GAME_SRC
        and "stageScene.mapFromItem(seatRing" in GAME_SRC
        and "root.stageSourcePoint = root.stageEnterPoint" in GAME_SRC
        and "sourcePoint: root.stageSourcePoint" in GAME_SRC,
        "缺 stageEnterPoint / 绑定")

# 10.3.5 DISCARD「平移向弃牌堆」：必须真的是位移（Translate.x），不是只淡出。
r.check("C10-19c/处理区 DISCARD 向弃牌堆平移（Translate.x，非仅淡出）",
        re.search(r"root\.phase === \"DISCARD\"[\s\S]{0,160}?SgsTheme\.dp\(72\)",
                  PROC_SRC) is not None,
        "DISCARD 无 x 位移")

# 10.3.4 B / 10.1 第 9 行「身份徽章翻转亮明」：翻转动画 + 中点换字 + reduceMotion 直落。
r.check("C10-19d/阵亡身份徽章翻转亮明（revealFlip + 中点换字 + reduceMotion）",
        "SequentialAnimation" in ROLE_SRC and "_flipScaleX" in ROLE_SRC
        and "_shownRevealed" in ROLE_SRC
        and "root._shownRevealed ? root._shownRole : 255" in ROLE_SRC
        and "SgsTheme.reduceMotion" in ROLE_SRC
        and "xScale: root._flipScaleX" in ROLE_SRC,
        "缺翻转动画或仍用 revealed/role 直出")

# 10.3.2「逐事件打点」扩展到音频：SGS_DEBUG 下 id + 实际落地档位可取证（M10-7）。
r.check("C10-19e/音频播放逐次打点（SGS_DEBUG + 六档位）",
        "audio.play id=" in AUDIO_SRC and "SGS_DEBUG" in AUDIO_SRC
        and all(t in AUDIO_SRC for t in
                ("FILE", "SYNTH", "SILENT", "NODEV", "NOFMT", "MUTED")),
        "缺打点或档位")

# M10-11 取证口：--replay-autoplay 只自动播一次，且真调 replayPlay。
r.check("C10-19f/录像回放自动播放诊断口（--replay-autoplay 只读）",
        '"--replay-autoplay"' in MAIN_SRC and "startupReplayAutoplay" in MAIN_SRC
        and "function maybeAutoPlay" in REPLAY_SRC
        and "gameClient.replayPlay()" in REPLAY_SRC
        and "root.autoPlayed" in REPLAY_SRC,
        "缺开关或未接到 replayPlay")

# ============================================================ 验收文档
print("\n[验收文档]")

r.check("C10-17a/第 10 章测试与验收文档存在", os.path.isfile(DOC), "缺失: %s" % DOC)
if os.path.isfile(DOC):
    doc = read(DOC)
    need = ["C10-1", "C10-2", "C10-5", "C10-7", "C10-9", "C10-11", "C10-15",
            "自动化", "手动", "M10-"]
    miss = [n for n in need if n not in doc]
    r.check("C10-17b/文档含判据编号 + 自动化/手动分栏 + M10-x 手动项",
            not miss, "缺: %s" % miss)
    r.check("C10-17c/文档写明过关公式（L1 + L2 + 手动项 三者都要过）",
            "TOTAL" in doc or "过关" in doc, "未见过关口径")

print("\n" + "=" * 72)
print("第 10 章 L1 静态验收：%d 通过 / %d 失败" % (r.passed, r.failed))
print("TOTAL passed=%d failed=%d" % (r.passed, r.failed))
print("=" * 72)
sys.exit(1 if r.failed else 0)
