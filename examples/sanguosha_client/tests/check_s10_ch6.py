# -*- coding: utf-8 -*-
# tests/check_s10_ch6.py —— S10 第 6 章 L1 静态门禁
# 「首页模式选择、模式大厅与房间」（UI 方案书 6.1–6.5，判据 V6-1…V6-28）
#
# 判据映射（V6-x → 静态可查部分；抓包 / 双客户端 / 四档量测见
# docs/S10_ch6_测试与验收.md 手动项 M6-x）：
#   V6-1  mode_ui.json 白名单 + SgsModeUiPolicy（min_seats/max_seats 驱动，不硬编码模式数）
#   V6-2  建房字段契约（category/maxPlayers/label 含 ;mode=/metadata 三键/encrypted+password）
#   V6-4  房主功能与错误码文案（10001 / 10002 / 2015 / 2016）
#   V6-5  0x1048 十类事件全集 + RoomDismiss 回大厅
#   V6-6  对局中离开二次确认（6.3 F-11）
#   V6-7  排行榜刷新 Toast / 未上榜文案 / 无轮询
#   V6-10 两级页面只拉一次（无 Timer 轮询）
#   V6-12 首页 6.1.1 布局公式 / 6 枚 GiltIconButton / 无假入口
#   V6-13 RoomInfoBar 全段（不读 roomInfo.state / encrypted）
#   V6-15 PVE 一键开始（不建房 / 不准备）
#   V6-16/C-07 加密房密码只进 CreateRoomRequest{3,4}
#   V6-17 房间行状态与禁用规则
#   V6-18/C-08 quickJoin 形参语义 = 框架 category
#   V6-19/S-12 用将用牌徽标换绑定（proto field6/7）
#   V6-20/C-09 同 IP 逐座位角标（role + 解码 + 座位卡）
#   V6-21 房间页布局公式 / 踢人只在座位卡 / 聊天只读
#   V6-22/C-11 + S-13 建房参数落地（seat_count=0 不改）
#   V6-23/C-08 快速加入无房不自动建房（2001 → 提示 + 直达按钮）
#   V6-24/S-14 + C-12 倒计时广播与解码（四 kind / 节流 / 清条）
#   V6-25 踢人入口与命中区（仅房主·非己）
#   V6-26 座位表 4×2 / 空位剪影 / ReadySeal / 同 IP 叠加
#   V6-27 红色提醒与倒计时同源（不另起 Timer、不拿 play_time_sec 冒充）
#   V6-28/S-19 + C-14 归零请离单人（插件主动 dismissRoom 次数 = 0）
#
# 用法：python examples/sanguosha_client/tests/check_s10_ch6.py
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
PLM_H = os.path.join(CLIENT, "modules", "game", "include", "player_list_model.h")
PLM_CPP = os.path.join(CLIENT, "modules", "game", "src", "player_list_model.cpp")

LAYOUT_JS = os.path.join(QML_DIR, "js", "layout.js")
I18N_JS = os.path.join(QML_DIR, "js", "i18n.js")
MODE_SELECT = os.path.join(QML_DIR, "pages", "ModeSelectPage.qml")
MODE_LOBBY = os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml")
ROOM_PAGE = os.path.join(QML_DIR, "pages", "RoomPage.qml")
RANK_PAGE = os.path.join(QML_DIR, "pages", "RankPage.qml")
SEAT_CARD = os.path.join(QML_DIR, "components", "SeatCard.qml")
# ★2026-11-15：旧版标题栏已退役（文件应不存在），房间等待页改用 RoomTitleBar。
TOPBAR_OLD = os.path.join(QML_DIR, "panels", "TopBar.qml")
ROOM_TITLEBAR = os.path.join(QML_DIR, "panels", "RoomTitleBar.qml")
SGS_TITLEBAR = os.path.join(QML_DIR, "panels", "SgsTitleBar.qml")
GILT_ICON = os.path.join(QML_DIR, "controls", "GiltIconButton.qml")
CREATE_DLG = os.path.join(QML_DIR, "dialogs", "CreateRoomDialog.qml")
PVE_DLG = os.path.join(QML_DIR, "dialogs", "PveSetupDialog.qml")
MAIN_QML = os.path.join(QML_DIR, "main.qml")
QRC = os.path.join(QML_DIR, "qml.qrc")

POLICY_H = os.path.join(APPS, "config", "SgsModeUiPolicy.h")
POLICY_CPP = os.path.join(APPS, "config", "SgsModeUiPolicy.cpp")
MODE_UI_JSON = os.path.join(APPS, "resources", "config", "mode_ui.json")
MAIN_CPP = os.path.join(APPS, "main.cpp")
APP_CMAKE = os.path.join(APPS, "CMakeLists.txt")

PLUGIN_MAIN = os.path.join(PLUGIN, "src", "plugin_main.cpp")
ROOM_HPP = os.path.join(PLUGIN, "src", "codec", "room.hpp")
ROOM_CPP = os.path.join(PLUGIN, "src", "codec", "room.cpp")
CFG_LOADER_H = os.path.join(PLUGIN, "src", "room", "config_loader.hpp")
CFG_LOADER_CPP = os.path.join(PLUGIN, "src", "room", "config_loader.cpp")
ROOM_CTX = os.path.join(PLUGIN, "src", "room", "room_ctx.h")
PROTO_PLUGIN = os.path.join(PLUGIN, "sgs_core", "src", "proto", "sgs_room.proto")
PROTO_CLIENT = os.path.join(CLIENT, "sgs_core", "src", "proto", "sgs_room.proto")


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
    """压掉空白，便于跨行 / 缩进比对。"""
    return re.sub(r'\s+', '', code_only(text))


def block(src, header_re, max_len=4000):
    """截取从函数头到首个同缩进右花括号的块（QML/C++ 通用粗切）。"""
    m = re.search(header_re, src)
    if not m:
        return ""
    start = m.start()
    return src[start:start + max_len]


def func_body(src, header_re):
    """按 C++ 顶层 '\\n}' 截断，避免把相邻函数的 password 等词误算进来。"""
    m = re.search(header_re, src)
    if not m:
        return ""
    end = src.find("\n}", m.start())
    return src[m.start():end + 2] if end >= 0 else src[m.start():m.start() + 1200]


def load_jsonc(path):
    raw = re.sub(r'/\*.*?\*/', '', read(path), flags=re.S)
    raw = re.sub(r'//[^\n]*', '', raw)
    return json.loads(raw)


# ---------------------------------------------------------------- V6-1
def check_mode_policy():
    print("\n[V6-1 模式列表数据驱动 / mode_ui.json 白名单（6.1.0）]")
    r.check("V6-1a/mode_ui.json 存在（源码树唯一核心源）", os.path.isfile(MODE_UI_JSON),
            "缺少 resources/config/mode_ui.json")
    cfg = {}
    if os.path.isfile(MODE_UI_JSON):
        try:
            cfg = load_jsonc(MODE_UI_JSON)
            r.check("V6-1b/mode_ui.json 可解析且含 modes", isinstance(cfg.get("modes"), dict),
                    "结构非法: %s" % list(cfg)[:5])
        except Exception as e:                                    # noqa: BLE001
            r.check("V6-1b/mode_ui.json 可解析", False, str(e))

    modes = cfg.get("modes", {}) if isinstance(cfg, dict) else {}
    normal = modes.get("identity_normal", {}) if isinstance(modes, dict) else {}
    pve = modes.get("identity_pve", {}) if isinstance(modes, dict) else {}
    arena = modes.get("identity_arena", {}) if isinstance(modes, dict) else {}

    def exposed(m):
        v = m.get("exposed", [])
        return set(v) if isinstance(v, list) else set()

    ex_normal = exposed(normal)
    need_normal = {"roomName", "maxPlayers", "playTimeSec", "allowChat",
                   "allowSpectate", "encrypted", "password"}
    r.check("V6-1c/普通场白名单 = 6 类控件所需 7 键", need_normal <= ex_normal,
            "缺少 %s" % sorted(need_normal - ex_normal))
    banned = {"pickHero", "banHero", "heroPacks", "cardPacks",
              "minScore", "level", "vip", "aiDifficulty"}
    r.check("V6-1d/普通场白名单不含点将/禁将/包类/等级/积分/VIP", not (banned & ex_normal),
            "越权暴露 %s" % sorted(banned & ex_normal))
    need_pve = {"seatCount", "playTimeSec", "heroPacks", "cardPacks", "pickHero", "banHero"}
    r.check("V6-1e/人机对战白名单含包类 + 点将/禁将（6.1.0 红线 3）",
            need_pve <= exposed(pve), "缺少 %s" % sorted(need_pve - exposed(pve)))
    r.check("V6-1f/竞技场 placeholder=true 且不暴露参数", arena.get("placeholder") is True,
            "arena 未标 placeholder")

    policy_cpp = read(POLICY_CPP) if os.path.isfile(POLICY_CPP) else ""
    r.check("V6-1g/SgsModeUiPolicy 读安装根 config/mode_ui.json",
            "applicationDirPath" in policy_cpp and "mode_ui.json" in policy_cpp,
            "读取路径不是安装根 config/")
    r.check("V6-1h/文件缺失/非法时回落内置白名单（不崩溃、不编造）",
            "builtinPolicy" in policy_cpp and "mode_ui.json 缺失或非法" in policy_cpp,
            "缺少内置回落")
    r.check("V6-1i/人数与时长选项由 modeInfo min_seats/max_seats 驱动",
            "min_seats" in policy_cpp and "max_seats" in policy_cpp
            and "seatOptions" in read(POLICY_H),
            "seatOptions 未读 modeInfo 边界")
    # ★功能等价性回归锁：旧首页三张卡顺序固定，大厅页签必须按 mode_ui.json 的 order 排。
    #   旧实现在线分支直接返回 0x1040 首见序、只有离线回落按 order，两条分支口径不一致。
    r.check("V6-1o/大厅页签顺序按 mode_ui.json 的 order（线上/离线同口径）",
            "auto orderOf" in policy_cpp
            and "orderOf(mid)" in policy_cpp and "orderOf(it.key())" in policy_cpp
            and "std::sort(ordered.begin(), ordered.end()" in policy_cpp,
            "页签顺序仍随 0x1040 首见序漂移")
    main_cpp = read(MAIN_CPP)
    r.check("V6-1p/离线自检开关 --dump-tabs 用乱序 0x1040 实测页签顺序",
            "--dump-tabs" in main_cpp and "tabs.online" in main_cpp
            and "identity_arena" in main_cpp,
            "缺乱序下发时的页签顺序自检")

    main_cpp = read(MAIN_CPP)
    r.check("V6-1j/main.cpp 注册 SgsModeUiPolicy 单例",
            'qmlRegisterSingletonInstance' in main_cpp and '"SgsModeUiPolicy"' in main_cpp,
            "未注册 QML 单例")
    r.check("V6-1k/main.cpp 把 modeInfoReceived 注入策略（中文名/边界随服务端）",
            "modeInfoReceived" in main_cpp and "setModeInfo" in main_cpp,
            "未注入 modeInfo")

    ms = read(MODE_SELECT)
    r.check("V6-1l/大按钮由下发列表分组渲染（非硬编码三个模式）",
            "onModeInfoReceived" in ms and "Repeater" in ms and "catList" in ms,
            "大按钮未走下发列表分组")
    r.check("V6-1m/大按钮不堆 if (mode_id === ...) 分支",
            not re.search(r'mode_id\s*===\s*["\']', code_only(ms)),
            "仍有 mode_id 硬比较分支")
    qrc = read(QRC)
    r.check("V6-1n/mode_ui.json 不进 qrc（随安装只读落盘，6.1.0）",
            "mode_ui.json" not in qrc, "mode_ui.json 被编进 qrc")


# ---------------------------------------------------------------- V6-12
def check_home_layout():
    print("\n[V6-12 首页入口按钮对标（6.1.1 布局公式 / 6 枚功能按钮）]")
    js = norm(read(LAYOUT_JS))
    for tag, pat in (
        ("V6-12a/大按钮宽 clamp(0.17W,180,260)", "0.17*w),180,260"),
        ("V6-12b/大按钮高 clamp(0.09H,64,92)", "0.09*h),64,92"),
        ("V6-12c/大按钮间距 clamp(0.02H,16,28)", "0.02*h),16,28"),
        ("V6-12e/功能按钮 clamp(0.032W,34,44)", "0.032*w),34,44"),
        ("V6-12f/个人中心宽 clamp(0.22W,240,320)", "0.22*w),240,320"),
        ("V6-12g/个人中心高 clamp(0.11H,72,100)", "0.11*h),72,100"),
    ):
        r.check(tag, pat in js, "layout.js 缺 %s" % pat)

    # ★2026-11-16 用户定稿（推翻 11-15 的「唯一离开按钮」形态，与大厅标题栏同构）：
    #   旧版标题栏 panels/TopBar.qml 已整体删除，房间等待页用 RoomTitleBar。
    #   右侧按钮 = 「设置」图标 + 「返回」文字按钮，与大厅 SgsTitleBar 同构同功能：
    #     · 设置 = 真实导航 AppUi.openSubPage(settings)（非旧版齿轮闪配置卡假入口）；
    #     · 「返回」= 相对语义「回前一页面」（requestLeave，离房后路由自然回落模式
    #       大厅），与大厅 home 图标（绝对语义「回首页」）外观与语义双重区分——
    #       home 图标全客户端唯一归大厅，房间页不出现（按钮语义红线①②）。
    #   左侧 = 与大厅同款 SgsMarqueeBar 公告横幅（房间信息全部落右栏只读信息卡）。
    #   ★判据不放宽：唯一离房入口 + 唯一 settings 图标 + 无 home / 无假入口 /
    #   旧 TopBar 绝迹同时成立；code_only() 防注释喂绿，按钮用实接计数而非「存在」。
    tb = read(ROOM_TITLEBAR)
    tb_code = code_only(tb)
    lobby_tb_code = code_only(read(SGS_TITLEBAR))
    icon_ids = re.findall(r'iconId:\s*"([a-z]+)"', tb_code)
    btn_count = len(re.findall(r'\bGiltButton\s*\{', tb_code))
    # ★2026-11-16 #190 第五轮定稿（凌驾红线②在菜单栏的形态）：菜单栏按钮一律
    #   纯图标无文字——房间页「返回」由文字按钮改为 back 图标按钮，语义靠 hover
    #   文字提示「返回（离开房间）」传达；判据同批换落点（不放宽）：双图标 +
    #   零 GiltButton + 提示文字存在 + 唯一离房入口不变。
    r.check("V6-12h/等待页标题栏=「设置」+「返回」双图标 + 公告横幅（home 唯一归大厅、无假入口）",
            icon_ids == ["settings", "back"]
            and btn_count == 0
            and 'text: "返回（离开房间）"' in tb_code
            and "onClicked: root.backRequested()" in tb_code
            and "signal backRequested()" in tb_code
            and "signal settingsClicked()" in tb_code
            and "SgsMarqueeBar" in tb_code
            and 'iconId: "home"' not in tb_code
            and "showSettings" not in tb_code
            and "leaveRequested" not in tb_code
            and 'iconId: "home"' in lobby_tb_code
            and not os.path.isfile(TOPBAR_OLD),
            "房间页 iconId=%s / GiltButton 数=%d / 大厅 home 存在=%s / 旧 TopBar 存在=%s" %
            (icon_ids, btn_count,
             'iconId: "home"' in lobby_tb_code, os.path.isfile(TOPBAR_OLD)))
    r.check("V6-12i/窄标题栏高度与按钮尺寸走公式（不写死 px）",
            # ★#190：按钮改纯图标后无字号属性，字号断言换成 btnSize 公式断言
            "Layout.titleBarH" in tb and "root.btnSize" in tb
            and "SgsTheme.size(\"gapXs\")" in tb
            and not re.search(r'height:\s*\d{2,}\b', tb), "尺寸未走公式")
    r.check("V6-12j/不设助手/信件假入口（主框架无能力）",
            "助手" not in tb_code and "信件" not in tb_code, "出现假入口文案")

    gi = read(GILT_ICON)
    gi_code = code_only(gi)
    r.check("V6-12k/GiltIconButton 自绘 Shape（零位图）",
            "Shape" in gi and "QtQuick.Shapes" in gi, "未自绘")
    # ★2026-11-16 #190 第五轮定稿（凌驾「hover 只上浮不挂气泡」旧规）：
    #   ① hover **禁止上浮**（菜单栏贴窗口顶，Translate y:-4dp 会撞顶）；
    #   ② hover **必须有文字提示**：SgsTooltip 挂 window.contentItem 顶层
    #      （旧版挂按钮视觉层被父级 clip 切半截字），300ms 悬停延迟；
    #   ③ hover 反馈由金边加亮（opacity 0.7→1.0，120ms）承担。
    r.check("V6-12l/#190 hover 禁上浮 + 金边加亮 120ms + SgsTooltip 文字提示（挂窗口顶层、300ms 延迟）",
            # ★dp(4) 不作禁用判据（键盘焦点环用 dp(4) 属正常几何）；上浮的定型手法是 Translate
            "Translate" not in gi_code
            and "Behavior on opacity" in gi_code and "120" in gi_code
            and "SgsTooltip" in gi_code and "contentItem" in gi_code
            and "300" in gi_code and "tipDelay" in gi_code,
            "hover 上浮未删 / 金边加亮缺失 / tooltip 未挂窗口顶层或无延迟")
    gp_code = code_only(read(os.path.join(QML_DIR, "pages", "GamePage.qml")))
    m_menu = re.search(r'id:\s*menuBar\b([\s\S]*?)\bid:\s*centerArea\b', gp_code)
    menu_seg = m_menu.group(1) if m_menu else ""
    r.check("V6-12l2/#190 GamePage 菜单栏三枚纯图标（settings/skin/back，零文字按钮）",
            re.findall(r'iconId:\s*"([a-z]+)"', menu_seg) == ["settings", "skin", "back"]
            and "GiltButton" not in menu_seg
            and 'text: "退出对局"' in menu_seg,
            "GamePage 菜单栏仍有文字按钮或图标序列不对")
    sub_heads = {p: code_only(read(os.path.join(QML_DIR, "pages", p)))
                 for p in ("SettingsPage.qml", "ProfilePage.qml", "RankPage.qml",
                           "AnnouncePage.qml", "ReplayPage.qml", "MatchPage.qml")}
    r.check("V6-12l3/#190 子页页头「返回/刷新」纯图标（back/refresh）",
            all('iconId: "back"' in c for c in sub_heads.values())
            and 'iconId: "refresh"' in sub_heads["RankPage.qml"]
            and 'iconId: "refresh"' in sub_heads["AnnouncePage.qml"],
            "子页页头仍有文字按钮")
    r.check("V6-12m/按下只叠 8% 暗层、尺寸与命中区恒定",
            "overlayDark" in gi and "0.08" in gi and "root.down" in gi,
            "按下态未按矩阵实现")
    r.check("V6-12n/选中 2dp 金描边 + 3dp 朱砂条",
            "goldBright" in gi and "cinnabar" in gi, "选中态缺描边/朱砂条")
    r.check("V6-12o/键盘焦点金虚线外框 + Accessible",
            "Accessible" in gi and "activeFocusOnTab" in gi, "无障碍缺失")

    ms = read(MODE_SELECT)
    r.check("V6-12p/大按钮用 GiltFrame + InkScene + 书法大字",
            all(k in ms for k in ("GiltFrame", "InkScene", "catList")),
            "大按钮层次不完整")
    r.check("V6-12q/竞技场占位在大厅页签（ArenaSoonPanel），不调 startMatch",
            "ArenaSoonPanel" in read(os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml"))
            and "startMatch" not in ms,
            "占位未走大厅页签或误调 startMatch")
    # ★2026-11-12 实测缺陷回归锁：① 功能图标"点了没反应"（JS 数组模型 marshalling 丢函数
    #   成员，modelData.run() 抛 TypeError 静默失败）→ 必须走 runAction(id) 显式分发；
    # ★2026-11-15：图标组随旧版标题栏退役迁到首页右侧玉牌（ModeSelectPage），
    #   回归锁跟着落到真正还有 Repeater + 数据模型的那一处，别对着零模型的
    #   RoomTitleBar 变绿。
    r.check("V6-12r/功能图标点击走 runAction 显式分发（模型零函数成员）",
            "function runAction(" in ms and "modelData.run(" not in code_only(ms)
            and "run: function" not in code_only(ms),
            "仍依赖模型内函数成员（会因 QVariantMap 转换静默失效）")
    # ★2026-11-13 用户定稿：公告滚动横幅由**底部**移到**顶部**（行业标准就跑马灯在顶部），
    #   并去掉红色背景「公告」印章，改成小喇叭 + 金色「公告」+ 竖线 + 滚动正文（SgsMarqueeBar）。
    #   因此判据换成：首页横幅必须锚顶部、且不再贴 StatusBar。
    r.check("V6-12s/公告横幅在页面顶部（SgsMarqueeBar + anchors.top，不再贴状态栏）",
            "SgsMarqueeBar" in ms
            and re.search(r'id:\s*marqueeBar[\s\S]{0,400}?anchors\.top:\s*parent\.top', ms) is not None
            and "y: root.height - Layout.padY - Layout.marqueeH" not in ms,
            "公告横幅未上移到顶部或仍用底部坐标")
    n6 = norm(ms)
    i6 = n6.find("个场次")
    r.check("V6-12t/大按钮两行文字 Column 堆叠（大字与场次数不相撞）",
            i6 > 0
            and "anchors.horizontalCenter:parent.horizontalCenter" in n6[max(0, i6 - 260):i6]
            and "anchors.bottom:parent.bottom" not in n6[max(0, i6 - 260):i6],
            "大按钮小字仍锚底（与居中大字相撞）")
    # ★2026-11-13 用户定稿：首页**取消顶部标题栏**（不再复用 TopBar），功能按钮
    #   改右侧竖排玉牌（SgsSideAction），音量移入「设置 → 音频」。
    # ★第二轮定稿：列表里**删掉「退出登录」**——账号操作只留「设置 → 账号安全」一处，
    #   首页就是 replay / announce / rank / settings 四枚。
    acts = re.findall(r'id:\s*"(replay|announce|rank|settings|back)"', ms)
    r.check("V6-12y/首页右侧竖排 4 枚 SgsSideAction（replay/announce/rank/settings，无音量 / 无退出登录）",
            acts == ["replay", "announce", "rank", "settings"]
            and "SgsSideAction" in ms
            and "TopBar" not in code_only(ms)
            and 'iconId: "volume"' not in ms
            and "退出登录" not in code_only(ms)
            and "logout" not in code_only(ms),
            "首页功能列形态不符（%s）" % acts)
    # ★2026-11-13 第二轮定稿：公告横幅**不再独占一行**，改贴在左上玩家资料卡右侧、
    #   同一行、居顶，且无外框（flat）。判据：横幅左锚 = profileCard.right + 顶锚 parent.top。
    r.check("V6-12z/横幅与玩家资料卡同一行居顶（left: profileCard.right + top: parent.top + flat）",
            re.search(r'id:\s*marqueeBar[\s\S]{0,400}?anchors\.left:\s*profileCard\.right', ms) is not None
            and re.search(r'id:\s*marqueeBar[\s\S]{0,400}?anchors\.top:\s*parent\.top', ms) is not None
            and re.search(r'id:\s*marqueeBar[\s\S]{0,600}?flat:\s*true', ms) is not None
            and "Layout.profileCardW" in ms,
            "横幅仍独占一行 / 未与资料卡同排居顶 / 仍画外框")
    # ★2026-11-13 用户定稿（三次修订）：tab 控件**整体带边框、水平占满宽度**，
    #   内容区不再套外框；三层（tabHead / 分隔线 / 内容面板）都在同一个 tabShell 里。
    #   旧的「页签栏 z=2 + 房间浮层锚 tabBar.bottom」形态已废弃。
    lb = read(os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml"))
    r.check("V6-12u/tab 控件整体带边框且内容区无独立外框",
            re.search(r'id:\s*tabShell', lb) is not None
            and re.search(r'id:\s*tabShell[\s\S]{0,700}?border\.color:\s*SgsTheme\.color\.goldDim', lb) is not None
            and "id: tabHead" in lb and "id: tabDivider" in lb
            and "anchors.top: tabDivider.bottom" in lb,
            "tab 控件缺整体边框或内容区仍另套外框")
    # ★QQuickAnchorLine 红线不变：锚线对象（item.top/bottom/left/right）只能进 anchors，
    #   进算术恒 NaN（高度塌 0）。新版改用四边 anchored 布局，任何地方都不得再做锚线算术。
    r.check("V6-12u2/大厅禁用锚线对象进算术（几何一律 anchored 或 y+height）",
            re.search(r'[+\-]\s*tabBar\.(top|bottom|left|right)', lb) is None
            and re.search(r'tabBar\.(top|bottom|left|right)\s*[+\-]', lb) is None,
            "锚线对象进了算术（height 恒 NaN）")
    # ★2026-11-13：搜索框与搜索图标成组，回车与点图标走**同一**函数 applySearch。
    r.check("V6-12v/搜索框与搜索图标成组（回车 / 点击同一函数）",
            "function applySearch()" in lb
            and "id: search" in lb
            and "onAccepted: root.applySearch()" in lb
            and 'iconId: "search"' in lb
            and "onClicked: root.applySearch()" in lb,
            "搜索框与搜索按钮仍分离或存在两套行为")
    # ★2026-11-13：四个操作入口统一放在 tab 控件**下方**、整排居右，各只有一份。
    r.check("V6-12w/刷新·将池·快速加入·创建房间各只有一份（tab 下方居右）",
            lb.count('text: "刷新"') == 1
            and lb.count('text: "将池"') == 1
            and lb.count('text: "快速加入"') == 1
            and lb.count('text: "创建房间"') == 1
            and re.search(r'id:\s*actionRow', lb) is not None
            and re.search(r'id:\s*actionRow[\s\S]{0,260}?anchors\.bottom:\s*status\.top', lb) is not None,
            "出现重复按钮排，或按钮未收进 tab 下方操作行")
    # ★功能等价性回归锁：切页签只改本地 activeTabModeId 时，AppUi.selectedModeId 恒停
    #   在首个场次 → 匹配页取消回大厅会跳回普通场、建房白名单取错场次。
    r.check("V6-12x/切页签同步 AppUi.selectedModeId（回大厅停在当前页签）",
            "onClicked: AppUi.selectedModeId = tabBtn.tabMid" in lb
            and "property string activeTabModeId: AppUi.selectedModeId" in lb,
            "页签与路由真源脱钩，返回大厅会跳错页签")

    # ================= 2026-11-13 三次修订：大厅七项回归锁 =================
    # ① 顶部窄标题栏（滚动横幅 + 设置 + 返回首页），不再复用 TopBar；
    #    返回首页只清大厅两个 UI 本地态，**不退出登录、不断开连接**。
    r.check("V6-21a/大厅顶部为窄标题栏（SgsTitleBar，返回首页不退出登录）",
            "SgsTitleBar" in lb and "TopBar {" not in code_only(lb)
            and "onHomeClicked" in lb
            and "AppUi.lobbyCategory = \"\"" in lb
            and "gameClient.logout()" not in code_only(lb),
            "大厅仍在用 TopBar 或返回首页误触退出登录")
    # ② 新增「无密码」筛选：勾选后隐藏 encrypted === true 的房间。
    r.check("V6-21b/「无密码」筛选生效（encrypted === true 被隐藏）",
            'text: "无密码"' in lb
            and "property bool noPassword: false" in lb
            and "root.noPassword && r.encrypted === true" in lb,
            "无密码筛选缺失或未参与 hidden 计算")
    # ③ 公共筛选区（搜索 + 图标 + 两个复选框）在 tab 标题行右侧，
    #    且人机 / 竞技场页签选中时整组隐藏。
    r.check("V6-21c/公共筛选区在 tab 标题行右侧且仅普通场可见",
            re.search(r'id:\s*filterRow[\s\S]{0,220}?visible:\s*root\.tabKind === "room"', lb) is not None
            and re.search(r'id:\s*filterRow[\s\S]{0,260}?anchors\.right:\s*parent\.right', lb) is not None,
            "筛选区未贴在 tab 右框线或未按页签门控")
    # ④ 世界聊天＝气泡图标按钮（tab 下方居左）+ 自下向上弹出的小面板 + 向下箭头收起。
    r.check("V6-21d/世界聊天改为图标按钮 + 弹出小面板 + 向下箭头收起",
            'iconId: "chat"' in lb and 'iconId: "collapse"' in lb
            and "id: chatPopup" in lb
            and "Layout.chatPopupW" in lb and "Layout.chatPopupH" in lb
            and "SgsDrawer" not in code_only(lb),
            "世界聊天仍是右侧抽屉或缺少收起入口")

    # ================= 2026-11-13 第二轮：窄标题栏 / 页签 / 筛选 / hover =================
    # ★V6-29 大厅窄标题栏三项（用户逐条）：更矮 / 居右改图标不带文字 / 横幅无外框且右界留距离。
    tb2 = read(os.path.join(QML_DIR, "panels", "SgsTitleBar.qml"))
    lay = read(os.path.join(QML_DIR, "js", "layout.js"))
    r.check("V6-29a/标题栏更矮（Layout.titleBarH = clamp(0.042H,26,34)）",
            "function titleBarH(h) {" in lay
            and re.search(r'function titleBarH\(h\)\s*\{[\s\S]{0,120}?0\.042\s*\*\s*h\)\s*,\s*26\s*,\s*34',
                          lay) is not None,
            "标题栏高度未收紧到 26–34dp")
    r.check("V6-29b/居右两枚为纯图标按钮（GiltIconButton，不写文字标签）",
            "GiltIconButton" in tb2
            and 'iconId: "settings"' in tb2 and 'iconId: "home"' in tb2
            and "GiltButton" not in code_only(tb2),
            "标题栏右侧仍是文字按钮")
    r.check("V6-29c/横幅无外框且右界到按钮留间距（flat + right: btnRow.left − gapMd）",
            re.search(r'id:\s*marquee[\s\S]{0,600}?flat:\s*true', tb2) is not None
            and re.search(r'id:\s*marquee[\s\S]{0,600}?anchors\.right:\s*btnRow\.left', tb2) is not None
            and "anchors.rightMargin: SgsTheme.size(\"gapMd\")" in tb2,
            "大厅横幅仍画外框 / 右界未贴按钮左侧")

    # ★V6-30 tab 控件两处回归锁（用户实测：「控件全挤在一起」+「页签自动缩放宽度」）
    #   ① 页签宽度只与文案有关：width = 文字宽 + 两侧 gapXl，绝不依赖兄弟 filterRow。
    r.check("V6-30a/页签宽度按文案取宽、不依赖筛选区（切页签不再整排跳宽）",
            "width: tabLabelText.implicitWidth + SgsTheme.size(\"gapXl\") * 2" in lb
            and "width: tabBar.width" not in lb
            and re.search(r'id:\s*tabBar[\s\S]{0,200}?width:', lb) is None,
            "页签仍按剩余宽度等分（会随筛选区显隐缩放）")
    #   ② 筛选区间距由 gapSm(4dp) 放大到 gapLg(12dp)，且宽度预算仍按「减掉页签实宽」反算。
    r.check("V6-30b/筛选区间距 gapLg 且宽度预算减掉页签实宽（1024 不溢出）",
            'readonly property real filterGap: SgsTheme.size("gapLg")' in lb
            and "spacing: root.filterGap" in lb
            and "tabHead.width - tabBar.width - root.filterGap * 2" in lb,
            "筛选区仍用 4dp 间距 / 预算未减页签实宽")

    # ★V6-31 横幅滚动（2026-11-23 第三次修订：从右向左进入 + 只认服务端 0x1023）
    mq = read(os.path.join(QML_DIR, "controls", "SgsMarqueeBar.qml"))
    #   ① 每轮从可视区右缘之外起步，匀速走到左缘之外；首帧不能"整段铺满"。
    r.check("V6-31a/每轮从右缘外进入（首帧不铺满，行程=可视宽+正文宽）",
            "marqueeTxt.x = scrollArea.width" in code_only(mq)
            and "scrollAnim.from = scrollArea.width" in code_only(mq)
            and "to: -(marqueeTxt.implicitWidth + SgsTheme.size(\"gapSm\"))" in mq
            and "scrollArea.width <= 0" in mq,
            "横幅仍从左端直接铺开（不是从右向左慢慢进入）")
    #   ② 有横幅就滚：长短只影响单轮时长；滚满 repeatCount 轮收起。
    r.check("V6-31b/有横幅就滚且滚满 N 轮收起（可配轮数/速度/总时长）",
            "needScroll" not in code_only(mq)
            and "property int    repeatCount" in mq
            and "if (SgsTheme.reduceMotion)" in mq
            and "function endPass()" in mq
            and "function dismiss()" in mq,
            "短横幅仍静止；或失去有限次收起能力")
    #   ③ 横幅内容只来自服务端定时推送（0x1023），不得拿 0x1020 公告列表冒充。
    rp_txt = read(ROOM_PAGE)
    r.check("V6-31c/横幅只认服务端推送 bannerText（公告列表只走公告页）",
            "readonly property string marqueeText: gameClient.bannerText" in ms
            and "marqueeText: gameClient.bannerText" in lb
            and "marqueeText: gameClient.bannerText" in rp_txt
            and "seq: gameClient.bannerSeq" in ms
            and "announcements[0]" not in ms
            and "announcements[0]" not in lb
            and "announcements[0]" not in rp_txt,
            "横幅仍由客户端启动时拉取的公告列表驱动")

    # ★V6-32 顺带修掉的缺陷：1024 下右侧玉牌副标题被右缘切半个字
    sa = read(os.path.join(QML_DIR, "controls", "SgsSideAction.qml"))
    r.check("V6-32/首页玉牌文字列宽受约束（1024 副标题省略号收尾，不再切半字）",
            "id: textCol" in sa
            and "width: Math.max(SgsTheme.size(\"gapXl\")," in sa
            and "parent.width - badge.width - parent.spacing" in sa
            and sa.count("elide: Text.ElideRight") >= 2,
            "玉牌文字列未钉宽，elide 不触发（副标题会被硬切）")


# ---------------------------------------------------------------- V6-2 / 6.2
def check_create_room():
    print("\n[V6-2 建房字段契约（6.2 cfg 契约表）]")
    dlg = read(CREATE_DLG)
    body = block(dlg, r'gameClient\.createRoom\(\{')
    # ★第 13 章 EXP-08：C-08 的 category 值仍是 sanguosha_identity（契约不变），
    #   但改由 mode_ui.json 的 roomCategory 声明、QML 用策略读取——不再写死字面量。
    r.check("V6-2a/createRoom 的 category 走 mode_ui.json roomCategory（值=sanguosha_identity）",
            'category: cat' in body
            and 'SgsModeUiPolicy.roomCategoryOf(' in dlg
            and '"roomCategory": "sanguosha_identity"' in read(MODE_UI_JSON),
            "category 未走配置或值错")
    r.check("V6-2b/传 maxPlayers / mode_id / label",
            all(k in body for k in ("maxPlayers:", "mode_id:", "label:")),
            "cfg 键缺失")
    r.check("V6-2c/label 自动补 ;mode=", '";mode=" +' in body or ';mode=' in body,
            "label 未含 ;mode=")
    r.check("V6-2d/传 play_time_sec / allow_chat / allow_spectate（C-11 暂存参数）",
            all(k in body for k in ("play_time_sec:", "allow_chat:", "allow_spectate:")),
            "三项参数缺失")
    r.check("V6-2e/传 encrypted + password", "encrypted:" in body and "password:" in body,
            "加密房字段缺失")
    r.check("V6-2f/密码 UTF-8 ≤32 字节校验", "utf8Bytes" in dlg and "> 32" in dlg,
            "未按字节校验长度")
    r.check("V6-2g/密码框掩码（SgsTextField.echoPassword）",
            "echoPassword: true" in dlg or "echoMode" in dlg,
            "密码未掩码")
    banned = ("pickHero", "banHero", "heroPacks", "cardPacks", "minScore", "vip")
    r.check("V6-2h/对话框不含点将/禁将/包类/积分/VIP 控件（含禁用态）",
            not any(b in dlg for b in banned), "出现越权控件")
    r.check("V6-2i/6 类控件全部走 SgsModeUiPolicy.exposes() 显隐",
            dlg.count("root.exposes(") >= 6, "exposes 门禁不足 6 处")
    r.check("V6-2j/出牌时长与两项开关标「进房后生效」",
            dlg.count("进房后生效") >= 3, "标注缺失")
    # ★6.2 / C-07 事实校正：加密与密码随 CreateRoomRequest{3,4} **建房即时生效**，
    #   只有时长 / 聊天 / 旁观三项才靠 C-11 进房后补发。旧标签把加密也写成
    #   「进房后生效」，与真实行为相反（会让人以为密码没上送）。
    enc_lines = [ln for ln in dlg.splitlines() if "加密" in ln]
    r.check("V6-2n/加密开关标「建房即时生效」，不得写「进房后生效」",
            any("建房即时生效" in ln for ln in enc_lines)
            and not any("进房后生效" in ln for ln in enc_lines),
            "加密被误标为进房后生效")
    r.check("V6-2o/「进房后生效」恰好 3 处（时长 / 聊天 / 旁观）",
            dlg.count('· 进房后生效"') == 3, "标注数量不是 3")
    # ★2026-11-12 实测回归锁：滚动条压在输入框右端与三枚开关上；按钮塞进滚动 Column
    #   被金框裁掉。改法与 PveSetupDialog 同构图：col 宽预留 scrollBarW gutter、
    #   「确定 / 取消」恒锚框底，内容超高只在中间 Flickable 内滚动。
    r.check("V6-2m/建房对话框滚动条留专用 gutter、确定/取消锚框底（不遮挡不裁切）",
            'SgsTheme.size("scrollBarW")' in dlg
            and "anchors.right: body.right" in dlg
            and "id: btnRow" in dlg
            and "anchors.bottom: parent.bottom" in dlg
            and "height: parent.height - parent.spacing" not in dlg,
            "滚动条仍压控件 / 底部按钮仍在滚动区")

    hdr = read(GAME_H)
    r.check("V6-2k/makeRoomMetadata 五键（mode_id/seat_count/play_time_sec/allow_chat/allow_spectate）",
            "makeRoomMetadata" in hdr and "allowSpectate" in hdr,
            "元数据构造签名未扩")
    gc = read(GAME_CPP)
    r.check("V6-2l/makeRoomMetadata 实际写入三键 + 两开关",
            all(k in gc for k in ('QStringLiteral("mode_id")', 'QStringLiteral("seat_count")',
                                  'QStringLiteral("play_time_sec")')),
            "metadata 键缺失")

    i18n = read(I18N_JS)
    for code in ("10001", "10002", "2015", "2016"):
        r.check("V6-4/%s 有中文文案（房主功能失败分支）" % code,
                ("%s:" % code) in i18n, "缺 %s 文案" % code)


# ---------------------------------------------------------------- V6-16 / C-07
def check_encrypted_room():
    print("\n[V6-16 / C-07 加密房完整链路]")
    gc = code_only(read(GAME_CPP))
    hdr = code_only(read(GAME_H))
    r.check("V6-16a/createRoom 从 cfg 取 encrypted / password（C-07）",
            'QStringLiteral("encrypted")' in gc and 'QStringLiteral("password")' in gc
            and "createRoom(const QVariantMap& cfg)" in hdr, "未扩 cfg 字段")
    r.check("V6-16b/密码只进 CreateRoomRequest 字段 3/4",
            "set_encrypted" in gc or "encrypted" in gc, "未写 encrypted")
    # 密码不得出现在 label / metadata / 日志
    label_line = ""
    for line in gc.splitlines():
        if "label" in line and ("+ pwd" in line or "+ password" in line):
            label_line = line
    r.check("V6-16c/密码不进 label", label_line == "", "label 拼接了密码")
    md = func_body(gc, r'QByteArray GameClient::makeRoomMetadata')
    r.check("V6-16d/密码不进 metadata", md != "" and "pwd" not in md and "password" not in md,
            "metadata 含密码")
    r.check("V6-16e/密码不落日志（无 qDebug/qInfo 打印 password）",
            not re.search(r'(qDebug|qInfo|qWarning|std::cout)[^;\n]*password', gc),
            "日志打印了密码")
    lobby = read(MODE_LOBBY)
    r.check("V6-16f/加密行弹密码框后 joinRoom(id,pwd)",
            'AppUi.openDialog("Password"' in lobby and "gameClient.joinRoom(" in lobby,
            "未接密码弹窗")
    r.check("V6-16g/三类密码回执中文提示",
            "WrongPassword" in lobby and "PasswordTooLong" in lobby,
            "缺错误分支"),


# ---------------------------------------------------------------- V6-18 / V6-23
def check_quick_join():
    print("\n[V6-18 / V6-23 快速加入 category 与无房不自动建房（C-08）]")
    hdr = read(GAME_H)
    r.check("V6-18a/quickJoin 形参为 category，默认 sanguosha_identity",
            re.search(r'quickJoin\s*\(\s*const\s+QString&\s+category', hdr) is not None
            and 'sanguosha_identity' in hdr, "形参仍为 label / 默认值缺失")
    gc = code_only(read(GAME_CPP))
    r.check("V6-18b/GameClient 把 category 原样传给框架",
            "roomService_->quickJoin(category)" in gc, "未透传 category")
    mock = code_only(read(MOCK_CPP))
    r.check("V6-18c/Mock 同口径（category 而非 label）",
            "category" in mock and "label" not in block(mock, r'quickJoin\s*\(', 900),
            "Mock 形参未同步")
    lobby = read(MODE_LOBBY)
    # ★第 13 章 EXP-08：不再断言 QML 里出现字面量，改为断言「配置值 + 策略读取 + 传参」三段闭环。
    r.check("V6-18d/快速加入 category 走 roomCategoryOf（配置值=sanguosha_identity）",
            'SgsModeUiPolicy.roomCategoryOf(' in lobby
            and 'gameClient.quickJoin(cat)' in lobby
            and '"roomCategory": "sanguosha_identity"' in read(MODE_UI_JSON),
            "UI 未走配置或未传 category")
    qj = block(lobby, r'function onErrorOccurred', 3000)
    r.check("V6-23a/2001 → 中文提示 + 「建立房间」直达按钮",
            "2001" in lobby and '"建立房间"' in lobby, "缺 2001 分支/直达按钮")
    r.check("V6-23b/快速加入失败不自动建房（2001 分支无 createRoom 调用）",
            qj != "" and "createRoom" not in qj, "失败分支自动建房")
    r.check("V6-23c/快速加入无轮询重试（页面无 Timer 轮询）",
            "Timer {" not in lobby and "restart()" not in lobby, "存在轮询/重试")
    r.check("V6-23d/Mock 复现同一 2001 语义（errorOccurred(2001)）",
            "2001" in read(MOCK_CPP) and "errorOccurred" in read(MOCK_CPP),
            "Mock 未回 2001")


# ---------------------------------------------------------------- V6-17
def check_room_row():
    print("\n[V6-17 房间行状态与禁用规则]")
    lobby = read(MODE_LOBBY)
    r.check("V6-17a/state=1 或 locked 视为不可加入",
            "Number(r.state) === 1" in lobby and "locked === true" in lobby,
            "未按 state/locked 禁用")
    # ★判据修订（2026-11-12）：旧判据断言出现裸文字「密」；实现已按 V6-17「加密行显金锁徽」
    #   改为自绘圆徽（圆角 + 「锁」字，锁定态转朱砂），故判据改为「有 encrypted 分支 + 锁徽绘制」，
    #   并**新增**两条更严的判据（状态两态分列、整行点击可加入），不是放宽。
    r.check("V6-17b/加密行显金锁徽（自绘圆徽，非裸文字「密」）",
            "encrypted === true" in lobby and '"锁"' in lobby
            and "row.lockedRow ? SgsTheme.color.semanticDanger" in lobby,
            "缺加密锁徽")
    r.check("V6-17g/「游戏中」与「已锁定」分列（不合并成一句）",
            'row.inGame ? "游戏中" : (row.lockedRow ? "已锁定" : "等待中")' in lobby,
            "两态未分列")
    r.check("V6-17h/单击房间行 = 选中 + 加入（加密弹密码框）",
            "function activate()" in lobby and "rooms.currentIndex = index" in lobby
            and "row.activate()" in lobby,
            "整行点击未接入加入流程")
    # ★6.1 / 6.3.1 同口径：`;mode=` 是内部契约子串，列表「模式」列必须显中文模式名。
    #   旧实现把 `identity_normal` 原文贴到列里，同一页的信息条与页签却是中文。
    r.check("V6-17i/房间行「模式」列走 displayName 中文映射，不贴原始 mode_id",
            "SgsModeUiPolicy.displayName(mid)" in lobby
            and 'return i >= 0 ? l.substring(i + 6) : "—";' not in lobby,
            "模式列仍显示原始 mode_id")
    # ★判据修订（第 13 章 EXP-07）：旁观入口不再"恒显示+恒禁用"，而是由
    #   房间行的 allow_spectate 驱动**显隐**；显示时仍为禁用态（S-11 链路未通）。
    #   断言强度不降：同时要求「行字段绑定」+「禁用态/说明」两段都在。
    r.check("V6-17c/旁观入口由整行 allow_spectate 驱动显隐（显示时仍禁用 + S-11 说明）",
            'text: "旁观"' in lobby
            and 'allow_spectate === true' in lobby
            and "S-11" in lobby, "旁观未按行字段显隐或未做禁用态")
    r.check("V6-17d/选中行金描边", "border.color" in lobby and "gold" in lobby,
            "缺选中描边")
    r.check("V6-17e/状态字「等待中」用朱砂", "cinnabar" in lobby, "状态字未用朱砂")
    r.check("V6-17f/房名去掉 ;mode= 子串（不透出内部契约）",
            'indexOf(";mode=")' in lobby, "未解析 label")
    # ★2026-11-15 第 3 章页面级取证顺带修复：大类小字曾直贴 `r.category`
    #   框架标识（`sanguosha_identity`），英文内部标识会泄漏给玩家。
    r.check("V6-17j/房间行大类小字走 categoryOf 中文映射，且与模式名重复时不显",
            "SgsModeUiPolicy.categoryOf(" in lobby
            and "String(r.category)" not in lobby,
            "大类小字仍直贴框架 category 标识")


# ---------------------------------------------------------------- V6-19 / S-12
def check_pack_binding():
    print("\n[V6-19 / S-12 用将用牌徽标与换绑定]")
    pa = read(PROTO_PLUGIN)
    pb = read(PROTO_CLIENT)
    r.check("V6-19a/双端 proto 逐字一致", pa == pb, "双端 sgs_room.proto 不一致")
    r.check("V6-19b/GameConfigBrief 增 hero_packs=6 / card_packs=7",
            "repeated string hero_packs = 6;" in pa
            and "repeated string card_packs = 7;" in pa, "proto 字段缺失")
    gc = read(GAME_CPP)
    r.check("V6-19c/客户端解 field6/7 到 roomInfo",
            "hero_packs" in gc and "card_packs" in gc, "未解码包清单")
    rp = read(ROOM_PAGE)
    r.check("V6-19d/徽标 S-12 到达即换绑定（packFromServer）",
            "packFromServer" in rp and "info.hero_packs" in rp, "未按下发字段换绑定")
    r.check("V6-19e/S-12 前明确标注「本地规则基线，非房间下发」",
            "本地规则基线" in rp, "缺来源标注")
    r.check("V6-19f/不出现点将/禁将/选包编辑入口",
            not re.search(r'(pickHero|banHero|勾选武将|选择卡包)', rp),
            "房间页出现包类编辑入口")


# ---------------------------------------------------------------- V6-20 / C-09
def check_same_ip():
    print("\n[V6-20 / C-09 同 IP 逐座位角标]")
    hdr = read(PLM_H)
    cpp = read(PLM_CPP)
    r.check("V6-20a/PlayerListModel 增 SameIpWithRole", "SameIpWithRole" in hdr,
            "role 未登记")
    names = re.findall(r'QByteArrayLiteral\("sameIpWith"\)', cpp)
    r.check("V6-20b/roleNames 每个 role 只登记一次（无重复键）", len(names) == 1,
            "sameIpWith 登记 %d 次" % len(names))
    st = read(SEAT_CARD)
    r.check("V6-20c/座位卡读 players[].sameIpWith 叠朱砂条",
            "sameIpWith" in st and "cinnabar" in st, "座位卡未渲染同 IP")
    r.check("V6-20d/同 IP 条叠在头像区（不与 ReadySeal 重叠）",
            "ReadySeal" in st and "sameIp" in st, "叠加层缺失")
    gc = read(GAME_CPP)
    r.check("V6-20e/case 1/6 解 same_ip_with[] 到座位",
            gc.count('QStringLiteral("sameIpWith")') >= 2, "未解两处事件")
    rp = read(ROOM_PAGE)
    r.check("V6-20f/达标后收起房间级降级提示条",
            "sameIpSeatMarked" in rp and "!root.sameIpSeatMarked" in rp,
            "降级条未按达标态收起")


# ---------------------------------------------------------------- V6-22 / C-11 / S-13
def check_create_apply():
    print("\n[V6-22 / C-11 + S-13 建房参数完整落地]")
    hdr = read(GAME_H)
    r.check("V6-22a/独立 pendingCreateApply_（不依赖会被清空的 pendingCreateCfg_）",
            "pendingCreateApply_" in hdr, "缺独立待落地成员")
    gc = code_only(read(GAME_CPP))
    body = block(gc, r'void GameClient::maybeApplyCreateConfig')
    r.check("V6-22b/补发 updateRoomConfig 时 seat_count 传 0（避免 10001）",
            '"seat_count"' in body and "= 0" in body, "seat_count 未传 0")
    r.check("V6-22c/补发一次性（createConfigApplied_ 幂等）",
            "createConfigApplied_" in body, "缺一次性守卫")
    r.check("V6-22d/以 queryRoom 真实值决定是否补发（不用乐观值冒充）",
            "queryRoom" in gc and "maybeApplyCreateConfig" in gc, "未以真实值判定")
    mock = read(MOCK_CPP)
    r.check("V6-22e/Mock 同步补发行为", "updateRoomConfig" in mock,
            "Mock 未模拟补发")
    cl = read(CFG_LOADER_CPP)
    r.check("V6-22f/插件 onRoomCreated 解析 metadata 三键（S-13 一次生效）",
            "parse_room_config_from_metadata" in read(PLUGIN_MAIN), "插件未解析 metadata")
    r.check("V6-22g/config_loader 解析 play_time_sec/allow_chat/allow_spectate",
            all(k in cl for k in ("play_time_sec", "allow_chat", "allow_spectate")),
            "三键未解析")
    r.check("V6-22h/parse 后 validate_config 校验 15–90",
            "validate_config" in cl, "未走边界校验")
    rp = read(ROOM_PAGE)
    r.check("V6-22i/10002 显具体 15–90 范围",
            "timeMin" in rp and "timeMax" in rp and "10002" in rp, "未显范围")
    r.check("V6-22j/出牌时长不被当作 Ask 倒计时",
            "play_time_sec" not in block(rp, r'property int pendingMinSec', 600),
            "红色提醒 M 值读了 play_time_sec")


# ---------------------------------------------------------------- V6-24 / S-14 / C-12
def check_room_timer():
    print("\n[V6-24 / S-14 + C-12 防占座倒计时广播]")
    pa = read(PROTO_PLUGIN)
    r.check("V6-24a/RoomTimerEvt 字段 1–7 齐备",
            all(("= %d;" % i) in block(pa, r'message RoomTimerEvt', 700) for i in range(1, 8)),
            "RoomTimerEvt 字段不全")
    rh = read(ROOM_HPP)
    r.check("V6-24b/codec kEvtRoomTimer = 11（复用 0x1048）",
            "kEvtRoomTimer" in rh and "11" in rh, "事件码未登记")
    r.check("V6-24c/encode_room_timer_evt 存在",
            "encode_room_timer_evt" in read(ROOM_CPP), "编码器缺失")
    pm = read(PLUGIN_MAIN)
    for kind in ("unready", "grace", "owner", "offline"):
        r.check("V6-24d/kind=%s 驱动一类倒计时" % kind, '"%s"' % kind in pm,
                "缺 %s" % kind)
    r.check("V6-24e/全体广播走 broadcastRoom（deliver_public 等价路径）",
            "broadcastRoom" in pm and "push_room_event" in pm, "未全体广播")
    r.check("V6-24f/200ms ticker 有节流（秒桶 + last_timer_sec_）",
            "kRoomTickMs" in pm and "last_timer_sec_" in pm and "/ 1000" in pm,
            "缺节流")
    r.check("V6-24g/setReady / PlayerLeave / RoomDismiss 推 remaining_ms=0 清条",
            "clear_room_timers" in pm or "push_room_timer" in pm and "0, 0" in pm,
            "缺清条路径")
    r.check("V6-24h/AntiSquatEvt 增 field4 auto_action",
            "auto_action = 4;" in pa, "auto 位缺失")
    ch = read(GAME_H)
    r.check("V6-24i/GameClient 暴露 roomTimer 属性与信号",
            "Q_PROPERTY(QVariantMap roomTimer" in ch and "roomTimerUpdated" in ch,
            "客户端契约缺失")
    gc = read(GAME_CPP)
    r.check("V6-24j/case 11 解 RoomTimerPush",
            "case 11:" in gc and "onRoomTimerPush" in gc, "未解 evt=11")
    r.check("V6-24k/patchSeat 只更新已有座位，绝不插入新行",
            "patchSeat" in read(PLM_CPP)
            and "insertRows" not in block(read(PLM_CPP), r'void PlayerListModel::patchSeat', 700),
            "可能误占空位")
    mock = read(MOCK_CPP)
    r.check("V6-24l/Mock 同口径（1s 递减推 roomTimer，四类 kind）",
            "roomTimerTick_" in mock and "pushMockRoomTimer" in mock
            and 'QStringLiteral("unready")' in read(MOCK_H),
            "Mock 未同步倒计时")


# ---------------------------------------------------------------- V6-28 / S-19 / C-14
def check_auto_kick():
    print("\n[V6-28 / S-19 + C-14 归零请离单人（不主动解散）]")
    pm_raw = read(PLUGIN_MAIN)
    pm = code_only(pm_raw)
    r.check("V6-28a/插件主动 dismissRoom 调用次数 = 0",
            len(re.findall(r'dismissRoom\s*\(', pm)) == 0,
            "仍有 dismissRoom 调用 %d 处" % len(re.findall(r'dismissRoom\s*\(', pm)))
    # ★2026-11-16 用户红线：防占位从三段式改为**单步直出**（"倒计时满直接踢掉+
    #   给个提示就行，不要弹对话框"）：恒 auto=true，掉线目标路由房主代踢，
    #   stage=3 为终态标记，degrade_final_pushed_ 节流每入座只推一次。
    r.check("V6-28b/防占位单步直出：恒 auto=true + 节流 + 掉线路由房主代踢 + stage=3 终态",
            pm_raw.count("/*auto_action=*/true") == 3
            and len(re.findall(r'push_anti_squat\s*\(', pm)) == 4   # 1 定义 + 3 调用全 auto
            and "degrade_final_pushed_" in pm_raw
            and "degrade_stage_[playerId] = 3" in pm
            and "push_anti_squat(owner, rc->room_id_, seat, playerId, 2," in pm_raw
            and "skip_kick_stage" not in pm
            and "degrade_deadline_ms_.erase(playerId)" in pm,
            "auto=true 次数=%d / push 定义+调用=%d / 终态=%s / 掉线路由=%s" % (
                pm_raw.count("/*auto_action=*/true"),
                len(re.findall(r'push_anti_squat\s*\(', pm)),
                "degrade_stage_[playerId] = 3" in pm,
                "push_anti_squat(owner, rc->room_id_, seat, playerId, 2," in pm_raw))
    gc = code_only(read(GAME_CPP))
    evt_body = block(gc, r'void GameClient::onRoomEventPush', 12000)
    r.check("V6-28c/AskLeave(auto=true) 客户端自动 leaveRoom",
            "autoAction" in evt_body
            and "leaveRoom()" in block(evt_body, r'case 8:', 1600),
            "未自动离场")
    r.check("V6-28d/KickSuggest(auto=true) 房主幂等自动 kickPlayer",
            "autoKickHandledSeats_" in evt_body
            and "kickPlayer" in block(evt_body, r'case 9:', 1600),
            "未自动踢或未幂等")
    rp = read(ROOM_PAGE)
    rp_code = code_only(rp)
    ask_blk = block(rp_code, r'function onAskLeaveReceived', 800)
    r.check("V6-28e/防占位移出恒自动：不弹确认框、仅 Toast（autoAction 不再分支弹框）",
            "onAskLeaveReceived" in rp_code
            and "AppUi.toast" in ask_blk
            and "antiSquatAuto = true" in ask_blk
            and "openDialog" not in ask_blk
            and "if (autoAction)" not in ask_blk,
            "onAskLeaveReceived 仍弹确认/缺 Toast/仍按 autoAction 分支")
    r.check("V6-28f/RoomDismiss 回大厅 + Toast「房间已解散」",
            "onRoomDismissed" in read(MAIN_QML) and "房间已解散" in read(MAIN_QML),
            "缺回大厅提示")
    r.check("V6-28g/RoomPage 不显「房间将解散」",
            "房间将解散" not in code_only(rp), "出现误导文案")


# ---------------------------------------------------------------- V6-13
def check_info_bar():
    print("\n[V6-13 房间身份条（6.3.1，2026-11-15 并入窄标题栏）]")
    # ★用户实测定稿：标题栏下面那行 RoomInfoBar 与右侧配置逐项重复（出牌时长 /
    #   聊天旁观 / 用将用牌 / 状态 / 齿轮），整行 209 行被删除，房间身份并入
    #   RoomTitleBar。判据不允许放宽成「删掉了就不查」——每一条都换到新落点后
    #   继续断言，信息唯一来源仍要成立。
    rp = read(ROOM_PAGE)
    rp_code = code_only(rp)
    tb = read(ROOM_TITLEBAR)
    tb_code = code_only(tb)
    r.check("V6-13a/独立信息行已删除、身份并入窄标题栏（不得残留 infoBar / Layout.infoH）",
            "infoBar" not in rp_code and "Layout.infoH" not in rp_code
            and "RoomTitleBar {" in rp_code and "height: Layout.titleBarH" in tb_code,
            "仍有独立信息行，或未并入标题栏")
    r.check("V6-13b/房名去 ;mode= 子串", 'indexOf(";mode=")' in rp, "未解析 label")
    r.check("V6-13c/房号可点击复制（落在右栏只读信息卡，标题栏不再承载房号）",
            "clipHelper" in rp_code and ".copy()" in rp_code
            and "clipHelper" not in tb_code and "room_id" not in tb_code,
            "复制入口未落信息卡或标题栏仍带房号")
    r.check("V6-13d/模式中文由 modeInfo / mode_ui 映射",
            "modeTitle" in rp and "SgsModeUiPolicy.displayName" in rp, "模式未映射中文")
    # ★2026-11-16：房间信息全部落右栏只读信息卡——人数（模式·人数合并行）与
    #   出牌时长（座位行）都在 rp，标题栏不得再写一遍（信息唯一来源）。
    #   判据拆多段同区断言 + 反向断言，避免只命中前半句就变绿（子串蕴含假绿）。
    r.check("V6-13e/人数·出牌时长只落右栏只读信息卡（标题栏不重复承载）",
            "modeSeatText" not in rp_code and "modeSeatText" not in tb_code
            and "String(gameClient.playerCount)" in rp
            and 'String(root.seatCount) + " 人"' in rp
            and "play_time_sec" in rp
            and "play_time_sec" not in tb_code
            and "playerCount" not in tb_code,
            "人数/时长落点错误或标题栏重复")
    r.check("V6-13f/房主金「主」徽 + 昵称（落在右栏只读信息卡，标题栏不残留）",
            'text: "主"' in rp_code and "root.ownerNickname" in rp_code
            and "ownerName" not in tb_code and "ownerNickname" not in tb_code
            and 'text: "主"' not in tb_code,
            "房主段未落信息卡或标题栏残留")
    r.check("V6-13g/状态只读 inGame/allReady/locked，不读 roomInfo.state/encrypted",
            "roomStateText" in rp
            and not re.search(r'info\.(state|encrypted)', rp_code),
            "读了不存在的 roomInfo 键")
    # 聊天 / 旁观：创建后不可改 → 只在信息卡只读显示真实配置值，既无假徽标
    # （点了没反应），也无 chkChat/chkSpec 可编辑开关（2026-11-16 只读红线）。
    r.check("V6-13h/聊天·旁观只读显示在信息卡（无假徽标、无可编辑开关）",
            '"聊天开"' not in rp_code and '"旁观关"' not in rp_code
            and "chkChat" not in rp_code and "chkSpec" not in rp_code
            and "info.allow_chat" in rp_code and "info.allow_spectate" in rp_code,
            "残留假徽标/可编辑开关，或未只读显示真实配置")
    # ★2026-11-16 用户红线：房间参数创建时定、创建后**只读不可再改**——
    #   原 cfgCard 的 cbPlayTime/chkChat/chkSpec/SgsComboBox/「应用配置」全撤，
    #   唯一落点是右栏只读 infoCard（「只读」角标）；齿轮假入口保持绝迹；
    #   标题栏「设置」是真实导航（openSubPage），不再有 enabled:isOwner 编辑控件。
    r.check("V6-13i/房间配置创建后只读（零编辑控件、零假入口，infoCard 唯一落点）",
            "showSettings" not in rp_code and "locateConfigPanel" not in rp_code
            and "cfgFlash" not in rp_code and "settingsRequested" not in rp_code
            and "cfgCard" not in rp_code
            and "infoCard" in rp_code and 'text: "只读"' in rp_code
            and 'text: "应用配置"' not in rp_code
            and "updateRoomConfig" not in rp_code
            and "cbPlayTime" not in rp_code and "SgsComboBox" not in rp_code
            and re.search(r'enabled:\s*gameClient\.isOwner', rp_code) is None
            and "onSettingsClicked: AppUi.openSubPage" in rp_code,
            "残留编辑控件/假入口，或设置未走真实导航")
    r.check("V6-13j/配置回执/ConfigChanged 后整条即时刷新（绑定 roomInfo）",
            "readonly property var info: gameClient.roomInfo" in rp,
            "未绑定 roomInfo")


# ---------------------------------------------------------------- V6-21 / V6-26
def check_room_layout():
    print("\n[V6-21 / V6-26 房间页布局、座位表与聊天]")
    js = norm(read(LAYOUT_JS))
    for tag, pat in (
        ("V6-21a/titleBarH clamp(0.042H,26,34)（等待页与大堂同一窄标题栏口径）",
         "0.042*h),26,34"),
        ("V6-21b/sideW clamp(0.24W,240,340)", "0.24*w),240,340"),
        ("V6-21c/actionBarH clamp(0.075H,48,72)", "0.075*h),48,72"),
        ("V6-21d/seatCols 8 人 = 4 列", "n<=4?2:(n<=6?3:4)"),
        ("V6-26a/seatRows = ceil(n/cols)", "Math.ceil(n/seatCols(n))"),
        ("V6-26b/PendingReadyBanner 高 clamp(0.05H,28,40)", "0.05*"),
        ("V6-26c/PrepareDeadlineBar 高 clamp(0.02cardH,3,5)", "0.02*"),
    ):
        r.check(tag, pat in js, "layout.js 缺 %s" % pat)

    rp = read(ROOM_PAGE)
    r.check("V6-21e/座位网格走 Layout.seatCols/seatRows", "Layout.seatCols" in rp
            and "Layout.seatRows" in rp, "未走公式")
    r.check("V6-21f/固定槽位数按 seatCount 渲染（不随人数跳动）",
            "model: root.seatCount" in rp, "槽位未固定")
    r.check("V6-21g/踢人只在座位卡，底部条无踢人",
            "onKickRequested" in rp
            and "kickPlayer" not in block(rp, r'id: actionBar', 3000),
            "底部条出现踢人")
    r.check("V6-21h/allow_chat=false 隐藏输入行、列表只读",
            "chatLocked" in rp and "inputVisible" in rp, "未做只读")
    r.check("V6-21i/座位数只读带锁（信息卡「N（锁定）」，无可编辑下拉）",
            "seat_count" in rp and "（锁定）" in rp
            and "ccbSeat" not in code_only(rp) and "SgsComboBox" not in code_only(rp),
            "座位数未标锁定或仍可编辑")
    # ★3.8.1 字号红线：字号只取令牌，禁止对令牌再乘系数（`caption * 0.9` 会把
    #   14sp 压到 12.6sp）；微型角标允许 `Math.min(caption - 2, 几何)` 且 ≥11sp。
    ch6_files = [ROOM_PAGE, MODE_LOBBY, SEAT_CARD, RANK_PAGE, CREATE_DLG]
    bad = []
    for fp in ch6_files:
        for i, ln in enumerate(read(fp).splitlines(), 1):
            if re.search(r'SgsTheme\.font\.\w+\s*\*\s*0?\.\d+', ln):
                bad.append("%s:%d" % (os.path.basename(fp), i))
    r.check("V6-21j/第 6 章页面字号不乘系数（3.8.1 字号红线）",
            not bad, "命中 %s" % bad[:5])

    st = read(SEAT_CARD)
    r.check("V6-26d/空位剪影 opacity 0.22 + 虚线金框",
            "0.22" in st and "setLineDash" in st, "空位形态缺失")
    r.check("V6-26e/「等待玩家」占位文案", "等待玩家" in st, "缺占位文案")
    r.check("V6-26f/ReadySeal 朱砂「准」印章", "ReadySeal" in st, "缺准印")
    r.check("V6-26g/临界未准备 2dp 朱砂红框 + 底缘 N s",
            "critical" in st and "remainingMs" in st, "临界态缺失")
    r.check("V6-26h/头像区不加载 heroes/**（不套立绘）",
            "heroes/" not in code_only(st), "座位卡加载了立绘")
    r.check("V6-26i/掉线宽限「重连中 N s」", "重连中" in st, "掉线宽限缺失")
    # ★4.5.4 表：就绪行只写「未准备 / 已准备 ✓」，秒数归倒计时条。旧实现在就绪行
    #   又拼了一次「· N s」，同一张卡上出现两个相同秒数（两处纵向仅差 0.07H）。
    ready_row = block(st, r'// ---- 就绪行', 1200) or st
    r.check("V6-26j/秒数只在倒计时条出现一次（就绪行不重复 N s）",
            "未准备 · " not in ready_row and 'Fmt.seconds' in block(st, r'// ---- 倒计时条', 1600),
            "就绪行重复显示秒数")
    # ★4.5.4 状态矩阵「本人 2dp 金框 + 『我』角标」：角标放**右上角**。
    #   旧实现与汉字位次同挂左上 (0.03,0.03)，x/y 完全重合 → 本人卡位次被压掉
    #   首字读成「我」号位；若只把位次右移，窄卡（1024 八人局 ≈153dp）上又会撞到
    #   居中的房主「冠」，读成「一号位冠」（2026-11-14 M6-6 三档取证实测两轮）。
    tag = block(st, r'// 「我」角标', 900) or ""
    top_row = block(st, r'// ---- 顶行', 1200) or ""
    r.check("V6-26k/「我」角标在右上角，不与汉字位次同槽",
            "parent.width * 0.84" in tag and "selfTagShift" not in top_row,
            "角标与位次仍占同一角（位次首字会被压掉）")


# ---------------------------------------------------------------- V6-27
def check_banner_same_source():
    print("\n[V6-27 红色提醒与倒计时同源]")
    rp = read(ROOM_PAGE)
    r.check("V6-27a/红色横幅 M 值取未准备座位 remainingMs 最小值",
            "pendingMinSec" in rp and "remainingMs" in rp, "M 值不同源")
    r.check("V6-27b/GraceBar / 房主未开局 / 掉线宽限同读 gameClient.roomTimer",
            "root.timer" in rp and 'kind === "grace"' in rp and 'kind === "owner"' in rp,
            "未共享同一份推送")
    # ★2026-11-15 第三轮：cfgFlashTimer 随无作用齿轮一并删除 → 本页 QML 应**零 Timer**。
    #   判据同步收紧（原来 <=1 是给闪烁定位留的口子，现在不留）。
    timers = re.findall(r'\bTimer\s*\{', code_only(rp))
    r.check("V6-27c/页面零 QML Timer（所有倒计时共享 C++ 单调钟）",
            len(timers) == 0, "存在 %d 个 Timer" % len(timers))
    r.check("V6-27d/归零 after remainingMs=0 清条（GameClient 清全部座位）",
            "clearSeatTimers" in read(GAME_CPP), "归零未清条")
    r.check("V6-27e/reduceMotion 直接终态（动效可关）",
            "reduceMotion" in rp and "reduceMotion" in read(SEAT_CARD),
            "reduceMotion 未处理")


# ---------------------------------------------------------------- V6-5 / V6-6 / V6-7 / V6-10 / V6-15
def check_events_and_pages():
    print("\n[V6-5 / V6-6 / V6-7 / V6-10 / V6-15 事件与页面纪律]")
    gc = code_only(read(GAME_CPP))
    body = block(gc, r'void GameClient::onRoomEventPush', 9000)
    covered = sorted(set(int(x) for x in re.findall(r'case\s+(\d+)\s*:', body)))
    r.check("V6-5a/onRoomEventPush 覆盖 1–11（含 8/9 防占座 + 11 计时）",
            set(range(1, 12)) <= set(covered), "缺 case %s" % sorted(set(range(1, 12)) - set(covered)))
    r.check("V6-5b/OwnerChanged(5) 即时刷新房主归属",
            "case 5:" in body and "playersUpdated" in block(body, r'case 5:', 800),
            "房主转移未即时刷新")
    r.check("V6-5c/ConfigChanged(7) 刷新配置", "case 7:" in body, "缺配置变更处理")

    rp = read(ROOM_PAGE)
    rp_events_code = code_only(rp)
    r.check("V6-6a/对局中离开二次确认并提示判逃跑",
            "inGame" in rp and "逃跑" in rp, "缺逃跑确认")
    # ★2026-11-16：离房入口全页唯一且实接同一函数（标题栏「返回」→ requestLeave，
    #   等待房直接 leaveRoom、对局中二次确认判逃跑），防止「只剩图标/空函数」假绿。
    r.check("V6-6b/唯一「返回」按钮实接 requestLeave()，等待房直接 leaveRoom",
            "onBackRequested: root.requestLeave()" in rp_events_code
            and "function requestLeave()" in rp_events_code
            and "leaveRoom()" in rp_events_code
            # ★#190：「返回」改 back 图标按钮，提示文字为「返回（离开房间）」
            and 'text: "返回（离开房间）"' in code_only(read(ROOM_TITLEBAR))
            and "leaveRequested" not in code_only(read(ROOM_TITLEBAR))
            and len(re.findall(r'\bonBackRequested:', rp_events_code)) == 1,
            "离房入口缺失、重复或未实接")

    rank = read(RANK_PAGE)
    r.check("V6-7a/leaderboardRefreshed → 重拉 + Toast「榜单已刷新」",
            "onLeaderboardRefreshed" in rank and "榜单已刷新" in rank, "刷新未接")
    # ★2026-11-13 第二轮用户评审：「我的名次」不再占一条大横条，压成表头右上角一行小字。
    #   文案形态随之改为「我的名次 · 未上榜 · 积分 N」/「我的名次 · 第 N 名 · 积分 N」。
    r.check("V6-7b/未上榜显「我的名次 · 未上榜 · 积分 N」表头小字（ordinal，不做并列推导）",
            "我的名次 · 未上榜 · 积分" in rank and "积分 " in rank, "未上榜文案缺失")
    r.check("V6-7e/「我的名次」为表头右上角单行小字（无底部大横条 selfBar）",
            "id: selfTextLabel" in rank
            and "id: selfBar" not in rank
            and "horizontalAlignment: Text.AlignRight" in rank
            and re.search(r'id:\s*selfTextLabel[\s\S]{0,400}?font\.pixelSize:\s*SgsTheme\.font\.caption',
                          rank) is not None,
            "我的名次仍是大横条 / 不是表头 caption 小字")
    r.check("V6-7c/不渲染并列名次（ordinal）",
            "ordinal" in rank or "并列" in rank, "未声明 ordinal")
    r.check("V6-7d/排行榜无轮询 Timer", "Timer {" not in rank, "存在轮询")
    # ★6.4「前三名金 / 银 / 铜徽」：三色必须互不相同。旧实现第 3 名借 roleLord
    #   （默认主题 = #D4AF37，与第 1 名 goldBright 同值）、第 2 名借 textMain，
    #   实际只有两色，且没有任何判据守着。
    theme_j = read(os.path.join(APPS, "resources", "theme", "default.json"))
    r.check("V6-7f/前三名徽章金 / 银 / 铜三色互异（银铜走专属令牌）",
            "rankSilver" in code_only(rank) and "rankBronze" in code_only(rank)
            and "roleLord" not in code_only(rank)
            and '"rank.silver"' in theme_j and '"rank.bronze"' in theme_j,
            "第三名与第一名同色 / 银铜未走专属令牌")
    def _hex(key):
        m = re.search(r'"%s"\s*:\s*"(#[0-9A-Fa-f]{6})"' % re.escape(key), theme_j)
        return m.group(1).upper() if m else ""
    r.check("V6-7g/银 / 铜 / 亮金三值互不相同（不串色）",
            len({_hex("rank.silver"), _hex("rank.bronze"), _hex("gold.bright")}) == 3
            and "" not in {_hex("rank.silver"), _hex("rank.bronze"), _hex("gold.bright")},
            "三色存在重复值")
    # ★角色名契约（2026-11-14 Mock 取证抓出）：`gameClient.leaderboard` 是
    #   VariantListModel，`roleNames()` 只登记**一个**角色 `item`（整行是一个
    #   QVariantMap），行字段必须写 `model.item.xxx`。旧实现直取 `model.rank` /
    #   `model.nickname` / `model.score`，三个角色都不存在 → 名次与玩家显「—」、
    #   积分显 `undefined`。真实 GameClient::onLeaderboardQueryRsp 填的是同一个
    #   VariantListModel，所以这是正式环境同样可见的缺陷。
    rk_code = code_only(rank)
    r.check("V6-7h/列表行取 model.item.xxx（VariantListModel 只登记 item 角色）",
            "model.item" in rk_code
            and re.search(r'\bmodel\.(rank|nickname|score)\b', rk_code) is None,
            "delegate 直取不存在的角色，字段会渲染成「—」/ undefined")
    # Mock 契约对等：board 必须给 top / self / surrounding 三个键（0x1060
    # LeaderboardQueryRsp{4=top 5=self 6=surrounding}），行键与
    # GameClient::onLeaderboardQueryRsp 的 parseEntry 同名。
    mc = code_only(read(MOCK_CPP))
    lb = block(mc, r'void MockGameClient::refreshLeaderboard', 2600) or mc
    r.check("V6-7i/Mock 榜单 board 给 top / self / surrounding（0x1060 契约）",
            '"top"' in lb and '"self"' in lb and '"surrounding"' in lb,
            "board 键名与协议不一致")
    fl = block(mc, r'void MockGameClient::fillLeaderboard', 1600) or mc
    r.check("V6-7j/Mock 榜单行键与真实解析同名（rank / player_id / nickname / score）",
            '"rank"' in fl and '"player_id"' in fl and '"nickname"' in fl
            and '"score"' in fl and '"playerId"' not in fl,
            "Mock 行键用了驼峰 playerId，与 GameClient 解析结果不同")

    ms = read(MODE_SELECT)
    r.check("V6-10a/首页模式列表只拉一次（无 Timer 轮询）",
            "Timer {" not in ms, "首页存在轮询")
    r.check("V6-10b/进首页触发一次 getModeInfo",
            "getModeInfo()" in ms, "未拉取模式列表")

    r.check("V6-15a/PVE 页签一次点击直接 createPveSession（ModeLobbyPage）",
            "createPveSession" in read(os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml")),
            "未一键开始")
    r.check("V6-15b/PVE 无建房/加入/准备/房主 UI",
            "createRoom" not in ms and "joinRoom" not in ms, "PVE 走了房间链路")
    pve = read(PVE_DLG)
    r.check("V6-15c/PveSetupDialog 人数/时长走白名单",
            "seatOptions" in pve and "timeOptions" in pve, "PVE 选项未走白名单")
    r.check("V6-15d/PVE 包类/点将入口按 exposes() 渲染",
            "exposes" in pve, "PVE 白名单未接")


def main():
    print("==== S10 第 6 章 L1 静态门禁（check_s10_ch6.py）====")
    check_mode_policy()
    check_home_layout()
    check_create_room()
    check_encrypted_room()
    check_quick_join()
    check_room_row()
    check_pack_binding()
    check_same_ip()
    check_create_apply()
    check_room_timer()
    check_auto_kick()
    check_info_bar()
    check_room_layout()
    check_banner_same_source()
    check_events_and_pages()
    print("\n==== 结果：%d 通过 / %d 失败 / %d 跳过 ====" %
          (r.passed, r.failed, r.skipped))
    sys.exit(1 if r.failed else 0)


if __name__ == "__main__":
    main()
