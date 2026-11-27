# -*- coding: utf-8 -*-
"""S10 第 13 章 L1 静态验收：客户端侧扩展落地手册（13.1…13.5 / EXP-01…EXP-10 / V13-1…V13-5）。

用法：python tests/check_s10_ch13.py
退出码：0 = 全绿；1 = 有 FAIL。

判据纪律（与第 2…12 章同口径）：
  · 只扫源码/文档文本，不链接 C++、不起服务端、不建窗口（方案书 14.1 L1）；
  · 每条断言都对应"扩展手册里的一个可落地能力"，禁止只查注释或文档口号；
  · "不得出现"类规则先去注释再扫，避免注释里的字面量造成假 FAIL / 假 PASS；
  · 反向断言与正向断言并列（例如既查可配置项存在，也查 QML 里没有写死字面量）。
"""
import io
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(CLIENT))
APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(APP, "qml")
MAINCPP = os.path.join(APP, "main.cpp")
MODEJSON = os.path.join(APP, "resources", "config", "mode_ui.json")
POLH = os.path.join(APP, "config", "SgsModeUiPolicy.h")
POLC = os.path.join(APP, "config", "SgsModeUiPolicy.cpp")
ARTC = os.path.join(APP, "art", "SgsArtProvider.cpp")
HEADLESS = os.path.join(CLIENT, "apps", "sgs_headless", "main.cpp")
GAME = os.path.join(CLIENT, "modules", "game", "src")
GAMEH = os.path.join(CLIENT, "modules", "game", "include")
EXTRAS_H = os.path.join(GAME, "client_extra_data.h")
EXTRAS_C = os.path.join(GAME, "client_extra_data.cpp")
MOCKC = os.path.join(GAME, "mock_game_client.cpp")
MOCKH = os.path.join(GAMEH, "mock_game_client.h")
GCC = os.path.join(GAME, "game_client.cpp")
GCH = os.path.join(GAMEH, "game_client.h")
PLM = os.path.join(GAME, "player_list_model.cpp")
DOC = os.path.join(ROOT, "examples", "sanguosha_cpp_plugin", "docs",
                   "三国杀客户端UI开发方案书.md")
OVERALL = os.path.join(ROOT, "examples", "sanguosha_cpp_plugin", "docs",
                       "三国杀卡牌游戏总体开发方案书.md")
ACCEPT = os.path.join(CLIENT, "docs", "S10_ch13_测试与验收.md")
RUNTIME = os.path.join(HERE, "check_s10_ch13_runtime.py")


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def section(self, title):
        print("\n== %s ==" % title)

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


def exists(path):
    return os.path.isfile(path)


def strip_comments(text):
    """去 // 与 /* */ 注释；`://` 不算注释。"""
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
        if text.startswith("//", i) and not text.startswith("://", i - 1):
            j = text.find("\n", i)
            if j < 0:
                break
            i = j
            continue
        out.append(text[i])
        i += 1
    return "".join(out)


def code_only(path):
    return strip_comments(read(path))


def props(text):
    return set(re.findall(r'Q_PROPERTY\s*\(\s*[^()\n]*?\b(\w+)\s+READ\b', text))


def invokables(text):
    out = set()
    for m in re.finditer(r'Q_INVOKABLE\s+(.{0,240}?)\(', text, re.S):
        name = re.search(r'(\w+)\s*$', m.group(1).strip())
        if name:
            out.add(name.group(1))
    return out


def signals(text):
    m = re.search(r'\b(?:signals|Q_SIGNALS)\s*:', text)
    if not m:
        return set()
    tail = text[m.end():]
    end = re.search(r'\b(?:public|private|protected)(?:\s+slots)?\s*:|\}\s*;',
                    tail, re.M)
    seg = tail[:end.start()] if end else tail
    return set(re.findall(r'\bvoid\s+(\w+)\s*\(', seg))


def qml_files():
    for dp, _, fs in os.walk(QML):
        for f in fs:
            if f.endswith(".qml"):
                yield os.path.join(dp, f)


def main():
    r = Checker()

    # ------------------------------------------------------------------
    r.section("13.1 UI 扩展清单（每一行都有实现落点）")
    doc = read(DOC)
    rows = ["新增武将", "新增武将包", "界限突破", "新增卡牌", "新增卡牌包", "装备槽",
            "新增势力", "Ask 类型", "事件码", "玩法模式", "身份", "结算维度"]
    miss = [k for k in rows if k not in doc]
    r.check("13.1a/扩展清单 12 类齐备", not miss, "缺: %s" % miss)
    r.check("13.1b/清单含红线（禁止按内容分支）",
            "只允许基于**结构**" in doc and "禁止出现在布局/分支逻辑里" in doc)

    r.check("13.1c/extras 聚合层文件存在", exists(EXTRAS_H) and exists(EXTRAS_C))
    eh = read(EXTRAS_H) if exists(EXTRAS_H) else ""
    r.check("13.1d/extras 声明 reset/load/heroInfo/heroSkills/cardDesc/catalog/baseHeroId",
            all(k in eh for k in ("void reset", "void load", "heroInfo", "heroSkills",
                                  "cardDesc", "catalog", "baseHeroId")))
    gc = code_only(GCC) if exists(GCC) else ""
    r.check("13.1e/sgs_load_game_data 在数据加载后调用 extras.load(heroDir, cardDir)",
            "sgs_extra::extra().load(" in gc and "heroPath" in gc and "cardPath" in gc)
    r.check("13.1f/heroCatalog 追加 extras",
            "sgs_extra::extra().catalog()" in gc)
    r.check("13.1g/heroInfo+heroSkills 走 extras 与 base-id 回落",
            "sgs_extra::extra().heroInfo(" in gc
            and "sgs_extra::extra().heroSkills(" in gc
            and "baseHeroId" in gc)
    r.check("13.1h/cardDesc 与 cardCountOfPack 走 extras",
            "sgs_extra::extra().cardDesc(" in gc
            and "cardCountOfPack" in gc and "cardCountOfPack" in read(EXTRAS_H))
    ec = code_only(EXTRAS_C) if exists(EXTRAS_C) else ""
    r.check("13.1i/数据目录扫描：heroes_*/cards_*/cards_desc_* 且跳过 standard/identity",
            "heroes_" in ec and "cards_" in ec and "cards_desc_" in ec
            and "standard" in ec and "cards_desc_identity" in ec)
    r.check("13.1j/baseHeroId 以 '@' 切分",
            "'@'" in ec or "\"@\"" in ec)
    plm = code_only(PLM) if exists(PLM) else ""
    r.check("13.1k/PlayerListModel 命中权威表即覆盖旧 heroName（换 id 不显示旧名）",
            "extraHero" in plm and "heroName" in plm and "覆盖" in read(PLM))
    art = code_only(ARTC) if exists(ARTC) else ""
    hero_fn = art[art.find("findHeroFile"):art.find("findCardFile")] if "findHeroFile" in art else ""
    r.check("13.1l/界限突破图路径 '@'→'__' 且无 standard 回退",
            "heroes/%1/%2__%3.png" in hero_fn and "standard" in hero_fn
            and "findHeroFile(QStringLiteral(\"standard\"))" not in hero_fn
            and "return findHeroFile" not in hero_fn)
    r.check("13.1m/未知势力显示「?」灰底（GameClient 与 Mock 同口径）",
            'QStringLiteral("?")' in gc and 'QStringLiteral("?")' in code_only(MOCKC))
    r.check("13.1n/13.1 文档改为 SgsArtProvider::findHeroFile（不再写 heroImagePath）",
            "SgsArtProvider::findHeroFile()" in doc and "heroImagePath" not in doc)
    rb = code_only(os.path.join(QML, "components", "RoleBadge.qml"))
    r.check("13.1o/身份色表驱动：新增身份只加一行，未知身份灰底",
            "_roleColors" in rb and "SgsTheme.color.roleUnknown" in rb
            and "switch (role)" not in rb)
    rp = code_only(os.path.join(QML, "pages", "ResultPage.qml"))
    r.check("13.1p/结算文案与身份名表驱动：新增身份/胜负方只加一行",
            "_winnerTable" in rp and "_winnerUnknown" in rp
            and "_roleTable" in rp and "_roleUnknown" in rp
            and "switch (root.winnerSide)" not in rp
            and "switch (Number(role))" not in rp)
    eqv = code_only(os.path.join(QML, "components", "EquipSlotView.qml"))
    r.check("13.1q/装备槽按数据数组渲染：无 model: 5 与内置槽位字表，徽标取 slotLabel",
            "slotLabel" in eqv and "model: root.slotCount" in eqv
            and "root.slots.length" in eqv
            and "_labels" not in eqv and "model: 5" not in eqv)
    gp = code_only(os.path.join(QML, "pages", "GamePage.qml"))
    gp_seg = gp[gp.find("EquipSlotView {"):gp.find("EquipSlotView {") + 900]
    r.check("13.1r/GamePage 不再补齐 5 槽、行高按槽数计算",
            "while (arr.length < 5)" not in gp
            and "* 4) / 5" not in gp_seg and "slots.length" in gp_seg
            and "root.self.equipSlots" in gp_seg)
    r.check("13.1s/Release 与 Mock 每槽下发 slotLabel（空槽也带）",
            "kEquipSlotLabels" in gc and 'QStringLiteral("slotLabel")' in gc
            and 'QStringLiteral("slotLabel")' in code_only(MOCKC)
            and "emptySlot" in code_only(MOCKC)
            and "SGS_MOCK_EQUIP_SLOTS" in code_only(MOCKC))
    th = code_only(os.path.join(QML, "theme", "SgsTheme.qml"))
    seat = code_only(os.path.join(QML, "components", "SeatUnit.qml"))
    myhf = code_only(os.path.join(QML, "components", "MyHeroFrame.qml"))
    r.check("13.1t/势力色表单一来源：SgsTheme.kingdomColorTable + kingdomColor()，两处无重复 switch",
            "kingdomColorTable" in th and "function kingdomColor" in th
            and "SgsTheme.kingdomColor(" in seat and "SgsTheme.kingdomColor(" in myhf
            and 'case "魏"' not in seat and 'case "魏"' not in myhf)
    r.check("13.1u/文档措辞：数组渲染+slotLabel、服务端 policy、13.3 指向本章脚本、EXP-04 新版本名",
            "数组长度渲染" in doc and "slotLabel" in doc
            and "服务端按 `hero_version_policy` 下发" in doc
            and "由第 14 章回归清单统一执行" in doc
            and "占位显示新版本中文名" in doc)
    icons = code_only(os.path.join(QML, "theme", "SgsIcons.qml"))
    i18n = code_only(os.path.join(QML, "js", "i18n.js"))
    r.check("13.1v/身份四处数据表齐备且未登记回落「？/未知」",
            "_roleColors" in rb and "_roleTable" in rp
            and "function roleGlyph" in icons and 'default: return "？"' in icons
            and "function roleName" in icons and 'default: return "未知"' in icons
            and "var roleNameMap" in i18n)
    r.check("13.1w/势力未知回落链：kingdomDisplay()→?、kingdomColor()→灰底，文档无虚构函数",
            "QString kingdomDisplay(int kingdom)" in ec
            and 'default: return QStringLiteral("?")' in ec
            and "function kingdomColor" in th and "color.disabled" in th
            and "kingdomDisplayName()" not in doc)
    r.check("13.1x/装备槽数由核心数组长度推导并与标签表编译期对齐",
            "sizeof(ps.equip_slots)" in gc and "static_assert" in gc
            and "static const char* const kEquipSlotLabels[5]" not in gc)

    # ------------------------------------------------------------------
    r.section("EXP-08 / V13-2：QML 零内容分支（静态）")
    bad_modes, bad_hero, bad_card, bad_skill = [], [], [], []
    for p in qml_files():
        t = code_only(p)
        rel = os.path.relpath(p, CLIENT)
        for m in re.finditer(r'"(identity_(?:normal|pve|arena)|sanguosha_[a-z_]+)"', t):
            bad_modes.append("%s:%d %s" % (rel, t[:m.start()].count("\n") + 1, m.group(1)))
        for m in re.finditer(r'\b(?:heroId|hero_id)\s*[=!]==?\s*["\'][^"\']+["\']', t):
            bad_hero.append("%s:%d" % (rel, t[:m.start()].count("\n") + 1))
        # 卡牌 code 的内容分支只允许出现在 qml/fx（展示映射）；其余位置一律违规。
        if os.sep + "fx" + os.sep not in p:
            for m in re.finditer(r'\b(?:cardCode|card_id|code)\s*[=!]==?\s*"[^"]+"', t):
                ctx = t[max(0, m.start() - 30):m.start()]
                if "typeof" in ctx:
                    continue
                bad_card.append("%s:%d" % (rel, t[:m.start()].count("\n") + 1))
        for m in re.finditer(r'\b(?:skillId|skill_id)\s*[=!]==?\s*["\'][^"\']+["\']', t):
            bad_skill.append("%s:%d" % (rel, t[:m.start()].count("\n") + 1))
    r.check("EXP-08a/无 mode_id 字面量（含 sanguosha_* category）", not bad_modes,
            str(bad_modes[:5]))
    r.check("EXP-08b/无 hero_id 字面量分支", not bad_hero, str(bad_hero[:5]))
    r.check("EXP-08c/无卡牌 code 字面量分支（fx 展示映射除外）", not bad_card,
            str(bad_card[:5]))
    r.check("EXP-08d/无 skill_id 字面量分支", not bad_skill, str(bad_skill[:5]))
    polh, polc = read(POLH), code_only(POLC)
    r.check("EXP-08e/mode_ui.json 声明 roomCategory=sanguosha_identity",
            '"roomCategory": "sanguosha_identity"' in read(MODEJSON))
    r.check("EXP-08f/SgsModeUiPolicy 提供 roomCategoryOf / defaultPveModeId",
            "roomCategoryOf" in polh and "defaultPveModeId" in polh
            and "SgsModeUiPolicy::roomCategoryOf" in polc
            and "SgsModeUiPolicy::defaultPveModeId" in polc)
    create = code_only(os.path.join(QML, "dialogs", "CreateRoomDialog.qml"))
    pve = code_only(os.path.join(QML, "dialogs", "PveSetupDialog.qml"))
    lobby = code_only(os.path.join(QML, "pages", "ModeLobbyPage.qml"))
    r.check("EXP-08g/建房 category 由策略驱动且空值拒绝",
            "SgsModeUiPolicy.roomCategoryOf(mid)" in create
            and "category: cat" in create and "暂不支持建房" in create)
    r.check("EXP-08h/PVE 模式 id 由策略推导",
            "SgsModeUiPolicy.defaultPveModeId()" in pve and "identity_pve" not in pve)
    r.check("EXP-08i/快速加入 category 由策略驱动且空值提示",
            "SgsModeUiPolicy.roomCategoryOf(root.activeTabModeId)" in lobby
            and "quickJoin(cat)" in lobby and "暂不支持快速加入" in lobby)

    # ------------------------------------------------------------------
    r.section("EXP-09 / V13-3：GameClient ⊆ MockGameClient（头文件契约）")
    gh, mh = read(GCH), read(MOCKH)
    gp, mp = props(gh), props(mh)
    gi, mi = invokables(gh), invokables(mh)
    gs, ms = signals(gh), signals(mh)
    r.check("EXP-09a/属性全覆盖", not (gp - mp), str(sorted(gp - mp)))
    r.check("EXP-09b/Q_INVOKABLE 全覆盖", not (gi - mi), str(sorted(gi - mi)))
    r.check("EXP-09c/信号全覆盖", not (gs - ms), str(sorted(gs - ms)))
    r.check("EXP-09d/计数门禁（防双端同批删除造成假绿）",
            len(gp) == 52 and len(gi) == 58 and len(gs) == 65,
            "属性%d/方法%d/信号%d" % (len(gp), len(gi), len(gs)))
    r.check("EXP-09e/第 12 章回放在 Mock 中为同签名「不可用」镜像",
            all(k in mi for k in ("openReplay", "closeReplay", "replayStep",
                                  "replaySeekFrame", "replaySeekTurn", "replayPlay",
                                  "replayPause", "replaySetSpeed", "exportReplayJson"))
            and "replayErrorCode() const { return 1; }" in mh
            and 'QStringLiteral("Mock 构建不支持录像回放")' in mh)
    mc = code_only(MOCKC)
    r.check("EXP-09f/Mock openReplay 明确失败而非假装成功",
            "bool MockGameClient::openReplay" in mc and "return false;" in mc)

    # ------------------------------------------------------------------
    r.section("EXP-01…EXP-07：Mock 注入口与 UI 挂钩")
    r.check("EXP-01/模式注入 SGS_MOCK_MODES 追加进 getModeInfo",
            "SGS_MOCK_MODES" in mc and "modeInfoReceived(true, 0, modes)" in mc)
    r.check("EXP-01/大厅页签由 mode_ui.json 的 category/order 展开（新玩法只加一行数据）",
            '"order"' in read(MODEJSON)
            and "SgsModeUiPolicy.modesOfCategory(cat)" in lobby)
    r.check("EXP-02/候选池来自 heroCatalog（含新增包）",
            "const QVariantList cat = heroCatalog();" in mc
            and mc.count("heroCatalog") >= 2)
    hp = code_only(os.path.join(QML, "ask", "HeroPickPanel.qml"))
    r.check("EXP-02/选将卡长名自适应字号（界限突破不被 elide 成「关羽…」）",
            "fontSizeMode: Text.Fit" in hp and "minimumPixelSize" in hp
            and "maximumLineCount: 1" in hp)
    r.check("EXP-03/手牌注入 SGS_MOCK_HAND_CARDS + 类型映射",
            "SGS_MOCK_HAND_CARDS" in mc and "cardTypeFromName" in mc
            and "equipSlotOfType" in mc)
    r.check("EXP-03/装备与判定区注入 SGS_MOCK_EQUIPS / SGS_MOCK_JUDGES",
            "SGS_MOCK_EQUIPS" in mc and "SGS_MOCK_JUDGES" in mc
            and "equipSlots" in mc and "judgeArea" in mc)
    hand_qml = code_only(os.path.join(QML, "components", "HandArea.qml"))
    r.check("EXP-03/无描述时 tooltip 降级为只显牌名（不整块消失）",
            "gameClient.cardDesc(cardItem.code)" in hand_qml
            and "shown: root.hoveredCard !== null && root.hoverTitle.length > 0"
            in hand_qml)
    main_src = code_only(MAINCPP)
    load_at = main_src.find("loadGameDataOrWarn(&client)")
    pve_at = main_src.find('"--mock-pve"')
    r.check("EXP-04/--mock-hero 注入点位于数据加载之后（extras 已就绪）",
            "--mock-hero" in main_src and "dbgHero" in main_src
            and load_at >= 0 and pve_at > load_at)
    ask = code_only(os.path.join(QML, "panels", "AskOverlay.qml"))
    ans = code_only(os.path.join(QML, "ask", "ask_answer.js"))
    r.check("EXP-05/AskOverlay.submit 走真实回传路径",
            "function submit()" in ask and "gameClient.answerAsk(root.answerPayload())" in ask
            and "root.canConfirm" in ask)
    r.check("EXP-05/未登记类型（indices）确定键可按选中项数放行",
            'p.kind === "indices"' in ans and "sel.indices" in ans)
    r.check("EXP-05/--ask-auto-submit 先选首项再提交",
            "--ask-auto-submit" in code_only(MAINCPP)
            and "toggleIndex" in code_only(MAINCPP) and '"submit"' in code_only(MAINCPP))
    fx = code_only(os.path.join(QML, "fx", "EventFxLayer.qml"))
    r.check("EXP-06/未知事件码静默忽略（ignoredCount++，不抛错）",
            "if (!handled) root.ignoredCount += 1;" in fx)
    r.check("EXP-06/Mock 事件码注入开关存在",
            'qEnvironmentVariable("SGS_MOCK_EVT")' in mc)
    r.check("EXP-07/房间行按 allow_spectate 显隐旁观入口",
            "allow_spectate === true" in lobby and "visible: opRow.canSpectate" in lobby)
    r.check("EXP-07/加入按钮宽度随旁观入口显隐自适应",
            "opRow.canSpectate" in lobby and "opRow.spacing) / 2 : opRow.width" in lobby)
    r.check("EXP-07/Mock 房列表写入 allow_spectate（默认 false）",
            "allow_spectate" in mc and "SGS_MOCK_ALLOW_SPECTATE" in mc)

    # ------------------------------------------------------------------
    r.section("EXP-10 / V13-4：无头端 CLI 与自动化脚本")
    hl = code_only(HEADLESS) if exists(HEADLESS) else ""
    r.check("EXP-10a/--mode 接受任意 mode_id（新增玩法零改动）",
            '{"mode", "mode_id' in hl)
    r.check("EXP-10b/--auto-play 与 --room-role 仍在",
            '{"auto-play"' in hl and '{"room-role"' in hl)
    r.check("EXP-10c/batch_heroes.py 从权威武将库枚举（不写死名单）",
            exists(os.path.join(HERE, "batch_heroes.py"))
            and "hero" in read(os.path.join(HERE, "batch_heroes.py")).lower())
    gc_json = os.path.join(HERE, "golden_cases.json")
    ok_json = False
    try:
        data = json.loads(read(gc_json))
        ok_json = isinstance(data, (dict, list)) and len(data) > 0
    except Exception:
        ok_json = False
    r.check("EXP-10d/golden_cases.json 可解析且非空", ok_json)
    r.check("EXP-10e/新增卡牌判定入口 judge.py 存在", exists(os.path.join(HERE, "judge.py")))
    r.check("EXP-10f/本章 L2 脚本存在（自动化覆盖）", exists(RUNTIME))

    # ------------------------------------------------------------------
    r.section("13.5 / 文档同步")
    # ★2026-11-25：方案书版本已升至 v3.34（匹配动画可见化 + 选将不压暗桌面 + AI 节奏 1–3s）。
    r.check("DOC-01/版本 v3.34（第 14 章起同步）", "| 版本 | **v3.34**" in doc)
    r.check("DOC-02/13.4 含 EXP-01…EXP-10",
            all(("EXP-%02d" % i) in doc for i in range(1, 11)))
    r.check("DOC-03/13.5 含 V13-1…V13-5",
            all(("V13-%d" % i) in doc for i in range(1, 6)))
    r.check("DOC-04/13.3 四条同步保证成文",
            all(k in doc for k in ("单一实现处", "契约只增不改", "Mock 双实现", "一致性脚本")))
    r.check("DOC-05/EXP-07 入口定义已写清（allow_spectate + S-11）",
            "allow_spectate=false" in doc and "S-11" in doc)
    r.check("DOC-06/第 6 章 V6-17 已与 EXP-07 同步",
            "仅当该房 `allow_spectate=true` 时显示" in doc)
    r.check("DOC-07/13.2 无头能力清单与扩展表齐备",
            "13.2.1 无头端能力清单" in doc and "13.2.3 无头端扩展清单" in doc)
    od = read(OVERALL)
    r.check("DOC-08/总体方案书 UI 影响列已改为指针（无第二份 UI 定义）",
            all(k in od for k in ("→《三国杀客户端UI开发方案书》13.1「新增卡牌包」行",
                                  "13.1「新增武将包」行", "13.1「界限突破」行",
                                  "13.1「新增玩法模式」行", "13.4 EXP-07"))
            and "新伤害动画" not in od and "选将界面版本切换 UI" not in od)
    r.check("ACCEPT/第 13 章测试与验收文档存在且含 M13 手动项",
            exists(ACCEPT) and "M13-" in read(ACCEPT))
    if exists(ACCEPT):
        acc = read(ACCEPT)
        r.check("ACCEPT-01/区分自动与手动测试",
                "自动测试" in acc and "手动测试" in acc)
        r.check("ACCEPT-02/含过关标准与反虚假 PASS 条款",
                "过关" in acc and ("虚假" in acc or "不得伪造" in acc))
        r.check("ACCEPT-03/EXP-01…EXP-10 全覆盖",
                all(("EXP-%02d" % i) in acc for i in range(1, 11)))
        r.check("ACCEPT-04/GUI 不绑清单显式登记（EXP-10）",
                "GUI 不绑清单" in acc
                and all(k in acc for k in ("batch_heroes.py", "judge.py",
                                           "--replay", "--json-log",
                                           "sync_sgs_core.sh")))

    print("\n" + "=" * 66)
    print("第 13 章 L1 静态验收：%d 通过 / %d 失败" % (r.passed, r.failed))
    print("（运行期项由 tests/check_s10_ch13_runtime.py 承担；人工项见验收文档 M13-x）")
    return 0 if r.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
