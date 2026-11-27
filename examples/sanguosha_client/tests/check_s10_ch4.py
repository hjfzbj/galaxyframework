#!/usr/bin/env python3
# tests/check_s10_ch4.py —— S10 第 4 章「页面骨架与路由」L1 静态验收
#
# L1 = 纯静态：**不启动 sgs_qt.exe**，只扫源码文本 / 比对两份头文件 / 读安装目录文件清单。
# 与之配套的运行期黑盒在 check_s10_ch4_runtime.py（L2），人工项见
# docs/S10_ch4_测试与验收.md 第 4 节。
#
# ★纪律（与第 3 章同口径）：
#   · 不做白盒单元测试、不写 CMake test 目标、不链接 C++（方案书 1.5 第 5 条）；
#   · 断言全部落在"用户能观测到的产物"上：源码文本、头文件契约、安装目录文件。
#
# 覆盖的验收判据：
#   V4-3    QML 零 #ifdef（QML 目录内检索 SGS_QT_USE_MOCK / MockGameClient / Mock）
#   V4-4    契约一致性：MockGameClient ⊇ GameClient（属性/信号/Q_INVOKABLE）
#   V4-7    S9-G01…G04 既有静态检查不回归
#   V4-8    15 页齐备 + qml.qrc 收录 + route.js 的 PAGES 表与磁盘一一对应
#   V4-10   页面内无写死的几何字面量（>= 40 的 width/height/x/y/spacing/margin）
#   V4-13   竞技场 comingSoon 占位链路（模式卡占位 + MatchPage 两态 + 不发 startMatch）
#   V4-21   选将期路由由 currentAsk.type=17 驱动且优先于 inRoom/inGame
#   V4-25/26  源码树 servers.json 与安装根 config/servers.json 逐字节一致
#   V4-29   CMakeLists 零绝对路径 / 零 build-release|install-release 字面量 / DESTINATION 全相对
#   D-01    安装目录 DLL 集合 == 可执行文件依赖闭包（objdump -p 重算，双向比对）
#   D-02    安装目录无清单外 DLL（不足即缺、超了即多）
#   D-03    QML 源码 import 的模块 ⊆ 已安装 QML 模块
#   D-04    安装目录体积报告（信息项，不判失败）
#
# 用法：
#   python examples/sanguosha_client/tests/check_s10_ch4.py [--install <安装根>] [--no-deploy]
#   退出码 0 = 全绿；1 = 有 FAIL；2 = 环境不满足（找不到安装根等）。
import argparse
import glob
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_INSTALL = os.path.normpath(os.path.join(CLIENT, "..", "install-release", "sanguosha_client"))

QT_BIN = r"D:\360Downloads\msys2\ucrt64\bin"       # 只为 objdump / 找 Qt 插件源文件
OBJDUMP = os.path.join(QT_BIN, "objdump.exe")

QML_DIR = os.path.join(CLIENT, "apps", "sgs_qt", "qml")
APP_DIR = os.path.join(CLIENT, "apps", "sgs_qt")
MAIN_CPP = os.path.join(APP_DIR, "main.cpp")
QRC = os.path.join(QML_DIR, "qml.qrc")
ROUTE_JS = os.path.join(QML_DIR, "js", "route.js")
LAYOUT_JS = os.path.join(QML_DIR, "js", "layout.js")
GAME_H = os.path.join(CLIENT, "modules", "game", "include", "game_client.h")
MOCK_H = os.path.join(CLIENT, "modules", "game", "include", "mock_game_client.h")
SRC_SERVERS = os.path.join(APP_DIR, "resources", "config", "servers.json")

# 4.5 / 1.4 的十五个页面（V4-8）
PAGES15 = [
    "ServerSelectPage", "LoginPage", "RegisterPage", "ModeSelectPage", "ModeLobbyPage",
    "HeroPickPage", "MatchPage", "RoomPage", "GamePage", "ResultPage",
    "ReplayPage", "RankPage", "AnnouncePage", "SettingsPage", "ProfilePage",
]

# Mock 相对真实实现**允许**多出来的东西（12.9 数据规范预留，不得再增长）
MOCK_EXTRA_INVOKABLE = {"pauseMockEvents", "resetMock", "setEventIntervalMs"}
MOCK_EXTRA_SIGNAL = {"askResolved", "logLine", "mockEventPushed"}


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
    """去掉 // 行注释与 /* */ 块注释。

    ★为什么需要：4.3/4.5 的红线在源码里**是用注释写下来的**（例如
      `// ★comingSoon 态绝不调用 startMatch()（0x1082）`），
      直接对原文做 in 判断会把"讲清红线的那行注释"误判成"违反红线"。
    """
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)


def cmake_code_only(text):
    """去掉 CMake 的 # 行注释 + 括号参数注释（#[[ ]] / #[=[ ]=]）。

    ★2026-11-15 复审：V4-29d 最初直接复用 code_only()，而 CMake 注释是 `#`
      不是 `//`，方案书 2.6.1 里写红线用的 `cmake -S . -B build-xxx`、
      `--prefix` 全在注释中，导致「讲红线的注释」被误判成「违反红线」。
      V4-29a/b/c 早已逐行 `startswith("#")`，此处必须同口径。
    """
    text = re.sub(r'#\[\[.*?\]\]', '', text, flags=re.S)
    text = re.sub(r'#\[=+\[.*?\]=+\]', '', text, flags=re.S)
    return "\n".join(re.sub(r'(?<!\\)#.*$', '', ln) for ln in text.splitlines())


# ---------------------------------------------------------------- V4-3
def check_qml_pure():
    print("\n[V4-3 QML 零 #ifdef（4.2 编译期换桩必须对 QML 完全透明）]")
    banned = ("SGS_QT_USE_MOCK", "MockGameClient", "Mock")
    qml_files = glob.glob(os.path.join(QML_DIR, "**", "*.qml"), recursive=True)
    js_files = glob.glob(os.path.join(QML_DIR, "**", "*.js"), recursive=True)
    # ★复审补强：glob 为空时旧判据 "" not in ... 与 not [] 都恒真，先钉住扫描基数
    r.check("V4-3d/QML 扫描基数有效（qml ≥ 60 个、js ≥ 5 个，防空 glob 假绿）",
            len(qml_files) >= 60 and len(js_files) >= 5,
            "qml=%d js=%d" % (len(qml_files), len(js_files)))
    hits = []
    for path in qml_files + js_files:
        txt = code_only(read(path))
        for b in banned:
            if b in txt:
                hits.append("%s:%s" % (os.path.relpath(path, CLIENT), b))
    r.check("V4-3a/QML 目录内 Mock 相关字样命中 0（去注释后）",
            not hits, "命中: %s" % hits[:6])
    r.check("V4-3b/QML 目录内无 #ifdef 预处理（去注释后）",
            "#ifdef" not in "".join(code_only(read(p)) for p in qml_files))
    # 上下文属性名恒为 gameClient（QML 不区分两种实现）
    main_qml = code_only(read(os.path.join(QML_DIR, "main.qml")))
    r.check("V4-3c/QML 只按上下文属性 gameClient 取值（与实现无关）",
            "gameClient." in main_qml
            # 反向判据：业务契约不得被注册成 QML 单例（4.1 业务层访问方式红线）
            and not re.search(r'qmlRegisterSingleton\w*\s*\([^)]*GameClient',
                              code_only(read(MAIN_CPP))))
    # ★V4-5e：--dump-route 是离线调 Route.table()，绕过了 main.qml 的 Loader；
    #   必须另有一条 L1 判据守住「页面切换唯一由 resolve(snapshot) 决定」这根接线。
    r.check("V4-5e/main.qml 的 Loader.source 只由 Route.resolve(snapshot) 决定",
            re.search(r'source\s*:[^\n]*Route\.resolve\s*\(', main_qml) is not None,
            "Loader.source 未接 Route.resolve（L2 --dump-route 全绿也会是假绿）")


# ---------------------------------------------------------------- V4-4
def props(text):
    return set(re.findall(r'Q_PROPERTY\s*\(\s*[^()\n]*?\b(\w+)\s+READ\b', text))


def invokables(text):
    out = set()
    for m in re.finditer(r'Q_INVOKABLE\s+(.{0,200}?)\(', text, re.S):
        name = re.search(r'(\w+)\s*$', m.group(1).strip())
        if name:
            out.add(name.group(1))
    return out


def signals(text):
    m = re.search(r'\b(?:signals|Q_SIGNALS)\s*:', text)
    if not m:
        return set()
    tail = text[m.end():]
    end = re.search(r'\b(?:public|private|protected)(?:\s+slots)?\s*:|^\}\s*;', tail, re.M)
    seg = tail[:end.start()] if end else tail
    return set(re.findall(r'\bvoid\s+(\w+)\s*\(', seg))


def check_contract():
    print("\n[V4-4 契约一致性：MockGameClient ⊇ GameClient（4.2 / 14.1）]")
    real, mock = read(GAME_H), read(MOCK_H)
    rp, mp = props(real), props(mock)
    ri, mi = invokables(real), invokables(mock)
    rs, ms = signals(real), signals(mock)
    # ★复审补强：两侧共用同一套正则提取器，若提取器对称漏检则三集合全空、
    #   「差异为空」照样全绿。先钉住集合基数（真实实现当前 35/48/59）。
    r.check("V4-4g/契约集合提取有效（属性≥30 / Q_INVOKABLE≥40 / 信号≥50，防对称漏检假绿）",
            len(rp) >= 30 and len(ri) >= 40 and len(rs) >= 50
            and len(mp) >= 30 and len(mi) >= 40 and len(ms) >= 50,
            "real %d/%d/%d mock %d/%d/%d" % (len(rp), len(ri), len(rs),
                                             len(mp), len(mi), len(ms)))
    r.check("V4-4a/属性集合：Mock 覆盖真实实现",
            not (rp - mp), "Mock 缺属性: %s" % sorted(rp - mp)[:8])
    r.check("V4-4b/Q_INVOKABLE 集合：Mock 覆盖真实实现",
            not (ri - mi), "Mock 缺方法: %s" % sorted(ri - mi)[:8])
    r.check("V4-4c/信号集合：Mock 覆盖真实实现",
            not (rs - ms), "Mock 缺信号: %s" % sorted(rs - ms)[:8])
    r.check("V4-4d/Mock 专有 Q_INVOKABLE 仅限 12.9 预留的 3 个",
            (mi - ri) == MOCK_EXTRA_INVOKABLE, "多出: %s" % sorted(mi - ri - MOCK_EXTRA_INVOKABLE))
    r.check("V4-4e/Mock 专有信号仅限 12.9 预留的 3 个",
            (ms - rs) == MOCK_EXTRA_SIGNAL, "多出: %s" % sorted(ms - rs - MOCK_EXTRA_SIGNAL))
    r.check("V4-4f/C-16 改密能力两侧都有（changePassword + passwordChanged）",
            "changePassword" in ri and "changePassword" in mi
            and "passwordChanged" in rs and "passwordChanged" in ms)


# ---------------------------------------------------------------- V4-7
def check_s9_static():
    print("\n[V4-7 S9-G01…G04 既有静态检查不回归]")
    top = os.path.join(CLIENT, "CMakeLists.txt")
    top_txt = read(top) if os.path.isfile(top) else ""
    top_code = code_only(top_txt)
    r.check("V4-7a/S9-G01 apps/sgs_qt/main.cpp 仍在",
            os.path.isfile(MAIN_CPP))
    # ★复审修补：旧判据 `"prefix" in qrc` 对任何合法 qrc 都恒真，
    #   S9-G02 真正要守的是 `/qml` 前缀与 main.qml 被收录。
    r.check("V4-7b/S9-G02 qml.qrc 的 /qml 前缀与 main.qml 收录（去注释后）",
            os.path.isfile(os.path.join(QML_DIR, "main.qml"))
            and 'prefix="/qml"' in code_only(read(QRC))
            and "<file>main.qml</file>" in code_only(read(QRC)))
    r.check("V4-7c/S9-G03 GUI 开关为 option 分段 find（去注释后）",
            "option(SGS_BUILD_QT_GUI" in top_code
            and re.search(r'if\s*\(\s*SGS_BUILD_QT_GUI\s*\)', top_code) is not None)
    # ★复审修补（确凿假绿）：旧判据 `"SGS_CORE_DIR" in top_txt` 命中的是第 23 行
    #   **注释**「不设 SGS_CORE_DIR 之类的可覆盖变量」，变量在代码里根本不存在。
    #   总体方案书 2.6.3 定稿客户端为独立工程，sgs_core 走相对 add_subdirectory；
    #   判据与方案书 V4-7 表述同批改为这个真实接线。
    r.check("V4-7d/S9-G04 sgs_core 以相对 add_subdirectory 引入（2.6.3 独立工程；去注释后）",
            re.search(r'add_subdirectory\s*\(\s*sgs_core\s*\)', top_code) is not None
            and not re.search(r'\$\{\s*SGS_CORE_DIR\s*\}', top_code),
            "相对 add_subdirectory(sgs_core) 缺失或被可覆盖变量替代")


# ---------------------------------------------------------------- V4-8
def check_pages():
    print("\n[V4-8 十五个页面齐备且被 qrc / 路由表收录]")
    missing = [p for p in PAGES15
               if not os.path.isfile(os.path.join(QML_DIR, "pages", p + ".qml"))]
    r.check("V4-8a/pages/ 下 15 个页面文件齐备", not missing, "缺: %s" % missing)

    qrc = read(QRC)
    not_in_qrc = [p for p in PAGES15
                  if ("pages/%s.qml" % p) not in qrc]
    r.check("V4-8b/15 个页面全部被 qml.qrc 收录（漏一个就是运行期白屏）",
            not not_in_qrc, "未收录: %s" % not_in_qrc)

    route = read(ROUTE_JS)
    pg_block = re.search(r'var\s+PAGES\s*=\s*\{(.*?)\};', route, re.S)
    route_pages = set()
    if pg_block:
        route_pages = set(re.findall(r'"(pages/\w+\.qml)"', pg_block.group(1)))
    disk_pages = set("pages/%s.qml" % p for p in PAGES15)
    r.check("V4-8c/route.js 的 PAGES 表与磁盘 15 页一一对应",
            route_pages == disk_pages,
            "多: %s 缺: %s" % (sorted(route_pages - disk_pages),
                              sorted(disk_pages - route_pages)))

    # ★全量比对：qml.qrc 与磁盘上的 .qml/.js 必须一一对应。
    #   只查 15 个页面会把"组件/JS 漏收录"漏掉 —— 那种漏项在 Release 里是
    #   `qrc:/qml/xxx.qml: No such file`，界面直接白屏。
    listed = set(m.group(1) for m in re.finditer(r'<file>([^<]+)</file>', qrc))
    on_disk = set()
    for path in glob.glob(os.path.join(QML_DIR, "**", "*"), recursive=True):
        if os.path.isfile(path):
            rel = os.path.relpath(path, QML_DIR).replace(os.sep, "/")
            if rel.endswith((".qml", ".js")):
                on_disk.add(rel)
    r.check("V4-8e/qml.qrc 与磁盘 .qml/.js 全量一一对应（%d 个）" % len(on_disk),
            on_disk == listed,
            "漏收录: %s 多余项: %s"
            % (sorted(on_disk - listed), sorted(listed - on_disk)))

    # 区域齐备（4.5）：每页至少有一个 4.5 规定的区域级构件或页面标题
    thin = []
    for p in PAGES15:
        txt = read(os.path.join(QML_DIR, "pages", p + ".qml"))
        if len(txt.strip()) < 800:
            thin.append("%s(%d 字节)" % (p, len(txt)))
    r.check("V4-8d/无空壳页面（每页 >= 800 字节实作）", not thin, "过薄: %s" % thin)


# ---------------------------------------------------------------- V4-10 / 19
def check_no_hard_geometry():
    print("\n[V4-10 / V4-19 页面内无写死几何字面量（4.5 红线：一律走 layout.js / SgsTheme）]")
    pat = re.compile(r'(?<![.\w])(width|height|x|y|spacing|'
                     r'anchors\.(?:left|top|right|bottom)Margin)\s*:\s*(-?\d+)\b')
    offenders = []
    targets = []
    for sub in ("pages", "panels", "dialogs"):
        targets += glob.glob(os.path.join(QML_DIR, sub, "*.qml"))
    for path in targets:
        for m in pat.finditer(read(path)):
            if abs(int(m.group(2))) >= 40:
                offenders.append("%s: %s: %s"
                                 % (os.path.basename(path), m.group(1), m.group(2)))
    r.check("V4-10a/页面/面板/对话框里无 >=40 的裸几何数字", not offenders,
            "命中: %s" % offenders[:8])
    r.check("V4-10b/几何公式唯一实现在 js/layout.js（页面只调用）",
            "function menuH" in read(LAYOUT_JS)
            and "function userH" in read(LAYOUT_JS)
            and "function chatW" in read(LAYOUT_JS))


# ---------------------------------------------------------------- V4-13
def check_arena():
    print("\n[V4-13 竞技场 comingSoon 占位链路（不得进入匹配流程）]")
    mode = read(os.path.join(QML_DIR, "pages", "ModeSelectPage.qml"))
    lo = read(os.path.join(QML_DIR, "pages", "ModeLobbyPage.qml"))
    match = read(os.path.join(QML_DIR, "pages", "MatchPage.qml"))
    # ★信息架构修订 2026-11-12：竞技场占位收进大厅「竞技场」页签（ArenaSoonPanel），
    #   ModeSelectPage 只做大类入口按钮；占位判据改查 ModeLobbyPage + ArenaSoonPanel。
    r.check("V4-13a/竞技场占位在大厅页签（ArenaSoonPanel）渲染「敬请期待」",
            "ArenaSoonPanel" in lo and "敬请期待" in read(
                os.path.join(QML_DIR, "components", "ArenaSoonPanel.qml")))
    r.check("V4-13b/MatchPage 具备 comingSoon 两态且共用同一套几何",
            "comingSoon" in match and "matchPanelW" in match)
    r.check("V4-13c/comingSoon 态不发 startMatch（禁止误排队）",
            "startMatch" not in code_only(match),
            "代码里仍有 startMatch 调用")
    r.check("V4-13d/QML 内零 0x1082 硬编码（入口由 0x1040 驱动，禁止硬编码隐藏）",
            "0x1082" not in code_only(mode) and "0x1082" not in code_only(match))


# ---------------------------------------------------------------- V4-21
def check_hero_pick_route():
    print("\n[V4-21 选将期路由：官方流程 inGame 优先，选将为对局页内浮层]")
    # ★复审修补：以下 5 条原判据全部读**含注释全文**，用子串 / 首次出现位置
    #   代替执行语义；这里统一改去注释，并按 resolve() 内真实 return 行号比对。
    main_qml = code_only(read(os.path.join(QML_DIR, "main.qml")))
    route = code_only(read(ROUTE_JS))
    resolve_m = re.search(r'function\s+resolve\s*\([^)]*\)\s*\{(.*?)\n\}', route, re.S)
    body = resolve_m.group(1) if resolve_m else ""
    lines = [ln.strip() for ln in body.splitlines()]

    def ret_line(key):
        for i, ln in enumerate(lines):
            if ln.startswith("if (") and key in ln and "return PAGES." in ln:
                return i
        return -1

    matching_i, hero_i, game_i = (ret_line("s.matching"), ret_line("s.heroPicking"),
                                  ret_line("s.inGame"))
    other_i = {k: ret_line("s." + k) for k in
               ("resultVisible", "inRoom", "selectedMode")}
    # ★2026-11-24 官方流程：匹配完成 → GameStartPush 先到（inGame=true）→ 选将作为
    #   对局页内浮层；heroPick 页面只在 inGame=false 时兜底。故顺序必须是
    #   inGame 在 heroPicking 之前，而 heroPicking 仍压过结算/房间/大厅。
    r.check("V4-21b/官方流程：inGame 先于 heroPicking，heroPicking 先于 inRoom",
            body != "" and game_i >= 0 and hero_i >= 0
            and other_i["inRoom"] >= 0
            and game_i < hero_i < other_i["inRoom"],
            "resolve() 内未找到 inGame / heroPicking / inRoom 的正确 return 顺序")
    r.check("V4-21c/matching 优先于首页/大厅/房间/对局四态（旧判据只比 heroPicking，挪位仍假绿）",
            body != "" and matching_i >= 0 and hero_i >= 0
            and all(matching_i < j for j in other_i.values() if j >= 0)
            and all(matching_i < j for j in (game_i,) if j >= 0)
            and len([j for j in other_i.values() if j >= 0]) >= 3,
            "matching 的 return 未压过四态")
    # ★S10 第 9 章 D9-12：判定「由浮层承载」的条件从数值 `t === 17` 收回到映射表
    #   `AskAnswer.pageHosted(t)`（9.2 实现约束：QML 内零 type 数值分支）。
    #   ★2026-11-24：置/清位允许带花括号（新增 heroPickSubmitted 复位）；
    #   清位收口改为 `heroPickDone`（GameStart 事件），不再由 GameStartPush 清。
    r.check("V4-21a/main.qml 由映射表判定选将 Ask 并置位 heroPicking（★空 ask 不清位，heroPickDone 收口）",
            re.search(r'if \(AskAnswer\.pageHosted\(t\)\)\s*\n?\s*\{?\s*\n?\s*'
                      r'AppUi\.heroPicking = true', main_qml) is not None
            and re.search(r'else if \(t >= 0\)\s*\n?\s*\{?\s*\n?\s*'
                          r'AppUi\.heroPicking = false', main_qml) is not None
            # 反向判据：不得写成 heroPicking=(t===17) 的无条件赋值（会在本人应答后把人踢出选将）
            and re.search(r'heroPicking\s*=\s*\(\s*t\s*===\s*17\s*\)', main_qml) is None
            # 反向判据：路由壳里不许再出现裸数值 17 的分支（D9-12）
            and re.search(r't\s*===\s*17', main_qml) is None
            # 清位收口：超时 / 全员选将完成（heroPickDone）各自清位
            and re.search(r'onAskTimedOut\(\)[^}]*heroPicking = false', main_qml) is not None
            and re.search(r'onHeroPickDoneChanged\(\)[^}]*gameClient\.heroPickDone[^}]*'
                          r'heroPicking = false', main_qml) is not None)
    r.check("V4-21d/未新增 Q_PROPERTY 承接 heroPicking（纯 UI 本地态，双端头文件去注释）",
            "heroPicking" not in code_only(read(GAME_H))
            and "heroPicking" not in code_only(read(MOCK_H)))
    # ★复审修补：旧判据 `"heroPicking" in AppUi.qml` 命中文件第 4–5 行注释即可通过。
    r.check("V4-21e/heroPicking 由 AppUi 以 property bool 真实声明（去注释后）",
            re.search(r'property\s+bool\s+heroPicking',
                      code_only(read(os.path.join(QML_DIR, "state", "AppUi.qml")))) is not None)


# ---------------------------------------------------------------- V4-25 / 26
def check_servers_json(install_root):
    print("\n[V4-25 / V4-26 / V4-27 出厂配置不变量（只读部署副本）]")
    src_cfg = os.path.join(APP_DIR, "resources", "config")
    inst_cfg = os.path.join(install_root, "config")
    src_jsons = sorted(glob.glob(os.path.join(src_cfg, "*.json")))
    if not src_jsons or not os.path.isdir(inst_cfg):
        r.skip("V4-25/V4-26 出厂 config/*.json 比对",
               "缺 %s 或 %s" % (src_cfg, inst_cfg))
        return
    # ★复审补强：V4-29 / 2.6.5 要求 config/ 有 servers.json 与 mode_ui.json
    #   **两个**只读副本，旧判据只比 servers.json，另一个被改/漏装不会红。
    names = [os.path.basename(p) for p in src_jsons]
    r.check("V4-25b/config/ 两个只读副本齐备（servers.json + mode_ui.json，第 6 章已交付）",
            "servers.json" in names and "mode_ui.json" in names
            and all(os.path.isfile(os.path.join(inst_cfg, n)) for n in names),
            "源码 %s / 安装根缺 %s" % (names, [n for n in names
                                            if not os.path.isfile(os.path.join(inst_cfg, n))]))
    diffs = []
    for n in names:
        ip = os.path.join(inst_cfg, n)
        if not os.path.isfile(ip):
            diffs.append(n + ":缺文件")
        elif open(os.path.join(src_cfg, n), "rb").read() != open(ip, "rb").read():
            diffs.append(n + ":字节不一致")
    r.check("V4-25a/源码 resources/config/*.json 与安装根 config/*.json 全量逐字节一致",
            not diffs, "差异: %s" % diffs)
    try:
        import json as _json
        doc = _json.loads(open(SRC_SERVERS, encoding="utf-8").read())
        rows = doc.get("servers", [])
        one = (len(rows) == 1 and rows[0].get("builtin") is True
               and str(rows[0].get("id", "")) == "srv_01")
        why = "rows=%d builtin=%s id=%s" % (
            len(rows), rows[0].get("builtin") if rows else "?",
            rows[0].get("id") if rows else "?")
    except Exception as e:                                  # noqa: BLE001
        one, why = False, str(e)
    # ★复审修补：旧判据 `txt.count('"id"') == 1` 用子串计数，嵌套字段也会计入。
    r.check("V4-26a/出厂基线恒为 1 条内置默认服务器（解析 JSON 实断言）", one, why)
    # ★复审修补（确凿假绿）：旧判据 `"resources/config" in CMakeLists.txt` 命中
    #   第 77 行注释即可通过，把 install() 删掉也全绿。
    cmake_code = cmake_code_only(read(os.path.join(APP_DIR, "CMakeLists.txt")))
    r.check("V4-26b/源码配置是唯一源头（CMake 真实 install 规则，去注释后）",
            re.search(r'install\s*\(\s*DIRECTORY\s+\$\{CMAKE_CURRENT_SOURCE_DIR\}/resources/config/\s+'
                      r'DESTINATION\s+config\b', cmake_code, re.S) is not None)
    # ★V4-27（4.6 明文明文判据，旧 L1/L2 零覆盖）：点名即连 + 成功/失败双写 reachable
    sel = code_only(read(os.path.join(QML_DIR, "pages", "ServerSelectPage.qml")))
    r.check("V4-27/单击整行即连接，且成功/失败都写回 reachable",
            re.search(r'MouseArea[\s\S]{0,400}?onClicked\s*:\s*root\.connectTo\s*\(', sel) is not None
            and "SgsServerConfig.markReachable(root.connectingId, true)" in sel
            and re.search(r'markReachable\s*\([^)]*,\s*false\s*\)', sel) is not None,
            "整行连接或 reachable 双向写回缺失")


# ---------------------------------------------------------------- V4-29
def check_cmake_paths():
    print("\n[V4-29 CMakeLists 零绝对路径 / 零构建-安装目录字面量]")
    files = glob.glob(os.path.join(CLIENT, "**", "CMakeLists.txt"), recursive=True)
    files = [f for f in files if os.sep + "3rdparty" + os.sep not in f]
    bad_abs, bad_dir, bad_dest = [], [], []
    for f in files:
        rel = os.path.relpath(f, CLIENT)
        for i, line in enumerate(read(f).splitlines(), 1):
            s = line.strip()
            if s.startswith("#"):
                continue
            if re.search(r'[A-Za-z]:[\\/]', s):
                bad_abs.append("%s:%d" % (rel, i))
            if re.search(r'build-release|install-release', s):
                bad_dir.append("%s:%d %s" % (rel, i, s[:60]))
            m = re.search(r'DESTINATION\s+(\S+)', s)
            if m:
                d = m.group(1).strip('"')
                if d.startswith("/") or re.match(r'[A-Za-z]:', d) or d.startswith("${CMAKE_INSTALL_PREFIX}"):
                    bad_dest.append("%s:%d %s" % (rel, i, d))
    r.check("V4-29a/全部 CMakeLists 无盘符绝对路径", not bad_abs, "%s" % bad_abs[:6])
    r.check("V4-29b/全部 CMakeLists 无 build-release / install-release 字面量",
            not bad_dir, "%s" % bad_dir[:4])
    r.check("V4-29c/install() 的 DESTINATION 全为相对路径", not bad_dest, "%s" % bad_dest[:6])
    # ★复审补强：旧判据只读顶层一个文件、且含注释；改为全量 CMakeLists + 去注释。
    all_code = "\n".join(cmake_code_only(read(f)) for f in files)
    r.check("V4-29d/全部 CMakeLists 都不写死 -B/--prefix（去 # 注释后全量扫描）",
            "--prefix" not in all_code and "-B " not in all_code,
            "命中的是 CMake 真实命令行参数而非注释")
    # ★2.6.5 第 704/723 行：fonts/ 内容可选、但 install 规则不可缺（否则用户放
    #   *.ttf 进 resources/fonts/ 后重装也不分发）。旧实现漏这条，V4-29 也未守。
    app_cmake = cmake_code_only(read(os.path.join(APP_DIR, "CMakeLists.txt")))
    # ★OPTIONAL 必须排在 FILES_MATCHING 之前，否则 CMake configure 直接报错；
    #   一并锁死顺序，避免「规则写了但构建红」这种只靠 ninja 才发现的回归。
    fonts_rule = re.search(
        r'install\s*\(\s*DIRECTORY\s+\$\{CMAKE_CURRENT_SOURCE_DIR\}/resources/fonts/\s+'
        r'DESTINATION\s+share/sanguosha/fonts\b([\s\S]*?)\)', app_cmake)
    fonts_body = cmake_code_only(fonts_rule.group(1)) if fonts_rule else ""
    r.check("V4-29e/可选字体资源仍有 install 规则且 OPTIONAL 在 FILES_MATCHING 之前（2.6.5）",
            fonts_rule is not None
            and "OPTIONAL" in fonts_body and "FILES_MATCHING" in fonts_body
            and fonts_body.find("OPTIONAL") < fonts_body.find("FILES_MATCHING")
            and 'PATTERN "*.ttf"' in fonts_body and 'PATTERN "*.otf"' in fonts_body,
            "缺 fonts install 规则或 OPTIONAL 顺序错误（会致 configure 失败）")


# ---------------------------------------------------------------- 2026-11-15 全面复审补强
def check_ch4_review():
    """复审轮新增：V4-6 / V4-8 区域级 / V4-13 全量 / V4-15 / V4-22。

    ★这些判据此前要么完全缺位（V4-6 / V4-27），要么只读含注释全文的
      字样（V4-7d / V4-26b / V4-21e 已被注释直接喂绿）。全部走 code_only，
      且补反向/基数断言，避免「字样存在即可」型假绿。
    """
    print("\n[2026-11-15 全面复审补强：V4-6 / V4-8 / V4-13 / V4-15 / V4-22]")
    qml_files = glob.glob(os.path.join(QML_DIR, "**", "*.qml"), recursive=True)
    page_dir = os.path.join(QML_DIR, "pages")

    # ---- V4-6：4.3 异步顺序红线（connect 后同步 login / login 后同帧建房）----
    net_calls = ("connectToServer(", ".login(", "registerAccount(", "createRoom(",
                 "createPveSession", "quickJoin(")
    bad = []
    for p in qml_files:
        for ln in code_only(read(p)).splitlines():
            s = ln.strip()
            if sum(1 for c in net_calls if c in s) > 1:
                bad.append("%s: %s" % (os.path.relpath(p, CLIENT), s[:70]))
    sel = code_only(read(os.path.join(page_dir, "ServerSelectPage.qml")))
    main_qml = code_only(read(os.path.join(QML_DIR, "main.qml")))
    r.check("V4-6/QML 零「同帧连写两个网络调用」（4.3 异步顺序红线，全量去注释扫描）",
            not bad
            and "connectToServer(" in sel and ".login(" not in sel
            and "onConnectedChanged" in main_qml and "onLoggedInChanged" in main_qml,
            "违规: %s" % bad[:4])

    # ---- V4-8：区域级判据（旧 V4-8d 只查 800 字节，空白占位页也能过）----
    gp = code_only(read(os.path.join(page_dir, "GamePage.qml")))
    regions = ("sgs.menuBar", "sgs.centerArea", "sgs.chatArea",
               "sgs.userArea", "sgs.stage")
    r.check("V4-8f/GamePage 四区 + 中央表演区都有 objectName（区域划分，非字节数）",
            all(('objectName: "%s"' % n) in gp for n in regions),
            "缺: %s" % [n for n in regions if ('objectName: "%s"' % n) not in gp])

    # ---- V4-13：全 QML 目录（旧判据只扫 2 个文件）----
    all_qml_code = "\n".join(code_only(read(p)) for p in qml_files)
    r.check("V4-13e/全 QML 目录零 startMatch 调用与 0x1082 硬编码（去注释后）",
            "startMatch(" not in all_qml_code and "0x1082" not in all_qml_code)

    # ---- V4-15：返回二次确认双分支 + doExit 分流 ----
    r.check("V4-15/对局页返回双分支（存活判逃跑 / 阵亡不判逃跑）且走 GameClient 调用链",
            "退出对局将被判定为逃跑并扣分" in gp
            and "离开本局（阵亡离场，不判逃跑）" in gp
            and "alive === false" in gp
            and "leavePveSession()" in gp and "leaveRoom()" in gp)

    # ---- V4-22：选将页 PVE 判定权威源 + 身份占位恒显 ----
    hp = code_only(read(os.path.join(page_dir, "HeroPickPage.qml")))
    r.check("V4-22a/选将页 PVE 判定取服务端 sessionId（不得用默认恒为 pve 的 AppUi.matchKind）",
            "readonly property bool pve: Number(gameClient.sessionId) > 0" in hp
            and 'AppUi.matchKind === "pve"' not in hp,
            "旧实现会让普通场也显示 AI 座位并丢失「身份分配中…」")
    # ★2026-11-22 选将页重构（用户实测：胶囊文字互相压字）：身份占位改成单行
    #   Text（恒显），座位条改为「按内容自适应宽度 + 状态圆点」，同一 roleArea 内
    #   上下分锚。判据随结构更新，但锁定的红线不变：身份占位不得被 PVE 分支隐藏、
    #   身份区与座位条不得重叠。
    seg = ""
    if "id: roleHint" in hp and 'text: "身份分配中…' in hp:
        seg = hp[hp.find("id: roleHint"):hp.find('text: "身份分配中…')]
    r.check("V4-22b/身份占位「身份分配中…」恒显（roleHint 无 visible 限制）",
            seg != "" and "visible:" not in seg,
            "身份占位被 visible: !root.pve 隐藏，PVE 下 V4-22 不成立")
    r.check("V4-22c/PVE AI 座位条与身份占位上下分层（同一 roleArea 内 top/bottom 分锚）",
            "anchors.top: parent.top" in seg
            and "id: pveStrip" in hp
            and "anchors.bottom: parent.bottom" in hp
            and "readonly property real chipH" in hp,
            "分层缺失会重演 1280×800 叠字缺陷")
    # ★复审取证新暴露的普通场缺陷：旧胶囊宽度写死 caption*6.4，单行塞
    #   「N 号位 · 选将中」在 8 人时溢出边框并压住身份占位第二行。
    #   ★2026-11-22：改为内容自适应宽度 + 状态圆点（不再用长文案「选将中」）。
    r.check("V4-22d/座位胶囊按内容自适应宽度 + 状态圆点（零溢出零叠字）",
            'width: seatBody.implicitWidth + SgsTheme.size("gapSm") * 2' in hp
            and 'width: aiBody.implicitWidth + SgsTheme.size("gapSm") * 2' in hp
            and 'text: self ? "你" : (index + 1) + " 号"' in hp
            and "readonly property real dotSize" in hp
            and "SgsTheme.font.caption * 6.4" not in hp,
            "固定宽胶囊会重演溢出叠字（修复 PVE 误判后该分支才可见）")
    # ★候选卡三件套：原单行 Row 把中文名限死 cardW*0.5，正式构建里
    #   kingdomName / maxHp 必然存在，三件相加会溢出 115px 金框。
    # ★第 9 章把候选卡迁入 ask/HeroPickPanel.qml（9.2 第 17 行「HeroPickPage 整页承载
    #   + HeroPickPanel 候选区组件」）——判据换落点不放宽：三件套断言改查组件，
    #   并**双端**断言页面确实在用该组件（防「组件写了没人用」的假绿）。
    hp_card = code_only(read(os.path.join(QML_DIR, "ask", "HeroPickPanel.qml")))
    r.check("V4-22e/候选卡姓名独占一行且显式给宽 + 势力徽/勾玉第二行（4.5.8 三件套不溢出）",
            "id: heroTitle" in hp_card
            and "width: heroCard.width - SgsTheme.size(\"gapSm\") * 2" in hp_card
            and "width: parent.width" in hp_card
            and "visible: heroTitle.hasBadge || heroTitle.hasHp" in hp_card
            and "heroCard.width * 0.5" not in hp_card
            and "HeroPickPanel {" in hp,
            "单行三件套 + 50% 卡名上限会重演「liu…」截断与金框溢出")


# ---------------------------------------------------------------- D-01..D-04
SYSTEM_RE = re.compile(
    r"^(api-ms-win|ext-ms-|kernel32|user32|gdi32|shell32|ole32|oleaut32|advapi32|ws2_32|"
    r"winmm|imm32|dwmapi|d3d|dxgi|dxva2|opengl32|glu32|comdlg32|comctl32|shlwapi|uxtheme|"
    r"version|msvcrt|netapi32|userenv|bcrypt|ntdll|crypt32|secur32|iphlpapi|dnsapi|mpr|"
    r"wtsapi32|oleacc|usp10|rpcrt4|setupapi|cfgmgr32|powrprof|dbghelp|psapi|winspool|"
    r"msimg32|msacm32|avrt|mf|mfuuid|wmcodecdspuuid|strmiids|authz|wldap32|normaliz|"
    r"ncrypt|sechost|winhttp|wininet|urlmon|wsock32|hid|dwrite|d2d1|dcomp|"
    r"windowscodecs|propsys|uiautomationcore|sensorsapi|portabledeviceapi|wlanapi|"
    r"credui|sspicli|schannel|twinapi|pathcch|shcore|gdiplus|sensapi|winscard|"
    r"mfreadwrite|evr|ksuser|quartz|amstrmid|msdmo|dmoguids)", re.I)


def objdump_imports(path):
    """返回该 PE 的 DLL 依赖名列表；objdump 不可用时返回 None。"""
    try:
        out = subprocess.run([OBJDUMP, "-p", path], capture_output=True, text=True,
                             errors="replace", timeout=60).stdout
    except Exception:
        return None
    return [m.group(1) for m in re.finditer(r"DLL Name:\s*(\S+)", out)]


def cmake_runtime_dlls():
    """从 apps/sgs_qt/CMakeLists.txt 的 SGS_QT_RUNTIME_DLLS 列表里读出显式清单。"""
    txt = read(os.path.join(APP_DIR, "CMakeLists.txt"))
    m = re.search(r'set\(SGS_QT_RUNTIME_DLLS(.*?)\)', txt, re.S)
    if not m:
        return set()
    body = "\n".join(l.split("#")[0] for l in m.group(1).splitlines())
    return set(re.findall(r'([\w.+-]+\.dll)', body))


def check_deployment(install_root):
    print("\n[D-01…D-04 安装目录按需部署（禁用 windeployqt 的物证）]")
    bin_dir = os.path.join(install_root, "bin")
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    if not os.path.isfile(exe) or not os.path.isfile(OBJDUMP):
        r.skip("D-01/D-02 DLL 闭包双向比对",
               "缺 %s 或 %s" % (exe, OBJDUMP))
        return

    declared = cmake_runtime_dlls()
    r.check("D-01a/CMakeLists 显式声明了运行时 DLL 清单（可审计，非 windeployqt）",
            len(declared) >= 20, "声明 %d 个" % len(declared))
    r.check("D-01b/清单里没有 windeployqt 才会带的调试/输入法/多余插件库",
            not (declared & {"Qt5Pdf.dll", "Qt5RemoteObjects.dll", "Qt5VirtualKeyboard.dll",
                             "Qt5QuickControls2.dll", "Qt5QuickTemplates2.dll",
                             "Qt5Svg.dll", "Qt5MultimediaWidgets.dll"}))

    # 递归求闭包：根 = exe + 保留下来的插件 + QML 模块插件
    roots = [exe]
    for rel in ("platforms/qwindows.dll", "platforms/qminimal.dll", "platforms/qoffscreen.dll",
                "mediaservice/dsengine.dll", "mediaservice/qtmedia_audioengine.dll",
                "qml/QtQuick.2/qtquick2plugin.dll",
                "qml/QtQuick/Window.2/windowplugin.dll",
                "qml/QtQuick/Shapes/qmlshapesplugin.dll",
                "qml/QtQml/qmlplugin.dll"):
        p = os.path.join(bin_dir, *rel.split("/"))
        if os.path.isfile(p):
            roots.append(p)

    search = [bin_dir, QT_BIN]
    seen, closure = set(), set()
    stack = list(roots)
    while stack:
        cur = stack.pop()
        deps = objdump_imports(cur)
        for name in (deps or []):
            key = name.lower()
            if key in seen or SYSTEM_RE.match(name):
                continue
            seen.add(key)
            found = None
            for d in search:
                cand = os.path.join(d, name)
                if os.path.isfile(cand):
                    found = cand
                    break
            if found:
                closure.add(name)
                stack.append(found)

    r.check("D-01c/闭包可算（objdump 覆盖到全部根对象）", len(closure) >= 25,
            "闭包 %d 个" % len(closure))
    missing = sorted(c for c in closure if c not in declared)
    extra = sorted(d for d in declared if d not in closure)
    r.check("D-01d/清单 ⊇ 真实闭包（不缺任何一个必需 DLL）", not missing,
            "清单缺: %s" % missing)
    r.check("D-01e/清单 ⊆ 真实闭包（不多留一个用不到的 DLL）", not extra,
            "清单多: %s" % extra)

    all_dll = [os.path.basename(p) for p in
               glob.glob(os.path.join(bin_dir, "**", "*.dll"), recursive=True)]
    top_dll = [os.path.basename(p) for p in glob.glob(os.path.join(bin_dir, "*.dll"))]
    stray_top = sorted(d for d in top_dll if d not in declared)
    r.check("D-02a/bin 顶层无清单外 DLL（多余的一个都不留）", not stray_top,
            "多余: %s" % stray_top)

    allowed_plugins = {
        "platforms": {"qwindows.dll", "qminimal.dll", "qoffscreen.dll"},
        "mediaservice": {"dsengine.dll", "qtmedia_audioengine.dll"},
        "qml/QtQuick.2": {"qtquick2plugin.dll"},
        "qml/QtQuick/Window.2": {"windowplugin.dll"},
        "qml/QtQuick/Shapes": {"qmlshapesplugin.dll"},
        "qml/QtQml": {"qmlplugin.dll"},
    }
    stray_plugin = []
    for path in glob.glob(os.path.join(bin_dir, "**", "*.dll"), recursive=True):
        rel = os.path.relpath(path, bin_dir).replace(os.sep, "/")
        if "/" not in rel:
            continue
        sub = rel.rsplit("/", 1)[0]
        if allowed_plugins.get(sub) is None or os.path.basename(path) not in allowed_plugins[sub]:
            stray_plugin.append(rel)
    r.check("D-02b/插件目录只剩白名单（qmltooling / virtualkeyboard / imageformats 全清）",
            not stray_plugin, "多余: %s" % stray_plugin[:8])

    # D-03：QML import ⊆ 已安装模块
    imports = set()
    for path in glob.glob(os.path.join(QML_DIR, "**", "*.qml"), recursive=True):
        for m in re.finditer(r'^\s*import\s+((?:Qt[A-Za-z]*(?:\.[A-Za-z]+)*))\s+[\d.]+',
                             read(path), re.M):
            imports.add(m.group(1))
    mod_dir = {
        "QtQuick": "qml/QtQuick.2",
        "QtQuick.Window": "qml/QtQuick/Window.2",
        "QtQuick.Shapes": "qml/QtQuick/Shapes",
        "QtQml": "qml/QtQml",
    }
    absent = []
    for imp in sorted(imports):
        base = imp.split(".")[0] if imp not in mod_dir else imp
        d = mod_dir.get(imp, mod_dir.get(base))
        if d is None:
            absent.append("%s(未列入映射)" % imp)
        elif not os.path.isdir(os.path.join(bin_dir, *d.split("/"))):
            absent.append("%s → 缺 %s" % (imp, d))
    r.check("D-03/QML 源码 import 的模块全部已安装（%d 类）" % len(imports),
            not absent, "缺: %s" % absent)

    total = sum(os.path.getsize(p) for p in
                glob.glob(os.path.join(bin_dir, "**", "*"), recursive=True)
                if os.path.isfile(p))
    print("  [INFO] D-04/bin 下 DLL 合计 %d 个 / 总体积 %.1f MB"
          % (len(all_dll), total / 1024.0 / 1024.0))
    print("  [INFO] D-04/其中顶层 %d 个、插件与 QML 模块 %d 个"
          % (len(top_dll), len(all_dll) - len(top_dll)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--install", default=DEFAULT_INSTALL)
    ap.add_argument("--no-deploy", action="store_true")
    args = ap.parse_args()
    install_root = os.path.normpath(args.install)

    print("=" * 72)
    print("第 4 章 L1 静态验收：页面骨架 / 路由 / 契约 / 构建安装约定")
    print("=" * 72)
    print("CLIENT  = %s" % CLIENT)
    print("INSTALL = %s" % install_root)
    if not os.path.isdir(CLIENT):
        print("[FATAL] 客户端源码目录不存在")
        return 2

    check_qml_pure()
    check_contract()
    check_s9_static()
    check_pages()
    check_no_hard_geometry()
    check_arena()
    check_hero_pick_route()
    check_servers_json(install_root)
    check_cmake_paths()
    check_ch4_review()
    if args.no_deploy:
        r.skip("D-01…D-04 安装目录按需部署", "--no-deploy")
    else:
        if not os.path.isdir(install_root):
            print("\n[FATAL] 安装根不存在：%s（先按方案书 2.6.1 阶段五安装）" % install_root)
            return 2
        check_deployment(install_root)

    print("\n" + "=" * 72)
    print("第 4 章 L1 静态验收：%d 通过 / %d 失败 / %d 跳过"
          % (r.passed, r.failed, r.skipped))
    print("TOTAL passed=%d failed=%d skipped=%d" % (r.passed, r.failed, r.skipped))
    if r.skipped:
        print("★跳过 ≠ 通过：跳过项必须人工补跑并登记（见文档 4.2）。")
    print("=" * 72)
    return 0 if r.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
