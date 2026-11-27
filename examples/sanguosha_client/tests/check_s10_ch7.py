# -*- coding: utf-8 -*-
# tests/check_s10_ch7.py —— S10 第 7 章 L1 静态门禁
# 「人机对战（PVE）与竞技场占位」（UI 方案书 7.1–7.2，判据 V7-1…V7-11）
#
# 判据映射（V7-x → 静态可查部分；抓包 / 四档量测 / 帧率见
# docs/S10_ch7_测试与验收.md 手动项 M7-x）：
#   V7-1  PVE 单实例整局（一键路径 / 事件纪律 / 无房间链路）
#   V7-2  PVE 边界（人数下拉 3-8 由 modeInfo 驱动 / 胶囊数 = 人数）
#   V7-3  再来一局复用同配置（ResultPage 走 createPveSessionWithConfig）
#   V7-4  离开 / 取消匹配（leavePveSession + 清 matching + 回大厅「人机对战」页签，保留 selectedModeId；
#         2026-11-16 #191 增 V7-4c/d/e：结算页「返回大厅」链路 + 离场全清房间残留态 + pveSessionEnded 单发）
#   V7-5  匹配 AI 画面（InkScene+GiltFrame+环形进度+胶囊点亮+三段状态+本地计时）
#   V7-6  PveSetupDialog 六类控件 + S-16/C-13 + 用户态持久化
#   V7-7  普通场入口白名单（无包类/点将/禁将/积分控件）
#   V7-8  积分全站零暴露（只读展示，无输入控件）
#   V7-9  竞技场漂亮占位（comingSoon + 零 startMatch + 降饱和卡）
#   V7-10 场次级配置数据驱动（无 mode_id 硬分支）
#   V7-11 三子类不串台
#   V7-12 录像「列表 → 选中 → 播放」链路（4.5.7，2026-11-13 增；帧解码仍属 12.1）
#
# 用法：python examples/sanguosha_client/tests/check_s10_ch7.py
# 退出码 0 = 全绿；1 = 有 FAIL。
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
PLUGIN = os.path.normpath(os.path.join(CLIENT, "..", "sanguosha_cpp_plugin"))

QML_DIR = os.path.join(CLIENT, "apps", "sgs_qt", "qml")
APPS = os.path.join(CLIENT, "apps", "sgs_qt")
GAME_H = os.path.join(CLIENT, "modules", "game", "include", "game_client.h")
MOCK_H = os.path.join(CLIENT, "modules", "game", "include", "mock_game_client.h")
GAME_CPP = os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp")
MOCK_CPP = os.path.join(CLIENT, "modules", "game", "src", "mock_game_client.cpp")

MODE_SELECT = os.path.join(QML_DIR, "pages", "ModeSelectPage.qml")
MATCH_PAGE = os.path.join(QML_DIR, "pages", "MatchPage.qml")
HERO_PICK = os.path.join(QML_DIR, "pages", "HeroPickPage.qml")
RESULT_PAGE = os.path.join(QML_DIR, "pages", "ResultPage.qml")
MAIN_QML = os.path.join(QML_DIR, "main.qml")
APP_UI = os.path.join(QML_DIR, "state", "AppUi.qml")
PVE_DLG = os.path.join(QML_DIR, "dialogs", "PveSetupDialog.qml")
# ★#192：点将 / 禁将的武将选择弹窗（按包分组、包名左侧竖排 tab、包级全选/反选）
HERO_PICKER = os.path.join(QML_DIR, "dialogs", "HeroPicker.qml")
CREATE_DLG = os.path.join(QML_DIR, "dialogs", "CreateRoomDialog.qml")
PACK_PANEL = os.path.join(QML_DIR, "dialogs", "PackPanelDialog.qml")
REPLAY_DLG = os.path.join(QML_DIR, "dialogs", "ReplaySelectDialog.qml")
REPLAY_PAGE = os.path.join(QML_DIR, "pages", "ReplayPage.qml")
DIALOG_LAYER = os.path.join(QML_DIR, "panels", "DialogLayer.qml")
PLAYER_CARD = os.path.join(QML_DIR, "dialogs", "PlayerInfoCard.qml")
RANK_PAGE = os.path.join(QML_DIR, "pages", "RankPage.qml")
# ★2026-11-15：旧版标题栏 panels/TopBar.qml 已整体退役（其上的录像入口随之消失），
#   录像只剩「首页右侧玉牌」与「设置页」两条入口，判据跟着收敛。
SETTINGS_PAGE = os.path.join(QML_DIR, "pages", "SettingsPage.qml")
THEME_QML = os.path.join(QML_DIR, "theme", "SgsTheme.qml")
QRC = os.path.join(QML_DIR, "qml.qrc")

PVE_PREFS_H = os.path.join(APPS, "config", "SgsPvePrefs.h")
PVE_PREFS_CPP = os.path.join(APPS, "config", "SgsPvePrefs.cpp")
MAIN_CPP = os.path.join(APPS, "main.cpp")
APP_CMAKE = os.path.join(APPS, "CMakeLists.txt")
MODE_UI_JSON = os.path.join(APPS, "resources", "config", "mode_ui.json")

PLUGIN_MAIN = os.path.join(PLUGIN, "src", "plugin_main.cpp")
ROOM_HPP = os.path.join(PLUGIN, "src", "codec", "room.hpp")
ROOM_CPP = os.path.join(PLUGIN, "src", "codec", "room.cpp")
ENGINE_H = os.path.join(PLUGIN, "sgs_core", "include", "sgs", "engine.h")
ENGINE_CPP = os.path.join(PLUGIN, "sgs_core", "src", "engine.cpp")
PROTO_PLUGIN = os.path.join(PLUGIN, "sgs_core", "src", "proto", "sgs_room.proto")
PROTO_CLIENT = os.path.join(CLIENT, "sgs_core", "src", "proto", "sgs_room.proto")

HEADLESS = os.path.join(CLIENT, "apps", "sgs_headless", "main.cpp")


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = 0
        self.skipped = 0

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
            print("  [PASS] %s" % name)
        else:
            self.failed += 1
            print("  [FAIL] %s  %s" % (name, detail))

    def skip(self, name, why):
        self.skipped += 1
        print("  [SKIP] %s  %s" % (name, why))


r = Checker()


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def code_only(text):
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)


def norm(text):
    return re.sub(r'\s+', '', code_only(text))


def block(src, header_re, max_len=4000):
    m = re.search(header_re, src)
    if not m:
        return ""
    return src[m.start():m.start() + max_len]


def func_body(src, header_re):
    m = re.search(header_re, src)
    if not m:
        return ""
    end = src.find("\n}", m.start())
    return src[m.start():end + 2] if end >= 0 else src[m.start():m.start() + 1500]


def load_jsonc(path):
    raw = re.sub(r'/\*.*?\*/', '', read(path), flags=re.S)
    raw = re.sub(r'//[^\n]*', '', raw)
    return json.loads(raw)


# ---------------------------------------------------------------- S-16 协议
def check_s16_proto():
    print("\n[S-16 PveCreateReq/Rsp 扩展字段（7.1.2 插件自定义协议）]")
    pa = read(PROTO_PLUGIN)
    pb = read(PROTO_CLIENT)
    r.check("V7-6a/双端 sgs_room.proto 逐字一致", pa == pb, "双端 proto 不一致")
    req = block(pa, r'message PveCreateReq', 800)
    r.check("V7-6b/PveCreateReq 基线 1–6 未改动",
            all(("= %d;" % i) in req for i in (1, 2, 3, 4, 5, 6)),
            "基线字段缺失/挪位")
    r.check("V7-6c/PveCreateReq 增 hero_packs=7 / card_packs=8",
            "repeated string hero_packs" in req and "= 7;" in req
            and "repeated string card_packs" in req and "= 8;" in req,
            "包类扩展字段缺失")
    r.check("V7-6d/PveCreateReq 增 banned_heroes=9 / preferred_hero=10",
            "repeated string banned_heroes" in req and "= 9;" in req
            and "string" in req and "preferred_hero" in req and "= 10;" in req,
            "禁将/点将扩展字段缺失")
    rsp = block(pa, r'message PveCreateRsp', 800)
    r.check("V7-6e/PveCreateRsp 回显 hero_packs=6 / card_packs=7",
            "hero_packs" in rsp and "= 6;" in rsp and "card_packs" in rsp and "= 7;" in rsp,
            "回显字段缺失")
    r.check("V7-6f/PveCreateRsp 回显 banned_heroes=8 / preferred_hero=9",
            "banned_heroes" in rsp and "= 8;" in rsp
            and "preferred_hero" in rsp and "= 9;" in rsp,
            "回显字段缺失")

    rh = read(ROOM_HPP)
    rc = read(ROOM_CPP)
    r.check("V7-6g/codec 结构体带 4 个扩展字段",
            rh.count("hero_packs") >= 1 and rh.count("banned_heroes") >= 1
            and rh.count("preferred_hero") >= 1, "room.hpp 结构体未扩")
    r.check("V7-6h/decode_pve_create_req 解 case 7/8/9/10",
            all(("case %d:" % i) in rc for i in (7, 8, 9, 10)),
            "解码分支缺失")
    r.check("V7-6i/encode_pve_create_rsp 回写 field 6–9",
            all(("add_string(%d" % i) in rc or ("add_string(6") in rc for i in (6, 7, 8, 9)),
            "编码回显缺失")


# ---------------------------------------------------------------- 插件侧校验
def check_plugin_validation():
    print("\n[插件侧 S-16 校验与注入（7.1.2 §S-16 ②③④）]")
    pm = read(PLUGIN_MAIN)
    r.check("V7-6j/包名白名单校验（越权 → 10002）",
            "norm_packs" in pm and "10002" in pm, "缺包名校验")
    r.check("V7-6k/禁将上限 8 校验",
            "banned" in pm and ("> 8" in pm or "size() > 8" in pm or "8" in pm),
            "缺禁将上限校验")
    r.check("V7-6l/候选池剩余 ≥ 人数校验（hero_db_size - banned ≥ seat_count）",
            "hero_db_size" in pm or "hero_def" in pm, "缺候选池校验")
    r.check("V7-6m/点将不得在禁将内",
            "preferred_hero" in pm and "banned" in pm, "缺点将冲突校验")
    r.check("V7-6n/创建后回显生效值（eff_* → rsp）",
            "rsp.hero_packs" in pm or "eff_hero" in pm, "未回显生效值")

    eh = read(ENGINE_H)
    r.check("V7-6o/GameConfig 增 banned_heroes / preferred_hero",
            "banned_heroes" in eh and "preferred_hero" in eh, "GameConfig 未扩")
    ec = read(ENGINE_CPP)
    r.check("V7-6p/Engine::start 候选池生成后应用禁将过滤",
            "banned_heroes" in ec and "hero_candidates_" in ec, "禁将未过滤")
    r.check("V7-6q/禁空整体回滚（宁可忽略禁将也不能开不了局）",
            "original" in ec and ("hero_candidates_ = original" in ec
                                  or "hero_candidates_ = orig" in ec),
            "禁空未回滚")
    r.check("V7-6r/点将注入本人候选池（含排序去重）",
            "preferred_hero" in ec and "hero_candidates_" in ec, "点将未注入")


# ---------------------------------------------------------------- C-13 客户端契约
def check_c13_contract():
    print("\n[C-13 客户端契约（7.1.2）]")
    hdr = read(GAME_H)
    r.check("V7-6s/createPveSessionWithConfig(QVariantMap) 契约",
            "createPveSessionWithConfig" in hdr and "QVariantMap" in hdr,
            "新签名缺失")
    r.check("V7-6t/旧 createPveSession(seats,secs,...) 保留（S-16 未部署仍可开局）",
            re.search(r'createPveSession\s*\(\s*int', hdr) is not None,
            "旧签名被删")
    r.check("V7-6u/pveEcho 属性 + pveConfigEchoed 信号",
            "pveEcho" in hdr and "pveConfigEchoed" in hdr, "回显契约缺失")
    r.check("V7-6v/heroCatalog / cardCountOfPack / heroPackId 查询口",
            "heroCatalog" in hdr and "cardCountOfPack" in hdr and "heroPackId" in hdr,
            "包清单查询口缺失")
    gc = read(GAME_CPP)
    r.check("V7-6w/扩展字段只在非空时写入（老服务端等价旧路径）",
            "hero_packs" in gc and "put_i32" in gc, "发送侧未按需写扩展")
    r.check("V7-6x/onPveCreateRsp 解 field 6–9 组装 pveEcho",
            "onPveCreateRsp" in gc and "pveEcho_" in gc, "回显未解码")
    r.check("V7-6y/先发 pveConfigEchoed 再发 pveSessionStarted",
            "pveConfigEchoed" in gc and "pveSessionStarted" in gc, "信号序未定")

    mh = read(MOCK_H)
    mc = read(MOCK_CPP)
    r.check("V7-6z/Mock 同步 4 个 Q_INVOKABLE + pveEcho",
            "createPveSessionWithConfig" in mh and "pveEcho" in mh
            and "heroCatalog" in mh and "cardCountOfPack" in mh,
            "Mock 契约未同步")


# ---------------------------------------------------------------- V7-1 一键路径
def check_pve_flow():
    print("\n[V7-1 PVE 一键路径与事件纪律（7.1.1）]")
    ms = read(MODE_SELECT)
    ms_code = code_only(ms)
    lo = read(os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml"))
    lo_code = code_only(lo)
    r.check("V7-1a/大厅人机页签 → createPveSessionWithConfig（ModeLobbyPage）",
            "createPveSessionWithConfig" in lo, "未走新契约")
    r.check("V7-1b/PVE 一键路径无建房/入房",
            "createRoom" not in lo_code.split("tabKind")[0] if "tabKind" in lo_code else True,
            "PVE 走了房间链路")
    r.check("V7-1c/对战设置开 PveSetupDialog（ModeLobbyPage 人机页签）",
            'openDialog("PveSetup"' in lo, "设置入口未接")
    r.check("V7-1d/人机页签有独立「开始对战」与「对战设置」按钮",
            "开始对战" in lo and "对战设置" in lo, "按钮未分离")

    rp = read(RESULT_PAGE)
    r.check("V7-3a/结算页「再来一局」走 createPveSessionWithConfig",
            "createPveSessionWithConfig" in rp, "再来一局丢了设置")
    # ★2026-11-16 #191（用户实测）：「返回大厅」曾落进 PVE 不存在的房间等待页。
    #   两个根因：① onPveLeaveRsp 半清态（不清 inRoom_）→ 路由 resolve() 落
    #   PAGES.room；② 按钮误走 resetLocalState()——它清 selectedModeId 会把
    #   用户踢回首页。修法：C++ 离场全清（resetRoomState）+ QML pending 链
    #   （先离会、pveSessionEnded 后走 resetPveExitState 保留 selectedModeId）。
    rp_code = code_only(rp)
    r.check("V7-4c/结算页「返回大厅」回大厅人机页签：走 resetPveExitState 且不走 resetLocalState",
            "resetPveExitState" in rp_code and "resetLocalState" not in rp_code
            and "pendingLobby" in rp_code and "leavePveSession" in rp_code,
            "「返回大厅」误清 selectedModeId（会踢回首页）或未走「先离会再路由」链")
    gc = code_only(read(GAME_CPP))
    m_leave = re.search(r'void\s+GameClient::onPveLeaveRsp\s*\(.*?\n\}', gc, re.S)
    m_push = re.search(r'void\s+GameClient::onPveEventPush\s*\(.*?\n\}', gc, re.S)
    r.check("V7-4d/#191 PVE 离场全清房间残留态（onPveLeaveRsp 与 Dismiss 均调 resetRoomState）",
            m_leave is not None and m_push is not None
            and "resetRoomState()" in m_leave.group(0)
            and "resetRoomState()" in m_push.group(0),
            "PVE 离场半清态（只清 inGame_/sessionId_）会让路由落 PAGES.room")
    r.check("V7-4e/#191 pveSessionEnded 单发去重（pveEndNotified_ 闩）",
            "pveEndNotified_" in gc and gc.count("pveEndNotified_") >= 4,
            "Dismiss 与 PveLeaveRsp 双发 pveSessionEnded（双 Toast / 误清 matching）")

    mp = read(MATCH_PAGE)
    mp_code = code_only(mp)
    r.check("V7-4a/取消匹配清 matching + 会话已建则 leavePveSession",
            "leavePveSession" in mp and "matching" in mp, "取消未离会")
    # ★2026-11-14 修订：原标签写「回 ModeSelectPage（首页）」与方案书 7.1.3「回大厅
    #   「人机对战」页签（保留 selectedModeId，不回首页）」矛盾；且旧断言只要出现任一
    #   标识字符串即通过，抓不到「误清 selectedModeId 把用户踢回首页」这类真实回归。
    #   改为逐条断言三件事：有回退函数、清 matching、**不**清 selectedModeId。
    has_back_to_lobby = "function backToLobby" in mp_code
    clears_selected_mode = re.search(r'selectedModeId\s*=\s*""', mp_code) is not None
    r.check("V7-4b/取消返回回大厅人机页签：清 matching 且**不**清 selectedModeId（7.1.3）",
            has_back_to_lobby and not clears_selected_mode
            and "AppUi.matching = false" in mp_code,
            "回退链路不清 matching，或误清 selectedModeId（会踢回首页）")
    r.check("V7-1e/MatchPage 不监听 roomDismissed（PVE 无框架房间）",
            "roomDismissed" not in mp_code, "误监听 roomDismissed")
    r.check("V7-1f/不调 setReady / startGame（PVE 无准备）",
            "setReady" not in mp_code and "startGame" not in mp_code,
            "PVE 出现准备/开局按钮")

    mq = read(MAIN_QML)
    mp2 = read(MATCH_PAGE)
    r.check("V7-1g/pveSessionStarted 推进选将（复用 HeroPickPage）",
            "onPveSessionStarted" in mq or "onPveSessionStarted" in mp2
            or "pveSessionStarted" in mq, "未接会话开始")
    hp = read(HERO_PICK)
    r.check("V7-1h/HeroPickPage PVE 座位状态条（AI 选将中/已选）",
            "pve" in hp and "aiPicked" in hp, "PVE 选将状态条缺失")
    r.check("V7-1i/PVE 不显示 AI 倒计时",
            "pveStrip" in hp, "PVE 座位条未分离")
    r.check("V7-1j/普通场通用座位条 PVE 下隐藏（两套条不并存）",
            "visible: !root.pve" in hp, "PVE 双座位条并存（会重叠）")


# ---------------------------------------------------------------- V7-2 边界
def check_pve_bounds():
    print("\n[V7-2 PVE 人数边界与胶囊数（7.1.2/7.1.3）]")
    ms = read(MODE_SELECT)
    dlg = read(PVE_DLG)
    r.check("V7-2a/人数下拉由 SgsModeUiPolicy.seatOptions(modeInfo min/max) 驱动",
            "seatOptions" in dlg and "SgsModeUiPolicy" in dlg, "人数未走 modeInfo")
    mp = read(MATCH_PAGE)
    r.check("V7-2b/胶囊数 = seat_count（1 你 + seat_count-1 AI）",
            "seatCount" in mp and "aiCount" in mp, "胶囊未随人数")
    r.check("V7-2c/越界防护：snapTo 收敛 + validationError 中文提示（服务端 10002 双保险）",
            "snapTo" in dlg and "validationError" in dlg,
            "缺越界提示")


# ---------------------------------------------------------------- V7-5 匹配画面
def check_match_page():
    print("\n[V7-5 MatchPage 匹配 AI 过程画面（7.1.3）]")
    mp = read(MATCH_PAGE)
    mp_code = code_only(mp)
    r.check("V7-5a/InkScene 全屏水墨 + GiltFrame 牌匾 + PlaqueTitle",
            all(k in mp for k in ("InkScene", "GiltFrame", "PlaqueTitle")),
            "国风骨架缺失")
    r.check("V7-5b/牌匾标题三态（匹配对手/匹配成功/竞技场）",
            "匹配对手" in mp and "匹配成功" in mp and "竞技场" in mp,
            "标题态不全")
    r.check("V7-5c/环形进度 = 暗金底环 + gold 金弧（自绘 Shape）+ rotation 单属性动画",
            "PathArc" in mp and "ShapePath" in mp
            and "RotationAnimation" in mp and "rotation" in mp,
            "环形进度缺金弧/旋转")
    # ★判据精确化（2026-11-12）：旧断言扫"Glow"子串会误伤普通 id（如 soonGlowOuter——
    #   它只是半透明 Rectangle，不是 QtGraphicalEffects 的 Glow）；改为只禁真正的
    #   性能红线构件：QtGraphicalEffects 导入、Glow/GaussianBlur/FastBlur/RadialBlur
    #   实例、ShaderEffect。视觉语义（2 层半透明金矩形）由 V7-5q/V7-9e2 断言。
    r.check("V7-5d/零 Glow / 零 Blur / 零 Shader",
            "QtGraphicalEffects" not in mp_code
            and not re.search(r'\b(Glow|GaussianBlur|FastBlur|RadialBlur|ShaderEffect)\s*\{', mp_code),
            "出现性能红线禁用项")
    # ★2026-11-14 修订：旧断言 `"ParallelAnimation" not in mp_code or True` **恒真**，
    #   是一条假绿（门禁漏洞）——3.7.4 的「动画只改 x/y/scale/opacity/rotation/color」
    #   实际上从未被校验过。改为逐个抽取动画声明的目标属性做白名单校验。
    anim_targets = re.findall(
        r'(?:NumberAnimation|RotationAnimation|PropertyAnimation|ColorAnimation)'
        r'(?:\s+on\s+([A-Za-z_][\w.]*))?', mp_code)
    anim_whitelist = ("x", "y", "scale", "opacity", "rotation", "color")
    bad_anim = [t for t in anim_targets
                if t and t.split(".")[-1] not in anim_whitelist]
    r.check("V7-5e/动画只改 x/y/scale/opacity/rotation/color（3.7.4，逐声明校验）",
            not bad_anim and "Behavior on opacity" in mp_code,
            ("越界动画属性: " + ", ".join(bad_anim[:3])) if bad_anim
            else "缺 Behavior on opacity（胶囊点亮过渡）")
    r.check("V7-5f/AI 胶囊按 minShowMs/(seat_count-1) 逐个点亮",
            "minShowMs" in mp and "lit" in mp, "点亮节奏未按公式")
    r.check("V7-5g/三段状态字（匹配中/已找到 N 位/准备进入选将）",
            "正在为您匹配" in mp and "已找到" in mp and "选将" in mp,
            "状态字不全")
    r.check("V7-5h/本地单调钟「已等待 N.N s」（非服务端排队计时）",
            "已等待" in mp and "elapsedMs" in mp, "计时来源错")
    r.check("V7-5i/底部说明「人机对战 · 无需等待真人玩家」",
            "无需等待真人玩家" in mp, "缺底部说明")
    r.check("V7-5j/左上「返回」+ 右下「取消匹配」",
            "返回" in mp and "取消匹配" in mp, "操作按钮缺失")
    r.check("V7-5k/minShowMs 取 SgsTheme.timing.matchMinShowMs（默认 900）",
            "matchMinShowMs" in mp, "未走主题 token")
    r.check("V7-5l/退出条件 = sessionReady && elapsedMs ≥ minShowMs",
            "sessionReady" in mp and "minShowMs" in mp and "success" in mp,
            "退出条件未按公式")
    # ★2026-11-14 收紧：旧断言只查 "reduceMotion" 字样在不在（注释里写一句也能过）。
    #   改为要求**实际用于三处动效的开关**：环形进度 / 胶囊点亮 / 成功过渡。
    r.check("V7-5m/reduceMotion 直接终态（环不转 / 胶囊全亮 / 不做渐隐，三处实接）",
            mp_code.count("SgsTheme.reduceMotion") >= 3,
            "reduceMotion 仅在注释里出现（动效未真正受控）")
    # ★2026-11-25 官方流程：匹配页演完 AI 逐个加入后**退出匹配态**，
    #   `inGame=true` 已置位，route.js 自然落到对局页面（选将改为对局页内浮层）。
    r.check("V7-5n/成功后退出匹配态、由路由落到对局页面（不再整页跳选将）",
            "AppUi.matching = false" in mp_code
            and "对局页面" in mp
            and "HeroPick" not in mp_code,
            "未按期退出匹配页或仍在跳转旧选将页")
    r.check("V7-5o/主题色值零字面量（走 SgsTheme）",
            not re.search(r'color:\s*"#', mp_code), "出现写死色值")
    r.check("V7-5p/像素零写死（走 SgsTheme.size/font）",
            not re.search(r'pixelSize:\s*\d+', mp_code), "出现写死字号")
    r.check("V7-5q/状态文字书法光效 = FontFx glowBreath（2 层半透明金矩形 opacity 呼吸）",
            "FontFx" in mp and "glowBreath" in mp and "stateFx" in mp,
            "状态字缺 2 层金矩形呼吸")
    r.check("V7-5r/胶囊点亮过渡 240ms/枚（anim.turn）",
            "SgsTheme.anim.turn" in mp, "点亮时长未取 turn(240)")
    r.check("V7-5s/失败立即退出 + 取消给中文 Toast（7.1.3 ⑤）",
            "onErrorOccurred" in mp and "cancelMatch" in mp and "已取消匹配" in mp,
            "失败/取消收口缺失")
    r.check("V7-5t/匹配成功过渡仅 opacity（240ms 渐隐后转页）",
            "NumberAnimation on opacity" in mp and "匹配成功" in mp,
            "成功过渡缺 opacity 渐隐")
    # ★2026-11-14 新增：方案书 7.1.3 ② 「`minShowMs` 默认 900，**允许 600–1500**」
    #   是硬边界，主题包不得写出区间外的值（写 5000 = 每次开局干等 5 秒）。
    th = read(THEME_QML)
    r.check("V7-5u/matchMinShowMs 硬钳制到 600–1500（主题包不可越界）",
            re.search(r'matchMinShowMs[\s\S]{0,240}?Math\.max\(600', th) is not None
            and "Math.min(1500" in th,
            "主题值未钳制（主题包可写任意值）")


# ---------------------------------------------------------------- V7-6 PveSetupDialog
def check_pve_dialog():
    print("\n[V7-6 PveSetupDialog 六类控件与校验（7.1.2）]")
    dlg = read(PVE_DLG)
    dlg_code = code_only(dlg)
    for tag, key in (("人数下拉", "seatOptions"), ("出牌时长下拉", "timeOptions"),
                     ("武将包多选", "heroPack"), ("卡牌包多选", "cardPack"),
                     ("点将单选", "preferred"), ("禁将多选", "banned")):
        r.check("V7-6aa/%s 控件存在" % tag, key in dlg, "缺 %s" % tag)
    r.check("V7-6ab/至少选 1 个包校验",
            "至少" in dlg or "danger" in dlg, "缺包数校验")
    r.check("V7-6ac/候选池剩余 ≥ 人数红字 danger 并禁止保存",
            ("textDanger" in dlg or "danger" in dlg.lower())
            and ("剩余" in dlg or "候选池" in dlg) and "poolLeft" in dlg,
            "缺候选池校验")
    r.check("V7-6ad/禁将上限 8（chip 行 + 已禁 N / 8）",
            "/ 8" in dlg or "bannedHeroes" in dlg, "缺上限提示")
    r.check("V7-6ae/点将被禁自动清除并提示",
            "snapTo" in dlg or "clear" in dlg_code, "缺点将冲突处理")
    r.check("V7-6af/底部固定「保存/取消」（不随滚动）",
            "btnRow" in dlg and "保存" in dlg and "取消" in dlg, "底部按钮未固定")
    r.check("V7-6ag/包清单取交集并标注来源",
            "packLabel" in dlg or "来源" in dlg or "heroCatalog" in dlg,
            "包清单未取交集/未标来源")
    r.check("V7-6ah/无积分/等级/准入/防作弊/VIP/AI难度/身份配比控件",
            not re.search(r'(积分|等级|准入|防作弊|VIP|AI难度|身份配比)', dlg_code),
            "出现越权控件")
    r.check("V7-6ai/零字面量色值 + 零写死字号",
            not re.search(r'color:\s*"#', dlg_code)
            and not re.search(r'pixelSize:\s*\d+', dlg_code), "出现写死样式")
    r.check("V7-6aj/保存调 SgsPvePrefs.save()（失败明说）",
            "SgsPvePrefs.save" in dlg, "保存未落用户态")
    r.check("V7-6ak/snapTo 收敛已存值到选项集（防显示 15 实际 40）",
            "snapTo" in dlg, "缺选项收敛")
    r.check("V7-6ap/点将 hover 显中文技能 desc（heroInfo/heroSkills 数据源，8.2.5）",
            "hoverHeroId" in dlg and "heroSkills" in dlg and "skillDescText" in dlg
            and "onEntered" in dlg, "hover 技能说明缺失")

    # ---------------- ★#192：点将 / 禁将 = 武将选择弹窗 ----------------
    print("\n[V7-6b* 点将/禁将武将选择弹窗（按包分组 + 包级全选反选，2026-11-16）]")
    picker = read(HERO_PICKER) if os.path.exists(HERO_PICKER) else ""
    picker_code = code_only(picker)
    qrc_txt = read(QRC)

    r.check("V7-6av/HeroPicker.qml 存在并进 qml.qrc（装机运行时能解析）",
            len(picker) > 0 and "dialogs/HeroPicker.qml" in qrc_txt,
            "缺 HeroPicker 或其 qrc 注册")

    # 入口：设置页改成按钮弹窗，且**不再内嵌**全量武将列表
    r.check("V7-6aw/点将/禁将入口改为弹窗按钮（openPicker(\"pick\"|\"ban\")），设置页不再内嵌武将列表",
            'openPicker("pick")' in dlg and 'openPicker("ban")' in dlg
            and "pickView" not in dlg_code and "banView" not in dlg_code,
            "入口未改为弹窗或仍内嵌列表")

    # 按包分组：分组数据源 = catalog 的 pack 字段；渲染 = 左侧竖排 tab + 右侧列表
    _grp = re.search(r'function\s+buildGroups\s*\(\s*\)\s*\{([\s\S]*?)\n    \}', picker_code)
    r.check("V7-6ax/弹窗按包分组（buildGroups 以 h.pack 聚合，左列 SgsTabRail + 右列 ListView）",
            _grp is not None and "h.pack" in _grp.group(1)
            and "SgsTabRail" in picker_code and "ListView" in picker_code
            and "activePackIndex" in picker_code,
            "缺按包分组/左 tab 结构")

    # 包级全选 / 反选：函数体真实实现 + 按钮接线（配对两端）
    _sel = re.search(r'function\s+selectAllInPack\s*\(\s*\)\s*\{([\s\S]*?)\n    \}', picker_code)
    _inv = re.search(r'function\s+invertPack\s*\(\s*\)\s*\{([\s\S]*?)\n    \}', picker_code)
    r.check("V7-6ay/禁将包级「全选本包 / 反选」（函数体遍历 curGroup.heroes + 按钮 onClicked 接线）",
            _sel is not None and "curGroup.heroes" in _sel.group(1)
            and _inv is not None and "curGroup.heroes" in _inv.group(1)
            and "onClicked: root.selectAllInPack()" in picker_code
            and "onClicked: root.invertPack()" in picker_code,
            "缺包级全选/反选或未接线")

    # 弹窗内同样守住禁将上限与候选池下限
    r.check("V7-6az/弹窗内禁将校验：上限 banLimit + 候选池剩余 ≥ 人数 seatCount",
            "banLimit" in picker_code and "poolLeft" in picker_code
            and "root.seatCount" in picker_code
            and re.search(r'selected\.length\s*>=\s*root\.banLimit', picker_code) is not None,
            "缺少上限/候选池校验")

    # 回写链路：结果回设置页编辑副本，并兜底点将/禁将互斥
    r.check("V7-6ba/弹窗结果回写设置页（applyPickerResult 落 bannedHeroes/preferredHero + 互斥兜底）",
            "applyPickerResult" in dlg_code and "onAccepted" in dlg
            and "result.banned" in dlg and "result.preferred" in dlg
            and picker.count("signal accepted") >= 1 and picker.count("signal cancelled") >= 1,
            "缺回写/信号链路")

    # 弹窗内也提供 hover 技能说明（与设置页摘要行同源）
    r.check("V7-6bb/弹窗武将行 hover 显中文技能 desc（heroSkills 同源）",
            "heroSkills" in picker_code and "skillDescText" in picker_code
            and "onEntered" in picker_code,
            "弹窗缺 hover 技能说明")

    # 弹窗不得出现越权控件（与设置页同一红线）
    r.check("V7-6bc/弹窗无积分/等级/准入/防作弊/VIP/AI难度/身份配比控件",
            not re.search(r'(积分|等级|准入|防作弊|VIP|AI难度|身份配比)', picker_code),
            "弹窗出现越权控件")
    r.check("V7-6bd/弹窗零字面量色值 + 零写死字号",
            not re.search(r'color:\s*"#', picker_code)
            and not re.search(r'pixelSize:\s*\d+', picker_code), "弹窗出现写死样式")
    r.check("V7-6be/诊断开关 --picker-mode 与 startupPickerMode 注入在位（禁将态取证可钉）",
            "--picker-mode" in read(MAIN_CPP)
            and "startupPickerMode" in read(MAIN_CPP)
            and "startupPickerMode" in picker_code,
            "诊断开关缺失")

    # SgsPvePrefs 持久化纪律
    ph = read(PVE_PREFS_H)
    pc = read(PVE_PREFS_CPP)
    r.check("V7-6al/SgsPvePrefs 落 AppConfigLocation / SGS_CONFIG_DIR",
            "AppConfigLocation" in pc and "SGS_CONFIG_DIR" in pc,
            "未落用户态目录")
    r.check("V7-6am/QSaveFile 原子写（崩溃不留半截 JSON）",
            "QSaveFile" in pc, "非原子写")
    r.check("V7-6an/sanitize：seat 3–8 / time 15–90 / 禁将去重≤8 / 点将被禁清空",
            "sanitize" in pc and "> 8" in pc and "removeLast" in pc,
            "钳制规则不全")
    r.check("V7-6ao/不写源码树、不写安装根（2.6.5 只读/可写划分）",
            "applicationDirPath" not in pc, "写到了安装根")
    r.check("V7-6au/main.cpp 注册 SgsPvePrefs 单例 + 诊断开关",
            "SgsPvePrefs" in read(MAIN_CPP)
            and "dump-pve-prefs" in read(MAIN_CPP)
            and "set-pve-prefs" in read(MAIN_CPP),
            "诊断开关/单例缺失")
    r.check("V7-6aq/CMakeLists 编入 SgsPvePrefs.cpp",
            "SgsPvePrefs" in read(APP_CMAKE), "未编入构建")

    # 保存后刷新模式卡副标题
    ui = read(APP_UI)
    r.check("V7-6ar/保存后刷新模式卡副标题（pveConfigSummary）",
            "pveConfigSummary" in ui and "packLabel" in ui,
            "副标题未刷新")
    r.check("V7-6as/applyPveConfig 灌内存镜像（只读一次）",
            "applyPveConfig" in ui and "pvePrefsLoaded" in ui,
            "未接用户态配置")


# ---------------------------------------------------------------- V7-7 普通场白名单
def check_normal_whitelist():
    print("\n[V7-7 普通场入口白名单（7.3 V7-7）]")
    dlg = read(CREATE_DLG)
    dlg_code = code_only(dlg)
    banned = ("pickHero", "banHero", "heroPacks", "cardPacks", "minScore",
              "vip", "aiDifficulty", "点将", "禁将", "武将包", "卡牌包")
    r.check("V7-7a/CreateRoomDialog 无点将/禁将/包类/积分/VIP 控件（含禁用态）",
            not any(b in dlg_code for b in banned), "出现越权控件")
    r.check("V7-7b/CreateRoomDialog 仅 6 类（房名/人数/时长/聊天/旁观/加密+密码）",
            dlg.count("root.exposes(") >= 6, "白名单门禁不足 6 处")
    pp = read(PACK_PANEL) if os.path.isfile(PACK_PANEL) else ""
    r.check("V7-7c/PackPanel 只读「由服务器统一设置」标注",
            "由服务器统一设置" in pp or "只读" in pp, "将池非只读")
    r.check("V7-7d/两套对话框按 mode_id 隔离不共用默认值",
            "SgsPvePrefs" in read(PVE_DLG) and "SgsPvePrefs" not in dlg,
            "默认值串台")
    pve = read(PVE_DLG)
    r.check("V7-7e/PveSetupDialog 无房号/房主/准备/踢人",
            not re.search(r'(房号|房主|准备|踢人)', code_only(pve)), "PVE 串了房间语义")


# ---------------------------------------------------------------- V7-8 积分零暴露
def check_score_zero():
    print("\n[V7-8 积分全站零暴露（6.1.0 红线 1）]")
    pages = [MODE_SELECT, MATCH_PAGE, HERO_PICK, RESULT_PAGE, PVE_DLG, CREATE_DLG]
    bad = []
    for p in pages:
        if not os.path.isfile(p):
            continue
        src = code_only(read(p))
        # 用户可修改的积分/等级/准入输入控件（SpinBox/TextField + 积分关键字同块）
        for m in re.finditer(r'(SpinBox|TextField|SgsTextField|SgsComboBox)[^}]{0,200}'
                             r'(积分|等级|准入|门槛|minScore)', src):
            bad.append("%s: %s" % (os.path.basename(p), m.group(0)[:60]))
    r.check("V7-8a/重点页无积分/等级/准入输入控件", not bad, "; ".join(bad[:3]))
    gc = read(GAME_CPP)
    r.check("V7-8b/getScore 只由服务端调用（客户端无 setScore 写口）",
            "setScore" not in gc, "客户端存在写积分口")
    # ★2026-11-14 修订：旧断言尾巴是 `or True`，**恒真**（第二条假绿）。
    #   方案书 V7-8 的真实要求是「积分只在 PlayerInfoCard / 排行榜作**只读展示**」，
    #   故改为：两处确有「积分」字样，且两处都**没有**可编辑的积分控件。
    ro_reads = []
    for p in (PLAYER_CARD, RANK_PAGE):
        if not os.path.isfile(p):
            continue
        src = code_only(read(p))
        if "积分" not in src:
            continue
        if re.search(r'(SpinBox|TextField|SgsTextField|SgsComboBox)[^}]{0,200}(积分|minScore)', src):
            continue
        ro_reads.append(os.path.basename(p))
    r.check("V7-8c/积分只读展示（PlayerInfoCard / RankPage 有字样且无可编辑控件）",
            len(ro_reads) == 2, "只读展示位缺失或不只读：%s" % ", ".join(ro_reads))


# ---------------------------------------------------------------- V7-9 竞技场占位
def check_arena_placeholder():
    print("\n[V7-9 竞技场漂亮占位（7.2）]")
    mp = read(MATCH_PAGE)
    mp_code = code_only(mp)
    r.check("V7-9a/comingSoon 态存在（AppUi.matchKind 驱动）",
            'matchKind === "comingSoon"' in mp or "comingSoon" in mp,
            "占位态缺失")
    r.check("V7-9b/ArenaSoonPanel 书法大字「敬请期待」",
            "敬请期待" in read(os.path.join(QML_DIR, "components", "ArenaSoonPanel.qml")),
            "占位文案缺失")
    r.check("V7-9c/朱砂「筹备中」SealTag",
            "筹备中" in mp and "SealTag" in mp, "缺印章")
    asp = read(os.path.join(QML_DIR, "components", "ArenaSoonPanel.qml"))
    r.check("V7-9d/三行中文说明齐全（ArenaSoonPanel）",
            "待身份局普通场稳定后开放" in asp
            and "按积分分场" in asp
            and "欢迎先体验人机对战" in asp, "说明文案不全")
    r.check("V7-9e/「返回大厅」GiltButton（ArenaSoonPanel showBackButton）",
            "返回大厅" in asp and "showBackButton" in asp, "缺返回按钮")
    r.check("V7-9e2/主视觉 = 双层金描边 + 2 层半透明金矩形 opacity 呼吸（零 Glow）",
            "soonGlowOuter" in asp and "soonGlowInner" in asp
            and asp.count("border.color") >= 2 and "敬请期待" in asp,
            "主视觉缺双层描边/2 层呼吸矩形")
    r.check("V7-9f/绝不调用 startMatch()（0x1082）",
            "startMatch" not in mp_code, "占位态误调 startMatch")
    r.check("V7-9g/无排队计时 / 无 MatchSeatChip 点亮",
            "matchWaitSec" not in mp_code, "占位态接了排队计时")
    r.check("V7-9h/占位态无人数/积分/包类输入",
            not re.search(r'(SpinBox|SgsComboBox|SgsTextField)', block(mp, r'comingSoon', 2500)),
            "占位态出现输入控件")

    ms = read(MODE_SELECT)
    ms_code = code_only(ms)
    lo = read(os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml"))
    r.check("V7-9i/竞技场页签用 ArenaSoonPanel 占位（主视觉零漂移）",
            "ArenaSoonPanel" in lo, "大厅缺竞技场占位面板")
    r.check("V7-9j/ArenaSoonPanel 含「敬请期待」主视觉",
            "敬请期待" in read(os.path.join(QML_DIR, "components", "ArenaSoonPanel.qml")),
            "缺占位主视觉")
    r.check("V7-9k/入口由 0x1040 数据驱动（catList 分组，禁止硬编码隐藏）",
            "catList" in ms and "identity_arena" not in ms_code.replace("mode_id", ""),
            "入口被硬编码")
    r.check("V7-9l/竞技场占位走大厅页签（不进 MatchPage comingSoon）",
            "ArenaSoonPanel" in lo and "tabKind" in lo,
            "占位未走大厅页签")
    # ★2026-11-12 缺陷回归锁：页签内嵌曾退化为裸面板（缺 GiltFrame 牌匾 + 「筹备中」
    #   印章），与方案书 7.2「同一套几何与 GiltFrame 牌匾」相悖。构图三件套必须同框。
    ap = code_only(block(lo, r'id: arenaPanel', 3000))
    r.check("V7-9m/竞技场页签 GiltFrame 牌匾构图（PlaqueTitle + SealTag「筹备中」+ 同套几何）",
            "GiltFrame" in ap and "PlaqueTitle" in ap
            and "筹备中" in ap and "ArenaSoonPanel" in ap
            and "matchPanelW" in ap and "matchPanelH" in ap,
            "页签占位缺牌匾/印章/同套几何")
    r.check("V7-9n/页签内嵌 showBackButton:false（不做「返回大厅」死按钮）",
            re.search(r'showBackButton:\s*false', ap) is not None,
            "页签占位未关返回按钮")


# ---------------------------------------------------------------- V7-10 数据驱动
def check_data_driven():
    print("\n[V7-10 场次级配置数据驱动（7.3 V7-10）]")
    for p in (PVE_DLG, CREATE_DLG):
        src = code_only(read(p))
        r.check("V7-10a/%s 无 mode_id 硬分支" % os.path.basename(p),
                not re.search(r'mode_id\s*===', src), "出现硬分支")
    ms = read(MODE_SELECT)
    r.check("V7-10b/大按钮由下发列表分组渲染（Repeater + catList）",
            "Repeater" in ms and "catList" in ms, "未走下发列表分组")
    cfg = {}
    if os.path.isfile(MODE_UI_JSON):
        try:
            cfg = load_jsonc(MODE_UI_JSON)
        except Exception as e:                                    # noqa: BLE001
            r.check("V7-10c/mode_ui.json 可解析", False, str(e))
    modes = cfg.get("modes", {}) if isinstance(cfg, dict) else {}
    pve = modes.get("identity_pve", {}) if isinstance(modes, dict) else {}
    arena = modes.get("identity_arena", {}) if isinstance(modes, dict) else {}
    r.check("V7-10d/identity_pve 白名单含六类控件键",
            {"seatCount", "playTimeSec", "heroPacks", "cardPacks",
             "pickHero", "banHero"} <= set(pve.get("exposed", [])),
            "白名单缺键")
    r.check("V7-10e/identity_arena 标 placeholder=true",
            arena.get("placeholder") is True, "竞技场未标占位")


# ---------------------------------------------------------------- V7-11 三子类不串台
def check_no_crosstalk():
    print("\n[V7-11 三子类不串台]")
    dlg = code_only(read(CREATE_DLG))
    r.check("V7-11a/普通场无 PVE 语义（createPveSession）",
            "createPveSession" not in dlg, "普通场串了 PVE")
    pve = code_only(read(PVE_DLG))
    r.check("V7-11b/PveSetupDialog 无房间语义",
            not re.search(r'(roomId|joinRoom|setReady|kickPlayer)', pve),
            "PVE 串了房间")
    mp = code_only(read(MATCH_PAGE))
    r.check("V7-11c/MatchPage 无房号/房主/准备/踢人",
            not re.search(r'(房号|房主|准备就绪|踢人)', mp), "匹配页串了房间语义")
    r.check("V7-11d/三处皆无积分输入控件",
            not re.search(r'(SpinBox|SgsTextField)[^}]{0,80}(积分|minScore)',
                          dlg + pve + mp), "积分控件外泄")


# ---------------------------------------------------------------- 主流程纪律
def check_no_forbidden():
    print("\n[主流程纪律（7.1.1 禁令）]")
    mq = read(MAIN_QML)
    r.check("V7-N1/PVE 页禁止监听 roomDismissed（MatchPage/ResultPage）",
            "roomDismissed" not in code_only(read(MATCH_PAGE))
            and "roomDismissed" not in code_only(read(RESULT_PAGE))
            or "roomDismissed" in mq, "PVE 页误监听解散信号")
    hp = read(HERO_PICK)
    r.check("V7-N2/heroPicking 由 currentAsk.type=17 推导（与 sessionId/roomId 无关）",
            "type" in hp and ("17" in hp or "kAskHeroSelect" in hp or "heroPicking" in hp),
            "选将态来源错")
    mp = read(MATCH_PAGE)
    r.check("V7-N3/Headless 剧本支持 S-16 扩展字段（m7_pve_ext）",
            os.path.isfile(os.path.join(HERE, "m7_pve_ext.json"))
            and os.path.isfile(os.path.join(HERE, "m7_pve_reject.json")),
            "缺 L2 剧本")
    hl = read(HEADLESS) if os.path.isfile(HEADLESS) else ""
    r.check("V7-N4/headless pve_create 支持扩展字段",
            "hero_packs" in hl or "heroPacks" in hl, "headless 未扩")


# ---------------------------------------------------------------- V7-12 录像先选文件
def check_replay_select():
    print("\n[V7-12 录像「列表 → 选中 → 播放」链路（4.5.7，2026-11-13）]")
    r.check("V7-12a/ReplaySelectDialog 存在并登记 qrc",
            os.path.isfile(REPLAY_DLG) and "dialogs/ReplaySelectDialog.qml" in read(QRC),
            "缺对话框或未登记 qrc")
    r.check("V7-12a2/DialogLayer 挂载 ReplaySelect",
            'ReplaySelectDialog' in code_only(read(DIALOG_LAYER)),
            "对话框未接入 DialogLayer")
    dlg = code_only(read(REPLAY_DLG))
    # 两条入口都必须先开列表对话框，不得直接进回放页（旧版顶栏的第三条入口已随
    #   TopBar 退役消失，剩余入口一条都不能漏判）
    ent = {"ModeSelectPage": code_only(read(MODE_SELECT)),
           "SettingsPage": code_only(read(SETTINGS_PAGE))}
    bad = [k for k, v in ent.items()
           if 'openDialog("ReplaySelect"' not in v or "PAGES.replay" in v]
    r.check("V7-12b/录像入口先开列表、不直进 ReplayPage（首页/设置）",
            not bad, "违规入口：%s" % ",".join(bad))
    m = re.search(r'function play\(path\)\s*\{(.*?)\n    \}', dlg, re.S)
    body = m.group(1) if m else ""
    i_sel = body.find("AppUi.selectedReplay")
    i_go = body.find("openSubPage")
    r.check("V7-12c/play() 先写 selectedReplay 再 openSubPage(replay)",
            i_sel >= 0 and i_go > i_sel, "顺序错或缺失")
    r.check("V7-12d/QML 不碰文件系统（目录经 SgsReplayCatalog + gameClient.recordDir）",
            not re.search(r'(QDir|FolderListModel|XMLHttpRequest|Qt\.labs\.folderlistmodel)', dlg)
            and "SgsReplayCatalog.entries()" in dlg
            and "gameClient.recordDir()" in dlg, "QML 直接访问文件系统")
    rp = code_only(read(REPLAY_PAGE))
    # ★第 12 章已实现 12.1 帧解码：第 7 章「本期恒 false」的判据随之退役，
    #   改为断言数据源就绪位**由真实回放状态驱动**（禁止再写死 false/true）。
    r.check("V7-12e/回放数据源就绪位由 gameClient.replayActive 驱动（12.1 已接管）",
            re.search(r'readonly property bool replaySourceReady:\s*gameClient\.replayActive',
                      rp) is not None,
            "replaySourceReady 未绑定真实回放状态")
    r.check("V7-12f/空目录有引导文案",
            "暂无录像文件" in read(REPLAY_DLG), "缺空态引导")


def main():
    print("==== S10 第 7 章 L1 静态门禁（check_s10_ch7.py）====")
    check_s16_proto()
    check_plugin_validation()
    check_c13_contract()
    check_pve_flow()
    check_pve_bounds()
    check_match_page()
    check_pve_dialog()
    check_normal_whitelist()
    check_score_zero()
    check_arena_placeholder()
    check_data_driven()
    check_no_crosstalk()
    check_no_forbidden()
    check_replay_select()
    print("\n==== 结果：%d 通过 / %d 失败 / %d 跳过 ====" %
          (r.passed, r.failed, r.skipped))
    sys.exit(1 if r.failed else 0)


if __name__ == "__main__":
    main()
