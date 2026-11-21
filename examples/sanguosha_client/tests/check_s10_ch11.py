# -*- coding: utf-8 -*-
"""S10 第 11 章 L1 静态验收：结算 / 设置 / 缩放（F-44、F-45、F-50、F-51 / 11.1…11.4）。

用法：python tests/check_s10_ch11.py
退出码：0 = 全绿；1 = 有 FAIL。

判据纪律（与第 2…10 章同口径）：
  · 只扫源码文本，不链接 C++、不起服务端（方案书 14.1 L1 定义）；
  · 断言语义「源—果配对」：既查实现处，也查唯一调用方（防止写了没人调）；
  · 反向断言与正向断言并列（例如既查 PVE 不显示积分，也查设置页不另存服务器条目）；
  · 扫描前一律去注释再判"不得出现"类规则（否则注释里的反面说明会被误判）。
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(CLIENT))
APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(APP, "qml")
DOC = os.path.join(CLIENT, "docs", "S10_ch11_测试与验收.md")
DOC_UI = os.path.join(ROOT, "examples", "sanguosha_cpp_plugin", "docs",
                      "三国杀客户端UI开发方案书.md")

RESULT = os.path.join(QML, "pages", "ResultPage.qml")
SETTINGS = os.path.join(QML, "pages", "SettingsPage.qml")
REPLAY = os.path.join(QML, "pages", "ReplayPage.qml")
SERVERS = os.path.join(QML, "pages", "ServerSelectPage.qml")
APPUI = os.path.join(QML, "state", "AppUi.qml")
MAINQML = os.path.join(QML, "main.qml")
ROUTE = os.path.join(QML, "js", "route.js")
MAINCPP = os.path.join(APP, "main.cpp")
FONTH = os.path.join(APP, "fonts", "SgsFonts.h")
FONTC = os.path.join(APP, "fonts", "SgsFonts.cpp")
AUDIOH = os.path.join(APP, "audio", "SgsAudioProvider.h")
AUDIOC = os.path.join(APP, "audio", "SgsAudioProvider.cpp")
CMAKE = os.path.join(APP, "CMakeLists.txt")
QRC = os.path.join(QML, "qml.qrc")
LAYOUT = os.path.join(QML, "js", "layout.js")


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
        if text.startswith("//", i) and not text.startswith("://", i - 1):
            j = text.find("\n", i)
            if j < 0:
                break
            i = j
            continue
        out.append(text[i])
        i += 1
    return "".join(out)


def main():
    c = Checker()
    missing = [p for p in (RESULT, SETTINGS, REPLAY, SERVERS, APPUI, MAINQML, ROUTE,
                           MAINCPP, FONTH, FONTC, AUDIOH, AUDIOC, CMAKE, QRC)
               if not exists(p)]
    if missing:
        print("缺少文件：")
        for p in missing:
            print("  - " + p)
        return 1

    rp = read(RESULT)
    rp_nc = strip_comments(rp)
    sp = read(SETTINGS)
    sp_nc = strip_comments(sp)
    rplay = read(REPLAY)
    rplay_nc = strip_comments(rplay)
    srv = read(SERVERS)
    srv_nc = strip_comments(srv)
    appui = read(APPUI)
    mainqml = read(MAINQML)
    mainqml_nc = strip_comments(mainqml)
    route = read(ROUTE)
    cpp = read(MAINCPP)
    fonth = read(FONTH)
    fontc = read(FONTC)
    audioh = read(AUDIOH)
    audioc = read(AUDIOC)
    cmake = read(CMAKE)
    qrc = read(QRC)
    layout = read(LAYOUT)

    # ================= C11-1 结算面板（11.1 / F-44） =================
    c.section("C11-1 结算面板（11.1 / F-44）")
    c.check("结果页已注册进 qrc 与路由表",
            "pages/ResultPage.qml" in qrc and "ResultPage.qml" in route)
    c.check("胜负标题四分支（主忠 / 反贼 / 内奸 / 平局）",
            all(s in rp for s in ("主公 · 忠臣 胜", "反贼 胜", "内奸 胜", "平局")))
    c.check("身份中文映射 0…3 + 未知（表驱动）",
            "_roleTable" in rp and "_roleUnknown" in rp and all(
                s in rp for s in ('0: { name: "主公"', '1: { name: "忠臣"',
                                  '2: { name: "反贼"', '3: { name: "内奸"',
                                  'name: "未知"')))
    c.check("逐座位：座位 / 昵称 / 身份 / 存活-逃跑", all(
        s in rp for s in ("号位", "rowNickname", "roleCn", '"逃跑" : "存活"')))
    c.check("积分取 results[] 自己那一行（不用兼容字段）",
            "modelData.score_delta" in rp and "score_delta_myself" not in rp_nc)
    c.check("积分仅普通场 / 竞技场显示（PVE 隐藏）",
            "visible: !root.pve" in rp and "text: \"积分 \" + root.deltaText" in rp)
    c.check("明细入口可展开 / 收起",
            "detailOpen" in rp and "收起明细" in rp and "查看明细" in rp)
    c.check("结算面板取证锚点（逐座位行 / 积分列 objectName）",
            '"sgs.result.row"' in rp and '"sgs.result.score"' in rp)
    c.check("--result-demo 仅注入展示数据（normal / pve 两态）",
            "--result-demo" in cpp and "startupResultDemo" in cpp
            and "startupResultDemo" in mainqml
            and 'String(startupResultDemo) === "pve"' in rp)
    c.check("结果页不写死颜色（只用 SgsTheme token）",
            not re.search(r"#[0-9a-fA-F]{3,8}\b", rp_nc) and "SgsTheme.color" in rp)

    # ================= C11-2 返回与再来一局（11.2 / F-45） =================
    c.section("C11-2 返回与再来一局（11.2 / F-45）")
    c.check("PVE 两键：再来一局 / 返回大厅",
            '"再来一局"' in rp and '"返回大厅"' in rp)
    c.check("PVE 再来一局复用同一配置（含包类/禁将/点将）",
            "AppUi.pveConfig()" in rp and "createPveSessionWithConfig" in rp)
    c.check("PVE 旧会话先离会（避免 10022 already in a pve session）",
            "leavePveSession()" in rp and "pendingReplay" in rp)
    c.check("返回大厅保留人机对战页签",
            "AppUi.resetPveExitState()" in rp)
    c.check("普通/竞技：返回房间并准备 + 等待房主提示",
            "setReady(true)" in rp and "已准备，等待房主开局" in rp)
    c.check("回放结束态：标题「回放结束」+「查看战报」打开录像列表",
            "回放结束" in rplay and '"查看战报"' in rplay
            and 'AppUi.openDialog("ReplaySelect"' in rplay)
    c.check("回放结束提供 finishReplay() 供第 12 章帧源调用",
            "function finishReplay()" in rplay and "root.ended = true" in rplay)
    c.check("回放态路由优先于结果面板（回放中结束不弹结算）",
            0 <= route.find("s.replay") < route.find("s.resultVisible"))
    c.check("--replay-ended 取证开关已接线",
            "--replay-ended" in cpp and "startupReplayEnded" in cpp
            and "startupReplayEnded" in rplay)

    # ================= C11-3 设置页（11.3 / F-50） =================
    c.section("C11-3 设置页（11.3 / F-50）")
    tabs = ['{ id: "audio",', '{ id: "video",', '{ id: "replay",',
            '{ id: "connection",', '{ id: "account",']
    c.check("左栏 5 个页签（音频/画面/录像/连接/账号安全）",
            all(t in sp for t in tabs))
    c.check("音频：三路音量 + 全部静音",
            all(s in sp for s in ("SgsAudio.volumeBgm", "SgsAudio.volumeSfx",
                                  "SgsAudio.volumeVoice", "SgsAudio.muteAll")))
    c.check("音频：语音字幕开关（控制 subtitles.json）",
            "SgsAudio.subtitlesEnabled" in sp
            and "subtitlesEnabled" in audioh and "subtitlesEnabled" in audioc)
    c.check("音频：无 BGM 时提示「未提供背景音乐」",
            "未提供背景音乐" in sp and "bgmProvided" in sp
            and "bgmProvided" in audioh and "bgmProvided" in audioc)
    c.check("画面：主题下拉来自 availableThemes，选择即 loadTheme",
            "SgsTheme.availableThemes" in sp and "SgsTheme.loadTheme" in sp)
    c.check("画面：三色预览卡 bg.base / gold / card.paper",
            all(s in sp for s in ('label: "bg.base"', 'label: "gold"',
                                  'label: "card.paper"')))
    c.check("画面：reduceMotion 开关 + 视口/缩放说明",
            "SgsTheme.reduceMotion" in sp and "缩放因子" in sp)
    c.check("录像：recordEnabled + recordDir() + 打开录像列表",
            "gameClient.recordEnabled" in sp and "gameClient.recordDir()" in sp
            and '"打开录像列表"' in sp and 'AppUi.openDialog("ReplaySelect"' in sp)
    c.check("连接：服务器列表入口跳 ServerSelectPage（共用 servers.json）",
            "管理服务器列表" in sp and "openSubPage(\"pages/ServerSelectPage.qml\")" in sp)
    c.check("连接：连接默认值 / SGS_ART_DIR / 窗口缩放说明",
            "连接默认值" in sp and "SGS_ART_DIR" in sp and "窗口 / 缩放" in sp)
    c.check("设置页不另存服务器条目（反向断言）",
            not any(s in sp_nc for s in ("servers.json", "writeServers", "saveServers")))
    c.check("账号安全：queryProfile(0) 进入本页签只拉一次",
            "gameClient.queryProfile(0)" in sp and "onSettingsTabChanged" in sp)
    c.check("账号安全：changePassword + 退出登录",
            "gameClient.changePassword" in sp and "gameClient.logout()" in sp)
    c.check("账号安全不重复放「切换服务器」按钮（唯一入口在连接页）",
            'text: "切换服务器"' not in sp[sp.find("id: accountPane"):])
    c.check("ServerSelectPage 子页模式：可返回、禁单击连接、隐藏进入上次服务器",
            "asSubPage" in srv and "返回设置" in srv and "leaveManage" in srv
            and srv.count("!root.asSubPage") >= 2)
    c.check("设置页不写死颜色（只用 SgsTheme token）",
            not re.search(r"#[0-9a-fA-F]{3,8}\b", sp_nc) and "SgsTheme.color" in sp)
    c.check("--settings-tab 取证开关有消费者",
            "startupSettingsTab" in mainqml and "startupSettingsTab" in cpp)

    # ================= C11-4 缩放 / 分辨率（11.4 / F-51） =================
    c.section("C11-4 缩放 / 分辨率（11.4 / F-51）")
    i_attr = cpp.find("AA_EnableHighDpiScaling")
    i_app = cpp.find("QGuiApplication app(")
    c.check("高 DPI 属性在构造 QGuiApplication 之前设置",
            0 <= i_attr < i_app)
    c.check("高 DPI 位图属性（AA_UseHighDpiPixmaps）", "AA_UseHighDpiPixmaps" in cpp)
    c.check("125%/150% 不四舍五入（PassThrough）",
            "setHighDpiScaleFactorRoundingPolicy" in cpp
            and "PassThrough" in cpp
            and cpp.find("setHighDpiScaleFactorRoundingPolicy") < i_app)
    c.check("最小可用尺寸 1024×640（layout.js 唯一真源）",
            "MIN_W = 1024" in layout and "MIN_H = 640" in layout
            and "minimumWidth: Layout.MIN_W" in mainqml
            and "minimumHeight: Layout.MIN_H" in mainqml)
    c.check("最小尺寸提示条（低于 1024×640 时显示）",
            '"sgs.minSizeHint"' in mainqml and "1024×640" in mainqml)
    i_font = cpp.find("SgsFonts::install")
    i_engine = cpp.find("QQmlApplicationEngine engine")
    c.check("字体装载在 QML 引擎建树之前",
            0 <= i_font < i_engine)
    c.check("字体查找顺序：SGS_ART_DIR → 安装 share → qrc",
            "SGS_ART_DIR" in fontc and "share/sanguosha/fonts" in fontc
            and '":/fonts"' in fontc)
    c.check("内嵌字体缺失时回落系统中文字体",
            "Microsoft YaHei" in fontc and "Noto Sans CJK SC" in fontc
            and "SimplifiedChinese" in fontc)
    c.check("字体源文件已纳入构建",
            "fonts/SgsFonts.cpp" in cmake and "fonts/SgsFonts.h" in cmake)
    c.check("--dump-fonts 诊断输出与退出码",
            "--dump-fonts" in cpp and "fonts.ok=" in cpp and "fonts.cjk=" in cpp)
    c.check("单因子缩放：applyScale 挂在 width/height 变化上",
            "function applyScale()" in mainqml
            and "onWidthChanged: applyScale()" in mainqml
            and "onHeightChanged: applyScale()" in mainqml)
    # ---- 11.4 渲染后端：弱显卡自动回退 CPU 软件渲染 ----
    c.check("渲染后端：OpenGL 探测 + 自动回退 software（11.4）",
            "probeOpenGL" in cpp and "setSceneGraphBackend" in cpp
            and 'QStringLiteral("software")' in cpp and "SGS_RENDER_BACKEND" in cpp
            and 0 <= cpp.find("decideRenderBackend()")
            and cpp.find("decideRenderBackend()") < cpp.find("QQmlApplicationEngine engine"))
    c.check("--dump-render 诊断输出（探测结论 / 最终后端 / 原因）",
            "--dump-render" in cpp and "render.opengl=" in cpp
            and "render.backend=" in cpp and "render.reason=" in cpp)
    c.check("窗口可最大化 / 全屏（F11 / Alt+Enter）",
            "Shortcut" in mainqml and "Window.FullScreen" in mainqml
            and "F11" in mainqml)

    # ================= C11-5 与方案书同步 / 文档 =================
    c.section("C11-5 与方案书同步 / 文档")
    ui_doc = read(DOC_UI) if exists(DOC_UI) else ""
    c.check("UI 方案书第 11 章覆盖 F-44 / F-45 / F-50 / F-51",
            "## 11. 结算与通用页面" in ui_doc
            and all(k in ui_doc for k in ("### 11.1 结算面板（F-44）",
                                          "### 11.2 返回与再来一局（F-45）",
                                          "### 11.3 设置页（F-50）",
                                          "### 11.4 多分辨率与自适应（F-51）")))
    c.check("第 11 章验收文档存在并含 C11 编号",
            exists(DOC) and ("C11-1" in read(DOC) if exists(DOC) else False))
    c.check("验收文档区分自动 / 手动项目",
            exists(DOC) and all(s in read(DOC) for s in ("自动", "手动"))
            if exists(DOC) else False)

    # ================= C11-6 移动端预留纪律（V11-12） =================
    c.section("C11-6 移动端预留纪律（V11-12）")
    qml_files = []
    for base, _, files in os.walk(QML):
        for fn in files:
            if fn.endswith(".qml"):
                qml_files.append(os.path.join(base, fn))
    pix_hits = []
    abs_xy_hits = []
    for p in qml_files:
        code = strip_comments(read(p))
        if "pixelDensity" in code:
            pix_hits.append(os.path.basename(p))
        for m in re.finditer(r"(?<![.\w])(?:x|y)\s*:\s*(\d{2,})\b", code):
            abs_xy_hits.append("%s:%s" % (os.path.basename(p), m.group(0)))
    c.check("V11-12a QML 零物理像素换算（pixelDensity）",
            not pix_hits, "命中: " + ", ".join(pix_hits[:4]))
    c.check("V11-12b QML 零绝对坐标字面量（>=10，几何走 Layout/SgsTheme）",
            not abs_xy_hits, "命中: " + ", ".join(abs_xy_hits[:6]))
    c.check("V11-12c 方案书登记拖牌等价手势与四个资源入口",
            "DragHandler" in ui_doc
            and all(k in ui_doc for k in ("image://sgs/", "SgsAudio.play()",
                                          "sgs_find_data_file()", "SgsTheme.loadTheme()")))

    print("\n---------------------------------------------")
    print("PASS %d / FAIL %d" % (c.passed, c.failed))
    return 0 if c.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
