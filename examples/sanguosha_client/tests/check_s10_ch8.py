# -*- coding: utf-8 -*-
# tests/check_s10_ch8.py —— S10 第 8 章 L1 静态门禁
# 「对局页与座位环」（UI 方案书 8.1–8.12，判据 V8-1…V8-48）
#
# 判据映射（V8-x → 静态可查部分；逐视口量测 / 抓包 / 帧率 / hover 实拍见
# docs/S10_ch8_测试与验收.md 的 L2 脚本与手动项 M8-x）：
#   V8-1 / 23 / 24 / 32   座位环：逐 dp 求解、分区、座次、无写死坐标表
#   V8-1c / 27 / 41        stage 常驻禁入矩形、牌堆不造假
#   V8-2 / 25 / 38         武将框叠层、勾玉、势力色、图片兜底
#   V8-3                   身份可见性（本人恒显 / 他人未亮「？」）
#   V8-4                   装备 5 固定槽 + 判定 chips
#   V8-5 / 7 / 26          手牌溢出算法、可出性、groupId 整组
#   V8-6 / 14              合法目标 / 距离 / 攻击范围只来自 C++
#   V8-8 / 34              Ask 倒计时 + 按钮按需创建
#   V8-10 / 15             状态标记
#   V8-11 / 12 / 40        技能区呈现、不越权、发动脉冲
#   V8-16 / 17             弃牌上限、濒死
#   V8-18                  AOE 队列
#   V8-19 / 20             主公技代打 / 奖惩文案
#   V8-22                  resources/images 白名单
#   V8-35                  出牌指示线
#   V8-39 / 42             处理区五态、动效层不阻塞
#   V8-43 / 44 / 45        SeatTurnStrip 紧挨、四态、askState 达标
#   V8-46                  AskStatePush 隐私（只 7 个公开键）
#   V8-47 / 48             hover 详情与浮层边界/性能
#
# 用法：python examples/sanguosha_client/tests/check_s10_ch8.py
# 退出码 0 = 全绿；1 = 有 FAIL。
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(APP, "qml")

GAME = os.path.join(QML, "pages", "GamePage.qml")
RING = os.path.join(QML, "components", "SeatRing.qml")
SEAT = os.path.join(QML, "components", "SeatUnit.qml")
SEAT_TIMER = os.path.join(QML, "components", "SeatTimerBar.qml")
PHASE_GLOW = os.path.join(QML, "components", "PhaseGlowLabel.qml")
HAND = os.path.join(QML, "components", "HandArea.qml")
MYHERO = os.path.join(QML, "components", "MyHeroFrame.qml")
HDC = os.path.join(QML, "components", "HeroDetailCard.qml")
CARD_FRAME = os.path.join(QML, "components", "CardFrame.qml")
PLAY_TIMER = os.path.join(QML, "components", "PlayTimerBar.qml")
TARGET_LINE = os.path.join(QML, "fx", "TargetLineLayer.qml")
AOE = os.path.join(QML, "fx", "AoeFx.qml")
STAGE_MODEL = os.path.join(QML, "fx", "StageModel.qml")
STAGE_SCENE = os.path.join(QML, "fx", "StageScene.qml")
LAYOUT = os.path.join(QML, "js", "layout.js")
I18N = os.path.join(QML, "js", "i18n.js")
APP_UI = os.path.join(QML, "state", "AppUi.qml")
INFO_LAYER = os.path.join(QML, "panels", "InfoCardLayer.qml")
ASK_OVERLAY = os.path.join(QML, "panels", "AskOverlay.qml")
QRC = os.path.join(QML, "qml.qrc")
IDENT = os.path.join(QML, "js", "identity_table.js")
THEME = os.path.join(QML, "theme", "SgsTheme.qml")

GAME_H = os.path.join(CLIENT, "modules", "game", "include", "game_client.h")
GAME_CPP = os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp")
MAIN_CPP = os.path.join(APP, "main.cpp")
IMAGES = os.path.join(APP, "resources", "images")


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


r = Checker()


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def strip_comments(text):
    """去行注释；保留字符串内的 `image://` 这类内容不受影响（本脚本对图片类判据用原文）。"""
    out = []
    for line in text.splitlines():
        idx = line.find("//")
        if idx >= 0:
            line = line[:idx]
        out.append(line)
    return "\n".join(out)


def code(path):
    return strip_comments(read(path))


g = code(GAME)
ring = code(RING)
seat = code(SEAT)
lay = code(LAYOUT)
hand = code(HAND)
myhero = code(MYHERO)
theme = code(THEME)
hdc = code(HDC)

# ============================================================ 8.1 座位环
print("\n[8.1 座位环与中央表演区（V8-1 / 23 / 24 / 32）]")

r.check("V8-1a/seatW 由 8.1.3 逐 dp 求解（SEAT_W_MAX→MIN 搜索，非写死）",
        "SEAT_W_MAX = 156" in lay and "SEAT_W_MIN = 64" in lay
        and "for (var w = SEAT_W_MAX; w >= SEAT_W_MIN; --w)" in lay)
r.check("V8-1b/官方分区：顶排 + 左侧列 + 右侧列（非一行、非圆周）",
        "function seatPartition" in lay and "nTop" in lay and "nSide" in lay)
r.check("V8-23/stage 为求解禁入矩形（0.36·cw × 0.24·ch，clamp [280,420]×[110,170]）",
        "0.36 * cw" in lay and "0.24 * ch" in lay
        and "280" in lay and "420" in lay and "110" in lay and "170" in lay)
r.check("V8-23b/三级降级链（常规 → stage 缩 0.85 → 强制 seatW_min）",
        "0.85" in lay and "forced: true" in lay and "degraded:" in lay)
joined = g + ring
r.check("V8-23c/无写死 8 人坐标表、无按人数硬分支",
        "seatTable" not in joined and "k7" not in joined and "case 8:" not in joined)
r.check("V8-23d/SeatRing 几何唯一来自 Layout.solveSeatLayout()",
        "Layout.solveSeatLayout(" in ring and "root.layout.seatW" in ring)

r.check("V8-24/座次 (mySeat+i+1)%count（右列自下而上→顶排自右向左→左列自上而下）",
        "(root.mySeat + i + 1) % Math.max(1, root.count)" in ring)
r.check("V8-24b/座位卡恒正立（环内唯一 rotation 为 0，无任何按座次算出的旋转角）",
        # ★2026-11-15 复审：原判据第二条是 `"8.1.2" in read(RING)`——只是「注释里出现过 8.1.2」，
        #   把任意一句提到 8.1.2 的注释都算通过，属查注释假绿。改为「去注释代码里
        #   rotation 恰好出现一次且恒为 0」，并反向禁止任何非零旋转。
        len(re.findall(r"rotation:", ring)) == 1
        and re.search(r"rotation:\s*0\b", ring) is not None
        and "rotation: -" not in ring and "rotation: Math" not in ring)
r.check("V8-32/3–8 人 seatW 一致（求解输入只有视口与人数，无按人数缩放）",
        # ★2026-11-15 复审：原判据 `"count" in ring` 恒真（mySeat / count 到处都是），
        #   `"seatW * k" not in lay` 也几乎撞不上。改为三条实质断言：
        #   ① solveSeatLayout 形参只有 (视口, 人数, 比例, 内边距)，无「按人数」的额外入参；
        #   ② seatW 来自 SEAT_W_MAX→SEAT_W_MIN 的逐 dp 搜索，与 N 无关；
        #   ③ layout.js 里没有任何 `N ===/== 8` 之类的按人数硬分支。
        "function solveSeatLayout(cw, ch, N, ratioHero, padX, padY, gap)" in lay
        and "for (var w = SEAT_W_MAX; w >= SEAT_W_MIN; --w)" in lay
        and re.search(r"\b[NHn]\s*===?\s*[3-8]\b", lay) is None
        and re.search(r"\b(seatW|w)\s*\*\s*\(?\s*(N|n)\s*\)?", lay) is None
        and re.search(r"Layout\.solveSeatLayout\(\s*root\.width,\s*root\.height,\s*"
                      r"root\.count,", ring) is not None)

r.check("V8-27/stage 常驻且挂 StageScene（Ask 收起后立即完整可见）",
        '"sgs.stage"' in g and "StageScene {" in g)
r.check("V8-41/牌堆与弃牌位显「—」，零本地累加",
        "牌堆 —" in g and "弃牌 —" in code(STAGE_SCENE)
        and "deckRemain" not in g)
# ★2026-11-17 第 10 章换落点：evt=20 的解析搬进 fx/EventFxLayer（onMessage → roundChanged），
#   页面只接 onRoundChanged 回填。判据不放宽：仍要求「只认 round_start 的 value」。
_evtfx8 = code(os.path.join(QML, "fx", "EventFxLayer.qml"))
r.check("V8-21/信息条显「第 N 轮」（不显牌堆总数）",
        # ★8.11.9：轮次必须来自 evt=20(round_start) 的 value（root.roundNo），
        #   `roomInfo.round` 在契约里根本不存在（旧实现读它恒得 undefined → 永远第 1 轮）
        '"第 "' in g and "String(root.roundNo)" in g and '" 轮"' in g
        and 'mid === "round_start"' in _evtfx8 and "roundChanged(Number(em.value))" in _evtfx8
        and "function onRoundChanged(n)" in g and "root.roundNo = v;" in g
        and "roomInfo.round" not in g
        and "牌堆 —" in g)

# ============================================================ 8.2 武将框
print("\n[8.2 武将框 / SeatTurnStrip / hover 详情（V8-2 / 25 / 38 / 43 / 44 / 47 / 48）]")

seat_raw = read(SEAT)
myhero_raw = read(MYHERO)
r.check("V8-2a/他人卡有图显图、无图 HeroSilhouette 兜底（同尺寸占位）",
        "image://sgs/hero/" in seat_raw and "HeroSilhouette" in seat_raw
        # ★2026-11-15 第 3 章复审：3.4 明禁 `PreserveAspectCrop`（会裁头），
        #   原判据把禁用项当「必须存在」，方向相反。改为等比填满 + 关缓存，
        #   与 V3-14 / V3-17c 同口径。
        and "PreserveAspectCrop" not in seat_raw
        and "PreserveAspectFit" in seat_raw
        and "cache: false" in seat_raw)
r.check("V8-2b/本人框同上（无图不白屏）",
        "image://sgs/hero/" in myhero_raw and "HeroSilhouette" in myhero_raw)
r.check("V8-2c/勾玉按 maxHp 动态（HpBar 自绘，非写死格数）",
        "HpBar {" in seat and "maxHp:" in seat and "HpBar {" in myhero)
r.check("V8-25a/SeatUnit 8.2.1 归一化锚点：武将图 (0,0.15,1,0.57)",
        "root.height * 0.15" in seat and "root.height * 0.57" in seat)
r.check("V8-25b/身份徽章 (0.79,0.17) 与技能 chips (0.78) 不重叠",
        "root.width * 0.79" in seat and "root.width * 0.78" in seat)
r.check("V8-38/他人技能 chip 常驻只读（不判断能否发动）",
        "root.skills[index].name" in seat and "canUse" not in seat)
r.check("V8-43a/SeatTurnStrip：条 y=0.72H；文字顶 0.025H、高 0.065H；条顶 0.09H（零间距）",
        "root.height * 0.72" in seat and "root.height * 0.025" in seat
        and "root.height * 0.065" in seat and "root.height * 0.09" in seat
        and "root.textH" in seat)
# ★2026-11-15 复审：原判据 `abs((0.025+0.065+0.035)-(0.845-0.72)) < 1e-9` 是**常量自证**
#   （两边都是判据自己写的数字，无论代码怎么写都成立）。改为从 SeatUnit.qml 里把
#   五个量真的读出来，再用读到的值算三段闭合；读不到就算失败。
def _ratio(pat):
    m = re.search(pat, seat)
    return float(m.group(1)) if m else None


_seg = {
    "stripY": _ratio(r'x: 0; y: root\.height \* (0\.72)\b'),
    "stripH": _ratio(r'height: root\.height \* (0\.125)\b'),
    "textY": _ratio(r'objectName: "sgs\.phaseGlowLabel"[\s\S]{0,120}?'
                    r'y: root\.height \* ([\d.]+)'),
    "textH": _ratio(r'readonly property real textH: Math\.max\(1, root\.height \* ([\d.]+)\)'),
    "barY": _ratio(r'SeatTimerBar \{[\s\S]{0,240}?y: root\.height \* ([\d.]+)'),
    "barH": _ratio(r'SeatTimerBar \{[\s\S]{0,600}?Math\.round\(([\d.]+) \* root\.height\)'),
    "infoY": _ratio(r'x: 0; y: root\.height \* (0\.845)\b'),
}
_seg_ok = all(v is not None for v in _seg.values())
if _seg_ok:
    _seg_ok = (abs(_seg["textY"] + _seg["textH"] - _seg["barY"]) < 1e-9      # 文字底 == 条顶
               and abs(_seg["barY"] + _seg["barH"] - _seg["stripH"]) < 1e-9  # 条底 == 条区底
               and abs(_seg["stripY"] + _seg["stripH"] - _seg["infoY"]) < 1e-9)  # 条区底 == 信息带顶
r.check("V8-43c/三段精确闭合（从源码读数）：文字顶+textH==条顶；条顶+条高==条区高；条区底==信息带顶",
        _seg_ok, "读数 %s" % _seg)
r.check("V8-43d/秒数画在阶段文字同行右端，SeatTimerBar 高度恒 0.035H（不额外占高）",
        "sgs.seatStripMeta" in seat
        and re.search(r"Math\.max\(5,\s*Math\.min\(7,\s*Math\.round\(0\.035 \* root\.height\)\)\)",
                      seat) is not None)
r.check("V8-43b/breathGap = clamp(0.025·H, 3, 6)dp 且该区无其它控件",
        "Math.max(3, Math.min(6, Math.round(0.025 * height)))" in seat
        and "breathGap" in seat)
r.check("V8-44a/未补时恒静态满条（totalMs<=0 → 1.0，不显空条）",
        re.search(r"ratio:\s*totalMs\s*>\s*0", code(SEAT_TIMER)) is not None)
r.check("V8-44b/达标态显秒数、暗态静态满条（dimmed 不收缩不显秒）",
        "authoritative" in code(SEAT_TIMER) and "dimmed" in code(SEAT_TIMER)
        and "showSeconds" in code(SEAT_TIMER))
r.check("V8-44c/不用 roomInfo.play_time_sec 冒充 ask 超时（降级链固定）",
        "play_time_sec" not in g)
r.check("V8-44d/阶段文字用「出牌阶段」这类完整阶段名（非短名）",
        'return n.length > 0 ? (n + "阶段") : "—";' in seat)

r.check("V8-47a/数据缺失显「技能资料暂不可用」，不弹空白框",
        "技能资料暂不可用" in hdc and "dataMissing" in hdc)
r.check("V8-47b/hover 200ms 出、移开即收（单一命中区在武将图）",
        "interval: 200" in seat and "hoverDelay" in seat and "hoverLeft" in seat)
r.check("V8-47c/浮层显「N 号位 · 昵称」与技能全文（公开信息 only）",
        "Fmt.cnSeat(Number(root.info.seat) + 1)" in hdc and "nickname" in hdc
        and "skills" in hdc)
r.check("V8-48a/浮层只用 opacity/scale，零 Glow/Blur/ShaderEffect",
        "Behavior on opacity" in hdc and "Behavior on scale" in hdc
        and re.search(r"\b(Glow|Blur|ShaderEffect|OpacityMask|DropShadow)\b", hdc) is None)
r.check("V8-48b/浮层边界翻转（水平换侧 + 垂直夹紧）+ 零进入 stage 禁入矩形",
        # ★2026-11-15 复审：原判据第三条 `"翻转" in read(HDC)` 只是在注释里搜「翻转」二字，
        #   属查注释假绿。改为断言真实求解逻辑：越界或压 stage → 换到座位另一侧；
        #   水平、垂直两端都必须夹在**中央区**内，且 stage 用矩形相交判定。
        "root.stage" in hdc and "info.stage" in hdc
        and "function rectsOverlap(" in hdc
        and re.search(r"if \(x < bx \|\| x \+ root\.cardW > bx \+ root\.sceneW", hdc) is not None
        and "root.preferX < root.anchor.x" in hdc
        and "rectsOverlap(x, root.clampedY, st)" in hdc
        and re.search(r"Math\.max\(bx, Math\.min\(bx \+ root\.sceneW - root\.cardW, x\)\)",
                      hdc) is not None
        and re.search(r"Math\.max\(by, Math\.min\(by \+ root\.sceneH - root\.cardH, y\)\)",
                      hdc) is not None)
r.check("V8-48e/浮层尺寸与夹紧同源：以中央区 centerW/centerH 为基准（8.2.5，非整窗）",
        # ★2026-11-15 复审新增：8.2.5 明写 `w = clamp(0.30·centerW, 220, 340)`、`h ≤ 0.46·centerH`。
        #   原实现注入整窗 `root.width/height` → 1280×800 宽出 22dp、1024×640 宽出 66dp，
        #   且夹紧范围也按整窗算，浮层会被夹到右侧聊天区上。
        "0.30 * root.sceneW" in hdc and "root.sceneH * 0.46" in hdc
        and "property var bounds:" in hdc
        and "readonly property real sceneW: Number(root.bounds.w)" in hdc
        and "readonly property real sceneH: Number(root.bounds.h)" in hdc
        and "merged.bounds = { x: pc.x, y: pc.y," in g
        and "centerArea.width, h: centerArea.height" in g
        and "merged.sceneW = root.width" not in g)
r.check("V8-48c/并发恒 ≤1 个浮层（AppUi 单槽 + InfoCardLayer 只挂一枚）",
        re.search(r"property\s+var\s+heroDetail", code(APP_UI)) is not None
        and code(INFO_LAYER).count("HeroDetailCard {") == 1)

# ============================================================ 8.3 / 8.4
print("\n[8.3 身份标记 / 8.4 装备与判定（V8-3 / 4 / 13）]")

r.check("V8-3/本人恒显；他人未亮显「?」；roleRevealed 或阵亡后锁定真身份",
        "roleLocked" in seat and "roleRevealed" in seat and "alive === false" in seat
        and "revealed: root.roleLocked" in seat
        and "role: root.roleLocked ? Number(root.player.role) : 255" in seat)
ident = code(IDENT)
r.check("V8-28a/身份构成条 badge 数 = 人数（IdTable.composition(seatCount) 展开，非写死）",
        "IdTable.composition(root.seatCount)" in g
        and "role: Number(modelData)" in g
        and "8: { lord: 1, loyal: 2, spy: 1, rebel: 4 }" in ident)
r.check("V8-28b/构成条只显公开配比、不含逐座位身份（零 player.role、零按座位号）",
        "roleComposition()" not in g and "player.role" not in ident
        and "IdTable.summary(root.seatCount)" in g)
r.check("V8-4a/装备槽数据驱动（槽数与徽标取 equipSlots/slotLabel），空槽占位不跳动",
        "slotLabel" in seat and "root.equipSlots.length" in seat
        and "model: 5" not in seat and '["武", "防"' not in seat)
r.check("V8-4b/判定区最多 3 枚 JudgeMark（自绘，不用乐不思蜀图片）",
        "Math.min(root.judgeArea.length, 3)" in seat and "JudgeMark {" in seat)
r.check("V8-13/未知势力兜底（kingdomColor 统一回落灰底，不崩溃）",
        "SgsTheme.kingdomColor(" in seat
        and "return c !== undefined ? c : root.color.disabled;" in theme)
r.check("V8-10a/状态标记五类齐备（横置/翻面/托管/离线/逃跑），他人卡与本人框都接",
        all(("%s: root.player && root.player." % k) in seat
            for k in ("tied", "flipped", "trustee", "offline", "fled"))
        and "StatusMarks {" in seat and "StatusMarks {" in myhero
        and "trustee: root.self && root.self.trustee === true" in myhero)
r.check("V8-15a/chained / flipped 只从 player·self 数据读，不在 QML 本地推断或写回",
        "tied: root.player && root.player.chained === true" in seat
        and "flipped: root.player && root.player.flipped === true" in seat
        and "tied: root.self && root.self.chained === true" in myhero
        and "chained:" not in lay and "chained:" not in ring)

# ============================================================ 8.5 手牌
print("\n[8.5 手牌区（V8-5 / 7 / 26）]")

r.check("V8-26a/8.5.1 溢出：maxStep = cardW+8dp，minStep = round(0.28·cardW)",
        "root.cardW + SgsTheme.dp(8)" in hand and "0.28 * root.cardW" in hand)
r.check("V8-26b/仅 N>N_max 才启用 Flickable 横向滚动（先重叠压缩）",
        "root.n > root.nMax" in hand and "Flickable {" in hand
        and "interactive: root.needScroll" in hand)
r.check("V8-26c/选中牌上浮 12dp 不被裁切（常驻 topReserve + CardFrame 自身上浮）",
        # ★2026-11-15 复审：原判据两个子句都只是 `"topReserve"` 字样，等于同一个词查两遍。
        #   改为「容器留 12dp 常驻空位」+「CardFrame 选中时 y = −12dp」两端对齐。
        "property real topReserve: SgsTheme.dp(12)" in hand
        and "y: root.topReserve + " in hand
        and "y: selected ? -SgsTheme.dp(12) : 0" in code(CARD_FRAME))
r.check("V8-5/可出性只用模型 playable，QML 不自算",
        "model.playable !== false" in hand and "queryLegal" not in hand)
r.check("V8-7/groupId>0 转化组合整组选中",
        "function onHandCardClicked(index, cardId, groupId)" in g
        and "Number(c.groupId ? c.groupId : 0) === g" in g)

# ============================================================ 8.6–8.9
print("\n[8.6–8.9 计时 / Ask / 指示线（V8-6 / 8 / 14 / 34 / 35）]")

r.check("V8-8/Ask 倒计时源自 currentAsk.timeout_ms，超时禁用面板",
        "root.ask.timeout_ms" in g and "askTimedOut = true" in g)
# ★8.7 红线（方案书 8.7 / 2.5 第 6 条 / 8.2.4 E 表）：
#   ① 必须单调钟（QElapsedTimer 系），禁 wall clock；② 所有条共享同一读数；
#   ③ 不得各自起 Timer；④ CountdownBar 仅在 currentAsk.seat == mySeat 时显示。
_gcode = code(GAME) if os.path.isfile(GAME) else g
r.check("V8-8.3/Ask 倒计时走 C++ 单调钟（禁 Date.now 墙钟）",
        "Date.now()" not in _gcode and "SgsMonotonicClock.nowMs()" in _gcode
        and "import Sgs.Core 1.0" in g)
r.check("V8-8.4/同源不重复计时：全页仅一个 200ms Timer 推进读数",
        _gcode.count("interval: 200") == 1
        and "root.askTick += 1" in _gcode
        and "SgsMonotonicClock.nowMs() - root.askStartMs" in _gcode)
r.check("V8-8.5/超时全面失效 + Ask 归属判定（倒计时条 / 选项网格 / 确定取消 三处都要停）",
        # ★2026-11-15 复审补：原判据只查倒计时条 `visible: …!askTimedOut`，
        #   而 AskOverlay 的选项网格仍可点（点了被服务端 10021 拒，玩家看到「没反应」）。
        #   G-03 / 8.7 要求超时后**整个面板**失效，故三处接线必须同时到位。
        # ★S10 第 9 章 D9-11/D9-12 改落点（断言强度未降）：
        #   ① 选将页排除条件从 `Number(root.ask.type) !== 17` 收回到映射表
        #      `AskAnswer.pageHosted(...)`（QML 内零 type 数值分支）；
        #   ② 超时**不再把 ask 置空**（置空则面板根本不渲染，「已超时，系统代答」永远
        #      执行不到 = V9-7b 子串假绿），改用各面板 `timedOut` 入参整体置灰；
        #      因此这里反向断言「ask 下发条件里不得再出现 askTimedOut」。
        "root.askIsMine" in _gcode and "root.askSeatOf === Number(gameClient.mySeat)" in _gcode
        and "visible: root.hasAsk && !root.askTimedOut" in _gcode
        and "!AskAnswer.pageHosted(Number(root.ask.type))" in _gcode
        and re.search(r'ask\s*:\s*\(root\.hasAsk && !root\.askTimedOut', _gcode) is None
        and re.search(r'ask\.type\)\s*!==\s*17', _gcode) is None
        and _gcode.count("enabled: !root.askTimedOut") == 2)
r.check("V8-34a/操作按钮按需创建（sourceComponent，非常住）",
        "sourceComponent:" in g and "root.hasAsk" in g and "root.isMyTurn" in g)
r.check("V8-34b/按钮行在倒计时条下方、水平居中于手牌区",
        "CountdownBar {" in g and "anchors.top: promptCountdown.bottom" in g)
r.check("V8-6/合法目标集合唯一来源 queryLegalTargets()（QML 不自算）",
        # ★2026-11-15 复审：原判据是 `"legalTargets" in g`——同一个词既可能是「源」也
        #   可能是「果」，只要文件里出现过就算通过。改为断言「赋值源就是查询结果」，
        #   并反向禁止 QML 侧自行 push 合法目标。
        "var r = gameClient.queryLegalTargets(String(root.selCardIds[0])) || []" in g
        and "root.legalTargets = out;" in g
        and "legalTargets.push" not in g
        and "root.legalTargets = [" in g)
r.check("V8-14/距离与攻击范围来自 distanceTo()/attackRangeOf()",
        "gameClient.distanceTo(" in g and "gameClient.attackRangeOf(" in g)
r.check("V8-14b/距离胶囊只做展示（≤范围高亮，不做合法性判断）",
        "root.distance <= root.attackRange" in seat)
r.check("V8-35a/指示线：草稿虚线→确认实线→反向 steal / 纯金 tao",
        '"steal"' in code(TARGET_LINE) and '"tao"' in code(TARGET_LINE)
        and "draft" in code(TARGET_LINE))
r.check("V8-35b/指示线不吃鼠标（enabled:false, z:20）",
        "enabled: false" in code(TARGET_LINE) and "z: 20" in code(TARGET_LINE))
r.check("V8-36/中央区出牌计时条 PlayTimerBar 存在并接入",
        os.path.isfile(PLAY_TIMER) and "PlayTimerBar {" in g)
# ★D8-17：8.1.1 信息条若取全宽（centerW-2·padX）会与 8.1.2/8.1.4 的顶排 topY=25
#   正面相撞（实测压 19dp）。判据锁「宽度必须走 layout.js 的让位函数」，
#   且 8.1.4 基准（127/169/25）不得为此改动。
LAYOUT_JS = LAYOUT
_lj = code(LAYOUT) if os.path.isfile(LAYOUT) else ""
r.check("V8-36b/顶部条横向让位：infoBarW = topRowLeft − padX − gap（D8-17）",
        "function topRowLeft(" in _lj and "function infoBarW(" in _lj
        and "topRowLeft(cw, nTop, seatW) - padX - gap" in _lj
        and "Layout.infoBarW(" in g
        # 信息条与计时条都不得再写全宽表达式
        and g.count("Layout.infoBarW(") >= 2
        and "width: parent.width - Layout.padX * 2" not in g)
r.check("V8-36c/8.1.4 基准零改动：stage 中心仍在 (0.50, 0.52)、顶排 topY=padY+0.025·centerH",
        "ch * 0.52 - h * 0.50" in _lj and "padY + 0.025 * ch" in _lj
        and "seatTopInset" not in _lj)

# ============================================================ 8.10 技能区
print("\n[8.10 武将技能展示区（V8-11 / 12 / 40）]")

r.check("V8-11a/SkillRail 数据 heroSkills()+grantedSkills，最多 5 枚 +「⋯」",
        "root.mySkills" in g and "SgsTheme.dp(56)" in g and '"⋯"' in g)
r.check("V8-11b/技能带 id/desc/kind（hover 全文与发动脉冲都需要）",
        "id: String(s.id ? s.id : \"\")" in g and "desc: String(s.desc ? s.desc : \"\")" in g)
r.check("V8-12/技能区不显示可发动自判（无 canUse / 无本地规则）",
        "canUse" not in g and "isSkillPlayable" not in g and "legalSkill" not in g)
r.check("V8-40a/技能发动脉冲由 EVT_SKILL_FIRE(12) 驱动（非 UI 自算）",
        # ★2026-11-17 第 10 章换落点：evt=12 的消费点搬到 fx 层（onSkillFire → skillFired），
        #   页面只接 onSkillFired 回填 firedSkillId / firedSeq。语义未变。
        "function onSkillFire(em)" in _evtfx8 and "skillFired(seat, sid)" in _evtfx8
        and "function onSkillFired(seat, skillId)" in g
        and "firedSkillId" in g and "skillPulse" in seat)
r.check("V8-40b/他人 chip 也接发动脉冲（按下标命中技能 id）",
        "skillChip.sid" in seat and "root.firedSkillId === skillChip.sid" in seat)
r.check("V8-10.2/技能 hover 显中文 desc 全文（全页唯一浮层，不被 PlayStrip 裁切）",
        "sgs.skillTip" in g and "skillTipBody" in g and "skillModel[index].desc" in g)

# ============================================================ 8.11 清单
print("\n[8.11 身份局 UI 元素清单（V8-16 / 17 / 18 / 19 / 20 / 39 / 42）]")

r.check("V8-16/手牌区右侧显「手牌 当前/上限」「范围 N」「需弃 M 张」，超限转 danger（#193 迁自 MyHeroFrame）",
        # ★#193：手牌计数/范围/需弃已从 MyHeroFrame 迁到 GamePage playStrip 右上 Column，
        #   MyHeroFrame 仅保留 handCount/handLimit 属性供 detailInfo；本判据双端断言。
        '"手牌 " + root.myHandCount' in g
        and '"/" + root.myHandLimit' in g
        and '"需弃 " + Number(root.ask.min_choose)' in g
        and '"范围 " + root.myAttackRange' in g
        and "root.myHandCount > root.myHandLimit" in g
        and "SgsTheme.color.textDanger" in g
        and "需弃" not in myhero)
r.check("V8-17/濒死座位暗红描边 + 求桃中文提示",
        "dying" in seat and "求桃" in read(I18N))
r.check("V8-18/AOE 队列逐座位 等待中 / 已响应 / 受伤 / 应答复中",
        all(s in read(AOE) for s in ('"等待中"', '"已响应"', '"受伤"', '"应答复中"')))
r.check("V8-19/主公技代打中文整句（jijiang / hujia 完整句，零裸 key）",
        # ★8.11.7 官方语序是「X 号位（主公）」，且 GamePage.promptLine() 不再给
        #   完整问句叠加阶段前缀（否则整句被污染成「出牌阶段：…：是否响应…」）
        "是否响应 {actor} 号位（主公）的【激将】" in read(I18N)
        and "【护驾】" in read(I18N)
        and 'body.indexOf("是否") === 0' in code(GAME))
r.check("V8-20/奖惩文案「弃置所有牌（惩罚）」",
        "弃置所有牌（惩罚）" in read(I18N))
r.check("V8-39/处理区五态 ENTER/ACTIVE/RESPONSE/RESOLVED/DISCARD + IDLE",
        all(s in read(STAGE_MODEL) for s in
            ('"ENTER"', '"ACTIVE"', '"RESPONSE"', '"RESOLVED"', '"DISCARD"', '"IDLE"')))
r.check("V8-42/动效层不吃鼠标 + 队列上限 32",
        "enabled: false" in g and "queueLimit: 32" in code(STAGE_MODEL))

# ============================================================ 8.12 资源 / 隐私 / 脚本
print("\n[8.12 资源白名单 / 隐私 / 诊断能力]")

bad_img = []
n_img = 0
_visited_dirs = 0
for dirpath, _dirs, files in os.walk(IMAGES):
    rel = os.path.relpath(dirpath, IMAGES).replace("\\", "/")
    _visited_dirs += 1
    for fn in files:
        if fn.lower().endswith((".md",)):
            continue
        n_img += 1
        if not (rel.startswith("heroes") or rel.startswith("cards")):
            bad_img.append("%s/%s" % (rel, fn))
_heroes_dir = os.path.join(IMAGES, "heroes")
_cards_dir = os.path.join(IMAGES, "cards")
r.check("V8-22/resources/images 只有 heroes/** 与 cards/**（无 card_back.png）",
        # ★2026-11-15 复审：`not bad_img` 在目录不存在 / 扫不到任何文件时恒真（空集合假绿）。
        #   补「扫描根与两个白名单目录必须真实存在」的下限——但**不**要求必须有图：
        #   2.6.5 允许美术资源整体缺席（用户后置放入），仓库里只有 README.md 占位是合规的。
        not bad_img and not os.path.exists(os.path.join(IMAGES, "card_back.png"))
        and os.path.isdir(IMAGES) and os.path.isdir(_heroes_dir) and os.path.isdir(_cards_dir)
        and _visited_dirs >= 2,
        "命中: %s / 共 %d 个文件 / 访问 %d 个目录"
        % (bad_img[:4], n_img, _visited_dirs))

ask_seg = read(GAME_CPP)
i0 = ask_seg.find("void GameClient::onAskStatePush")
i1 = ask_seg.find("void GameClient::clearAskState", i0)
ask_body = ask_seg[i0:i1] if i0 >= 0 and i1 > i0 else ""
r.check("V8-46a/AskStatePush 只读 field1..7（零 options / 候选 / 牌 / prompt）",
        ask_body.count("fld_i64(p,") == 7
        and "options" not in ask_body and "hero_candidates" not in ask_body
        and "prompt" not in ask_body)
r.check("V8-46b/askState 只暴露 7 个公开键",
        all(k in ask_body for k in ("askSeq", "deciderSeat", "actorSeat", "askType",
                                    "timeoutMs", "turnSeat", "phaseId")))
r.check("V8-45/座位条接 askState 公开字段（deciderSeat / askType / timeout）",
        "askPub.deciderSeat" in g and "askState" in g and "timerMode" in g)

need_qml = ["SeatRing", "SeatUnit", "SeatTimerBar", "PhaseGlowLabel", "HeroDetailCard",
            "HandArea", "MyHeroFrame", "PlayTimerBar", "AoeFx", "StageModel",
            "StageScene", "TargetLineLayer"]
qrc = read(QRC)
missing = [n for n in need_qml if ("%s.qml" % n) not in qrc]
r.check("V8-1q/第 8 章新组件全部进 qml.qrc（装机运行时能解析）",
        not missing, "缺: %s" % missing)

r.check("V8-1d/诊断开关 --dump-seat-layout / --seat-count 可用于量测",
        "--dump-seat-layout" in read(MAIN_CPP) and "--seat-count" in read(MAIN_CPP))
r.check("V8-31/SeatUnit 预留 replayMode（回放页不出身份推测；完整回放属 12.1）",
        "replayMode" in seat and "replayMode" in ring
        and "visible: !root.replayMode" in seat)

# ============================== 审查补强（8.1.1 / 8.4.1 / 8.6.1 / 8.8.1 / 8.10.3 / 8.11.4 / 8.11.5）
print("\n[审查补强：Ask 浮层职责 / ActionCol 三段 / 濒死 / 回合横幅 / 弃牌统计 / 技能类型]")

ao = code(ASK_OVERLAY)
ao_raw = read(ASK_OVERLAY)
# ★注释里会写「不承载确定/取消/倒计时」这类说明，判据必须查去注释后的代码体
r.check("V8-1e/Ask 浮层只渲染选项（不承载提示文字 / 倒计时 / 确定取消按钮，8.1.1）",
        # ★第 9 章改落点（不放宽）：浮层从「选项网格」升级为「面板宿主」，
        #   显示条件由 hasOptions 改为 hasContent（= 该 type 有专属面板且不在整页承载）。
        #   「不承载提示文字 / 倒计时 / 确定取消」三条原判据保持不变。
        "gameClient.answerAsk(" in ao and "CountdownBar" not in ao
        and "确定" not in ao and "取消" not in ao
        and "visible: root.active && root.hasContent && !root.answered" in ao
        and "readonly property bool hasContent" in ao
        and "root.pageHosted" in ao and "root.panelInfo.center" in ao)
r.check("V8-1f/Ask 浮层几何：中心 (0.5W,0.72H)、clamp 420–680×160–220、遮罩不吃点击",
        "root.width * 0.62" in ao and "root.height * 0.34" in ao
        and "parent.height * 0.72 - height / 2" in ao
        and ao.count("MouseArea") == 0)

r.check("V8-8.1/toolRow 三段：托管小按钮(dp64) → 阶段提示(showPrompt 条件) → 状态小字（#193 无设置快捷钮）",
        '"sgs.actionCol"' in g and "requestToggleTrustee(" in g
        and "id: phaseBox" in g and "root.phaseColor()" in g
        and "visible: root.showPrompt" in g
        and '"等待 " + String(gameClient.turnSeat + 1) + " 号位操作"' in g
        and '"取消托管" : "托管"' in g)
r.check("V8-8.2/ActionCol 不含确定/取消/结束出牌（三者只在 PromptStrip 按钮行按需创建）",
        "actionCol" in g and g.count("结束出牌") >= 1
        and g.find("结束出牌") > g.find("id: promptStrip"))

r.check("V8-43e/SeatTurnStrip 秒数同行显「N s」，降级态不显秒（V8-44 一致）",
        "root.showSeconds" in seat and '"s"' in seat and "sgs.seatStripMeta" in seat)
r.check("V8-25c/StatusMarks 与 RoleBadge 不同锚点（横排 0.24–0.76W、0.43H 起，不压技能/装备）",
        "x: root.width * 0.24; y: root.height * 0.43" in seat
        and "maxMarks: 6" in seat and "root.width * 0.79" in seat
        # ★几何不交叠（原判据只查两个坐标数字存在，而 0.79W/0.78W 恰恰必然重叠）：
        #   RoleBadge 图区内 y=0.02H、边长 0.20W=0.15H → 底边 0.17H；
        #   技能 chips 顶边必须 ≥ 0.17H（本轮下移到 0.21H 留 4dp 余量）。
        and "x: root.width * 0.78; y: root.height * 0.21" in seat)
r.check("V8-4c/判定区收窄到中部 0.24–0.76W（不压势力徽 / 身份徽）",
        "root.width * 0.24" in seat and "root.width * 0.52" in seat)
# ★2026-11-15 复审：原判据只查 `"suitName"/"rankName"/"cardType"` 三个键，且在整个
#   game_client.cpp 里搜（别处出现也算数）——D8-15 要补的正是「5 字段」，少查两个
#   就等于漏掉一半。改为从 `equip` 槽的赋值块里切片，5 键 + 取值来源一起断言。
_cpp = read(GAME_CPP)
_e0 = _cpp.find('cm[QStringLiteral("range")]')
_e1 = _cpp.find('cm[QStringLiteral("cardType")]', _e0)
_eqblk = _cpp[_e0:_e1 + 60] if _e0 >= 0 and _e1 > _e0 else ""
r.check("V8-4.1/equipSlots 补齐 suit / rank / suitName / rankName / cardType（8.4.1 花色点数与范围）",
        all(k in _eqblk for k in ('"suit"', '"rank"', '"suitName"', '"rankName"', '"cardType"'))
        and "int(sp->suit)" in _eqblk and "int(sp->rank)" in _eqblk
        and "int(sp->type)" in _eqblk
        and "sgs::to_string(sp->suit)" in _eqblk and "sgs::to_string(sp->rank)" in _eqblk,
        "equip 槽块长度 %d" % len(_eqblk))

# ★2026-11-17 第 10 章换落点：横幅从 GamePage 内联块搬进 fx/TurnBannerFx.qml，
#   由 EventFxLayer 在 EVT_TURN_CHANGE(1) 且 seat==本人 时 play()。判据不放宽：
#   组件、文案、淡出三件照旧断言，只是落点文件换了；并补反向断言「页面里已不再有」（防止两处并存）。
_banner = code(os.path.join(QML, "fx", "TurnBannerFx.qml"))
_evtfx = code(os.path.join(QML, "fx", "EventFxLayer.qml"))
r.check("V8-6.1/本人回合横幅「你的回合 · X阶段」：出现后自动淡出（≤600ms 入场）",
        '"sgs.turnBanner"' in _banner and "你的回合" in _banner
        and "Behavior on fade" in _banner
        and "bannerFx.play(" in _evtfx
        and '"sgs.turnBanner"' not in g)
r.check("V8-16b/弃牌面板常驻「手牌上限 N · 需弃 M 张（已选 k/M）」（8.11.4）",
        "id: discardStat" in g and "手牌上限 " in g and "需弃 " in g and "已选 " in g
        and "root.discardNeed()" in g and "root.myHandLimit" in g)
r.check("V8-16c/弃牌统计 M 只认 currentAsk.min_choose，N 只认 handLimitOf()（不自算上限）",
        "root.ask.min_choose" in g and "gameClient.handLimitOf(" in g)

r.check("V8-17b/濒死：座位暗红 + 全屏边缘渐晕 + 中央「X 号位濒死，求桃」",
        '"sgs.dyingVignette"' in g and '"sgs.dyingText"' in g
        and "濒死，求桃" in g and "dyingSeat" in g)
r.check("V8-17c/渐晕只用四条半透明矩形（零位图 / 零 Blur / 不吃鼠标），不遮手牌",
        "sgs.dyingVignette" in g and "ShaderEffect" not in g
        and "enabled: false" in g)
r.check("V8-17d/求桃金线 variant:\"tao\" 由 askState.deciderSeat 驱动，不推断求桃顺序",
        # ★2026-11-15 复审：原判据 `"求桃顺序" not in g.replace("不推断求桃顺序", "")` 的
        #   replace 是**死代码**（g 已去注释，那句本身就在注释里），等于什么都没排除。
        #   改为正向断言「tao 变体的两端接线都在」，并反向禁止本地自建求桃队列。
        '"tao"' in g and "pubDeciderSeat" in g and "dyingSeat" in g
        and "求桃顺序" not in g
        and not any(k in g for k in ("taoQueue", "taoOrder", "taoList", "askOrder")))

r.check("V8-11c/技能类型字形：锁定=实心块 / 主公=金菱形 / 触发=空心圆 / 主动=实心三角",
        all(s in seat for s in ('skillChip.skind === "locked"',
                                'skillChip.skind === "triggered"',
                                'skillChip.isLordSkill')))
r.check("V8-11d/获技能虚线描边 +「获·」前缀（8.10.4，纯 Shape 零位图）",
        "strokeStyle: ShapePath.DashLine" in seat and "获·" in seat
        and "granted: true" in g)
r.check("V8-11e/限定 / 觉醒技已发动置灰 +「已」角标，且为纯本地态（usedSkills 不上传）",
        "root.usedSkills[skillChip.sid]" in seat and "root.usedSkills = outer" in g
        and '"已"' in seat and "markSkillUsed(" in g)
r.check("V8-11f/本人与座位环共用同一 usedSkills 表（seatUsedSkills 注入链完整）",
        "seatUsedSkills" in ring and "seatUsedSkills: root.usedSkills" in g
        and "usedSkills: root.seatUsedSkills" in ring)

# ============================================================ 汇总
print("\n" + "=" * 72)
print("TOTAL passed=%d failed=%d" % (r.passed, r.failed))
print("=" * 72)
raise SystemExit(0 if r.failed == 0 else 1)
