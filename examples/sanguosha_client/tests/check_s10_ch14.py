# -*- coding: utf-8 -*-
"""S10 第 14 章 L1 静态验收：验收体系与实施纪律（14.1…14.10 / V14-1…V14-8）。

用法：python tests/check_s10_ch14.py
退出码：0 = 全绿；1 = 有 FAIL。

判据纪律（与前 13 章同口径）：
  · 只扫源码 / 文档文本，不链接 C++、不起服务端、不建窗口（方案书 14.1 L1）；
  · 每条断言对应 14.1…14.10 的一个可落地要求，禁止只查口号；
  · 负向规则先去注释再扫，避免注释里的示例字面量造成假 FAIL / 假 PASS；
  · 缺文件直接 FAIL，不以"文件不存在所以没有违规"判 PASS；
  · 通过数设基线，删用例式"全绿"视为 FAIL。
"""
import io
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(CLIENT))
APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(APP, "qml")
TESTS = os.path.join(CLIENT, "tests")
CLIENT_DOCS = os.path.join(CLIENT, "docs")
PLUGIN = os.path.join(ROOT, "examples", "sanguosha_cpp_plugin")
PLUGIN_MAIN = os.path.join(PLUGIN, "src", "plugin_main.cpp")
ROOM_HPP = os.path.join(PLUGIN, "src", "codec", "room.hpp")
GAME_HPP = os.path.join(PLUGIN, "src", "codec", "game.hpp")
ASK_H = os.path.join(PLUGIN, "sgs_core", "include", "sgs", "ask.h")
DOC = os.path.join(PLUGIN, "docs", "三国杀客户端UI开发方案书.md")
OVERALL = os.path.join(PLUGIN, "docs", "三国杀卡牌游戏总体开发方案书.md")
CH14_DOC = os.path.join(CLIENT_DOCS, "S10_ch14_测试与验收.md")
RECORDS = os.path.join(PLUGIN, "docs", "S10_章节确认记录.md")
GCH = os.path.join(CLIENT, "modules", "game", "include", "game_client.h")
MOCKH = os.path.join(CLIENT, "modules", "game", "include", "mock_game_client.h")
GCC = os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp")
MOCKC = os.path.join(CLIENT, "modules", "game", "src", "mock_game_client.cpp")
GAME_CMAKE = os.path.join(CLIENT, "modules", "game", "CMakeLists.txt")
SGSQT_CMAKE = os.path.join(APP, "CMakeLists.txt")
ROOT_CMAKE = os.path.join(ROOT, "CMakeLists.txt")
GITIGNORE = os.path.join(ROOT, ".gitignore")
I18N = os.path.join(QML, "js", "i18n.js")

BASELINE = 78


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


def strip_hash_comments(text):
    out = []
    for line in text.splitlines():
        idx = line.find("#")
        out.append(line if idx < 0 else line[:idx])
    return "\n".join(out)


def cmake_files():
    for dp, _, fs in os.walk(CLIENT):
        for f in fs:
            if f == "CMakeLists.txt" or f.endswith(".cmake"):
                yield os.path.join(dp, f)


def qml_files():
    for dp, _, fs in os.walk(QML):
        for f in fs:
            if f.endswith(".qml"):
                yield os.path.join(dp, f)


def qml_text():
    return "\n".join(code_only(p) for p in qml_files())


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


def func_body(text, name):
    m = re.search(r'\b' + re.escape(name) + r'\s*\([^)]*\)\s*\{', text)
    if not m:
        return ""
    i = m.end() - 1
    depth = 0
    for j in range(i, len(text)):
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                return text[i:j + 1]
    return text[i:]


def enum_block(text, name):
    m = re.search(r'\benum\s+(?:class\s+)?' + re.escape(name) + r'\s*(?::[^{]+)?\{', text)
    if not m:
        return ""
    i = m.end() - 1
    depth = 0
    for j in range(i, len(text)):
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                return text[i:j + 1]
    return ""


def table_rows_between(text, start_marker, end_marker):
    i = text.find(start_marker)
    if i < 0:
        return []
    j = text.find(end_marker, i + len(start_marker))
    seg = text[i:j if j >= 0 else len(text)]
    rows = []
    for line in seg.splitlines():
        s = line.strip()
        if s.startswith("|") and not re.match(r'^\|[\s\-:|]+\|$', s):
            rows.append(s)
    return rows


def install_blocks(text):
    blocks = []
    i = 0
    while True:
        m = re.search(r'\binstall\s*\(', text[i:])
        if not m:
            break
        start = i + m.start()
        p = i + m.end() - 1
        depth = 0
        for j in range(p, len(text)):
            if text[j] == '(':
                depth += 1
            elif text[j] == ')':
                depth -= 1
                if depth == 0:
                    blocks.append(text[start:j + 1])
                    i = j + 1
                    break
        else:
            break
    return blocks


def main():
    r = Checker()
    doc = read(DOC) if exists(DOC) else ""
    ch14 = read(CH14_DOC) if exists(CH14_DOC) else ""
    qt = qml_text()

    # ------------------------------------------------------------------
    r.section("14.1 三层验收体系（L1 静态 / L2 黑盒 / L3 人工）")
    r.check("14.1a/方案书定义三层验收与判定口径",
            all(k in doc for k in ("三层验收", "L1 静态", "L2 黑盒", "L3 人工")))
    r.check("14.1b/方案书写明「未执行 = 未通过」",
            "未执行 = 未通过" in doc)
    l1_scripts = ["check_s10_ch%d.py" % i for i in range(2, 14)]
    miss = [f for f in l1_scripts if not exists(os.path.join(TESTS, f))]
    r.check("14.1c/第 2–13 章 L1 脚本齐备", not miss, "缺: %s" % miss)
    l2_scripts = ["check_s10_ch9_runtime.py", "check_s10_ch12_runtime.py",
                  "check_s10_ch13_runtime.py", "check_s10_ch14_runtime.py"]
    miss = [f for f in l2_scripts if not exists(os.path.join(TESTS, f))]
    r.check("14.1d/L2 运行期脚本齐备（含本章）", not miss, "缺: %s" % miss)
    r.check("14.1e/黑盒工具链齐备：test_s9_all.py + check_i18n_keys.py",
            exists(os.path.join(TESTS, "test_s9_all.py"))
            and exists(os.path.join(TESTS, "check_i18n_keys.py")))
    wb = []
    for p in cmake_files():
        t = strip_hash_comments(read(p))
        if re.search(r'\b(enable_testing|add_test)\s*\(', t) or "gcov" in t or "lcov" in t:
            wb.append(p)
    r.check("14.1f/禁止新增白盒测试目标（无 enable_testing/add_test/gcov/lcov）",
            not wb, "命中: %s" % wb)
    r.check("14.1g/客户端无 Qt Test 依赖（14.2 采用等价诊断链）",
            not re.search(r'Qt5::Test|QtTest|quick_test', "\n".join(
                strip_hash_comments(read(p)) for p in cmake_files())))
    r.check("14.1h/本章验收文档分列 L1/L2/L3",
            all(k in ch14 for k in ("L1", "L2", "L3")))

    # ------------------------------------------------------------------
    r.section("14.2 GUI 冒烟（minimal / offscreen + 平台插件）")
    sq = read(SGSQT_CMAKE) if exists(SGSQT_CMAKE) else ""
    r.check("14.2a/安装 qwindows + qminimal + qoffscreen 三个平台插件",
            all(k in sq for k in ("qwindows.dll", "qminimal.dll", "qoffscreen.dll"))
            and "bin/platforms" in sq)
    r.check("14.2b/方案书 14.2 已改为安装产物等价诊断链",
            "等价诊断链" in doc and "--page" in doc and "--ask-auto-submit" in doc
            and "Qt Test 的 QML 模拟点击" not in doc)
    r.check("14.2c/方案书保留无头轨优先与不重复逻辑回归",
            "无头轨优先" in doc or "无头回归" in doc)
    rt = read(os.path.join(TESTS, "check_s10_ch14_runtime.py")) \
        if exists(os.path.join(TESTS, "check_s10_ch14_runtime.py")) else ""
    r.check("14.2d/L2 脚本实测 minimal 与 offscreen 两种平台",
            "minimal" in rt and "offscreen" in rt and "QT_QPA_PLATFORM" in rt)
    r.check("14.2e/L2 脚本覆盖 15 页路由与截图冒烟",
            "--dump-route" in rt and "--dump-shot" in rt)

    # ------------------------------------------------------------------
    r.section("14.3 CI 分层（每提交 / 夜间 / 发布前）")
    t9 = read(os.path.join(TESTS, "test_s9_all.py"))
    r.check("14.3a/test_s9_all.py 支持 --server-bin/--cwd/--headless",
            all(k in t9 for k in ('"--server-bin"', '"--cwd"', '"--headless"')))
    r.check("14.3b/方案书三档 CI 齐备",
            all(k in doc for k in ("每提交", "夜间", "发布前")))
    ci = doc[doc.find("### 14.3"):doc.find("### 14.4")]
    r.check("14.3c/每提交档引用 ch2 L1 且基线为 35 项",
            "check_s10_ch2.py" in ci and "35 项" in ci and "31 项" not in ci,
            "14.3 段内基线口径不符")
    r.check("14.3d/每提交档引用 UI 静态脚本",
            "check_s10_ch13.py" in doc or "UI 静态" in doc)
    r.check("14.3e/本章验收文档含每提交/夜间/发布前",
            all(k in ch14 for k in ("每提交", "夜间", "发布前")))

    # ------------------------------------------------------------------
    r.section("14.4 构建与编译验证")
    hard = []
    for p in cmake_files():
        t = strip_hash_comments(read(p))
        if re.search(r'build-release|install-release|build-mock|install-mock|[A-Za-z]:[\\/]', t):
            hard.append(p)
    r.check("14.4a/CMakeLists 零写死构建/安装路径（V4-29）", not hard, "命中: %s" % hard)
    bad_inst = []
    for p in cmake_files():
        for b in install_blocks(strip_hash_comments(read(p))):
            if re.match(r'install\s*\(\s*(TARGETS|FILES|DIRECTORY|PROGRAMS)', b):
                if "DESTINATION" not in b:
                    bad_inst.append(p)
                elif re.search(r'DESTINATION\s+[A-Za-z]:[\\/]|DESTINATION\s+/', b):
                    bad_inst.append(p)
    r.check("14.4b/install() 全相对 DESTINATION，无绝对路径", not bad_inst,
            "命中: %s" % sorted(set(bad_inst)))
    rc = read(ROOT_CMAKE) if exists(ROOT_CMAKE) else ""
    r.check("14.4c/框架编译选项含 -Wall -Wextra -Werror",
            all(k in rc for k in ("-Wall", "-Wextra", "-Werror")))
    r.check("14.4d/方案书指向总体方案书 2.6.1 且要求零错误零警告",
            "2.6.1" in doc and ("零错误零警告" in doc or "零警告" in doc))
    r.check("14.4e/本章验收文档登记 Release 与 Mock 双构建",
            "Release" in ch14 and "Mock" in ch14)

    # ------------------------------------------------------------------
    r.section("14.5 版本库与补丁纪律")
    gi = read(GITIGNORE) if exists(GITIGNORE) else ""
    r.check("14.5a/.gitignore 覆盖 .trae/.screenshots/build/install/__pycache__",
            all(k in gi for k in ("/.trae/", "/.screenshots/", "/examples/build-*/",
                                  "/examples/install-*/", "__pycache__/")))
    r.check("14.5b/方案书登记补丁三步与不写版本库纪律",
            "git add -N" in doc and "git diff" in doc and "补丁" in doc)
    r.check("14.5c/方案书写明未经用户明确同意禁止版本库写操作",
            "未经用户明确同意" in doc or "禁止版本库写操作" in doc)
    junk = []
    for base in ("apps", "modules", "sgs_core", "tests"):
        for dp, _, fs in os.walk(os.path.join(CLIENT, base)):
            for f in fs:
                if f.lower().endswith((".log", ".tmp", ".patch", ".o", ".obj",
                                       ".dll", ".exe")):
                    junk.append(os.path.join(dp, f))
    r.check("14.5d/源码目录无日志/临时/补丁/构建产物", not junk,
            "命中: %s" % junk[:6])

    # ------------------------------------------------------------------
    r.section("14.6 人工审查清单（可静态项自动化）")
    bad = []
    for p in qml_files():
        t = code_only(p)
        if re.search(r'(?:ask_type|askType|ask\.type)\s*(?:===|==|!==|!=)\s*\d', t):
            bad.append((p, "ask_type 数值分支"))
        if "sgs::" in t:
            bad.append((p, "sgs::"))
        if "attack_range" in t or re.search(r'\bdistance\s*\(', t):
            bad.append((p, "自算距离/攻击范围"))
        if re.search(r'\b(hero_id|mode_id|skill_id|code)\s*(?:===|==|!==|!=)\s*["\']', t):
            bad.append((p, "内容 id 字面量分支"))
    r.check("14.6-01/QML 无 ask_type 数值分支、sgs::、自算距离、内容 id 分支",
            not bad, "命中: %s" % bad[:6])
    gm = read(GAME_CMAKE) if exists(GAME_CMAKE) else ""
    r.check("14.6-02/modules/game 不依赖 Qt Quick / Gui / Widgets",
            not re.search(r'Qt5::(Quick|Gui|Widgets)|Qt::(Quick|Gui|Widgets)', gm))
    gch = code_only(GCH) if exists(GCH) else ""
    mkh = code_only(MOCKH) if exists(MOCKH) else ""
    gp, mp = props(gch), props(mkh)
    gi_, mi = invokables(gch), invokables(mkh)
    gs, ms = signals(gch), signals(mkh)
    r.check("14.6-03a/属性契约 GameClient ⊆ MockGameClient 且计数门禁 ≥47",
            gp <= mp and len(gp) >= 47, "Game=%d Mock=%d" % (len(gp), len(mp)))
    r.check("14.6-03b/方法契约 GameClient ⊆ MockGameClient 且计数门禁 ≥58",
            gi_ <= mi and len(gi_) >= 58, "Game=%d Mock=%d" % (len(gi_), len(mi)))
    r.check("14.6-03c/信号契约 GameClient ⊆ MockGameClient 且计数门禁 ≥63",
            gs <= ms and len(gs) >= 63, "Game=%d Mock=%d" % (len(gs), len(ms)))
    gcc = code_only(GCC) if exists(GCC) else ""
    body = func_body(gcc, "refreshPlayersFromState")
    r.check("14.6-04/refreshPlayersFromState 只写模型，不写 state_",
            bool(body) and not re.search(r'state_(?:->[\w.]+)?\s*=\s*[^=]', body))
    mc = code_only(MOCKC) if exists(MOCKC) else ""
    r.check("14.6-05/Mock 假数据同步表现侧字段（判定区/装备/标记/askState）",
            all(k in mc for k in ("judgeArea", "equipSlots", "slotLabel",
                                  "marks", "askState")))
    imgs = []
    res = os.path.join(APP, "resources")
    for dp, _, fs in os.walk(res):
        for f in fs:
            if f.lower().endswith((".png", ".jpg", ".jpeg", ".webp", ".svg")):
                p = os.path.join(dp, f).replace("\\", "/")
                if "/images/heroes/" not in p and "/images/cards/" not in p:
                    imgs.append(p)
    r.check("14.6-06/图片仅存在于 images/heroes 与 images/cards", not imgs,
            "命中: %s" % imgs[:6])
    r.check("14.6-07/QML 不直接引用 qrc:/art", "qrc:/art" not in qt)
    settings = code_only(os.path.join(QML, "pages", "SettingsPage.qml"))
    r.check("14.6-08/QML 无心跳 interval/timeout 覆盖项",
            "不提供覆盖项" in settings
            and not re.search(r'heartbeat(?:Interval|Timeout|_interval|_timeout)', qt, re.I))
    r.check("14.6-09/PVE 分支无 roomDismissed() 等待", "roomDismissed" not in qt)
    ans = code_only(os.path.join(QML, "ask", "ask_answer.js")) \
        if exists(os.path.join(QML, "ask", "ask_answer.js")) else ""
    r.check("14.6-10/应答下标仅 4 个白名单且 payload 只经 buildAnswer",
            "function isIndexSemantics(type)" in ans
            and ans.count("t === T.YES_NO") >= 1
            and "t === T.CHOOSE_OPTIONS" in ans and "t === T.HERO_PICK" in ans
            and "t === T.TRUSTEE_CONFIRM" in ans
            and "function buildAnswer(" in ans)
    r.check("14.6-11/QML 不把 currentAsk.prompt 直接绑 Text.text",
            not re.search(r'text\s*:\s*[^\n]*currentAsk\.prompt', qt))
    fx_bad = []
    for dp, _, fs in os.walk(os.path.join(QML, "fx")):
        for f in fs:
            if f.endswith(".qml"):
                t = code_only(os.path.join(dp, f))
                if re.search(r'queryLegalCards|isCardPlayable|queryLegalTargets|gameClient\.state', t):
                    fx_bad.append(f)
    r.check("14.6-12/qml/fx 无 queryLegal*/isCardPlayable/state 规则调用",
            not fx_bad, "命中: %s" % fx_bad)
    comp_bad = []
    for dp, _, fs in os.walk(os.path.join(QML, "components")):
        for f in fs:
            if f.endswith(".qml"):
                t = code_only(os.path.join(dp, f))
                if re.search(r'target\s*:\s*(gameClient|GameClient)\b', t):
                    comp_bad.append(f)
    r.check("14.6-13/components 不直接订阅业务信号（target: gameClient）",
            not comp_bad, "命中: %s" % comp_bad)
    r.check("14.6-14/技能区无本地可发动判断（canUseSkill/canUseCard/skillUsable）",
            not re.search(r'canUseSkill|canUseCard|skillUsable|\bcanUse\s*\(', qt))
    i18n = read(I18N) if exists(I18N) else ""
    r.check("14.6-15/i18n 四张表齐备（prompt/option_label/reason/msg_id）",
            all(k in i18n for k in ("promptMap", "optionLabelMap",
                                    "reasonMap", "msgIdMap")))
    i18n_ok = False
    try:
        p = subprocess.run([sys.executable, os.path.join(TESTS, "check_i18n_keys.py")],
                           cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        i18n_ok = (p.returncode == 0)
    except Exception:
        i18n_ok = False
    r.check("14.6-15b/check_i18n_keys.py 实跑退出码 0", i18n_ok)

    # ------------------------------------------------------------------
    r.section("14.7 服务端待办 S-1…S-19 登记")
    miss = [s for s in range(1, 20) if ("S-%d" % s) not in doc]
    r.check("14.7a/S-1…S-19 全部登记", not miss, "缺: %s" % miss)

    def todo_row(s):
        """取 14.7 表中「首列就是该待办编号」的那一行（避免正文/其它表的前置提及抢中）。"""
        for line in doc.splitlines():
            if not line.startswith("|"):
                continue
            cells = line.split("|")
            if len(cells) < 3:
                continue
            first = cells[1].replace("*", "").strip()
            if re.match(r'^%s(?!\d)' % re.escape(s), first):
                return line
        return ""

    closed = ["S-9", "S-13", "S-14", "S-16", "S-19"]
    closed_ok = all(todo_row(s) and ("✅" in todo_row(s) or "已" in todo_row(s))
                    for s in closed)
    r.check("14.7b/已关闭项 S-9/S-13/S-14/S-16/S-19 均标 ✅", closed_ok)
    s11 = todo_row("S-11")
    r.check("14.7c/S-11 旁观仍待办且客户端为禁用态 + Toast",
            "禁用态" in s11 and "Toast" in s11)
    lobby = code_only(os.path.join(QML, "pages", "ModeLobbyPage.qml"))
    r.check("14.7d/ModeLobbyPage 旁观按钮数据驱动且禁用 + 说明 Toast",
            "allow_spectate" in lobby and "enabled: false" in lobby
            and "旁观入口待服务端补齐" in lobby)
    r.check("14.7e/S-15/S-17/S-18 不做假入口/零用户控件口径齐全",
            "不做假入口" in doc and "永久不增任何用户控件" in doc)
    r.check("14.7f/音频资源不列入服务端待办的说明存在",
            "配音 / 音频资源不列入服务端待办" in doc)

    # ------------------------------------------------------------------
    r.section("14.8 服务端能力 ↔ UI 落位（15 行 / 20 handler / 19 AskType / 21 EVT）")
    rows = table_rows_between(doc, "### 14.8", "### 14.9")
    body_rows = [x for x in rows if "维度" not in x and "---" not in x]
    r.check("14.8a/落位表 15 行", len(body_rows) == 15, "实际 %d" % len(body_rows))
    pm = code_only(PLUGIN_MAIN) if exists(PLUGIN_MAIN) else ""
    tbl = pm[pm.find("kHandlerTable"):pm.find("};", pm.find("kHandlerTable"))]
    handlers = re.findall(r'\{\s*kMsg\w+\s*,\s*"(\w+)"', tbl)
    r.check("14.8b/kHandlerTable 20 条 handler", len(handlers) == 20,
            "实际 %d" % len(handlers))
    r.check("14.8c/debug_tools 消息 5 条",
            len(re.findall(r'&handle_\w+\s*,\s*true\s*\}', tbl)) == 5)
    ak = code_only(ASK_H) if exists(ASK_H) else ""
    ab = strip_comments(enum_block(ak, "AskType"))
    names = []
    for part in ab.strip("{}").split(","):
        m = re.match(r'\s*([A-Z][A-Z0-9_]*)', part)
        if m:
            names.append(m.group(1))
    base_names = [n for n in names if n not in ("MOUYI", "MISSION_CHOICE")]
    r.check("14.8d/AskType 基础型 19 个（另有 0x40/0x41 扩展）",
            len(base_names) == 19 and "MOUYI = 0x40" in ab
            and "MISSION_CHOICE = 0x41" in ab, "实际 %d" % len(base_names))
    gh = code_only(GAME_HPP) if exists(GAME_HPP) else ""
    evt = set(int(x) for x in re.findall(r'EVT_\w+\s*=\s*(\d+)', gh))
    r.check("14.8e/EVT_* 21 个且覆盖 1..21", evt == set(range(1, 22)),
            "实际 %d" % len(evt))
    rh = code_only(ROOM_HPP) if exists(ROOM_HPP) else ""
    reb = enum_block(rh, "RoomEventCode")
    rev = set(int(x) for x in re.findall(r'kEvt\w+\s*=\s*(\d+)', reb))
    r.check("14.8f/RoomEventCode 11 类（含 8/9 防占座 + 11 倒计时）",
            rev == set(range(1, 12)), "实际 %s" % sorted(rev))
    peb = enum_block(rh, "PveEventCode")
    pev = set(int(x) for x in re.findall(r'kEvt\w+\s*=\s*(\d+)', peb))
    r.check("14.8g/PveEventCode 3 类", pev == {1, 2, 3}, "实际 %s" % sorted(pev))
    labels = ["连接 / 账号 / 版本", "模式 / 房间 / 建房", "PVE 人机", "选将 / 开局",
              "询问面板", "Ask 状态广播", "选牌交互", "对局事件", "处理区牌位",
              "牌堆统计", "动画 / 音频 / 主题", "聊天 / 公告 / 横幅 / 排行 / 资料",
              "托管 / 断线 / 逃跑 / 结算 / 回放", "桌面 / 移动自适应",
              "竞场 / 观星专用面板 / 旁观 / 普通场高级参数"]
    miss = [x for x in labels if x not in doc]
    r.check("14.8h/15 行维度标签齐备", not miss, "缺: %s" % miss)
    r.check("14.8i/方案书已按 RoomEventCode=11 修正（10 类表述清零）",
            "11 类" in doc and "10 类事件" not in doc and "10 类 `0x1048`" not in doc)
    pages = ["ServerSelectPage", "LoginPage", "RegisterPage", "ModeSelectPage",
             "ModeLobbyPage", "RoomPage", "GamePage", "HeroPickPage",
             "ResultPage", "ReplayPage", "RankPage", "AnnouncePage",
             "ProfilePage", "SettingsPage", "MatchPage"]
    miss = [x for x in pages if not exists(os.path.join(QML, "pages", x + ".qml"))]
    r.check("14.8j/15 个业务页面齐备", not miss, "缺: %s" % miss)
    r.check("14.8k/无假入口：旁观禁用 + 竞技场 comingSoon 占位",
            "enabled: false" in lobby and "comingSoon" in code_only(
                os.path.join(QML, "pages", "MatchPage.qml")))
    r.check("14.8l/覆盖结论已按 11 类事件收口",
            "11 类 `0x1048` 房间事件" in doc)

    # ------------------------------------------------------------------
    r.section("14.9 交付前置动作与收口验收")
    sec = doc[doc.find("### 14.9"):doc.find("### 14.10")]
    acts = re.findall(r'^\|\s*([1-7])\s*\|', sec, re.M)
    r.check("14.9a/前置动作 7 项齐备", sorted(set(acts)) == [str(i) for i in range(1, 8)],
            "实际 %s" % sorted(set(acts)))
    miss = [v for v in range(1, 9) if ("V14-%d" % v) not in sec]
    r.check("14.9b/收口验收 V14-1…V14-8 齐备", not miss, "缺: %s" % miss)
    r.check("14.9c/V14-5/V14-7/V14-8 收口证据指向第 14 章文档",
            all(("V14-%d" % v) in ch14 for v in (5, 7, 8)))
    r.check("14.9d/V14-6 引用 13 行章节门禁", "13 行" in sec)

    # ------------------------------------------------------------------
    r.section("14.10 章节确认记录与门禁执行规则")
    last = doc[doc.find("### 14.10"):]
    r.check("14.10a/门禁 7 项条件齐备", "以下 7 项同时满足" in last
            and all(("| %d |" % i) in last for i in range(1, 8)))
    tpl = ["章 / 主题", "完成日期", "推进步骤", "自动项结果", "人工项结论",
           "Mock / 真实双跑", "契约一致性", "git 状态", "遗留项", "确认人 / 结论"]
    r.check("14.10b/确认记录模板 10 个字段齐备",
            all(k in last for k in tpl), "缺: %s" % [k for k in tpl if k not in last])
    r.check("14.10c/并行轨道与返工纪律齐备",
            "并行轨道" in last and "返工与变更纪律" in last and "循序渐进总检表" in last)
    r.check("14.10d/章节确认记录文件存在且含第 2–14 章",
            exists(RECORDS) and all(("第 %d 章" % i) in read(RECORDS)
                                    if exists(RECORDS) else False
                                    for i in range(2, 15)))
    r.check("14.10e/总检表 13 章条目存在",
            "第2章" in last and "第14章" in last)

    # ------------------------------------------------------------------
    r.section("本章验收文档与版本同步")
    r.check("DOC-1/本章验收文档存在", exists(CH14_DOC))
    r.check("DOC-2/含自动测试与手动测试分列",
            "自动测试" in ch14 and "手动测试" in ch14)
    r.check("DOC-3/含过关标准与反虚假 PASS",
            "过关标准" in ch14 and "反虚假 PASS" in ch14)
    r.check("DOC-4/含 BLOCKED 登记", "BLOCKED" in ch14)
    r.check("DOC-5/覆盖 V14-1…V14-8、14.6 十五项、S-1…S-19",
            all(("V14-%d" % v) in ch14 for v in range(1, 9))
            and "14.6" in ch14 and "S-19" in ch14)
    r.check("DOC-6/方案书版本 v3.34", "| 版本 | **v3.34**" in doc)

    # ------------------------------------------------------------------
    print("\n== 汇总 ==")
    print("通过 %d / 失败 %d（基线 %d）" % (r.passed, r.failed, BASELINE))
    if r.passed < BASELINE:
        print("  [FAIL] 通过数低于基线，疑似删用例式全绿")
        r.failed += 1
    if r.failed:
        print("结果：FAIL")
        return 1
    print("结果：PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
