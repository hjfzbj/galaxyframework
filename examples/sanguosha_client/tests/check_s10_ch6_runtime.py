#!/usr/bin/env python3
# tests/check_s10_ch6_runtime.py —— S10 第 6 章「运行期黑盒」L2 验收
#
# 与 check_s10_ch6.py（L1 纯静态）互补：本脚本**真的启动 sgs_qt.exe**，只用它的
# 只读诊断开关（--page / --dump-shot / --shot-size）读取程序实际行为：
#
#   V6-R1  第 6 章改动页 / 对话框 / 控件启动存活且零 QML 告警
#   V6-R2  第 6 章重点页逐页加载零告警并出画面（截图非空白）
#   V6-R3  四档窗口下重点页截图两两不同（模式卡 / 座位网格随视口重排、不写死）
#   V6-R4  安装根 config/mode_ui.json 已落盘且与源码树唯一核心源同内容
#
# ★纪律：必须脱离 MSYS2，从**安装目录**直接启动 exe（总体方案书 2.6.1）。
# ★不做白盒单测（方案书 1.5 第 5 条）：只读程序自打印的诊断行与截图。
#
# 用法：
#   python examples/sanguosha_client/tests/check_s10_ch6_runtime.py [--bin <dir>] [--shots <dir>]
#        [--no-shots]   跳过截图类检查（无桌面会话时用）
# 退出码 0 = 全绿；1 = 有 FAIL；2 = 环境不满足。
import argparse
import hashlib
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_BIN = os.path.normpath(os.path.join(CLIENT, "..", "install-release",
                                            "sanguosha_client", "bin"))
DEFAULT_SHOTS = os.path.normpath(os.path.join(CLIENT, "..", "build-release", "ch6_shots"))

# ★隔离的用户态配置目录（每次运行新建空目录）：让 SgsServerConfig 读**出厂基线**
#   config/servers.json，不受本机 %LOCALAPPDATA% 里已删除 / 改乱的用户态影响。
_ISOLATED_CFG = tempfile.mkdtemp(prefix="sgs_ch6_cfg_")

# 第 6 章直接改动或强相关的页面（6.1 / 6.2 / 6.3 / 6.4）
PAGES6 = [
    "pages/ModeSelectPage.qml",
    "pages/ModeLobbyPage.qml",
    "pages/RoomPage.qml",
    "pages/RankPage.qml",
]
# 对话框 / 控件 / 面板：强制加载，验证 qrc 注册与语法
EXTRA6 = [
    "dialogs/CreateRoomDialog.qml",
    "dialogs/PveSetupDialog.qml",
    "dialogs/PackPanelDialog.qml",
    "components/SeatCard.qml",
    "controls/GiltIconButton.qml",
    # ★2026-11-16：旧版 TopBar（个人中心卡 + 5 枚功能按钮）已删除，
    #   房间页改用与大厅同构的 RoomTitleBar；此处换成真正在用的窄标题栏。
    "panels/RoomTitleBar.qml",
]
FOCUS4 = ["ModeSelectPage", "ModeLobbyPage", "RoomPage", "RankPage"]
SIZES = [(1024, 640), (1280, 800), (1600, 900), (1920, 1080)]

BENIGN_WARNINGS = (
    "QStandardPaths:",
    "setGeometry: Unable to set geometry",   # 见 check_s10_ch4_runtime.py 注释
)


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


def qt_problems(out):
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


def parse_kv(out):
    kv = {}
    for line in out.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            kv[k.strip()] = v.strip()
    return kv


def run(bin_dir, args, timeout=120, platform=None, auto_kill=None):
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    if platform:
        env["QT_QPA_PLATFORM"] = platform
    else:
        env.pop("QT_QPA_PLATFORM", None)
    env.setdefault("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    # ★隔离用户态：不继承开发者机器上的 %LOCALAPPDATA%/sanguosha/三国杀/servers.json。
    #   否则「用户把服务器删空」这类合法状态会让用例里的零告警判据假红。
    env["SGS_CONFIG_DIR"] = _ISOLATED_CFG
    try:
        p = subprocess.run([exe] + args, cwd=bin_dir, env=env,
                           timeout=auto_kill or timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        return ("exited", p.returncode,
                p.stdout.decode("utf-8", "replace"), p.stderr.decode("utf-8", "replace"))
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or b"").decode("utf-8", "replace")
        err = (e.stderr or b"").decode("utf-8", "replace")
        return "timeout", None, out, err


def shot(bin_dir, path, size=None, delay=None, page=None):
    args = ["--dump-shot", path]
    if page:
        args += ["--page", page]
    if size:
        args += ["--shot-size", "%dx%d" % size]
    if delay is not None:
        args += ["--shot-delay", str(delay)]
    _state, rc, out, err = run(bin_dir, args, timeout=180)
    return rc, out, err


def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


# ---------------------------------------------------------------- V6-R1
def check_smoke(bin_dir):
    print("\n[V6-R1 第 6 章页面 / 对话框 / 控件启动存活且零 QML 告警]")
    for target in PAGES6 + EXTRA6:
        state, rc, out, err = run(bin_dir, ["--page", target],
                                  platform="minimal", auto_kill=4)
        problems = qt_problems(out)
        r.check("V6-R1/%s minimal 启动存活且零告警" % os.path.basename(target),
                state == "timeout" and not problems,
                "state=%s problems=%s" % (state, problems[:3]))


# ---------------------------------------------------------------- V6-R2
def check_pages(bin_dir, shots_dir, want_shots):
    print("\n[V6-R2 第 6 章重点页逐页加载零告警并出画面]")
    for target in PAGES6:
        name = os.path.basename(target).replace(".qml", "")
        if want_shots:
            p = os.path.join(shots_dir, "page_%s.png" % name)
            rc, out, _err = shot(bin_dir, p, size=(1280, 800), delay=1000, page=target)
            kv = parse_kv(out)
            problems = qt_problems(out)
            ok = (rc == 0 and kv.get("shot.ok") == "1" and os.path.isfile(p)
                  and os.path.getsize(p) > 3000 and not problems)
            r.check("V6-R2/%s 加载零告警并出画面" % name, ok,
                    "rc=%s ok=%s problems=%s" % (rc, kv.get("shot.ok"), problems[:3]))
        else:
            state, rc, out, err = run(bin_dir, ["--page", target],
                                      platform="minimal", auto_kill=4)
            problems = qt_problems(out)
            r.check("V6-R2/%s minimal 加载零告警" % name,
                    state == "timeout" and not problems,
                    "state=%s problems=%s" % (state, problems[:3]))


# ---------------------------------------------------------------- V6-R3
def check_reflow(bin_dir, shots_dir, want_shots):
    print("\n[V6-R3 四档窗口重点页截图两两不同（模式卡 / 座位网格随视口重排）]")
    if not want_shots:
        r.skip("V6-R3/四档截图", "--no-shots")
        return
    for page in FOCUS4:
        hashes = []
        for (w, h) in SIZES:
            p = os.path.join(shots_dir, "reflow_%s_%dx%d.png" % (page, w, h))
            rc, out, _err = shot(bin_dir, p, size=(w, h), delay=800,
                                 page="pages/%s.qml" % page)
            kv = parse_kv(out)
            if rc == 0 and kv.get("shot.ok") == "1" and os.path.isfile(p):
                hashes.append(md5(p))
        r.check("V6-R3/%s 四档截图均产出" % page, len(hashes) == len(SIZES),
                "只出 %d/%d 张" % (len(hashes), len(SIZES)))
        r.check("V6-R3/%s 四档截图两两不同（无写死布局）" % page,
                len(set(hashes)) == len(hashes),
                "MD5 撞车: %s" % hashes)


# ---------------------------------------------------------------- V6-R4
def check_mode_ui_installed(bin_dir):
    print("\n[V6-R4 安装根 config/mode_ui.json 只读副本与源码树同内容]")
    install_cfg = os.path.normpath(os.path.join(bin_dir, "..", "config", "mode_ui.json"))
    src_cfg = os.path.normpath(os.path.join(CLIENT, "apps", "sgs_qt", "resources",
                                            "config", "mode_ui.json"))
    r.check("V6-R4a/安装根 config/mode_ui.json 存在", os.path.isfile(install_cfg),
            "未安装 %s" % install_cfg)
    if os.path.isfile(install_cfg) and os.path.isfile(src_cfg):
        r.check("V6-R4b/安装副本与唯一核心源 SHA256 一致",
                sha256(install_cfg) == sha256(src_cfg), "安装副本已漂移")
    else:
        r.skip("V6-R4b/SHA256 比对", "文件缺失")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=DEFAULT_BIN)
    ap.add_argument("--shots", default=DEFAULT_SHOTS)
    ap.add_argument("--no-shots", action="store_true")
    args = ap.parse_args()

    if not os.path.isfile(os.path.join(args.bin, "sgs_qt.exe")):
        print("环境不满足：未找到 %s" % os.path.join(args.bin, "sgs_qt.exe"))
        sys.exit(2)

    want_shots = not args.no_shots
    if want_shots:
        os.makedirs(args.shots, exist_ok=True)

    print("==== S10 第 6 章 L2 运行时门禁（check_s10_ch6_runtime.py）====")
    check_smoke(args.bin)
    check_pages(args.bin, args.shots, want_shots)
    check_reflow(args.bin, args.shots, want_shots)
    check_mode_ui_installed(args.bin)
    print("\n==== 结果：%d 通过 / %d 失败 / %d 跳过 ====" %
          (r.passed, r.failed, r.skipped))
    sys.exit(1 if r.failed else 0)


if __name__ == "__main__":
    main()
