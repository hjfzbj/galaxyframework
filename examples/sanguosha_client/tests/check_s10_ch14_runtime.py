# -*- coding: utf-8 -*-
"""S10 第 14 章 L2 运行期验收：GUI 冒烟 + 15 页路由 + 两条 Mock 全链路。

用法：python tests/check_s10_ch14_runtime.py
前置：已按方案书安装
  · Mock 构建  examples/install-mock/sanguosha_client/bin/sgs_qt.exe
  · 常规构建  examples/install-release/sanguosha_client/bin/sgs_qt.exe
退出码：0 = 全绿；1 = 有 FAIL；2 = 前置缺失（BLOCKED，不是 PASS）。

判据纪律：
  · **只跑安装目录的可执行文件**，不跑 build 目录产物（项目规则第 6 条）；
  · GUI 冒烟走 minimal / offscreen，画面证据走默认平台 --dump-shot；
  · 每条断言读进程真实输出（dump 键 / 文本行 / 退出码 / PNG 大小），不看截图猜；
  · 进程崩溃、输出缺键、期望页没加载 → FAIL，绝不跳过；
  · 证据文件全部落 examples/build-release/sanguosha_client/ch14_verify/，每次重建。
"""
import io
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
EXAMPLES = os.path.dirname(CLIENT)
MOCK_BIN = os.path.join(EXAMPLES, "install-mock", "sanguosha_client", "bin")
REAL_BIN = os.path.join(EXAMPLES, "install-release", "sanguosha_client", "bin")
WORK = os.path.join(EXAMPLES, "build-release", "sanguosha_client", "ch14_verify")
CREATED = 0x08000000  # CREATE_NO_WINDOW

PAGES15 = [
    "ServerSelectPage", "LoginPage", "RegisterPage", "ModeSelectPage", "ModeLobbyPage",
    "HeroPickPage", "MatchPage", "RoomPage", "GamePage", "ResultPage",
    "ReplayPage", "RankPage", "AnnouncePage", "SettingsPage", "ProfilePage",
]

# 4.3 状态表的 13 条判据 → 期望页面（与 qml/js/route.js::table() 一一对应）
ROUTE_EXPECT = [
    ("subPage", "AnnouncePage"),
    ("replay", "ReplayPage"),
    ("noConnect", "ServerSelectPage"),
    ("connected", "LoginPage"),
    ("registering", "RegisterPage"),
    ("modeSelect", "ModeSelectPage"),
    ("modeLobby", "ModeLobbyPage"),
    ("matching", "MatchPage"),
    ("inMatch", "MatchPage"),
    ("heroPick", "HeroPickPage"),
    ("room", "RoomPage"),
    ("game", "GamePage"),
    ("result", "ResultPage"),
]

BENIGN_WARNINGS = (
    "QStandardPaths:",
    "setGeometry: Unable to set geometry",
)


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


def read(path, mode="r"):
    if mode == "rb":
        with io.open(path, "rb") as f:
            return f.read()
    with io.open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def env_for(platform=None, extra=None):
    env = dict(os.environ)
    for k in list(env.keys()):
        if k.startswith("SGS_MOCK_") or k in ("SGS_DATA_DIR", "SGS_HERO_DB",
                                              "SGS_CARD_DB", "QT_QPA_PLATFORM"):
            del env[k]
    env["QT_QPA_FONTDIR"] = r"C:\Windows\Fonts"
    env["SGS_RENDER_BACKEND"] = "software"
    if platform:
        env["QT_QPA_PLATFORM"] = platform
    if extra:
        env.update({k: str(v) for k, v in extra.items()})
    return env


def run(bin_dir, args, name, platform=None, extra=None, timeout=120):
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    out_path = os.path.join(WORK, name + ".out.txt")
    err_path = os.path.join(WORK, name + ".err.txt")
    with io.open(out_path, "wb") as fo, io.open(err_path, "wb") as fe:
        p = subprocess.Popen([exe] + args, cwd=bin_dir, env=env_for(platform, extra),
                             stdout=fo, stderr=fe, creationflags=CREATED)
        try:
            rc = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            p.kill()
            rc = -9
    return rc, read(out_path), read(err_path)


def qt_problems(out, err):
    bad = []
    for line in (out + "\n" + err).splitlines():
        for lvl in ("warning", "critical", "fatal"):
            tag = "qtlog.%s=" % lvl
            if line.startswith(tag):
                msg = line[len(tag):]
                if not any(b in msg for b in BENIGN_WARNINGS):
                    bad.append("%s: %s" % (lvl, msg))
    for key in ("TypeError", "is not defined", "Unable to assign",
                "Cannot assign", "QML Shadow", "ReferenceError"):
        if key in (out + "\n" + err):
            bad.append(key)
    return bad


def kv(out):
    d = {}
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def main():
    r = Checker()
    required = [
        os.path.join(MOCK_BIN, "sgs_qt.exe"),
        os.path.join(REAL_BIN, "sgs_qt.exe"),
    ]
    if any(not os.path.isfile(p) for p in required):
        print("BLOCKED: 缺少安装目录可执行文件")
        for p in required:
            print("  %s  %s" % ("OK" if os.path.isfile(p) else "MISS", p))
        return 2

    if os.path.isdir(WORK):
        shutil.rmtree(WORK)
    os.makedirs(WORK)

    # ------------------------------------------------------------------
    print("\n== 14.2 平台插件（两套安装） ==")
    plugins = ("qwindows.dll", "qminimal.dll", "qoffscreen.dll")
    for tag, b in (("real", REAL_BIN), ("mock", MOCK_BIN)):
        miss = [p for p in plugins if not os.path.isfile(os.path.join(b, "platforms", p))]
        r.check("14.2a/%s 安装含 3 个平台插件" % tag, not miss, "缺: %s" % miss)

    # ------------------------------------------------------------------
    print("\n== 14.2 GUI 启动冒烟（minimal / offscreen） ==")
    rc, out, err = run(REAL_BIN, ["--page", "pages/LoginPage.qml",
                                  "--dump-text", "--shot-delay", "900"],
                       "gui_minimal_login", platform="minimal")
    r.check("14.2b/minimal 平台启动并渲染登录页", rc == 0 and "text.ok=1" in out,
            "rc=%s err=%s" % (rc, err[-200:]))
    r.check("14.2c/minimal 启动零 QML warning/critical",
            not qt_problems(out, err), str(qt_problems(out, err)[:4]))

    rc, out, err = run(REAL_BIN, ["--page", "pages/ModeSelectPage.qml",
                                  "--dump-text", "--shot-delay", "900"],
                       "gui_offscreen_mode", platform="offscreen")
    r.check("14.2d/offscreen 平台启动并渲染模式页", rc == 0 and "text.ok=1" in out,
            "rc=%s err=%s" % (rc, err[-200:]))
    r.check("14.2e/offscreen 启动零 QML warning/critical",
            not qt_problems(out, err), str(qt_problems(out, err)[:4]))

    shot_path = os.path.join(WORK, "gui_mode_select.png")
    rc, out, err = run(REAL_BIN, ["--page", "pages/ModeSelectPage.qml",
                                  "--dump-shot", shot_path,
                                  "--shot-size", "1280x800", "--shot-delay", "900"],
                       "gui_shot_mode")
    ok_shot = rc == 0 and os.path.isfile(shot_path) and os.path.getsize(shot_path) > 4096
    r.check("14.2f/默认平台 --dump-shot 产出非空画面（GUI 冒烟证据）", ok_shot,
            "rc=%s exists=%s size=%s" % (
                rc, os.path.isfile(shot_path),
                os.path.getsize(shot_path) if os.path.isfile(shot_path) else 0))

    # ------------------------------------------------------------------
    print("\n== 14.3 / V14-4 15 页路由与逐页加载 ==")
    rc, out, err = run(REAL_BIN, ["--dump-route"], "route_dump", platform="offscreen")
    r.check("14.3a/--dump-route 退出码 0 且 route.ok=1",
            rc == 0 and "route.ok=1" in out, "rc=%s" % rc)
    pages = {}
    cur = None
    for line in out.splitlines():
        if line.startswith("route.case="):
            cur = line.split("=", 1)[1]
        elif line.startswith("route.page=") and cur:
            pages[cur] = line.split("=", 1)[1]
    miss = [(c, p) for c, p in ROUTE_EXPECT if pages.get(c) != p]
    r.check("14.3b/13 条路由判据与 route.js 表一致", not miss, "偏差: %s" % miss[:6])

    page_bad = []
    for page in PAGES15:
        rc, out, err = run(REAL_BIN, ["--page", "pages/%s.qml" % page,
                                      "--dump-text", "--shot-delay", "700"],
                           "page_" + page, platform="offscreen")
        if rc != 0 or "text.ok=1" not in out or int(kv(out).get("text.count", "0")) <= 0:
            page_bad.append(page)
    r.check("14.3c/15 个页面逐页加载且可见文本非空", not page_bad, "失败: %s" % page_bad)

    # ------------------------------------------------------------------
    print("\n== V14-4 身份局链路（大厅 → 对局 → 8 座） ==")
    rc, out, err = run(MOCK_BIN, ["--page", "pages/ModeLobbyPage.qml",
                                  "--lobby-category", "身份局",
                                  "--dump-text", "--shot-delay", "1200"],
                       "chain_identity_lobby", platform="offscreen")
    r.check("V14-4a/身份局大厅加载且页签文本可见",
            rc == 0 and "text.ok=1" in out and "身份局" in out,
            "rc=%s" % rc)
    rc, out, err = run(MOCK_BIN, ["--page", "pages/GamePage.qml",
                                  "--mock-pve", "8", "--dump-text",
                                  "--shot-delay", "1400"],
                       "chain_identity_game8", platform="offscreen")
    r.check("V14-4b/8 人身份局对局页加载且座位/阶段文本可见",
            rc == 0 and "text.ok=1" in out
            and any("阶段" in l for l in out.splitlines() if l.startswith("text.")),
            "rc=%s" % rc)

    # ------------------------------------------------------------------
    print("\n== V14-4 PVE 链路（匹配 → 选将 → 对局 → 结算 → 回放） ==")
    chain = [
        ("MatchPage", ["--page", "pages/MatchPage.qml", "--match-kind", "pve"],
         "chain_pve_match"),
        ("HeroPickPage", ["--page", "pages/HeroPickPage.qml", "--mock-pve", "3"],
         "chain_pve_pick"),
        ("ResultPage", ["--page", "pages/ResultPage.qml"], "chain_pve_result"),
        ("ReplayPage", ["--page", "pages/ReplayPage.qml"], "chain_pve_replay"),
    ]
    for page, args, name in chain:
        rc, out, err = run(MOCK_BIN, args + ["--dump-text", "--shot-delay", "1200"],
                           name, platform="offscreen")
        r.check("V14-4c/%s 链路页面加载" % page,
                rc == 0 and "text.ok=1" in out and int(kv(out).get("text.count", "0")) > 0,
                "rc=%s" % rc)

    rc, out, err = run(MOCK_BIN, ["--page", "pages/GamePage.qml", "--mock-pve", "3",
                                  "--ask-auto-submit", "2500", "--dump-text"],
                       "chain_pve_game_ask", platform="offscreen",
                       extra={"SGS_MOCK_ASK": "64"})
    r.check("V14-4d/PVE 对局 Ask 面板真实提交路径",
            rc == 0 and "ask.found=1" in out and "ask.canConfirm=1" in out
            and "ask.submit.called=1" in out
            and any(l.startswith("mocklog=") and "answerAsk" in l
                    for l in out.splitlines()), out[-300:])
    r.check("V14-4e/PVE 对局全程零 QML warning/critical",
            not qt_problems(out, err), str(qt_problems(out, err)[:4]))
    r.check("V14-4f/PVE 对局可见文本非空",
            "text.ok=1" in out and int(kv(out).get("text.count", "0")) > 0)

    # ------------------------------------------------------------------
    print("\n== 汇总 ==")
    print("通过 %d / 失败 %d" % (r.passed, r.failed))
    if r.failed:
        print("结果：FAIL")
        return 1
    print("结果：PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
