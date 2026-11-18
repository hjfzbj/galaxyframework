#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# tests/check_s10_ch7_runtime.py —— S10 第 7 章「运行期黑盒」L2 验收
#
# 与 check_s10_ch7.py（L1 纯静态）互补：本脚本**真的启动 sgs_qt.exe**，只用它的
# 只读诊断开关读取程序实际行为（总体方案书 2.6.1：脱离 MSYS2、从安装目录启动）：
#
#   V7-R1  PVE 相关页 / 对话框启动存活且零 QML 告警
#   V7-R2  MatchPage pve 态 + comingSoon 态四档视口截图（非空白、零告警）
#   V7-R3  --set-pve-prefs / --dump-pve-prefs：落盘 + 越界钳制 + 点将被禁清空
#   V7-R4  pve.json 落用户态目录（SGS_CONFIG_DIR / AppConfigLocation），
#          保存后源码树与安装根逐字节不变（2.6.5 只读/可写划分）
#   V7-R5  四档视口截图两两不同（匹配页布局随视口重排、不写死）
#
# ★不做白盒单测（方案书 1.5 第 5 条）：只读程序自打印的诊断行与截图。
#
# 用法：
#   python examples/sanguosha_client/tests/check_s10_ch7_runtime.py [--bin <dir>] [--shots <dir>]
#        [--no-shots]   跳过截图类检查（无桌面会话时用）
# 退出码 0 = 全绿；1 = 有 FAIL；2 = 环境不满足。
import argparse
import hashlib
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_BIN = os.path.normpath(os.path.join(CLIENT, "..", "install-release",
                                            "sanguosha_client", "bin"))
DEFAULT_SHOTS = os.path.normpath(os.path.join(CLIENT, "..", "build-release", "ch7_shots"))

# ★隔离的用户态配置目录：让 SgsPvePrefs 读写都在临时目录里发生，
#   既可复现「出厂默认」，又能验证「pve.json 不落安装根 / 源码树」。
_ISOLATED_CFG = tempfile.mkdtemp(prefix="sgs_ch7_cfg_")

# 第 7 章直接改动或强相关的页面 / 对话框
TARGETS = [
    "pages/ModeSelectPage.qml",
    "pages/MatchPage.qml",
    "pages/HeroPickPage.qml",
    "pages/ResultPage.qml",
    "dialogs/PveSetupDialog.qml",
]
FOCUS = ["ModeSelectPage", "MatchPage", "PveSetupDialog"]
SIZES = [(1024, 640), (1280, 800), (1600, 900), (1920, 1080)]

BENIGN_WARNINGS = (
    "QStandardPaths:",
    "setGeometry: Unable to set geometry",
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
    """解析单行多组 `key=value`（空格分隔，值内无空格）。
    诊断输出形如：`pve_prefs path=... seat=8 time=90 banned=a,b preferred=`
    注意首键前可能有标签（`pve_prefs ` / `pve_prefs_saved=1`），用正则全量抽取。"""
    kv = {}
    for line in out.splitlines():
        for m in re.finditer(r'([A-Za-z_][A-Za-z0-9_.]*)=([^\s]*)', line):
            kv[m.group(1)] = m.group(2)
    return kv


def run(bin_dir, args, timeout=120, platform=None, auto_kill=None, cfg_dir=None):
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    if platform:
        env["QT_QPA_PLATFORM"] = platform
    else:
        env.pop("QT_QPA_PLATFORM", None)
    env.setdefault("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    env["SGS_CONFIG_DIR"] = cfg_dir or _ISOLATED_CFG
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


def shot(bin_dir, path, size=None, delay=None, page=None, extra=None):
    args = ["--dump-shot", path]
    if page:
        args += ["--page", page]
    if size:
        args += ["--shot-size", "%dx%d" % size]
    if delay is not None:
        args += ["--shot-delay", str(delay)]
    if extra:
        args += extra
    _state, rc, out, err = run(bin_dir, args, timeout=180)
    return rc, out, err


def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def tree_digest(paths):
    """对若干文件/目录取内容摘要，用于「保存后源码树与安装根不变」。"""
    h = hashlib.sha256()
    for p in sorted(paths):
        if os.path.isfile(p):
            h.update(p.encode("utf-8"))
            with open(p, "rb") as f:
                for chunk in iter(lambda: f.read(65536), b""):
                    h.update(chunk)
        elif os.path.isdir(p):
            for root, _dirs, files in os.walk(p):
                for fn in sorted(files):
                    fp = os.path.join(root, fn)
                    h.update(fp.encode("utf-8"))
                    with open(fp, "rb") as f:
                        for chunk in iter(lambda: f.read(65536), b""):
                            h.update(chunk)
    return h.hexdigest()


# ---------------------------------------------------------------- V7-R1
def check_smoke(bin_dir):
    print("\n[V7-R1 PVE 页 / 对话框启动存活且零 QML 告警]")
    for target in TARGETS:
        state, rc, out, err = run(bin_dir, ["--page", target],
                                  platform="minimal", auto_kill=4)
        problems = qt_problems(out)
        r.check("V7-R1/%s minimal 启动存活且零告警" % os.path.basename(target),
                state == "timeout" and not problems,
                "state=%s problems=%s" % (state, problems[:3]))


# ---------------------------------------------------------------- V7-R2
def check_match_shots(bin_dir, shots_dir, want_shots):
    print("\n[V7-R2 MatchPage pve / comingSoon 四档视口截图]")
    if not want_shots:
        r.skip("V7-R2/四档截图", "--no-shots")
        return
    for kind, tag in ((["--match-kind", "pve"], "pve"),
                      (["--match-kind", "comingSoon"], "soon")):
        for (w, h) in SIZES:
            p = os.path.join(shots_dir, "r7_match_%s_%dx%d.png" % (tag, w, h))
            rc, out, _err = shot(bin_dir, p, size=(w, h), delay=1400,
                                 page="pages/MatchPage.qml", extra=kind)
            kv = parse_kv(out)
            problems = qt_problems(out)
            ok = (rc == 0 and kv.get("shot.ok") == "1" and os.path.isfile(p)
                  and os.path.getsize(p) > 3000 and not problems)
            r.check("V7-R2/MatchPage %s 态 %dx%d 零告警出画面" % (tag, w, h), ok,
                    "rc=%s ok=%s size=%s problems=%s" %
                    (rc, kv.get("shot.ok"),
                     os.path.getsize(p) if os.path.isfile(p) else 0, problems[:3]))


# ---------------------------------------------------------------- V7-R3
def check_prefs_clamp(bin_dir):
    print("\n[V7-R3 --set-pve-prefs 落盘与越界钳制（7.1.2 sanitize）]")
    cfg = tempfile.mkdtemp(prefix="sgs_ch7_prefs_")
    # ① 越界输入：seat=12 time=600 ban=9 个 pick=其中被禁的一个
    ban9 = ",".join("h%02d" % i for i in range(9))
    payload = "seat=12;time=600;hero=standard;card=standard;ban=%s;pick=h00" % ban9
    _st, rc, out, _err = run(bin_dir, ["--set-pve-prefs", payload],
                             platform="minimal", timeout=30, cfg_dir=cfg)
    r.check("V7-R3a/--set-pve-prefs 退出码 0", rc == 0, "rc=%s out=%s" % (rc, out[:200]))
    kv = parse_kv(out)
    seat = kv.get("seat", "")
    time = kv.get("time", "")
    banned = kv.get("banned", "")
    pref = kv.get("preferred", "")
    r.check("V7-R3b/seat=12 → 钳到 8", seat == "8", "实际 seat=%s" % seat)
    r.check("V7-R3c/time=600 → 钳到 90", time == "90", "实际 time=%s" % time)
    ban_list = [x for x in banned.split(",") if x]
    r.check("V7-R3d/禁将 9 个 → 截到 8 个", len(ban_list) == 8,
            "实际 %d 个: %s" % (len(ban_list), banned))
    r.check("V7-R3e/点将 h00 在禁将内 → 自动清空", pref == "",
            "实际 preferred=%s" % pref)

    # ② 回读一致性：--dump-pve-prefs 应与写入后的钳制值一致
    _st2, rc2, out2, _err2 = run(bin_dir, ["--dump-pve-prefs"],
                                 platform="minimal", timeout=30, cfg_dir=cfg)
    kv2 = parse_kv(out2)
    r.check("V7-R3f/--dump-pve-prefs 回读 seat/time/banned 一致",
            kv2.get("seat") == seat and kv2.get("time") == time
            and kv2.get("banned") == banned and kv2.get("preferred") == pref,
            "写读不一致: %s vs %s" % (kv, kv2))
    # ③ 合法值原样保存（不做无谓钳制）
    _st3, rc3, out3, _err3 = run(bin_dir,
                                 ["--set-pve-prefs",
                                  "seat=5;time=45;hero=standard;card=standard;ban=liubei;pick=guanyu"],
                                 platform="minimal", timeout=30, cfg_dir=cfg)
    kv3 = parse_kv(out3)
    r.check("V7-R3g/合法值原样落盘（seat=5 time=45 ban=liubei pick=guanyu）",
            kv3.get("seat") == "5" and kv3.get("time") == "45"
            and kv3.get("banned") == "liubei" and kv3.get("preferred") == "guanyu",
            "实际 %s" % kv3)


# ---------------------------------------------------------------- V7-R4
def check_user_state_only(bin_dir):
    print("\n[V7-R4 pve.json 只落用户态目录（2.6.5 只读/可写划分）]")
    cfg = tempfile.mkdtemp(prefix="sgs_ch7_userstate_")
    install_root = os.path.normpath(os.path.join(bin_dir, ".."))
    src_cfg_dir = os.path.join(CLIENT, "apps", "sgs_qt", "config")
    src_res_dir = os.path.join(CLIENT, "apps", "sgs_qt", "resources")
    before = tree_digest([os.path.join(install_root, "config"),
                          src_cfg_dir, src_res_dir])

    _st, rc, out, _err = run(bin_dir,
                             ["--set-pve-prefs",
                              "seat=6;time=30;hero=standard;card=standard;ban=liubei;pick=guanyu"],
                             platform="minimal", timeout=30, cfg_dir=cfg)
    kv = parse_kv(out)
    path = kv.get("path", "")
    norm_path = path.replace("\\", "/").lower()
    norm_cfg = cfg.replace("\\", "/").lower()
    r.check("V7-R4a/--dump 输出 configPath 落在用户态目录",
            norm_path.startswith(norm_cfg),
            "path=%s cfg=%s" % (path, cfg))
    r.check("V7-R4b/pve.json 实际落盘在 SGS_CONFIG_DIR",
            os.path.isfile(os.path.join(cfg, "pve.json")),
            "目录里没有 pve.json")
    r.check("V7-R4c/不写安装根（无 install*/pve.json）",
            not os.path.isfile(os.path.join(install_root, "pve.json"))
            and not os.path.isfile(os.path.join(install_root, "config", "pve.json")),
            "pve.json 落到了安装根")
    r.check("V7-R4d/不写源码树（apps/sgs_qt/** 无 pve.json）",
            not os.path.isfile(os.path.join(src_cfg_dir, "pve.json"))
            and not os.path.isfile(os.path.join(src_res_dir, "pve.json")),
            "pve.json 落到了源码树")
    after = tree_digest([os.path.join(install_root, "config"),
                         src_cfg_dir, src_res_dir])
    r.check("V7-R4e/保存后源码树与安装根 config 逐字节不变",
            before == after, "安装根/源码树被改动")


# ---------------------------------------------------------------- V7-R5
def check_reflow(bin_dir, shots_dir, want_shots):
    print("\n[V7-R5 四档视口截图两两不同（布局随视口重排）]")
    if not want_shots:
        r.skip("V7-R5/四档截图", "--no-shots")
        return
    for kind, tag in ((["--match-kind", "pve"], "pve"),
                      (["--match-kind", "comingSoon"], "soon")):
        hashes = []
        for (w, h) in SIZES:
            p = os.path.join(shots_dir, "r7_reflow_%s_%dx%d.png" % (tag, w, h))
            rc, out, _err = shot(bin_dir, p, size=(w, h), delay=1000,
                                 page="pages/MatchPage.qml", extra=kind)
            kv = parse_kv(out)
            if rc == 0 and kv.get("shot.ok") == "1" and os.path.isfile(p):
                hashes.append(md5(p))
        r.check("V7-R5/MatchPage %s 态四档截图均产出" % tag,
                len(hashes) == len(SIZES), "只出 %d/%d 张" % (len(hashes), len(SIZES)))
        r.check("V7-R5/MatchPage %s 态四档截图两两不同（无写死布局）" % tag,
                len(set(hashes)) == len(hashes), "MD5 撞车: %s" % hashes)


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

    print("==== S10 第 7 章 L2 运行时门禁（check_s10_ch7_runtime.py）====")
    check_smoke(args.bin)
    check_match_shots(args.bin, args.shots, want_shots)
    check_prefs_clamp(args.bin)
    check_user_state_only(args.bin)
    check_reflow(args.bin, args.shots, want_shots)
    print("\n==== 结果：%d 通过 / %d 失败 / %d 跳过 ====" %
          (r.passed, r.failed, r.skipped))
    sys.exit(1 if r.failed else 0)


if __name__ == "__main__":
    main()
