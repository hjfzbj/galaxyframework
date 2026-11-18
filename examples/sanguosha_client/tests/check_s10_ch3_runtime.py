#!/usr/bin/env python3
# tests/check_s10_ch3_runtime.py —— S10 第 3 章「运行期兜底」L2 验收
#
# 与 check_s10_ch3.py（纯静态扫文本）互补：本脚本**真的启动 sgs_qt.exe**，
# 用它的只读诊断开关读取程序实际解析结果，因此能自动判定那些"必须跑起来才知道"的项：
#
#   V3-7   外部资源目录 SGS_ART_DIR 有图显图 / 空目录回落兜底
#   V3-10  主题包缺字段逐令牌回落 default.json
#   V3-13  图片零资源时 provider 返回全透明占位（QML 底层自绘透出）
#   V3-14  1:1 / 16:9 / 9:16 三种比例 → 输出恒为 3:4 与 62:87
#   V3-19  换主题包后令牌同步变化（安装目录即生效）
#   V3-25  安装目录 default.json 覆盖内嵌基线（"重新安装即生效"）
#
# ★纪律：必须脱离 MSYS2，从**安装目录**直接启动 exe（总体方案书 2.6.1 / 本文档 0.3）。
# ★不写 CMake test 目标、不链接 C++、不做白盒单测（方案书 1.5 第 5 条）。
#
# 用法：
#   python examples/sanguosha_client/tests/check_s10_ch3_runtime.py [--bin <dir>]
# 默认 --bin 指向 examples/install-release/sanguosha_client/bin。
# 退出码 0 = 全绿；非 0 = 存在 FAIL 或环境不满足。
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
DEFAULT_BIN = os.path.join(CLIENT, "..", "install-release", "sanguosha_client", "bin")

# 3.4 规定的目标比例（与 resources/theme/default.json 的 ratio.* 一致）
RATIO_HERO = 0.75           # 3:4
RATIO_CARD = 62.0 / 87.0    # 62:87 ≈ 0.712643678
RATIO_TOL = 0.002           # 允许 1px 取整误差

results = []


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


# ---------------------------------------------------------------- 测试夹具：手写 PNG
def write_png(path, w, h, strip_ratio=0.08):
    """生成纯色 RGBA PNG（顶部 8% 画一条红条，用于肉眼核对"武将头部是否被裁"）。

    只用标准库：手写 IHDR/IDAT/IEND，避免引入 Pillow；也避开 PowerShell
    Add-Type 被安全策略拦截的问题。
    """
    raw = bytearray()
    strip_h = max(1, int(h * strip_ratio))
    for y in range(h):
        raw.append(0)  # filter type 0 (None)
        px = bytes((220, 40, 40, 255)) if y < strip_h else bytes((40, 90, 160, 255))
        raw += px * w

    def chunk(tag, data):
        out = struct.pack(">I", len(data)) + tag + data
        out += struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        return out

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)  # 8bit RGBA
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", ihdr)
           + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
           + chunk(b"IEND", b""))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(png)


def run_exe(bin_dir, args, env_extra=None, timeout=90, platform="offscreen"):
    """从安装目录直接启动 sgs_qt.exe 并取 stdout。

    platform="offscreen"：诊断开关不建窗口，但 QGuiApplication 仍需要平台插件。
    platform=None      ：用默认平台（真实窗口）。★`--dump-shot` 必须走这条：
                         offscreen 平台下窗口从不 expose，`grabWindow()` 返回空图。
    """
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    if platform:
        env["QT_QPA_PLATFORM"] = platform
    else:
        env.pop("QT_QPA_PLATFORM", None)
    env["QT_QPA_FONTDIR"] = os.environ.get("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    env.pop("SGS_ART_DIR", None)
    if env_extra:
        env.update(env_extra)

    proc = subprocess.run([exe] + args, cwd=bin_dir, env=env,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=timeout)
    out = proc.stdout.decode("utf-8", "replace")
    err = proc.stderr.decode("utf-8", "replace")
    kv = {}
    problems = []
    # ★具名环境限制（不是「忽略全部告警」）：宿主桌面工作区把窗口钳到
    #   1920×1055 / 2048×1280，Qt 平台层会打 `setGeometry: Unable to set
    #   geometry ...`。文档 6.1 已登记该限制；除此之外的任何 warning /
    #   critical 仍然判失败，见下方 problems。
    ENV_CLAMP = "setGeometry: Unable to set geometry"
    env_clamp = []
    for line in out.splitlines():
        # ★main.cpp::sgsMessageHandler 把全部 Qt/QML 日志改道 stdout 并加
        #   `qtlog.<级别>=` 前缀；Windows GUI 进程 stderr 常为空。
        #   QML 的 `console.log("route.page=...")` 实际形态是
        #   `qtlog.debug=route.page=StyleGallery`，用 startswith 永远取不到。
        if "=" in line:
            k, v = line.split("=", 1)
            k, v = k.strip(), v.strip()
            if k.startswith("qtlog."):
                if "route.page=" in v:
                    kv["route.page"] = v.split("route.page=", 1)[1].strip()
                if k in ("qtlog.warning", "qtlog.critical", "qtlog.fatal"):
                    if ENV_CLAMP in v and k == "qtlog.warning":
                        env_clamp.append(v)
                    else:
                        problems.append(v)
                continue
            kv[k] = v
        for bad in ("qrc:/qml", "TypeError", "is not a type",
                    "Cannot assign", "Unable to assign"):
            if bad in line:
                problems.append(line.strip())
                break
    kv["_qtProblems"] = " | ".join(problems[:5])
    kv["_envClamp"] = " | ".join(env_clamp[:2])
    return proc.returncode, kv, out, err


# ★第 3 章的取证对象是「控件展厅」，不是业务页面。第 4 章把 main.qml 换成
#   `Route.resolve()` 路由壳后，不带 --page 的截图全部落到「选择服务器」页，
#   V3-5 / V3-18 / V3-20 / V3-21 / V3-22 的 9 张 PNG 证据一律失效。
GALLERY_PAGE = "gallery/StyleGallery.qml"
GALLERY_ROUTE = "StyleGallery"


def shot(bin_dir, path, size=None, delay=None, scale=None, page=GALLERY_PAGE):
    """截一张图并返回 (rc, kv, err)。size 形如 (1920, 1080)。

    ★必须显式传 --page：shot.ok=1 只证明 PNG 生成，不证明页面加载成功。
    每张取证图都要同时校验 shot.ok=1、route.page 与零 QML 告警。
    """
    args = ["--page", page, "--dump-shot", path]
    if size:
        args += ["--shot-size", "%dx%d" % size]
    if delay is not None:
        args += ["--shot-delay", str(delay)]
    env = {"QT_SCALE_FACTOR": str(scale)} if scale else None
    rc, kv, _out, err = run_exe(bin_dir, args, env_extra=env, platform=None, timeout=120)
    return rc, kv, err


def shot_ok(rc, kv, path, route=GALLERY_ROUTE):
    """截图三件套：进程成功 + PNG 有效 + 页面正确 + 零 QML 告警。"""
    return (rc == 0 and kv.get("shot.ok") == "1"
            and kv.get("route.page") == route
            and not kv.get("_qtProblems")
            and os.path.isfile(path) and os.path.getsize(path) > 20000)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=os.path.normpath(DEFAULT_BIN))
    ap.add_argument("--shots",
                    default=os.path.normpath(os.path.join(CLIENT, "..", "build-release", "ch3_shots")),
                    help="截图证据输出目录（默认 build-release/ch3_shots）")
    ap.add_argument("--no-shots", action="store_true", help="跳过截图类检查（无桌面会话时用）")
    args = ap.parse_args()
    bin_dir = os.path.normpath(args.bin)
    shots_dir = os.path.normpath(args.shots)

    print("=" * 72)
    print("第 3 章 L2 运行期验收：资源兜底与主题解析")
    print("=" * 72)
    print("BIN = %s" % bin_dir)

    exe = os.path.join(bin_dir, "sgs_qt.exe")
    if not os.path.isfile(exe):
        print("\n[FATAL] 找不到 %s" % exe)
        print("        先按本文档 0.2 的「阶段五」构建并安装客户端。")
        return 2

    probe_root = tempfile.mkdtemp(prefix="sgs_ch3_probe_")
    try:
        # ============================================================ V3-25 基线解析
        print("\n[V3-25 / V3-9 主题解析（安装目录生效）]")
        rc, kv, out, err = run_exe(bin_dir, ["--dump-theme"])
        r.check("V3-25a/--dump-theme 正常退出且 stdout 零 QML 告警",
                rc == 0 and not kv.get("_qtProblems"),
                "rc=%s qt=%s stderr=%s" % (rc, kv.get("_qtProblems"), err[-160:]))
        _tok_n = sum(1 for k in kv if k.startswith("token."))
        r.check("V3-25b/八段令牌全部可解析（无 <missing>、token 行 ≥20）",
                kv.get("theme.ok") == "1" and "<missing>" not in out
                and _tok_n >= 20,
                "theme.ok=%s tokens=%d" % (kv.get("theme.ok"), _tok_n))
        r.check("V3-25c/安装目录被识别为 share/sanguosha/theme",
                kv.get("theme.installedDir", "").replace("\\", "/").endswith(
                    "share/sanguosha/theme"),
                "installedDir=%s" % kv.get("theme.installedDir"))
        # 出厂基线色值（3.8.1 / default.json）
        r.check("V3-25d/基线色值来自 default.json（bgBase=#241A12 / gold=#B8912F）",
                kv.get("token.color.bg.base", "").upper() == "#241A12"
                and kv.get("token.color.gold", "").upper() == "#B8912F",
                "bg.base=%s gold=%s" % (kv.get("token.color.bg.base"),
                                        kv.get("token.color.gold")))
        r.check("V3-25e/几何与比例令牌来自主题包（cardW=62 / ratio.hero=0.75）",
                kv.get("token.size.cardW") == "62"
                and abs(float(kv.get("token.ratio.hero", "0") or 0) - RATIO_HERO) < 1e-9,
                "cardW=%s ratio.hero=%s" % (kv.get("token.size.cardW"),
                                            kv.get("token.ratio.hero")))

        # ============================================================ V3-19/10 换包 + 回落
        print("\n[V3-19 / V3-10 换主题包即时生效 + 逐令牌回落]")
        theme_dir = os.path.join(bin_dir, "..", "share", "sanguosha", "theme")
        theme_dir = os.path.normpath(theme_dir)
        probe_json = os.path.join(theme_dir, "ch3probe.json")
        created = False
        try:
            if os.path.isdir(theme_dir):
                # 只给 1 个色键：既验"覆盖生效"，又验"其余键回落基线"
                with open(probe_json, "w", encoding="utf-8") as f:
                    f.write('{"name":"ch3probe","version":1,'
                            '"color":{"bg.base":"#123456","gold":"#654321"}}')
                created = True

            if created:
                rc2, kv2, out2, err2 = run_exe(
                    bin_dir, ["--dump-theme", "--theme", "ch3probe"])
                r.check("V3-19a/安装目录新增主题包被枚举",
                        "ch3probe" in kv2.get("theme.available", ""),
                        "available=%s" % kv2.get("theme.available"))
                r.check("V3-19b/切换后 themeName 生效且 revision 递增",
                        kv2.get("theme.name") == "ch3probe"
                        and int(kv2.get("theme.revision", "0") or 0) > 1,
                        "name=%s rev=%s" % (kv2.get("theme.name"),
                                            kv2.get("theme.revision")))
                r.check("V3-10a/包内出现的键被覆盖（bg.base=#123456）",
                        kv2.get("token.color.bg.base", "").upper() == "#123456",
                        "bg.base=%s" % kv2.get("token.color.bg.base"))
                r.check("V3-10b/包内未出现的键回落 default（text.main=#E8D9BC）",
                        kv2.get("token.color.text.main", "").upper() == "#E8D9BC",
                        "text.main=%s" % kv2.get("token.color.text.main"))
                # 基线字号从安装目录的 default.json 现读：3.8.7 允许主题包调字号，
                # 判据不能把某个具体数值写死，否则调字号就假红
                base_body = ""
                try:
                    with open(os.path.join(theme_dir, "default.json"), encoding="utf-8") as bf:
                        base_body = str(json.load(bf).get("font", {}).get("body", ""))
                except Exception as be:  # noqa: BLE001
                    base_body = ""
                r.check("V3-10c/缺字段不整包丢弃（font.body 回落 default 基线）",
                        base_body != "" and kv2.get("token.font.body") == base_body,
                        "font.body=%s 期望=%s" % (kv2.get("token.font.body"), base_body))

                # 删除整个主题包 → 必须回落 default，不崩溃
                os.remove(probe_json)
                created = False
                rc3, kv3, out3, err3 = run_exe(
                    bin_dir, ["--dump-theme", "--theme", "ch3probe"])
                r.check("V3-10d/主题包整个不存在时回落 default 且不崩溃",
                        rc3 == 0 and kv3.get("theme.name") == "default"
                        and kv3.get("theme.ok") == "1",
                        "rc=%s name=%s" % (rc3, kv3.get("theme.name")))
            else:
                r.skip("V3-19/V3-10 换包与回落", "安装目录下没有 share/sanguosha/theme")
        finally:
            if created and os.path.isfile(probe_json):
                os.remove(probe_json)

        # ============================================================ V3-13 缺图兜底
        print("\n[V3-13 图片零资源 → provider 返回全透明占位]")
        rc4, kv4, out4, err4 = run_exe(bin_dir, ["--dump-art", "hero/caocao@standard"])
        r.check("V3-13a/缺图时输出 1x1 全透明占位（placeholder=1）",
                rc4 == 0 and kv4.get("art.placeholder") == "1",
                "rc=%s placeholder=%s" % (rc4, kv4.get("art.placeholder")))
        r.check("V3-13b/缺图不报错（stdout 零 QML 告警 + stderr 零 IO 错误）",
                not kv4.get("_qtProblems")
                and "Cannot open" not in err4 and "Failed to" not in err4,
                "qt=%s err=%s" % (kv4.get("_qtProblems"), err4[-160:]))

        # ============================================================ V3-7 / V3-14 有图 + 归一化
        print("\n[V3-7 / V3-14 外部资源目录 + 裁剪归一化]")
        # 三种源比例：1:1、16:9、9:16，全部应被归一化为 3:4
        hero_cases = [("square", 400, 400), ("wide", 640, 360), ("tall", 360, 640)]
        card_cases = [("square", 400, 400), ("wide", 640, 360), ("tall", 360, 640)]
        hero_hits = 0
        for tag, w, h in hero_cases:
            write_png(os.path.join(probe_root, "images", "heroes", "standard",
                                   "caocao__standard.png"), w, h)
            rc5, kv5, out5, err5 = run_exe(
                bin_dir, ["--dump-art", "hero/caocao@standard", "--w", "120"],
                env_extra={"SGS_ART_DIR": probe_root})
            got = float(kv5.get("art.ratio", "0") or 0)
            r.check("V3-14a/武将图 %s(%dx%d) → 输出比例 3:4" % (tag, w, h),
                    rc5 == 0 and kv5.get("art.placeholder") == "0"
                    and abs(got - RATIO_HERO) <= RATIO_TOL,
                    "ratio=%s size=%s" % (kv5.get("art.ratio"), kv5.get("art.size")))
            if rc5 == 0 and kv5.get("art.placeholder") == "0":
                hero_hits += 1
        r.check("V3-7a/SGS_ART_DIR 有图时三次均命中外部目录（不用循环外泄漏变量）",
                hero_hits == len(hero_cases) and not kv5.get("_qtProblems"),
                "命中 %d/%d qt=%s" % (hero_hits, len(hero_cases), kv5.get("_qtProblems")))

        for tag, w, h in card_cases:
            write_png(os.path.join(probe_root, "images", "cards", "standard",
                                   "sha.png"), w, h)
            rc6, kv6, out6, err6 = run_exe(
                bin_dir, ["--dump-art", "card/sha", "--w", "62"],
                env_extra={"SGS_ART_DIR": probe_root})
            got = float(kv6.get("art.ratio", "0") or 0)
            r.check("V3-14b/卡牌图 %s(%dx%d) → 输出比例 62:87" % (tag, w, h),
                    rc6 == 0 and kv6.get("art.placeholder") == "0"
                    and abs(got - RATIO_CARD) <= RATIO_TOL,
                    "ratio=%s size=%s" % (kv6.get("art.ratio"), kv6.get("art.size")))

        # 空目录回落：SGS_ART_DIR 指向空目录 → 不得崩溃、不得报错，回落占位
        empty_dir = os.path.join(probe_root, "empty")
        os.makedirs(empty_dir, exist_ok=True)
        rc7, kv7, out7, err7 = run_exe(
            bin_dir, ["--dump-art", "hero/caocao@standard"],
            env_extra={"SGS_ART_DIR": empty_dir})
        r.check("V3-7b/SGS_ART_DIR 指向空目录 → 回落兜底且 stdout 零告警",
                rc7 == 0 and kv7.get("art.placeholder") == "1"
                and not kv7.get("_qtProblems"),
                "rc=%s placeholder=%s qt=%s"
                % (rc7, kv7.get("art.placeholder"), kv7.get("_qtProblems")))

        # 换包不错显：jxts 包缺图时不得错显 standard 包
        write_png(os.path.join(probe_root, "images", "heroes", "standard",
                               "guanyu__standard.png"), 400, 400)
        rc8, kv8, out8, err8 = run_exe(
            bin_dir, ["--dump-art", "hero/guanyu@jxts"],
            env_extra={"SGS_ART_DIR": probe_root})
        r.check("V3-7c/界限突破包缺图不得错显标准包（guanyu@jxts → 占位）",
                rc8 == 0 and kv8.get("art.placeholder") == "1",
                "placeholder=%s" % kv8.get("art.placeholder"))

    finally:
        shutil.rmtree(probe_root, ignore_errors=True)

    theme_dir = os.path.normpath(os.path.join(bin_dir, "..", "share", "sanguosha", "theme"))

    # ============================================================ V3-14c 比例来自主题包
    print("\n[V3-14c 比例 / 焦点取自主题包 ratio.*（不是 C++ 硬编码）]")
    ratio_probe = os.path.join(theme_dir, "ratio_probe.json")
    probe_ratio = tempfile.mkdtemp(prefix="sgs_ch3_ratio_")
    try:
        if os.path.isdir(theme_dir):
            with open(ratio_probe, "w", encoding="utf-8") as f:
                f.write('{"name":"ratio_probe","version":1,'
                        '"ratio":{"hero":0.5,"focusHero":0.15,'
                        '"card":0.5,"focusCard":0.5}}')
            write_png(os.path.join(probe_ratio, "images", "heroes", "standard",
                                   "caocao__standard.png"), 400, 400)

            rc9, kv9, _o9, _e9 = run_exe(
                bin_dir, ["--dump-art", "hero/caocao@standard", "--w", "120",
                          "--theme", "ratio_probe"],
                env_extra={"SGS_ART_DIR": probe_ratio})
            got = float(kv9.get("art.ratio", "0") or 0)
            r.check("V3-14c/主题包 ratio.hero=0.5 → provider 输出比例随之变 0.5",
                    rc9 == 0 and kv9.get("art.placeholder") == "0"
                    and abs(got - 0.5) <= RATIO_TOL,
                    "ratio=%s size=%s" % (kv9.get("art.ratio"), kv9.get("art.size")))

            rc10, kv10, _o10, _e10 = run_exe(
                bin_dir, ["--dump-art", "hero/caocao@standard", "--w", "120"],
                env_extra={"SGS_ART_DIR": probe_ratio})
            got2 = float(kv10.get("art.ratio", "0") or 0)
            r.check("V3-14c'/切回 default 后回到 ratio.hero=0.75（读当前主题，非常量）",
                    rc10 == 0 and kv10.get("art.placeholder") == "0"
                    and abs(got2 - RATIO_HERO) <= RATIO_TOL,
                    "ratio=%s" % kv10.get("art.ratio"))
        else:
            r.skip("V3-14c 比例来自主题包", "安装目录下没有 share/sanguosha/theme")
    finally:
        if os.path.isfile(ratio_probe):
            os.remove(ratio_probe)
        shutil.rmtree(probe_ratio, ignore_errors=True)

    # ============================================================ V3-18 / V3-22 截图取证
    if args.no_shots:
        r.skip("V3-18 四档分辨率截图", "--no-shots")
        r.skip("V3-22 四档 DPI 截图", "--no-shots")
        r.skip("V3-5b 零资源界面截图", "--no-shots")
    else:
        os.makedirs(shots_dir, exist_ok=True)

        print("\n[V3-18 四档分辨率（真实窗口截图，几何按逻辑像素重排）]")
        for w, h in ((1024, 640), (1280, 800), (1600, 900), (1920, 1080)):
            p = os.path.join(shots_dir, "res_%dx%d.png" % (w, h))
            rc, kv, err = shot(bin_dir, p, size=(w, h), delay=900)
            ok = shot_ok(rc, kv, p)
            r.check("V3-18/%dx%d 展厅渲染成功、页面正确、零 QML 告警" % (w, h), ok,
                    "rc=%s ok=%s route=%s qt=%s size=%s"
                    % (rc, kv.get("shot.ok"), kv.get("route.page"),
                       kv.get("_qtProblems"), kv.get("shot.size")))
            lo = kv.get("shot.logical", "0x0").split("x")
            # 桌面工作区可能装不下 1920x1080（标题栏 + 任务栏），留 48px 容差
            r.check("V3-18/%dx%d 请求尺寸被采纳（未被钳制成更小窗口）" % (w, h),
                    int(lo[1] or 0) >= h - 48,
                    "logical=%s" % kv.get("shot.logical"))
            # ★环境钳位登记：只有宿主工作区装不下时才允许出现 setGeometry 平台告警，
            #   且必须同时看到逻辑尺寸被真的减小（证明是钳位而非渲染失败）。
            if kv.get("_envClamp"):
                r.check("V3-18/%dx%d 平台钳位属环境限制（逻辑尺寸确实变小）" % (w, h),
                        int(lo[1] or 0) < h,
                        "logical=%s clamp=%s"
                        % (kv.get("shot.logical"), kv.get("_envClamp")[:60]))

        print("\n[V3-22 四档 DPI（QT_SCALE_FACTOR 模拟 100/125/150/200%）]")
        for scale in (1.0, 1.25, 1.5, 2.0):
            tag = int(round(scale * 100))
            p = os.path.join(shots_dir, "dpi_%03d.png" % tag)
            rc, kv, err = shot(bin_dir, p, size=(1100, 700), delay=900, scale=scale)
            ph = kv.get("shot.size", "0x0").split("x")
            lo = kv.get("shot.logical", "0x0").split("x")
            dpr = float(kv.get("shot.dpr", "0") or 0)
            px = (int(ph[0]) / int(lo[0])) if int(lo[0] or 0) else 0.0
            r.check("V3-22/%d%% 展厅 dpr=%.2f 且页面正确、零 QML 告警" % (tag, scale),
                    shot_ok(rc, kv, p) and abs(dpr - scale) < 0.02
                    and abs(px - scale) < 0.04,
                    "dpr=%s route=%s qt=%s 物理=%s 逻辑=%s"
                    % (dpr, kv.get("route.page"), kv.get("_qtProblems"),
                       kv.get("shot.size"), kv.get("shot.logical")))
            # 最小窗口约束（main.qml minimumWidth/minimumHeight = 1024x640）在任何缩放下都成立
            r.check("V3-22/%d%% 逻辑尺寸遵守最小窗口约束（≥1024×640）" % tag,
                    int(lo[0] or 0) >= 1024 and int(lo[1] or 0) >= 640,
                    "logical=%s" % kv.get("shot.logical"))

        # ★反向证据：证明 --page 真的把 Loader.source 钉住了。第 4 章起
        #   main.qml 是路由壳，不带 --page 时 9 张图会全部落到「选择服务器」页；
        #   旧 L2 正是这样把 V3-5/18/20/21/22 的截图证据全部取错的。
        p_def = os.path.join(shots_dir, "probe_default_route.png")
        rc_d, kv_d, _e_d = shot(bin_dir, p_def, size=(1280, 800), delay=700,
                                page="pages/ServerSelectPage.qml")
        p_gal = os.path.join(shots_dir, "res_1280x800.png")

        def _png(p):
            with open(p, "rb") as f:
                return f.read() if os.path.isfile(p) else b""

        r.check("V3-18e/--page 生效对照（展厅图 ≠ 服务器选择页图，且 route.page 各异）",
                shot_ok(rc_d, kv_d, p_def, "ServerSelectPage")
                and os.path.isfile(p_gal) and _png(p_def) != _png(p_gal),
                "route=%s qt=%s" % (kv_d.get("route.page"), kv_d.get("_qtProblems")))

    # ============================================================ V3-5 / V3-13 零用户资源
    print("\n[V3-5 / V3-13 零用户资源：清空 images/audio/theme 后仍可跑]")
    share = os.path.normpath(os.path.join(bin_dir, "..", "share", "sanguosha"))
    moved = []
    try:
        for d in ("images", "audio", "theme"):
            p = os.path.join(share, d)
            if not os.path.isdir(p):
                continue
            bak = p + ".bak_ch3rt"
            if os.path.isdir(bak):
                shutil.rmtree(bak, ignore_errors=True)
            os.rename(p, bak)
            os.makedirs(p)
            moved.append((p, bak))

        if len(moved) != 3:
            r.skip("V3-5 / V3-13 零用户资源", "安装目录缺少 images/audio/theme 之一")
        else:
            rc11, kv11, _o11, _e11 = run_exe(bin_dir, ["--dump-theme"])
            r.check("V3-5a/主题目录清空后回落内嵌 default.json（theme.ok=1、name=default）",
                    rc11 == 0 and kv11.get("theme.ok") == "1"
                    and kv11.get("theme.name") == "default"
                    and not kv11.get("_qtProblems"),
                    "name=%s ok=%s" % (kv11.get("theme.name"), kv11.get("theme.ok")))
            rc12, kv12, _o12, e12 = run_exe(bin_dir, ["--dump-art", "hero/caocao@standard"])
            r.check("V3-13a/图片目录清空 → 全透明占位且 stdout/stderr 零报错",
                    rc12 == 0 and kv12.get("art.placeholder") == "1"
                    and not kv12.get("_qtProblems") and "Failed" not in e12,
                    "placeholder=%s qt=%s err=%s"
                    % (kv12.get("art.placeholder"), kv12.get("_qtProblems"), e12[-120:]))
            if not args.no_shots:
                p = os.path.join(shots_dir, "zero_res.png")
                rc13, kv13, err13 = shot(bin_dir, p, size=(1280, 800), delay=1200)
                r.check("V3-5b/零用户资源下展厅完整渲染（页面正确、零 QML 告警）",
                        shot_ok(rc13, kv13, p),
                        "rc=%s ok=%s route=%s qt=%s"
                        % (rc13, kv13.get("shot.ok"), kv13.get("route.page"),
                           kv13.get("_qtProblems")))
    finally:
        for p, bak in moved:
            if os.path.isdir(bak):
                shutil.rmtree(p, ignore_errors=True)
                os.rename(bak, p)

    print("\n" + "=" * 72)
    print("第 3 章 L2 运行期验收：%d 通过 / %d 失败 / %d 跳过"
          % (r.passed, r.failed, r.skipped))
    print("TOTAL passed=%d failed=%d skipped=%d" % (r.passed, r.failed, r.skipped))
    if r.skipped:
        print("★跳过 ≠ 通过：跳过项必须人工补跑并登记（见文档 3.x）。")
    print("=" * 72)
    # ★SKIP ≠ 通过：无桌面会话 / 安装根缺资源时不得静默全绿
    return 0 if (r.failed == 0 and r.skipped == 0) else 1


if __name__ == "__main__":
    sys.exit(main())
