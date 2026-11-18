# -*- coding: utf-8 -*-
# tests/check_s10_ch5.py —— S10 第 5 章 L1 静态门禁
# 「服务器选择、登录/注册、账号、公告与聊天」（UI 方案书 5.1–5.6）
#
# 判据映射（V5-x → 静态可查部分；真机/抓包部分见 docs/S10_ch5_测试与验收.md 手动项）：
#   V5-C01a/b  C-01 频道回落修复：sendChat 空 channel → __world__ / dm:<lo>:<hi>（双端）
#   V5-A03a/b  5.5.1 身份配比镜像表差集纪律：identity_table.js vs 插件 identity_table
#   V5-2a/b    5.2 校验未完成登录禁用：LoginPage versionOk 门禁 + 契约双侧 versionOk
#   V5-4a      5.2 两层版本校验模态阻断（versionMismatch → Confirm 阻断）
#   V5-5a/b    5.4 公告：publish_at epoch 毫秒口径 + 0x1022 角标与 Toast
#   V5-6a…e    5.5 聊天：ChatListModel 复用 / 权威频道串 / kind 分流 / allow_chat 只读 / 未读红点
#   V5-8a      5.5.1 身份构成条按 7.5 配比展开（IdTable.composition）
#   V5-3a      5.3 昵称失败码 10003–10007 中文文案齐备
#   V5-7a      5.3 改密成功吊销 token → 重登；对局中禁止改密
#   V5-10a     5.1/5.3 注册链路异步顺序（loggedIn 后 createNickname）
#   V5-11a     5.3 改密/改昵称入口唯一（登录/注册页无入口）
#   V5-1a      5.1 SgsServerConfig 四方法 + QSaveFile 用户态写入（不写源码/安装目录）
#
# 用法：python tests/check_s10_ch5.py
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
PLUGIN = os.path.normpath(os.path.join(CLIENT, "..", "sanguosha_cpp_plugin"))

QML_DIR = os.path.join(CLIENT, "apps", "sgs_qt", "qml")
GAME_H = os.path.join(CLIENT, "modules", "game", "include", "game_client.h")
MOCK_H = os.path.join(CLIENT, "modules", "game", "include", "mock_game_client.h")
GAME_CPP = os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp")
MOCK_CPP = os.path.join(CLIENT, "modules", "game", "src", "mock_game_client.cpp")
IDT_JS = os.path.join(QML_DIR, "js", "identity_table.js")
I18N_JS = os.path.join(QML_DIR, "js", "i18n.js")
GAMEPAGE = os.path.join(QML_DIR, "pages", "GamePage.qml")
ROOMPAGE = os.path.join(QML_DIR, "pages", "RoomPage.qml")
LOBBYPAGE = os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml")
LOGINPAGE = os.path.join(QML_DIR, "pages", "LoginPage.qml")
REGPAGE = os.path.join(QML_DIR, "pages", "RegisterPage.qml")
PROFILEPAGE = os.path.join(QML_DIR, "pages", "ProfilePage.qml")
ANNOUNCE = os.path.join(QML_DIR, "pages", "AnnouncePage.qml")
# ★2026-11-15 旧版标题栏退役：panels/TopBar.qml（玩家信息居左 + 一排按钮居右）
#   已整体删除，公告角标/Toast 的落点迁到首页 ModeSelectPage，退出登录确认文案
#   迁到设置页「账号安全」。判据跟着落点走，不允许靠「文件不存在 → 判据报错」放过。
MODESELECT = os.path.join(QML_DIR, "pages", "ModeSelectPage.qml")
SETTINGS_PAGE = os.path.join(QML_DIR, "pages", "SettingsPage.qml")
MAIN_QML = os.path.join(QML_DIR, "main.qml")
APPUI = os.path.join(QML_DIR, "state", "AppUi.qml")
SERVER_CFG_CPP = os.path.join(CLIENT, "apps", "sgs_qt", "config", "SgsServerConfig.cpp")
SERVER_CFG_H = os.path.join(CLIENT, "apps", "sgs_qt", "config", "SgsServerConfig.h")
SERVERSELECT = os.path.join(QML_DIR, "pages", "ServerSelectPage.qml")
LOGINPREFS_CPP = os.path.join(CLIENT, "apps", "sgs_qt", "config", "SgsLoginPrefs.cpp")
ROOMS_JSON = os.path.join(PLUGIN, "config", "sanguosha_rooms.json")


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


# ---------------------------------------------------------------- V5-C01
def check_c01_channel():
    print("\n[V5-C01 sendChat 空 channel 回落权威频道串（5.5.3 / A.6 C-01）]")
    for label, path in (("GameClient", GAME_CPP), ("MockGameClient", MOCK_CPP)):
        src = code_only(read(path))
        # 只看 sendChat 函数体
        m = re.search(r'void\s+\w*::sendChat\s*\(.*?\n\}', src, re.S)
        body = m.group(0) if m else ""
        r.check("V5-C01%s/空 channel 回落 __world__（%s）" % ("a" if "Game" in label else "b", label),
                '__world__' in body,
                "sendChat 未出现 __world__ 回落")
        r.check("V5-C01%s/私聊回落 dm:<lo>:<hi> 升序（%s）" % ("a" if "Game" in label else "b", label),
                'dm:%1:%2' in body or 'dm:' in body,
                "sendChat 未出现 dm: 权威频道串")
        r.check("V5-C01%s/旧回落 \"world\"/\"private:\" 已清（%s）" % ("a" if "Game" in label else "b", label),
                'QStringLiteral("world")' not in body and 'QStringLiteral("private:' not in body,
                "sendChat 仍残留 world/private: 旧回落")


# ---------------------------------------------------------------- V5-A03
def check_identity_table():
    print("\n[V5-A03 身份配比镜像表差集纪律（5.5.1 / 2.5 差集纪律）]")
    if not os.path.isfile(IDT_JS):
        r.check("V5-A03/identity_table.js 存在", False, "文件缺失")
        return
    js = read(IDT_JS)
    mirror = set(re.findall(r'^\s*(\d+)\s*:\s*\{', js, re.M))
    # 插件 config/sanguosha_rooms.json 全部 identity_table 键的并集
    # ★该 JSON 允许 // 与 /* */ 注释（ignore_comments=true），解析前先剥注释
    try:
        raw = re.sub(r'/\*.*?\*/', '', read(ROOMS_JSON), flags=re.S)
        raw = re.sub(r'//[^\n]*', '', raw)
        cfg = json.loads(raw)

        def walk(node, out):
            if isinstance(node, dict):
                tbl = node.get("identity_table")
                if isinstance(tbl, dict):
                    out.append(tbl)
                for v in node.values():
                    walk(v, out)
            elif isinstance(node, list):
                for v in node:
                    walk(v, out)

        tables = []
        walk(cfg, tables)
        union = set()
        for t in tables:
            union |= set(t.keys())
        # 官方表 = identity_normal 的 identity_table（总体方案书 7.5）
        normal_tbl = (cfg.get("sanguosha_identity", {})
                          .get("identity_normal", {})
                          .get("identity_table", {}))
        normal = set(normal_tbl.keys()) if isinstance(normal_tbl, dict) else set()
        r.check("V5-A03a/插件 identity_table 键 ⊆ 镜像表键（差集为空）",
                bool(union) and not (union - mirror),
                "差集(插件有镜像无): %s union=%s" % (sorted(union - mirror), sorted(union)))
        r.check("V5-A03b/镜像表键 == identity_normal 官方键（不自造档位）",
                bool(normal) and mirror == normal,
                "镜像=%s normal=%s" % (sorted(mirror), sorted(normal)))
    except Exception as e:                                   # noqa: BLE001
        r.check("V5-A03/插件 identity_table 可解析", False, str(e))
    # 配比数值与 7.5 一致（主/忠/内/反 顺序展开函数存在）
    r.check("V5-A03c/composition() 按 主→忠→内→反 展开",
            "for (i = 0; i < row.lord" in js and "row.loyal" in js
            and "row.spy" in js and "row.rebel" in js,
            "composition 展开顺序缺角色")
    r.check("V5-A03d/summary() 提供 hover 配比摘要",
            "本局共" in js and "主公" in js,
            "summary 缺 hover 文案")


# ---------------------------------------------------------------- V5-2 / V5-4
def check_version_gate():
    print("\n[V5-2/V5-4 两层版本校验与登录门禁（5.2）]")
    gh, mh = read(GAME_H), read(MOCK_H)
    r.check("V5-2a/GameClient 暴露 versionOk 属性 + versionOkChanged 信号",
            re.search(r'Q_PROPERTY\s*\(\s*bool\s+versionOk\b', gh) and
            "versionOkChanged" in gh,
            "game_client.h 缺 versionOk 契约")
    r.check("V5-2b/MockGameClient 同口径（V4-4 契约 ⊇）",
            re.search(r'Q_PROPERTY\s*\(\s*bool\s+versionOk\b', mh) and
            "versionOkChanged" in mh,
            "mock_game_client.h 缺 versionOk 契约")
    lp = read(LOGINPAGE)
    r.check("V5-2c/LoginPage 登录按钮 versionOk 门禁（校验未完成禁用）",
            "gameClient.versionOk" in lp,
            "LoginPage 未按 versionOk 禁用登录")
    r.check("V5-2d/LoginPage 状态条三态（校验中/通过/不匹配）",
            "版本校验中" in lp and "版本校验通过" in lp and "版本不匹配" in lp,
            "三态文案缺失")
    main = read(MAIN_QML)
    r.check("V5-4a/versionMismatch → 模态升级框阻断（不提供仍要继续）",
            "onVersionMismatch" in main and "versionBlocked" in main
            and "版本不匹配" in main and "cancelVisible: false" in main,
            "main.qml 版本阻断链路缺失或未禁取消")
    r.check("V5-4b/versionBlocked 阻断登录按钮",
            "versionBlocked" in lp and "AppUi.versionBlocked" in lp,
            "LoginPage 未接 versionBlocked")
    # ★真实联调发现：L1 版本被拒后 SDK 自动重连无限循环；且 L1 只弹 toast 不弹升级框
    gcpp = read(GAME_CPP)
    r.check("V5-4c/L1 版本被拒阻断重连（versionChecked(false) → disconnectFromServer）",
            "disconnectFromServer" in gcpp.split("versionChecked")[1][:600],
            "versionChecked(false) 未停重连")
    r.check("V5-4d/code=4 VersionRejected → versionBlocked + 升级模态（L1/L2 同口径）",
            "c === 4" in main and "showUpgradeModal" in main,
            "main.qml 未对 code=4 弹升级模态")


# ---------------------------------------------------------------- V5-5
def check_announce():
    print("\n[V5-5 公告（5.4：epoch 毫秒 / 0x1022 角标+Toast）]")
    an = read(ANNOUNCE)
    r.check("V5-5a/AnnouncePage publish_at 按毫秒口径（无 *1000 误乘）",
            "publish_at) * 1000" not in an and "publish_at)*1000" not in an,
            "publish_at 被误乘 1000（已是 epoch 毫秒）")
    r.check("V5-5b/AnnouncePage 时间走本地时间格式化（Fmt.hhmm）",
            "Fmt.hhmm(" in an,
            "AnnouncePage 未用 Fmt.hhmm 本地化")
    # ★2026-11-15：0x1022 的落点随旧版标题栏退役迁到首页（ModeSelectPage）。
    #   判据必须钉在**接入点**上：既要 announceUnread 置位、也要 toast 文案，
    #   缺任一条都不算「角标 + Toast」成立。
    ms5 = read(MODESELECT)
    r.check("V5-5c/0x1022 → 公告角标 + Toast「公告已更新」（首页 ModeSelectPage）",
            "onAnnouncementChanged" in ms5 and "公告已更新" in ms5
            and "announceUnread" in ms5,
            "首页 0x1022 角标/Toast 缺失")
    # ★2026-11-12 实测回归锁：公告页底部「刷新 / 返回」被 clipContent 裁成一条边。
    #   根因是 Column 自动排布 + Flickable 高 = parent.height - spacing - title*2，
    #   三块高度必然溢出；改为按钮锚底、详情区锚在按钮行之上。
    # ★2026-11-13 第二轮改写（用户：「点公告还是旧页面，按行业标准优化」）：
    #   旧形态还挂着 TopBar（个人中心卡 + 连接状态 + 功能图标组），与设置 / 排行 / 资料
    #   三页的紧凑页头不统一，底部按钮行又白占一条高度。定稿为「紧凑页头 + 左右双栏」：
    #   按钮上移到页头右侧，列表与详情各占一栏、各自吃满框高——底部无按钮行，
    #   所以「按钮被裁」的旧根因随之消失。判据同批换成新形态。
    an_code = code_only(an)
    r.check("V5-5d/公告页为紧凑页头 + 左右双栏（列表/详情），无 TopBar、无底部按钮行",
            "TopBar" not in an_code
            and "id: listFrame" in an_code and "id: detailFrame" in an_code
            and "anchors.left: listFrame.right" in an_code
            and "id: headerActions" in an_code
            and "id: actionRow" not in an_code,
            "公告页仍是 TopBar 旧形态 / 缺左右双栏结构")


# ---------------------------------------------------------------- V5-18
def check_logout_semantics():
    print("\n[V5-18 退出登录语义（2026-11-12 实测：三段跳 + 自动重登）]")
    gcpp = code_only(read(GAME_CPP))
    hdr = read(os.path.join(CLIENT, "modules", "game", "include", "game_client.h"))
    main_cpp = read(os.path.join(CLIENT, "apps", "sgs_qt", "main.cpp"))
    logout_fn = re.search(r'void GameClient::logout\(\).*?\n\}', gcpp, re.S)
    lbody = logout_fn.group(0) if logout_fn else ""
    r.check("V5-18a/logout 清空缓存凭据 + 复位自动注册标志（防重连自动重登）",
            all(k in lbody for k in ("user_.clear()", "pwd_.clear()",
                                     "autoRegister_ = false", "registerTried_ = false",
                                     "registerFirst_ = false")),
            "logout 仍留着 user_/pwd_ → SDK 自动重连后 versionChecked 会自动重登")
    r.check("V5-18b/logout 吊销本地 token + 置预期断连标记",
            "setToken(QByteArray(), QByteArray())" in lbody
            and "logoutPending_ = true" in lbody,
            "logout 未吊销 token / 未标记预期断连")
    disc = re.search(r'GalaxySession::disconnected.*?\n\s*\}\);', gcpp, re.S)
    dbody = disc.group(0) if disc else ""
    r.check("V5-18c/预期断连不翻 connected 态（UI 稳定停在登录页，不三段跳）",
            "silentLogout" in dbody
            and "if (!silentLogout) connected_ = false" in dbody
            and "if (!silentLogout) emit connectedChanged(false)" in dbody,
            "disconnected 未对退出登录做静默处理")
    r.check("V5-18d/退出登录窗口有看门狗兜底 + 重连成功即清标记",
            "logoutWatchdog_" in gcpp and "logoutPending_ = false" in gcpp
            and "logoutWatchdog_->stop()" in gcpp,
            "缺看门狗 / 重连成功后未清预期断连标记")
    r.check("V5-18e/离线自检开关 --dump-logout 可脚本验证凭据已清",
            "--dump-logout" in main_cpp and "logout.cached_after" in main_cpp
            and "hasCachedCredentials" in main_cpp and "hasCachedCredentials" in hdr,
            "缺离线退出登录契约自检")
    # ★2026-11-15：退出登录入口随旧版标题栏退役迁到设置页「账号安全」，
    #   确认文案的落点跟着改（不放宽判据：仍然要求文案与真实行为一致）。
    r.check("V5-18f/退出登录确认文案与真实行为一致（不谎称保留连接）",
            "重新输入账号密码" in read(SETTINGS_PAGE),
            "退出登录文案仍声称「当前服务器连接保留」")


# ---------------------------------------------------------------- V5-6
def check_chat():
    print("\n[V5-6 聊天（5.5：ChatListModel 复用 / 权威频道 / kind 分流 / 只读 / 未读）]")
    pages = (("GamePage", GAMEPAGE), ("RoomPage", ROOMPAGE), ("ModeLobbyPage", LOBBYPAGE))
    for name, path in pages:
        src = read(path)
        r.check("V5-6a/%s 复用 gameClient.chatMessages（ChatListModel）" % name,
                "gameClient.chatMessages" in src,
                "%s 未接 ChatListModel" % name)
    gp, rp, lp = read(GAMEPAGE), read(ROOMPAGE), read(LOBBYPAGE)
    r.check("V5-6b/GamePage 权威频道串（room: + __world__，无裸 world）",
            "room:" in gp and "__world__" in gp
            and not re.search(r'sendChat\(\s*"world"', gp),
            "GamePage 频道串不权威")
    r.check("V5-6c/RoomPage 权威频道串",
            "room:" in rp and "__world__" in rp,
            "RoomPage 频道串不权威")
    r.check("V5-6d/ModeLobbyPage 世界聊天显式 __world__",
            '"__world__"' in lp,
            "世界聊天未显式传 __world__")
    # kind 分流：BattleLog 不进聊天框
    r.check("V5-6e/GamePage 聊天与战报按 kind 分流（BattleLog 不进聊天框）",
            "isBattle" in gp and "Number(kind) === 2" in gp,
            "GamePage 缺 kind 分流")
    r.check("V5-6f/RoomPage 聊天按 kind 分流",
            "isBattle" in rp and "Number(kind) === 2" in rp,
            "RoomPage 缺 kind 分流")
    # allow_chat=false → 输入行隐藏 + 提示
    r.check("V5-6g/allow_chat=false 输入行隐藏 + 「本房已关闭聊天」（GamePage）",
            "allow_chat" in gp and "本房已关闭聊天" in gp and "inputVisible" in gp,
            "GamePage 只读聊天规则缺失")
    r.check("V5-6h/allow_chat=false 输入行隐藏 + 「本房已关闭聊天」（RoomPage）",
            "allow_chat" in rp and "本房已关闭聊天" in rp and "inputVisible" in rp,
            "RoomPage 只读聊天规则缺失")
    # 未读红点
    r.check("V5-6i/Tab 未读红点（GamePage/RoomPage 接 SgsTabBar unread）",
            "unread" in gp and "markUnread" in gp and "markUnread" in rp,
            "未读红点接线缺失")
    # 私聊分流占位（V5-6 保留能力、不设 tab）
    r.check("V5-6j/私聊 dm: 分流能力保留（ChatListModel channel 口径）",
            "dm:" in code_only(read(GAME_CPP)),
            "GameClient 缺 dm: 频道口径")
    # 时间本地化
    r.check("V5-6k/消息时间走 timeText（ChatListModel 本地时间）",
            "timeText" in gp and "timeText" in rp and "timeText" in lp,
            "timeText 未接")


# ---------------------------------------------------------------- V5-8
def check_identity_strip():
    print("\n[V5-8 身份构成条（5.5.1：公开配比展开）]")
    gp = read(GAMEPAGE)
    r.check("V5-8a/GamePage 身份构成条按 IdTable.composition 展开 RoleBadge",
            "IdTable.composition" in gp and "RoleBadge" in gp,
            "身份构成条未按配比展开")
    r.check("V5-8b/hover 配比摘要（IdTable.summary）",
            "IdTable.summary" in gp,
            "缺 hover 配比摘要")
    r.check("V5-8c/不泄露逐座位身份（不读 roleRevealed 做构成统计）",
            "roleComposition" not in code_only(gp),
            "旧 roleComposition（已亮明身份统计）仍残留")
    r.check("V5-8d/窄屏徽标间距降级 3dp（4.5.5 断点，badgeGap + Layout.isNarrow）",
            "badgeGap" in gp and "Layout.isNarrow" in gp,
            "窄屏间距未按 5.5.1 降为 3dp")


# ---------------------------------------------------------------- V5-2e/f/g / V5-15
def check_error_texts():
    print("\n[V5-2e/f/g / V5-15 错误码中文文案·调试模式（5.2）]")
    i18n = read(I18N_JS)

    def has_code(c):
        # 精确匹配 map 键（防 "3:" 被 "10003:" 子串误判）
        return re.search(r'(?<![\d])%d\s*:' % c, i18n) is not None

    # 5.2：业务错误码 10001–10030 按 2.4.2 给中文可读文案（10003-10007 走 nickErrorMap）
    biz_missing = [c for c in list(range(10001, 10003)) + list(range(10008, 10013))
                   + [10020, 10021, 10022, 10023, 10024, 10025, 10026, 10030]
                   if not has_code(c)]
    r.check("V5-2e/业务错误码 10001–10030 中文文案齐备（2.4.2 全集）",
            not biz_missing, "缺码: %s" % biz_missing)
    # 框架账号码 1001–1012（M-3 错误密码 1004 等）+ 聊天码 6001–6004 + 通用 3/4
    fw_missing = [c for c in list(range(1001, 1013)) + [6001, 6002, 6003, 6004, 3, 4]
                  if not has_code(c)]
    r.check("V5-2e2/框架账号码 1001–1012 + 聊天码 6001–6004 + 通用 3/4 文案齐备",
            not fw_missing, "缺码: %s" % fw_missing)
    r.check("V5-2f/统一入口 errorText() 分发全码 + 不显示裸码（debug 才附码值）",
            "function errorText" in i18n and "_withCode" in i18n,
            "i18n.js 缺 errorText 统一入口")
    main_qml = read(MAIN_QML)
    r.check("V5-2f2/main.qml onErrorOccurred 走 I18n.errorText（通用回落不再裸显 code）",
            "I18n.errorText" in main_qml,
            "main.qml 未走统一错误文案入口")
    # 调试模式：SGS_DEBUG=1 / --debug → sgsDebug 上下文属性（仅呈现层）
    mcpp = read(os.path.join(CLIENT, "apps", "sgs_qt", "main.cpp"))
    r.check("V5-2g/调试模式 sgsDebug 上下文属性（SGS_DEBUG=1 或 --debug）",
            "sgsDebug" in mcpp and "SGS_DEBUG" in mcpp,
            "main.cpp 未注册 sgsDebug")
    # ★单飞防重（真实联调发现：VersionCheck 双发 → 双重登录 → loggedInChanged 双发）
    gcpp = read(GAME_CPP)
    r.check("V5-2h/VersionCheck 单飞防重（versionCheckInFlight_，login*() 在途不重发）",
            "versionCheckInFlight_" in gcpp
            and gcpp.find("versionCheckInFlight_ = true") < gcpp.find("emit connectedChanged(true)"),
            "connected 回调未先置 inFlight 再发 connectedChanged，或 login*() 缺在途防重")
    sb = read(os.path.join(QML_DIR, "panels", "StatusBar.qml"))
    r.check("V5-15a/StatusBar host:port 仅调试模式可见（业务文案只显显示名）",
            "sgsDebug" in sb and "entry(" in sb,
            "StatusBar 缺调试 host:port 或未按 sgsDebug 门禁")


# ---------------------------------------------------------------- V5-16
def check_answer_guard():
    print("\n[V5-16 answerAsk 陈旧应答竞态守卫（10023/10021，M-5 真实联调发现）]")
    gcpp = code_only(read(GAME_CPP))
    mcpp = code_only(read(MOCK_CPP))
    # 守卫必须在组包（put_u64(b, 1, lastAskSeq_)）之前：无待应答询问不发 AnswerReq
    for label, src, pat in (("GameClient", gcpp, r'void\s+GameClient::answerAsk\s*\('),
                            ("MockGameClient", mcpp, r'void\s+MockGameClient::answerAsk\s*\(')):
        m = re.search(pat + r'.*?\n\}', src, re.S)
        body = m.group(0) if m else ""
        guard_at = body.find("return;")
        send_at = body.find("put_u64(b, 1, lastAskSeq_)")   # GameClient 组包点
        if send_at < 0:
            send_at = body.find("emit logLine")             # Mock 消费点
        r.check("V5-16a/%s answerAsk 发送/消费前有有效性守卫（ask 失效不发）" % label,
                bool(body) and guard_at >= 0 and send_at > guard_at,
                "%s answerAsk 缺「ask 已失效则不发」前置守卫" % label)
    # 对局结束/离场/复位必须作废待应答询问（clearCurrentAsk），防残留 lastAskSeq_ 发陈旧应答
    sites = all("clearCurrentAsk()" in re.search(
                    r'void\s+GameClient::%s\s*\(.*?\n\}' % fn, gcpp, re.S).group(0)
                for fn in ("onGameOverPush", "resetRoomState", "onPveLeaveRsp"))
    r.check("V5-16b/对局结束/离房复位/离场 三处作废待应答询问（clearCurrentAsk）",
            "void GameClient::clearCurrentAsk" in gcpp and sites,
            "game_over/resetRoomState/pveLeave 缺 clearCurrentAsk（陈旧 ask_seq 会发回服务端）")


# ---------------------------------------------------------------- V5-17
def check_change_pwd_semantics():
    print("\n[V5-17 改密「断开即成功」语义（5.1.1 契约，M-7 真实联调发现）]")
    gcpp = code_only(read(GAME_CPP))
    hdr = read(os.path.join(CLIENT, "modules", "game", "include", "game_client.h"))
    # ① 请求在途标志 + 3s 兜底定时器（断开/静默 = 成功的判定基础）
    r.check("V5-17a/changePassword 置在途标志 + 3s 兜底定时器（断开即成功）",
            "passwordChangeInFlight_ = true" in gcpp
            and "passwordChangeTimer_" in gcpp
            and "passwordChangeInFlight_" in hdr,
            "GameClient 缺 passwordChangeInFlight_/passwordChangeTimer_（5.1.1 断开即成功）")
    # ② 断连时若改密在途 → 发 passwordChanged(true)（成功回执被框架丢弃，断连是唯一到达路径）
    disc = re.search(r'GalaxySession::disconnected.*?\n\s*\}\);', gcpp, re.S)
    dbody = disc.group(0) if disc else ""
    ok_emit = ("passwordChangeInFlight_" in dbody
               and "emit passwordChanged(true" in dbody)
    r.check("V5-17b/disconnected 中改密在途 → passwordChanged(true)（断开即成功）",
            ok_emit,
            "disconnected 回调缺「改密在途→视为成功」补发（回执被 closing_ 丢弃）")
    # ③ 失败回执到达时清在途 + 停定时器（不与断连成功双发）
    rsp = re.search(r'case kMsgChangePassword:.*?break;', gcpp, re.S)
    rbody = rsp.group(0) if rsp else ""
    r.check("V5-17c/失败回执到达清在途标志 + 停 3s 定时器（防双发）",
            "passwordChangeInFlight_ = false" in rbody
            and "passwordChangeTimer_" in rbody,
            "kMsgChangePassword 回执处理缺清在途/停定时器")


# ---------------------------------------------------------------- V5-3 / V5-7 / V5-10 / V5-11
def check_account():
    print("\n[V5-3/V5-7/V5-10/V5-11 昵称·资料·改密·注册链路（5.1/5.3）]")
    i18n = read(I18N_JS)
    codes_ok = all(str(c) in i18n for c in (10003, 10004, 10005, 10006, 10007))
    r.check("V5-3a/昵称失败码 10003–10007 中文文案齐备", codes_ok, "i18n.js 缺码文案")
    r.check("V5-3b/10003 给可读原因且不回显原词（rule 口径）",
            "10003" in i18n and "不合规" in i18n
            and not re.search(r'10003:\s*"[^"]*\{msg\}', i18n),
            "10003 文案缺可读原因或回显了原词")
    pp = read(PROFILEPAGE)
    # ★2026-11-13 用户评审结论：改密属「账号与安全」，不属「玩家资料」。
    #   改密表单已从 ProfilePage 迁到 SettingsPage 的「账号安全」tab，
    #   因此 5.3 的这两条判据跟着迁移（判据不删，只是换宿主页面）。
    sp = read(os.path.join(QML_DIR, "pages", "SettingsPage.qml"))
    r.check("V5-7a/改密成功 → 提示重登 + logout（token 吊销）",
            "重新登录" in sp and "logout()" in sp and "changePassword" in sp,
            "SettingsPage「账号安全」改密后未引导重登")
    r.check("V5-7b/对局中禁止改密（UI 约束）",
            "inGame" in sp and "对局中禁止改密" in sp,
            "缺对局禁改密约束")
    r.check("V5-7c/玩家资料页不再承载改密表单（评审结论落地）",
            "changePassword" not in pp and "账号安全" in pp,
            "改密仍混在玩家资料里")
    login, reg = read(LOGINPAGE), read(REGPAGE)
    r.check("V5-11a/登录页无改密/改昵称入口",
            "changePassword" not in login and "changeNickname" not in login,
            "登录页出现改密/改昵称入口")
    r.check("V5-11b/注册页无改密/改昵称入口",
            "changePassword" not in reg and "changeNickname" not in reg,
            "注册页出现改密/改昵称入口")
    main = read(MAIN_QML)
    r.check("V5-10a/注册链路异步顺序：loggedIn 后 createNickname",
            "onLoggedInChanged" in main and "createNickname" in main,
            "注册昵称异步顺序缺失")
    r.check("V5-10b/pendingNickname 缓冲（AppUi）",
            "pendingNickname" in read(APPUI),
            "AppUi 缺 pendingNickname")
    # ★S10 昵称早判修复：登录链 emit loggedInChanged →（同步路由到首页）→ 再发
    #   queryProfile(0)；首页若在 onCompleted 早判 myNickname 必为空 → 强制昵称框
    #   每次登录必弹（已有昵称也弹）。判据：4.5.2 流程 1 必须等 0x1002 本人回执。
    gc_h = read(os.path.join(CLIENT, "modules", "game", "include", "game_client.h"))
    gc_cpp = read(os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp"))
    mcpp = read(os.path.join(CLIENT, "modules", "game", "include", "mock_game_client.h"))
    r.check("V5-10c/selfProfileLoaded 契约（本人资料回执标志）",
            "selfProfileLoaded" in gc_h and "selfProfileLoadedChanged" in gc_h
            and "selfProfileLoaded_ = true" in gc_cpp
            and "selfProfileLoaded" in mcpp,
            "GameClient/Mock 缺 selfProfileLoaded 契约（属性/信号/回执置位）")
    mp2 = read(os.path.join(QML_DIR, "pages", "ModeSelectPage.qml"))
    r.check("V5-10d/无昵称强制流程等回执不早判",
            "selfProfileLoaded" in mp2 and "nickGateCheck" in mp2
            and 'openDialog("Nickname"' in mp2,
            "ModeSelectPage 强制昵称流程未按 selfProfileLoaded 延迟判定")
    mp = read(os.path.join(QML_DIR, "pages", "ModeSelectPage.qml"))
    r.check("V5-3c/未创建昵称前不开放建房/入房/匹配（门禁）",
            "nickRequired" in mp or "请先创建昵称" in mp,
            "ModeSelectPage 昵称门禁缺失")


# ---------------------------------------------------------------- V5-1
def check_server_config():
    print("\n[V5-1 服务器配置单例（5.1：四级读取 / 用户态写入）]")
    cpp = read(SERVER_CFG_CPP)
    r.check("V5-1a/SgsServerConfig 四方法（reload/upsert/remove/markUsed 等）",
            all(k in cpp for k in ("reload", "upsertServer", "removeServer", "markUsed")),
            "SgsServerConfig 方法缺失")
    r.check("V5-1b/QSaveFile 原子写用户态（不写源码树/安装目录）",
            "QSaveFile" in cpp,
            "写回未用 QSaveFile 原子落盘")
    r.check("V5-1c/写回只落用户态（AppConfigLocation / SGS_CONFIG_DIR）",
            ("AppConfigLocation" in cpp) or ("SGS_CONFIG_DIR" in cpp),
            "写回路径不是用户态")
    hdr = read(os.path.join(CLIENT, "apps", "sgs_qt", "config", "SgsServerConfig.h"))
    r.check("V5-1d/QtCore only 红线（头文件不引 QtGui/QtQuick）",
            "QtGui" not in hdr and "QtQuick" not in hdr,
            "SgsServerConfig 引入了 GUI 依赖")


def check_login_rework():
    print("\n[V5-20 登录页行业标准重做（2026-11-13 用户实测 8 项）]")
    login = read(LOGINPAGE)
    login_code = code_only(login)
    # ① 登录页不能有「设置」入口：设置必须登录后才能进（4.5.2 A）。
    r.check("V5-20a/登录页无设置入口（设置仅登录后可用）",
            "Route.PAGES.settings" not in login
            and 'text: "设置"' not in login
            and "切换服务器" in login,
            "登录页仍暴露设置入口")
    # ② 「账号不存在时自动注册」不符合行业标准，登录页不得再暴露。
    #   ★只看去注释后的代码：头注释里会解释「autoRegister_ 契约保留但不再暴露」，
    #     用全文匹配会把注释误判成实现（假阳性）。
    r.check("V5-20b/登录页删除「账号不存在时自动注册」复选框",
            "自动注册" not in login_code and "autoRegister" not in login_code,
            "登录页仍暴露自动注册开关")
    # ③ 服务器 / 连接 / 版本校验合并成右下角**单行**，用「·」分隔。
    r.check("V5-20c/状态信息移到右下角单行（· 分隔）",
            "statusLine" in login
            and " · " in login
            and re.search(r'text:\s*root\.statusLine', login) is not None
            and re.search(r'anchors\.right:\s*parent\.right[\s\S]{0,200}?anchors\.bottom:\s*parent\.bottom'
                          r'[\s\S]{0,200}?text:\s*root\.statusLine', login) is not None,
            "状态信息未落右下角单行")
    # ④ 账号 / 密码 = 标签 + 输入框，且 Tab 键可依次切换聚焦（行业标准表单）。
    r.check("V5-20d/账号·密码为「标签+输入框」且 Tab 焦点链完整",
            'text: "账号"' in login and 'text: "密码"' in login
            and "tabNext: fPwd.input" in login
            and "KeyNavigation.tab" in read(os.path.join(QML_DIR, "controls", "SgsTextField.qml")),
            "表单不是标签+输入框，或缺 Tab 焦点链")
    # ⑤ 「记住密码」真正持久化：只回填表单，不进 SDK 凭据缓存、不自动登录（5.1/5.3 红线）。
    prefs_h = read(os.path.join(CLIENT, "apps", "sgs_qt", "config", "SgsLoginPrefs.h"))
    prefs_cpp = read(os.path.join(CLIENT, "apps", "sgs_qt", "config", "SgsLoginPrefs.cpp"))
    r.check("V5-20e/记住密码真正落盘（SgsLoginPrefs load/save + 登录页预填）",
            "SgsLoginPrefs.load()" in login and "SgsLoginPrefs.save(" in login
            and "QSaveFile" in prefs_cpp,
            "记住密码仍是纯内存开关（进页面仍为空）")
    r.check("V5-20f/记住密码不越红线（不碰 SDK 凭据、不自动登录）",
            "setToken" not in prefs_cpp and "sdk_->login" not in prefs_cpp
            and "login(" not in prefs_cpp
            and "只持久化登录页表单" in prefs_h,
            "持久化类把凭据写进了 SDK 或触发自动登录")
    # ⑥ 「记住密码」居左 /「注册新账号」居右，同一行（行业标准）。
    r.check("V5-20g/记住密码居左、注册新账号居右同一行",
            'text: "记住密码"' in login and 'text: "注册新账号 ›"' in login
            and re.search(r'id:\s*rememberBox[\s\S]{0,200}?anchors\.left:\s*parent\.left', login) is not None
            and re.search(r'id:\s*registerLink[\s\S]{0,260}?anchors\.right:\s*parent\.right', login) is not None,
            "两个入口未左右分置同一行")


# ---------------------------------------------------------------- V5-21 / V5-22
def check_account_security():
    print("\n[V5-21/V5-22 账号安全 tab 窗体布局 + 账号内容唯一处（2026-11-13 第二轮）]")
    sp = read(os.path.join(QML_DIR, "pages", "SettingsPage.qml"))
    sp_code = code_only(sp)
    pp = read(PROFILEPAGE)
    ms = read(os.path.join(QML_DIR, "pages", "ModeSelectPage.qml"))
    # ① 用户实测：「确认密码」四个字被右侧编辑框盖掉一部分。
    #   根因是标签列宽按 gapXl*2.6 ≈ 52dp 写死，装不下 4 个字且 Text 不省略。
    #   定稿：标签列宽按字号反算（body*4.9）+ 输入框给固定上限宽 + 标签 elide 兜底。
    r.check("V5-21a/改密表单为标准窗体布局（labelW=body*4.9 / fieldW 有上限 / 标签 elide）",
            "readonly property real formLabelW: Math.round(SgsTheme.font.body * 4.9)" in sp
            and "readonly property real formFieldW" in sp
            and sp.count("width: root.formLabelW") >= 3
            and sp.count("width: root.formFieldW") >= 3
            and sp.count("elide: Text.ElideRight") >= 3,
            "改密表单仍是旧比例（确认密码会被输入框覆盖）")
    # ② 账号信息（昵称 / 积分 / 账号 ID / 服务器）在账号安全 tab 内，账号 ID 取 0x1002 真值。
    r.check("V5-21b/账号信息（账号 / 积分 / 账号 ID / 服务器）在账号安全 tab 内",
            all(('text: "%s"' % k) in sp for k in ("账号", "积分", "账号 ID", "服务器"))
            and "accountInfo" in sp and "player_id" in sp,
            "账号信息缺字段 / 未取服务端 player_id")
    # ③ 会话操作（切换服务器 / 退出登录）**只在设置页**：首页与资料页都不再放。
    r.check("V5-21c/切换服务器 + 退出登录只在设置页（首页已无退出登录）",
            'text: "切换服务器"' in sp and 'text: "退出登录"' in sp
            and "logout()" in sp_code
            and "退出登录" not in code_only(ms) and "logout" not in code_only(ms),
            "退出登录仍散落在首页")
    # ④ 玩家资料页不留任何账号内容（旧版 3 个 tab 里那个 account tab 已删干净）。
    #   ★只判「有没有实现」：本页仍保留一句指路文案（账号操作统一在「设置 → 账号安全」），
    #     所以不能用「出现退出登录四个字」当判据，要判 logout() 调用与字段。
    r.check("V5-22a/玩家资料页无账号内容（无 account tab / player_id / 改密 / 退出登录调用）",
            "changePassword" not in pp and "player_id" not in pp
            and 'id: "account"' not in pp and "logout()" not in code_only(pp)
            and 'id: "profile"' in pp and "战绩" in pp
            and "设置 → 账号安全" in pp,
            "玩家资料页仍保留账号内容")
    # ⑤ 账号 ID 只在切到 account tab 时拉一次，不轮询（4.5 V4-11 同口径）。
    r.check("V5-22b/切到账号安全 tab 才拉一次本人资料（无 Timer 轮询）",
            "function onSettingsTabChanged()" in sp and "loadAccountInfo()" in sp
            and "queryProfile(0)" in sp and "Timer {" not in sp_code,
            "账号资料拉取时机不对或存在轮询")


# ---------------------------------------------------------------- 2026-11-14 第 5 章复审补强
def check_ch5_review():
    print("\n[V5-1e…V5-6m 第 5 章全面审查补强（2026-11-14）]")
    cfg = read(SERVER_CFG_CPP)
    cfg_code = code_only(cfg)
    sel = read(SERVERSELECT)
    sel_code = code_only(sel)
    login_code = code_only(read(LOGINPAGE))
    reg_code = code_only(read(REGPAGE))
    prefs = read(LOGINPREFS_CPP)
    gp = read(GAMEPAGE)
    rp = read(ROOMPAGE)

    # ① 1.4「启动读取顺序」四级：旧实现把两个用户态路径合并成二选一，只有三级。
    r.check("V5-1e/服务器配置四级读取（两个用户态候选 + 出厂基线 + 内嵌默认）",
            "const QStringList candidates = {userPath_, readFallbackPath_, factoryPath_};" in cfg_code
            and "readFallbackPath_ = QDir(appCfg)" in cfg_code
            and "builtinEntry()" in cfg_code,
            "四级读取仍被合并成三级（V5-14 无法命中）")
    # ② 1.4 解析失败 / 非法条目必须 Toast，只写 qWarning 等于用户不可见。
    r.check("V5-1f/解析失败与非法条目汇总成中文提示并由页面 Toast",
            "return lastLoadIssue_;" in cfg_code
            and "服务器列表有 %1 条配置无效，已忽略" in cfg
            and "invalidRows" in cfg_code and "parseFailures" in cfg_code
            and "var issue = SgsServerConfig.reload();" in sel_code
            and "AppUi.toast(issue" in sel_code,
            "非法条目只写 qWarning，用户不可见")
    # ③b 4.5.1 页头小字必须显示实际命中路径，不能指向不存在的 SGS_CONFIG_DIR。
    r.check("V5-1h/页头配置路径显示四级实际命中文件（非写回目标）",
            "Q_PROPERTY(QString activePath" in read(SERVER_CFG_H)
            and "activePath_ = usedPath;" in cfg_code
            and "SgsServerConfig.activePath" in sel_code,
            "回落到第 2/3 级时仍显示不存在的 userPath")
    # ③ 读取侧也不能只查 name/host/port，否则错 transport 会一路带到 connectToServer。
    r.check("V5-1g/load 逐条校验覆盖 transport / wsPort / wsHost",
            all(k in cfg_code for k in ("validPort(wsPort, true)",
                                        "validTransport(transport)",
                                        "validHost(wsHost)")),
            "读取侧字段校验不全")
    # ④ reachable 是「上次连接结果」，成功必须写 true，否则绿点恒灰。
    r.check("V5-2i/连接成功写回 reachable=true（在线绿点真的会亮）",
            "SgsServerConfig.markReachable(root.connectingId, true)" in sel_code,
            "只有失败写 false，markReachable(true) 零调用")
    # ⑤ 两层版本校验都要求「阻断重连」，不能只靠模态遮罩。
    r.check("V5-4e/versionBlocked 阻断重连（connectTo + 整行点击双守卫）",
            "if (AppUi.versionBlocked) return;" in sel_code
            and 'enabled: root.connectingId === "" && !AppUi.versionBlocked' in sel_code,
            "模态关闭后仍可点服务器名重连")
    # ⑥ 4.5.2 A 单行状态 + §6.3 承诺的 elide 兜底（旧实现两者皆无）。
    r.check("V5-20h/登录页右下单行状态有宽度上限与 elide 兜底",
            "width: Math.min(implicitWidth, parent.width * 0.60)" in login_code
            and "elide: Text.ElideLeft" in login_code,
            "长版本文案会溢出窗口并压到卡片")
    # ⑦ C5-1 陷阱：登录页已修，注册页不能留着写死 panelH。
    r.check("V5-20i/注册页卡片高度按内容自适应（C5-1 同口径）",
            "height: Math.min(Layout.panelH(root.width, root.height)," in reg_code
            and "col.implicitHeight + 2 * (contentInset" in reg_code
            and "id: col" in reg_code,
            "注册页仍写死 panelH，表单下方大片空白")
    # ⑧ 方案书 5.1 / M-17 写的是 login.json，旧实现落 login_prefs.json。
    r.check("V5-20j/记住密码落盘文件名与方案书 5.1 一致（login.json）",
            'QStringLiteral("login.json")' in prefs
            and "login_prefs.json" not in code_only(prefs),
            "文件名与方案书 / M-17 不符")
    # ⑧b M-16 第 ⑥ 项 Tab 焦点链：逐环实接校验，不能只查「出现过 KeyNavigation」。
    field = read(os.path.join(QML_DIR, "controls", "SgsTextField.qml"))
    chain = ("tabNext: fPwd.input", "tabNext: loginBtn",
             "KeyNavigation.tab: rememberBox", "KeyNavigation.tab: registerLink",
             "KeyNavigation.tab: fUser.input")
    r.check("V5-20k/Tab 焦点链 5 环闭合（账号→密码→登录→记住密码→注册→账号）",
            all(k in login_code for k in chain)
            and "activeFocusOnTab: true" in code_only(field)
            and "KeyNavigation.tab: root.tabNext" in code_only(field),
            "Tab 链有断环，M-16 第 ⑥ 项不成立")
    # ⑨ 5.5.3 只读提示必须与消息列表错开（静态「字样存在」判据查不出叠层）。
    for name, page, list_id in (("GamePage", gp, "chatList"),
                                ("RoomPage", rp, "roomChatList")):
        m = re.search(r'ListView\s*\{\s*id:\s*%s[\s\S]{0,400}' % list_id, page)
        r.check("V5-6l/%s 只读提示独占一行（列表锚 chatClosedHint.bottom）" % name,
                "id: chatClosedHint" in page
                and "anchors.top: chatClosedHint.bottom" in page
                and m is not None
                and "anchors.top: chanTabs.bottom" not in m.group(0)
                and "anchors.top: chatTabs.bottom" not in m.group(0),
                "提示与消息列表同锚，仍会叠字")
    # ⑩ PVE 首帧必须落世界 tab，否则发送频道与显示频道错位。
    for name, page in (("GamePage", gp), ("RoomPage", rp)):
        r.check("V5-6m/%s PVE 无房间频道时初始落世界 tab" % name,
                "onHasRoomChannelChanged: if (!hasRoomChannel) chanIndex = 1" in page
                and "Component.onCompleted: if (!hasRoomChannel) chanIndex = 1" in page,
                "首帧停在空房间 tab，发送回落世界导致频道错位")


def main():
    print("==== S10 第 5 章 L1 静态门禁（check_s10_ch5.py）====")
    check_c01_channel()
    check_identity_table()
    check_version_gate()
    check_announce()
    check_chat()
    check_identity_strip()
    check_error_texts()
    check_account()
    check_server_config()
    check_answer_guard()
    check_change_pwd_semantics()
    check_logout_semantics()
    check_login_rework()
    check_account_security()
    check_ch5_review()
    print("\n==== 结果：%d 通过 / %d 失败 / %d 跳过 ====" %
          (r.passed, r.failed, r.skipped))
    sys.exit(1 if r.failed else 0)


if __name__ == "__main__":
    main()
