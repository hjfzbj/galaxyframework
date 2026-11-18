#!/usr/bin/env python3
# tests/check_s10_ch5_runtime.py —— S10 第 5 章「运行期黑盒」L2 验收
#
# 与 check_s10_ch5.py（L1 纯静态）互补：本脚本**真的启动 sgs_qt.exe**，只用它的
# 只读诊断开关（--page / --dump-shot）读取程序实际行为：
#
#   V5-R1  第 5 章改动页（GamePage 新聊天区/身份构成条等）启动零 QML 告警
#   V5-R2  第 5 章重点 9 页逐页加载零告警且出画面（截图非空白）
#   V5-R3  四档窗口下重点页截图两两不同（新聊天区随视口重排、不写死）
#
# ★纪律：必须脱离 MSYS2，从**安装目录**直接启动 exe（总体方案书 2.6.1）。
# ★不做白盒单测（方案书 1.5 第 5 条）：只读程序自打印的诊断行与截图。
#
# 用法：
#   python examples/sanguosha_client/tests/check_s10_ch5_runtime.py [--bin <dir>] [--shots <dir>]
#        [--no-shots]   跳过截图类检查（无桌面会话时用）
# 退出码 0 = 全绿；1 = 有 FAIL；2 = 环境不满足。
import argparse
import hashlib
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_BIN = os.path.normpath(os.path.join(CLIENT, "..", "install-release",
                                            "sanguosha_client", "bin"))
DEFAULT_SHOTS = os.path.normpath(os.path.join(CLIENT, "..", "build-release", "ch5_shots"))

# 第 5 章直接改动或强相关的页面
PAGES9 = [
    "LoginPage", "RegisterPage", "ModeSelectPage", "ModeLobbyPage",
    "RoomPage", "GamePage", "AnnouncePage", "ProfilePage", "ServerSelectPage",
]
# 新聊天区 / 公告接线所在页（四档窗口重点回归）
FOCUS4 = ["GamePage", "RoomPage", "ModeLobbyPage", "AnnouncePage"]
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


def run(bin_dir, args, env_extra=None, timeout=120, platform=None, auto_kill=None):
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
    args = ["--dump-shot", path]
    if page:
        args += ["--page", page]
    if size:
        args += ["--shot-size", "%dx%d" % size]
    if delay is not None:
        args += ["--shot-delay", str(delay)]
    _state, rc, out, err = run(bin_dir, args, timeout=180, platform=None)
    return rc, out, err


def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


# ---------------------------------------------------------------- V5-R1
def check_smoke(bin_dir):
    print("\n[V5-R1 第 5 章改动页启动零 QML 告警（GamePage 新聊天区/身份条）]")
    for page in ("pages/GamePage.qml", "pages/RoomPage.qml", "pages/ModeLobbyPage.qml"):
        state, rc, out, err = run(bin_dir, ["--page", page],
                                  platform="minimal", auto_kill=4)
        problems = qt_problems(out)
        r.check("V5-R1/%s minimal 启动存活且零告警" % os.path.basename(page),
                state == "timeout" and not problems,
                "state=%s problems=%s" % (state, problems[:3]))


# ---------------------------------------------------------------- V5-R2
def check_pages(bin_dir, shots_dir, want_shots):
    print("\n[V5-R2 第 5 章重点 9 页逐页加载零告警并出画面]")
    for page in PAGES9:
        target = "pages/%s.qml" % page
        if want_shots:
            p = os.path.join(shots_dir, "page_%s.png" % page)
            rc, out, err = shot(bin_dir, p, size=(1280, 800), delay=1000, page=target)
            kv = parse_kv(out)
            problems = qt_problems(out)
            ok = (rc == 0 and kv.get("shot.ok") == "1" and os.path.isfile(p)
                  and os.path.getsize(p) > 3000 and not problems)
            r.check("V5-R2/%s 加载零告警并出画面" % page, ok,
                    "rc=%s ok=%s problems=%s" % (rc, kv.get("shot.ok"), problems[:3]))
        else:
            state, rc, out, err = run(bin_dir, ["--page", target],
                                      platform="minimal", auto_kill=4)
            problems = qt_problems(out)
            r.check("V5-R2/%s minimal 加载零告警" % page,
                    state == "timeout" and not problems,
                    "state=%s problems=%s" % (state, problems[:3]))


# ---------------------------------------------------------------- V5-R3
def check_reflow(bin_dir, shots_dir, want_shots):
    print("\n[V5-R3 四档窗口重点页截图两两不同（聊天区随视口重排）]")
    if not want_shots:
        r.skip("V5-R3/四档截图", "--no-shots")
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
        r.check("V5-R3/%s 四档截图均产出" % page, len(hashes) == len(SIZES),
                "只出 %d/%d 张" % (len(hashes), len(SIZES)))
        r.check("V5-R3/%s 四档截图两两不同（无写死布局）" % page,
                len(set(hashes)) == len(hashes),
                "MD5 撞车: %s" % hashes)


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

    print("==== S10 第 5 章 L2 运行时门禁（check_s10_ch5_runtime.py）====")
    check_smoke(args.bin)
    check_pages(args.bin, args.shots, want_shots)
    check_reflow(args.bin, args.shots, want_shots)
    print("\n==== 结果：%d 通过 / %d 失败 / %d 跳过 ====" %
          (r.passed, r.failed, r.skipped))
    sys.exit(1 if r.failed else 0)


if __name__ == "__main__":
    main()
