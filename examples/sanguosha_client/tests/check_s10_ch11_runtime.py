# -*- coding: utf-8 -*-
"""S10 第 11 章 L2 黑盒运行验收：渲染后端 / 字体回落 / 设置页五栏 / 最小尺寸 /
回放结束 / 外部主题 / 结算面板 / 高 DPI。

用法：python tests/check_s10_ch11_runtime.py [--bin <安装 bin>] [--no-shots]
退出码：0 = 全绿；1 = 有 FAIL。

前置：
  · 客户端已按方案书 2.6.1 阶段五安装到 examples/install-release/sanguosha_client；
  · 本脚本只调用安装目录内的 sgs_qt.exe，不读源码树运行期文件。

★渲染后端：不再由脚本强制 QT_QUICK_BACKEND。应用自身通过 `--dump-render` 的探测结果
  决定后端（OpenGL 可用 → 硬件加速；不可用 → 自动回退 Qt 软件渲染，11.4）。
"""
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_BIN = os.path.normpath(os.path.join(CLIENT, "..", "install-release",
                                            "sanguosha_client", "bin"))
DEFAULT_SHOTS = os.path.normpath(os.path.join(CLIENT, "..", "build-release", "ch11_shots"))

BENIGN_WARNINGS = (
    "QStandardPaths:",
    "setGeometry: Unable to set geometry",
    "Failed to load libEGL",
    "Failed to load and resolve libEGL",
    "Failed to load opengl32sw",
    "Failed to load and resolve WGL/OpenGL",
)

SETTINGS_TABS = ("audio", "video", "replay", "connection", "account")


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
_CFG = tempfile.mkdtemp(prefix="sgs_ch11_cfg_")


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
        if "=" in line and not line.startswith("qtlog."):
            k, _, v = line.partition("=")
            kv[k.strip()] = v.strip()
    return kv


def run(bin_dir, args, timeout=180, extra_env=None):
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    env.pop("QT_QPA_PLATFORM", None)          # 截图必须是真窗口
    # ★不设 QT_QUICK_BACKEND：验证客户端自身的 OpenGL 探测 + 软件回落是否真的生效，
    #   否则就是脚本替应用兜底（会掩盖"弱显卡机器黑屏"的真实缺陷）。
    env.pop("QT_QUICK_BACKEND", None)
    env.setdefault("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    env["SGS_CONFIG_DIR"] = _CFG
    if extra_env:
        env.update(extra_env)
    p = subprocess.run([exe] + args, cwd=bin_dir, env=env, timeout=timeout,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode("utf-8", "replace")


def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def shot(bin_dir, path, page, size="1280x800", extra=None, extra_env=None):
    args = ["--dump-shot", path, "--page", page,
            "--shot-delay", "2600", "--shot-size", size]
    if extra:
        args += extra
    rc, out = run(bin_dir, args, extra_env=extra_env)
    return rc, out


# ---------------------------------------------------------------- R0 渲染后端
def check_render(bin_dir, want_shots):
    print("\n[C11-R0 渲染后端：GL 可用走硬件加速，不可用自动回退软件（11.4）]")
    rc, out = run(bin_dir, ["--dump-render"])
    kv = parse_kv(out)
    gl_ok = kv.get("render.opengl") == "1"
    backend = kv.get("render.backend", "")
    reason = kv.get("render.reason", "")
    r.check("C11-R0a --dump-render 退出码 0 且 render.ok=1",
            rc == 0 and kv.get("render.ok") == "1", "rc=%s %s" % (rc, kv))
    consistent = (
        (backend == "opengl" and reason in ("auto-opengl", "requested-opengl"))
        or (backend == "software"
            and reason in ("auto-fallback", "invalid-requested-fallback",
                           "qt-backend-software"))
    )
    r.check("C11-R0b 探测结论与最终后端自洽（GL 可用→opengl，否则→software）",
            consistent and gl_ok == (backend == "opengl"), str(kv))
    if gl_ok:
        ver = kv.get("render.gl.version", "0.0").split(".")
        r.check("C11-R0c OpenGL 版本 ≥ 2.0（Qt Quick 硬性下限）",
                len(ver) == 2 and int(ver[0]) >= 2, kv.get("render.gl.version", ""))
    else:
        r.check("C11-R0c OpenGL 不可用时明确回落软件渲染（不硬撑）",
                backend == "software", str(kv))

    rc, out = run(bin_dir, ["--dump-render"], extra_env={"SGS_RENDER_BACKEND": "software"})
    kv = parse_kv(out)
    r.check("C11-R0d SGS_RENDER_BACKEND=software 强制软件渲染",
            rc == 0 and kv.get("render.backend") == "software"
            and kv.get("render.reason") == "requested-software", str(kv))

    rc, out = run(bin_dir, ["--dump-render"], extra_env={"SGS_RENDER_BACKEND": "opengl"})
    kv = parse_kv(out)
    ok = rc == 0 and (
        (kv.get("render.opengl") == "1" and kv.get("render.backend") == "opengl"
         and kv.get("render.reason") == "requested-opengl")
        or (kv.get("render.opengl") == "0" and kv.get("render.backend") == "software"
            and kv.get("render.reason") == "requested-opengl-unavailable"))
    r.check("C11-R0e SGS_RENDER_BACKEND=opengl：可用走 GL，不可用回退且不崩溃",
            ok, str(kv))

    if not want_shots:
        r.skip("C11-R0f 自动后端真实出帧", "--no-shots")
        return
    shot_dir = tempfile.mkdtemp(prefix="sgs_ch11_render_")
    png = os.path.join(shot_dir, "auto_backend.png")
    rc, out = run(bin_dir, ["--dump-shot", png, "--page", "pages/SettingsPage.qml",
                            "--shot-delay", "2600"])
    kv2 = parse_kv(out)
    r.check("C11-R0f 不设 QT_QUICK_BACKEND 也能真实出帧（自动决策生效）",
            rc == 0 and kv2.get("shot.ok") == "1" and os.path.isfile(png)
            and os.path.getsize(png) > 8000 and not qt_problems(out),
            "rc=%s %s problems=%s" % (rc, kv2, qt_problems(out)[:2]))
    expected = "opengl" if backend == "opengl" else "software"
    r.check("C11-R0g 实际渲染 API 与决策一致（shot.api=%s）" % expected,
            kv2.get("shot.api") == expected,
            "api=%s %s" % (kv2.get("shot.api"), kv2))


# ---------------------------------------------------------------- R1 字体
def check_fonts(bin_dir):
    print("\n[C11-R1 字体：安装目录回落系统中文（11.4）]")
    rc, out = run(bin_dir, ["--dump-fonts"])
    kv = parse_kv(out)
    r.check("C11-R1a --dump-fonts 退出码 0（选到中文字体）", rc == 0, "rc=%s" % rc)
    r.check("C11-R1b fonts.ok=1 / fonts.cjk=1",
            kv.get("fonts.ok") == "1" and kv.get("fonts.cjk") == "1", str(kv))
    r.check("C11-R1c 首选家族非空", bool(kv.get("fonts.chosen")), str(kv))
    r.check("C11-R1d 查找顺序含安装 share 与 qrc",
            "share/sanguosha/fonts" in kv.get("fonts.dirs", "")
            and ":/fonts" in kv.get("fonts.dirs", ""), kv.get("fonts.dirs", ""))

    print("\n[C11-R2 字体：SGS_ART_DIR 外部字体优先，非中文字体仍回落（11.4）]")
    src = r"C:\Windows\Fonts\consola.ttf"
    if not os.path.isfile(src):
        r.skip("C11-R2a 外部字体装载", "本机无 consola.ttf")
        return
    art = tempfile.mkdtemp(prefix="sgs_ch11_art_")
    os.makedirs(os.path.join(art, "fonts"))
    shutil.copy2(src, os.path.join(art, "fonts", "consola.ttf"))
    rc, out = run(bin_dir, ["--dump-fonts"], extra_env={"SGS_ART_DIR": art})
    kv = parse_kv(out)
    r.check("C11-R2a 外部 fonts/ 被优先装载（files>=1 且 loaded 非空）",
            int(kv.get("fonts.files", "0")) >= 1 and bool(kv.get("fonts.loaded")), str(kv))
    r.check("C11-R2b 非中文字体不抢占首选，仍回落中文家族",
            rc == 0 and kv.get("fonts.ok") == "1"
            and kv.get("fonts.chosen", "") not in kv.get("fonts.loaded", "").split(","),
            str(kv))


# ---------------------------------------------------------------- R3 设置页
def check_settings_shots(bin_dir, shots_dir, want_shots):
    print("\n[C11-R3 设置页五栏出图 + 零 QML 告警（11.3 / F-50）]")
    if not want_shots:
        r.skip("C11-R3 设置页截图", "--no-shots")
        return
    digests = {}
    for tab in SETTINGS_TABS:
        png = os.path.join(shots_dir, "settings_%s.png" % tab)
        rc, out = shot(bin_dir, png, "pages/SettingsPage.qml",
                       extra=["--settings-tab", tab])
        ok = (rc == 0 and "shot.ok=1" in out and os.path.isfile(png)
              and os.path.getsize(png) > 8000 and not qt_problems(out))
        r.check("C11-R3/%s 出图且零告警" % tab, ok,
                "rc=%s size=%s problems=%s" % (
                    rc, os.path.getsize(png) if os.path.isfile(png) else 0,
                    qt_problems(out)[:2]))
        if ok:
            digests[tab] = md5(png)
    r.check("C11-R3/五栏画面互不相同（不是同一张图）",
            len(set(digests.values())) == len(digests) and len(digests) == len(SETTINGS_TABS),
            str(digests))


# ---------------------------------------------------------------- R4 最小尺寸
def check_min_size(bin_dir, shots_dir, want_shots):
    print("\n[C11-R4 最小可用尺寸 1024×640 钳制（11.4 / F-51）]")
    rc, out = run(bin_dir, ["--dump-geometry", "--page", "pages/SettingsPage.qml",
                            "--shot-size", "800x600"])
    kv = parse_kv(out)
    # rc=4 是 --dump-geometry 的"四区对象不足 4 个"约定（设置页不是对局页），
    # 这里只判窗口尺寸钳制，不把 4 当失败。
    r.check("C11-R4a 请求 800×600 被钳到 1024×640",
            rc in (0, 4) and kv.get("geometry.window") == "1024x640",
            "rc=%s window=%s" % (rc, kv.get("geometry.window")))
    if not want_shots:
        r.skip("C11-R4b 1024×640 出图", "--no-shots")
        return
    png = os.path.join(shots_dir, "settings_1024x640.png")
    rc, out = shot(bin_dir, png, "pages/SettingsPage.qml", size="1024x640",
                   extra=["--settings-tab", "connection"])
    r.check("C11-R4b 1024×640 设置页出图且零告警",
            rc == 0 and "shot.ok=1" in out and not qt_problems(out),
            "rc=%s problems=%s" % (rc, qt_problems(out)[:2]))


# ---------------------------------------------------------------- R5 回放结束
def check_replay_ended(bin_dir, shots_dir, want_shots):
    print("\n[C11-R5 回放结束态可渲染（11.2 / F-45）]")
    if not want_shots:
        r.skip("C11-R5 回放结束截图", "--no-shots")
        return
    png = os.path.join(shots_dir, "replay_ended.png")
    rc, out = shot(bin_dir, png, "pages/ReplayPage.qml", extra=["--replay-ended"])
    r.check("C11-R5a --replay-ended 出图且零告警",
            rc == 0 and "shot.ok=1" in out and os.path.isfile(png)
            and not qt_problems(out),
            "rc=%s problems=%s" % (rc, qt_problems(out)[:2]))


# ---------------------------------------------------------------- R6 外部主题
def check_theme(bin_dir, shots_dir, want_shots):
    print("\n[C11-R6 外部主题被发现并可即时加载（11.3 画面栏）]")
    art = tempfile.mkdtemp(prefix="sgs_ch11_theme_")
    theme_dir = os.path.join(art, "theme")
    os.makedirs(theme_dir)
    with io.open(os.path.join(CLIENT, "apps", "sgs_qt", "resources", "theme",
                              "default.json"), "r", encoding="utf-8") as f:
        data = json.load(f)
    data["name"] = "testtheme"
    data["color"]["bg.base"] = "#123456"
    with io.open(os.path.join(theme_dir, "testtheme.json"), "w", encoding="utf-8") as f:
        f.write(json.dumps(data, ensure_ascii=False, indent=2))

    rc, out = run(bin_dir, ["--dump-theme", "--theme", "testtheme"],
                  extra_env={"SGS_ART_DIR": art})
    kv = parse_kv(out)
    r.check("C11-R6a 外部 theme/*.json 出现在 available",
            "testtheme" in kv.get("theme.available", ""), kv.get("theme.available", ""))
    r.check("C11-R6b 外部主题可加载（theme.ok=1 / name=testtheme）",
            rc == 0 and kv.get("theme.ok") == "1" and kv.get("theme.name") == "testtheme",
            str(kv))

    if not want_shots:
        r.skip("C11-R6c 换肤前后画面不同", "--no-shots")
        return
    png_def = os.path.join(shots_dir, "theme_default.png")
    png_new = os.path.join(shots_dir, "theme_testtheme.png")
    rc1, out1 = shot(bin_dir, png_def, "pages/SettingsPage.qml",
                     extra=["--settings-tab", "video"])
    # ★必须把 SGS_ART_DIR 一起带进截图进程：否则外部 testtheme.json 不可见，
    #   --theme 会回落默认主题，两张图必然相同（假绿）。
    rc2, out2 = shot(bin_dir, png_new, "pages/SettingsPage.qml",
                     extra=["--settings-tab", "video", "--theme", "testtheme"],
                     extra_env={"SGS_ART_DIR": art})
    r.check("C11-R6c 换肤前后画面不同（loadTheme 真正重绘）",
            rc1 == 0 and rc2 == 0 and os.path.isfile(png_def) and os.path.isfile(png_new)
            and md5(png_def) != md5(png_new),
            "rc=%s/%s" % (rc1, rc2))


# ---------------------------------------------------------------- R7 结算面板
def check_result_demo(bin_dir, shots_dir, want_shots):
    print("\n[C11-R7 结算面板：逐座位行 / 自己高亮 / PVE 隐藏积分（11.1 / F-44）]")
    if not want_shots:
        r.skip("C11-R7 结算面板取证", "--no-shots")
        return

    def geo(mode):
        return parse_kv(run(bin_dir, [
            "--dump-geometry", "--page", "pages/ResultPage.qml",
            "--result-demo", mode, "--shot-size", "1280x800"])[1])

    png_n = os.path.join(shots_dir, "result_normal.png")
    png_p = os.path.join(shots_dir, "result_pve.png")
    rc1, out1 = shot(bin_dir, png_n, "pages/ResultPage.qml",
                     extra=["--result-demo", "normal"])
    rc2, out2 = shot(bin_dir, png_p, "pages/ResultPage.qml",
                     extra=["--result-demo", "pve"])
    r.check("C11-R7a 普通场结算出图且零告警",
            rc1 == 0 and "shot.ok=1" in out1 and os.path.isfile(png_n)
            and os.path.getsize(png_n) > 8000 and not qt_problems(out1),
            "rc=%s problems=%s" % (rc1, qt_problems(out1)[:2]))
    r.check("C11-R7b PVE 结算出图且零告警",
            rc2 == 0 and "shot.ok=1" in out2 and os.path.isfile(png_p)
            and os.path.getsize(png_p) > 8000 and not qt_problems(out2),
            "rc=%s problems=%s" % (rc2, qt_problems(out2)[:2]))

    gn, gp = geo("normal"), geo("pve")
    r.check("C11-R7c 逐座位行 = 5（results[] 每一行都渲染）",
            gn.get("geometry.resultRowCount") == "5"
            and gp.get("geometry.resultRowCount") == "5",
            "normal=%s pve=%s" % (gn.get("geometry.resultRowCount"),
                                  gp.get("geometry.resultRowCount")))
    r.check("C11-R7d 积分列：普通场 5 个 / PVE 0 个",
            gn.get("geometry.resultScoreCount") == "5"
            and gp.get("geometry.resultScoreCount") == "0",
            "normal=%s pve=%s" % (gn.get("geometry.resultScoreCount"),
                                  gp.get("geometry.resultScoreCount")))
    r.check("C11-R7e 两支画面不同（积分列确实隐藏，不是同一张图）",
            os.path.isfile(png_n) and os.path.isfile(png_p)
            and md5(png_n) != md5(png_p),
            "md5=%s/%s" % (md5(png_n) if os.path.isfile(png_n) else "-",
                           md5(png_p) if os.path.isfile(png_p) else "-"))


# ---------------------------------------------------------------- R8 高 DPI
def check_scaling(bin_dir, shots_dir, want_shots):
    print("\n[C11-R8 高 DPI：逻辑尺寸受最小尺寸约束、物理像素 = 逻辑×DPR（11.4 / V11-10）]")
    if not want_shots:
        r.skip("C11-R8 高 DPI 取证", "--no-shots")
        return
    for factor in ("1.25", "1.5", "2.0"):
        png = os.path.join(shots_dir, "scale_%s.png" % factor.replace(".", "_"))
        rc, out = shot(bin_dir, png, "pages/SettingsPage.qml",
                       extra=["--settings-tab", "video"],
                       extra_env={"QT_SCALE_FACTOR": factor})
        kv = parse_kv(out)
        try:
            dpr = float(kv.get("shot.dpr", "0"))
            lw, lh = [int(v) for v in kv.get("shot.logical", "0x0").split("x")]
            sw, sh = [int(v) for v in kv.get("shot.size", "0x0").split("x")]
        except ValueError:
            dpr, lw, lh, sw, sh = 0.0, 0, 0, 0, 0
        # ★--shot-size 是**物理像素**：逻辑尺寸 = 请求值 / DPR，再被 1024×640 下限钳制。
        #   判据只要求"物理 = 逻辑 × DPR（±2px 边框/取整）"+"不越最小尺寸"，
        #   这两个条件同时成立才能证明缩放因子只作用一次（没有二次放大/缩小）。
        phys_ok = abs(sw - round(lw * dpr)) <= 2 and abs(sh - round(lh * dpr)) <= 2
        r.check("C11-R8/%s 逻辑≥1024×640 且物理=逻辑×DPR（单因子）" % factor,
                rc == 0 and kv.get("shot.ok") == "1" and abs(dpr - float(factor)) <= 0.06
                and lw >= 1024 and lh >= 640 and phys_ok and not qt_problems(out),
                "rc=%s dpr=%s size=%s logical=%s problems=%s"
                % (rc, kv.get("shot.dpr"), kv.get("shot.size"),
                   kv.get("shot.logical"), qt_problems(out)[:2]))


# ---------------------------------------------------------------- R9 辅助链路
def check_aux(bin_dir, shots_dir, want_shots):
    print("\n[C11-R9 辅助链路：退出登录清凭据 / 录像目录 / 服务器子页 / 录像列表（11.2 / 11.3）]")
    rc, out = run(bin_dir, ["--dump-logout"])
    kv = parse_kv(out)
    r.check("C11-R9a 退出登录清空缓存凭据（不会自动重登）",
            rc == 0 and kv.get("logout.cached_before") == "1"
            and kv.get("logout.cached_after") == "0" and kv.get("logout.ok") == "1",
            "rc=%s %s" % (rc, kv))
    rc, out = run(bin_dir, ["--dump-replays"])
    kv = parse_kv(out)
    r.check("C11-R9b 录像目录可解析（recordDir 单一入口）",
            rc == 0 and kv.get("replays.ok") == "1" and bool(kv.get("replays.dir")),
            "rc=%s %s" % (rc, kv))
    rc, out = run(bin_dir, ["--audio-self-test"])
    kv = parse_kv(out)
    r.check("C11-R9e 三组音量 / 静音 / 字幕开关 QSettings 往返（重启可回填）",
            rc == 0 and kv.get("audio.roundtrip") == "1" and kv.get("audio.ok") == "1",
            "rc=%s %s" % (rc, kv))

    if not want_shots:
        r.skip("C11-R9c 服务器列表子页取证", "--no-shots")
        r.skip("C11-R9d 录像列表对话框取证", "--no-shots")
        return
    png = os.path.join(shots_dir, "server_select.png")
    rc, out = shot(bin_dir, png, "pages/ServerSelectPage.qml")
    r.check("C11-R9c 服务器列表（设置子页同源）可出图且零告警",
            rc == 0 and "shot.ok=1" in out and os.path.isfile(png)
            and not qt_problems(out),
            "rc=%s problems=%s" % (rc, qt_problems(out)[:2]))
    png2 = os.path.join(shots_dir, "replay_select_dialog.png")
    rc, out = shot(bin_dir, png2, "pages/ReplayPage.qml",
                   extra=["--replay-ended", "--dialog", "ReplaySelect"])
    r.check("C11-R9d 「查看战报」录像列表对话框可渲染且零告警",
            rc == 0 and "shot.ok=1" in out and os.path.isfile(png2)
            and os.path.getsize(png2) > 8000 and not qt_problems(out),
            "rc=%s problems=%s" % (rc, qt_problems(out)[:2]))


def main():
    argv = sys.argv[1:]
    bin_dir = DEFAULT_BIN
    if "--bin" in argv:
        bin_dir = argv[argv.index("--bin") + 1]
    want_shots = "--no-shots" not in argv
    if not os.path.isfile(os.path.join(bin_dir, "sgs_qt.exe")):
        print("找不到安装产物：%s" % os.path.join(bin_dir, "sgs_qt.exe"))
        return 1
    shots_dir = DEFAULT_SHOTS
    if want_shots:
        os.makedirs(shots_dir, exist_ok=True)

    check_render(bin_dir, want_shots)
    check_fonts(bin_dir)
    check_settings_shots(bin_dir, shots_dir, want_shots)
    check_min_size(bin_dir, shots_dir, want_shots)
    check_replay_ended(bin_dir, shots_dir, want_shots)
    check_theme(bin_dir, shots_dir, want_shots)
    check_result_demo(bin_dir, shots_dir, want_shots)
    check_scaling(bin_dir, shots_dir, want_shots)
    check_aux(bin_dir, shots_dir, want_shots)

    print("\n---------------------------------------------")
    print("PASS %d / FAIL %d / SKIP %d" % (r.passed, r.failed, r.skipped))
    return 0 if r.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
