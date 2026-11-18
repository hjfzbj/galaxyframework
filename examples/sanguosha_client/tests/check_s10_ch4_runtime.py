#!/usr/bin/env python3
# tests/check_s10_ch4_runtime.py —— S10 第 4 章「运行期黑盒」L2 验收
#
# 与 check_s10_ch4.py（L1 纯静态）互补：本脚本**真的启动 sgs_qt.exe**，只用它的
# 只读诊断开关（--dump-route / --dump-geometry / --dump-shot / --page）读取程序实际行为，
# 因此能自动判定那些"必须跑起来才知道"的项：
#
#   V4-1   Mock / 正式产物都能独立启动（minimal 平台冒烟 + 正式产物零 QML 报错）
#   V4-5   路由正确：13 条判据逐条命中 4.3 状态表
#   V4-8   15 个页面逐页加载零 QML 报错、且能出画面（截图非空白）
#   V4-9   中央表演区 stage 落在中央区内、不与菜单栏/聊天区/用户区相交
#   V4-10  四档窗口下四区几何随视口重排（不写死 px）
#   V4-14  四区几何与 4.5.5 公式逐值一致（±1dp）
#
# ★纪律：必须脱离 MSYS2，从**安装目录**直接启动 exe（总体方案书 2.6.1 / 文档 0.3）。
# ★不做白盒单测（方案书 1.5 第 5 条）：本脚本只读程序自己打印的诊断行与截图。
#
# 用法：
#   python examples/sanguosha_client/tests/check_s10_ch4_runtime.py [--bin <dir>] [--shots <dir>]
#        [--no-shots]          跳过截图/窗口类检查（无桌面会话时用）
#        [--pages-only]        只跑 15 页加载检查
# 退出码 0 = 全绿；1 = 有 FAIL；2 = 环境不满足。
import argparse
import glob
import hashlib
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_BIN = os.path.normpath(os.path.join(CLIENT, "..", "install-release",
                                            "sanguosha_client", "bin"))
DEFAULT_SHOTS = os.path.normpath(os.path.join(CLIENT, "..", "build-release", "ch4_shots"))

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

# 允许出现的 warning（否则"--page 逐页零 QML 报错"就失去意义）
BENIGN_WARNINGS = (
    "QStandardPaths:",              # Windows 上 AppConfigLocation 的常规提示
    # 请求 1920x1080 而桌面工作区装不下（标题栏 + 任务栏）时，Windows 平台插件
    # 会把窗口钳到可用高度并打一条 setGeometry 通知。这是桌面尺寸限制，不是布局缺陷；
    # 几何一致性判据（V4-14）用的是**实测视口** window=1920x1055，因此不受影响。
    "setGeometry: Unable to set geometry",
)

SIZES = [(1024, 640), (1280, 800), (1600, 900), (1920, 1080)]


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


# ---------------------------------------------------------------- 4.5.5 公式镜像
# ★这里**故意重抄一遍 layout.js 的公式**而不是 import 它：
#   若哪天 layout.js 的公式被改了，这个 Python 副本不会跟着变 → 立刻 FAIL，
#   从而把"悄悄改公式"这种最危险的漂移变成红灯。改公式必须同时改这里与方案书。
def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def rnd(x):
    # JS Math.round 对 .5 向上取整；Python round 是银行家舍入 → 必须自己实现
    return int(x + 0.5) if x >= 0 else -int(-x + 0.5)


RATIO_HERO = 0.75


def expect_geometry(w, h):
    menu_h = clamp(rnd(0.055 * h), 32, 56)
    user_h = clamp(rnd(0.30 * h), 190, 300)
    chat_w = clamp(rnd(0.20 * w), 220, 300)
    center_w = w - chat_w
    center_h = h - menu_h - user_h

    pad, gap = 12, 10
    inner_h = user_h - 2 * pad
    # ★#193 toolRowH：行1 顶行高
    tool_h = clamp(rnd(0.075 * user_h), 22, 28)
    equip_w = clamp(rnd(0.16 * w), 170, 230)
    hero_w = rnd(inner_h * RATIO_HERO)
    # ★#193 handAreaW：actionCol 不再独立占列（升为 toolRow）
    hand_w = w - 2 * pad - equip_w - hero_w - 2 * gap

    row2_y = pad + tool_h + gap          # 行2 顶（相对 userArea）
    row2_h = inner_h - tool_h - gap      # 行2 高

    y0 = menu_h + center_h
    return {
        "sgs.menuBar":    (0, 0, w, menu_h),
        "sgs.centerArea": (0, menu_h, center_w, center_h),
        "sgs.chatArea":   (center_w, menu_h, chat_w, center_h),
        "sgs.userArea":   (0, y0, w, user_h),
        # ★#193 行1 toolRow（objectName 沿用 sgs.actionCol）
        "sgs.actionCol":  (pad, y0 + pad, equip_w + gap + hand_w, tool_h),
        # ★#193 行2：装备栏 | 手牌区 | MyHeroFrame（最右）
        "sgs.equipCol":   (pad, y0 + row2_y, equip_w, row2_h),
        "sgs.handCol":    (pad + equip_w + gap, y0 + row2_y, hand_w, row2_h),
        "sgs.heroCol":    (w - pad - hero_w, y0 + row2_y, hero_w, row2_h),
    }


def parse_kv(out):
    kv = {}
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            kv[k.strip()] = v.strip()
    return kv


def qt_problems(out):
    """抓 message handler 加过前缀的 Qt/QML 告警行。"""
    bad = []
    for line in out.splitlines():
        for lvl in ("warning", "critical", "fatal"):
            tag = "qtlog.%s=" % lvl
            if line.startswith(tag):
                msg = line[len(tag):]
                if any(b in msg for b in BENIGN_WARNINGS):
                    continue
                bad.append("%s: %s" % (lvl, msg))
    return bad


def run(bin_dir, args, env_extra=None, timeout=120, platform=None, auto_kill=None):
    """从安装目录直接启动 sgs_qt.exe。

    platform=None  → 用默认平台（真实窗口），--dump-shot 必须走这条；
    platform="minimal"/"offscreen" → 无头，用于只打印诊断行的场景；
    auto_kill=N    → 不指望进程自己退出：跑满 N 秒后杀掉，视为"启动成功且在跑"。
    """
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    if platform:
        env["QT_QPA_PLATFORM"] = platform
    else:
        env.pop("QT_QPA_PLATFORM", None)
    env.setdefault("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    if env_extra:
        env.update(env_extra)

    if auto_kill:
        try:
            p = subprocess.run([exe] + args, cwd=bin_dir, env=env, timeout=auto_kill,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            return "exited", p.returncode, p.stdout.decode("utf-8", "replace"), \
                p.stderr.decode("utf-8", "replace")
        except subprocess.TimeoutExpired as e:
            out = (e.stdout or b"").decode("utf-8", "replace")
            err = (e.stderr or b"").decode("utf-8", "replace")
            return "timeout", None, out, err

    p = subprocess.run([exe] + args, cwd=bin_dir, env=env, timeout=timeout,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return "exited", p.returncode, p.stdout.decode("utf-8", "replace"), \
        p.stderr.decode("utf-8", "replace")


def shot(bin_dir, path, size=None, delay=None, page=None):
    # ★page 必须一起传：漏了它就只是在截"默认路由页"，15 张图会全是同一个画面，
    #   V4-8 的"逐页出画面"就成了假绿（首版真的踩到过）。
    args = ["--dump-shot", path]
    if page:
        args += ["--page", page]
    if size:
        args += ["--shot-size", "%dx%d" % size]
    if delay is not None:
        args += ["--shot-delay", str(delay)]
    _state, rc, out, err = run(bin_dir, args, timeout=180, platform=None)
    return rc, out, err


# ---------------------------------------------------------------- V4-1
def check_smoke(bin_dir):
    print("\n[V4-1 可独立启动（minimal 无头冒烟 + 正式产物零 QML 报错）]")
    state, rc, out, err = run(bin_dir, ["--page", "pages/LoginPage.qml"],
                              platform="minimal", auto_kill=4)
    problems = qt_problems(out)
    r.check("V4-1a/minimal 平台启动后事件循环存活 >=4s（不是启动即崩）",
            state == "timeout", "state=%s rc=%s err=%s" % (state, rc, err[-200:]))
    r.check("V4-1b/minimal 启动全程零 QML warning/critical", not problems,
            "%s" % problems[:4])

    _s, rc2, out2, err2 = run(bin_dir, ["--dump-route"], platform="offscreen")
    problems2 = qt_problems(out2)
    r.check("V4-1c/正式产物诊断模式零告警（--dump-route 不建窗口）",
            rc2 == 0 and not problems2, "rc=%s %s" % (rc2, problems2[:4]))


# ---------------------------------------------------------------- V4-5
def check_route(bin_dir):
    print("\n[V4-5 路由正确（4.3 状态表 13 条判据）]")
    _s, rc, out, err = run(bin_dir, ["--dump-route"], platform="offscreen")
    kv = parse_kv(out)
    r.check("V4-5a/--dump-route 正常退出且 route.ok=1",
            rc == 0 and kv.get("route.ok") == "1",
            "rc=%s ok=%s err=%s" % (rc, kv.get("route.ok"), err[-200:]))

    got = {}
    for line in out.splitlines():
        if line.startswith("route.case="):
            got[line.split("=", 1)[1].strip()] = None
    pages = {}
    cases = [l.split("=", 1)[1].strip() for l in out.splitlines()
             if l.startswith("route.case=")]
    page_lines = [l.split("=", 1)[1].strip() for l in out.splitlines()
                  if l.startswith("route.page=")]
    for c, p in zip(cases, page_lines):
        pages[c] = p

    r.check("V4-5b/13 条判据全部参与（不多不少）",
            len(cases) == len(ROUTE_EXPECT),
            "实际 %d 条: %s" % (len(cases), cases))
    wrong = []
    for case, page in ROUTE_EXPECT:
        if pages.get(case) != page:
            wrong.append("%s→%s(期望 %s)" % (case, pages.get(case), page))
    r.check("V4-5c/每条判据命中 4.3 规定的页面", not wrong, "%s" % wrong)
    r.check("V4-5d/PVE 不卡房间页（matching 态压过 room）",
            pages.get("matching") == "MatchPage" and pages.get("heroPick") == "HeroPickPage")


# ---------------------------------------------------------------- V4-14 / V4-9 / V4-10
def check_geometry(bin_dir, shots_dir, want_shots):
    print("\n[V4-14 四区几何与 4.5.5 公式逐值一致（±1dp）]")
    for w0, h0 in SIZES:
        _s, rc, out, err = run(bin_dir, ["--page", "pages/GamePage.qml", "--dump-geometry",
                                         "--shot-size", "%dx%d" % (w0, h0)],
                               timeout=120, platform=None)
        kv = parse_kv(out)
        win = kv.get("geometry.window", "0x0").split("x")
        aw, ah = int(win[0] or 0), int(win[1] or 0)
        if rc != 0 or aw == 0:
            r.check("V4-14/%dx%d 几何可量测" % (w0, h0), False,
                    "rc=%s window=%s err=%s" % (rc, kv.get("geometry.window"), err[-160:]))
            continue
        exp = expect_geometry(aw, ah)
        worst = []
        for name, (ex, ey, ew, eh) in exp.items():
            raw = kv.get("geometry." + name, "")
            if not raw or raw == "<absent>":
                worst.append("%s=<absent>" % name)
                continue
            gx, gy, gw, gh = [float(v) for v in raw.split(",")]
            if (abs(gx - ex) > 1 or abs(gy - ey) > 1
                    or abs(gw - ew) > 1 or abs(gh - eh) > 1):
                worst.append("%s 实测(%g,%g,%g,%g) 期望(%d,%d,%d,%d)"
                             % (name, gx, gy, gw, gh, ex, ey, ew, eh))
        r.check("V4-14/%dx%d 八区边界与公式一致（视口实测 %dx%d）"
                % (w0, h0, aw, ah), not worst, "偏差: %s" % worst[:3])

        # 用户区恒为整行、聊天区恒在右、中央区吃满剩余宽度
        ua = kv.get("geometry.sgs.userArea", "")
        ca = kv.get("geometry.sgs.chatArea", "")
        ce = kv.get("geometry.sgs.centerArea", "")
        if ua and ca and ce:
            ux, uy, uw, uh = [float(v) for v in ua.split(",")]
            cx, _cy, cw, _ch = [float(v) for v in ca.split(",")]
            mx, _my, mw, _mh = [float(v) for v in ce.split(",")]
            r.check("V4-14/%dx%d 用户区独占整行、聊天区贴右、中央区吃满剩余"
                    % (w0, h0),
                    abs(ux) <= 1 and abs(uw - aw) <= 1
                    and abs(cx + cw - aw) <= 1 and abs(mx) <= 1
                    and abs(mw + cw - aw) <= 1,
                    "user=(%g,%g,%g) chat=(%g,%g) center=(%g,%g)"
                    % (ux, uw, uh, cx, cw, mx, mw))

        # V4-9：stage 在中央区内、且不与菜单栏/聊天区/用户区相交
        st = kv.get("geometry.sgs.stage", "")
        if st and st != "<absent>":
            sx, sy, sw, sh = [float(v) for v in st.split(",")]
            inside = (sx >= 0 and sy >= 0 and sx + sw <= aw + 1
                      and sy + sh <= ah + 1)
            no_overlap = (sy >= float(kv.get("geometry.sgs.menuBar", "0,0,0,0")
                                      .split(",")[3]) - 1
                          and sx + sw <= float(kv.get("geometry.sgs.chatArea", "0,0,0,0")
                                               .split(",")[0]) + 1
                          and sy + sh <= uy + 1)
            r.check("V4-9/%dx%d 中央表演区可见且不被常驻面板覆盖" % (w0, h0),
                    inside and no_overlap,
                    "stage=(%g,%g,%g,%g) 视口=%dx%d" % (sx, sy, sw, sh, aw, ah))

    if not want_shots:
        r.skip("V4-10 四档截图", "--no-shots")
        return
    print("\n[V4-10 四档窗口下对局页完整渲染（截图取证）]")
    for w0, h0 in SIZES:
        p = os.path.join(shots_dir, "game_%dx%d.png" % (w0, h0))
        rc, out, err = shot(bin_dir, p, size=(w0, h0), delay=1200,
                            page="pages/GamePage.qml")
        kv = parse_kv(out)
        problems = qt_problems(out)
        r.check("V4-10/%dx%d 截图成功、非空白、零 QML 报错" % (w0, h0),
                rc == 0 and kv.get("shot.ok") == "1" and os.path.isfile(p)
                and os.path.getsize(p) > 8000 and not problems,
                "rc=%s ok=%s size=%s %s"
                % (rc, kv.get("shot.ok"),
                   os.path.getsize(p) if os.path.isfile(p) else "-", problems[:3]))


# ---------------------------------------------------------------- V4-8
def check_pages(bin_dir, shots_dir, want_shots):
    print("\n[V4-8 十五个页面逐页加载零 QML 报错]")
    hashes = {}
    for page in PAGES15:
        target = "pages/%s.qml" % page
        if want_shots:
            p = os.path.join(shots_dir, "page_%s.png" % page)
            rc, out, err = shot(bin_dir, p, size=(1280, 800), delay=1000, page=target)
            kv = parse_kv(out)
            ok = (rc == 0 and kv.get("shot.ok") == "1" and os.path.isfile(p)
                  and os.path.getsize(p) > 3000)
            r.check("V4-8/%s --page 加载并出画面" % page, ok,
                    "rc=%s ok=%s size=%s"
                    % (rc, kv.get("shot.ok"),
                       os.path.getsize(p) if os.path.isfile(p) else "-"))
            if os.path.isfile(p):
                hashes[page] = hashlib.md5(open(p, "rb").read()).hexdigest()
            problems = qt_problems(out)
            r.check("V4-8/%s 加载全程零 QML warning/critical" % page, not problems,
                    "%s" % problems[:3])
        else:
            state, rc, out, err = run(bin_dir, ["--page", target],
                                      platform="minimal", auto_kill=3)
            problems = qt_problems(out)
            r.check("V4-8/%s 加载零 QML 报错且不崩" % page,
                    state == "timeout" and not problems,
                    "state=%s rc=%s %s" % (state, rc, problems[:3]))

    # ★反向校验：15 张图必须两两不同。若 --page 没生效（首版漏传过），
    #   每张图都会是同一个默认路由页 —— 单看"文件存在 + 非空白"是查不出来的。
    if want_shots and len(hashes) == len(PAGES15):
        uniq = len(set(hashes.values()))
        dup = {}
        for k, v in hashes.items():
            dup.setdefault(v, []).append(k)
        same = [v for v in dup.values() if len(v) > 1]
        r.check("V4-8/15 张页面截图两两不同（证明 --page 真的切了页）",
                uniq == len(PAGES15), "仅 %d 种画面，重复: %s" % (uniq, same[:3]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=DEFAULT_BIN)
    ap.add_argument("--shots", default=DEFAULT_SHOTS,
                    help="截图证据输出目录（默认 build-release/ch4_shots）")
    ap.add_argument("--no-shots", action="store_true",
                    help="跳过截图类检查（无桌面会话时用，改走 minimal 无头加载）")
    ap.add_argument("--pages-only", action="store_true")
    args = ap.parse_args()
    bin_dir = os.path.normpath(args.bin)
    shots_dir = os.path.normpath(args.shots)
    want_shots = not args.no_shots

    print("=" * 72)
    print("第 4 章 L2 运行期验收：路由 / 几何 / 15 页加载")
    print("=" * 72)
    print("BIN = %s" % bin_dir)

    exe = os.path.join(bin_dir, "sgs_qt.exe")
    if not os.path.isfile(exe):
        print("\n[FATAL] 找不到 %s" % exe)
        print("        先按方案书 2.6.1 阶段五构建并安装客户端。")
        return 2
    if want_shots:
        os.makedirs(shots_dir, exist_ok=True)

    if not args.pages_only:
        check_smoke(bin_dir)
        check_route(bin_dir)
        check_geometry(bin_dir, shots_dir, want_shots)
    check_pages(bin_dir, shots_dir, want_shots)

    print("\n" + "=" * 72)
    print("第 4 章 L2 运行期验收：%d 通过 / %d 失败 / %d 跳过"
          % (r.passed, r.failed, r.skipped))
    print("TOTAL passed=%d failed=%d skipped=%d" % (r.passed, r.failed, r.skipped))
    if r.skipped:
        print("★跳过 ≠ 通过：跳过项必须人工补跑并登记（见文档 4.2）。")
    print("=" * 72)
    return 0 if r.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
