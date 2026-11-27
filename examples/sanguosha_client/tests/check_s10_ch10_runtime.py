# -*- coding: utf-8 -*-
"""S10 第 10 章 L2 运行期验收：事件表现层 / 战报 / 音频（F-41…F-43）。

用法：
    python tests/check_s10_ch10_runtime.py
    python tests/check_s10_ch10_runtime.py --bin ../install-mock/sanguosha_client/bin

★为什么默认用 install-mock：逐码取证依赖 Mock 侧三个诊断开关
  （`SGS_MOCK_EVENT_MS` / `SGS_MOCK_EVT` / `SGS_MOCK_SOFTWARN`，见
  modules/game/src/mock_game_client.cpp::createPveSession）。真实客户端没有它们，
  也不该有 —— 它们只写私有成员、不发协议、不改公共 API（V2-17a / V4-4d）。

★判据口径（不冒充已验）：本脚本证明
  ① 21 个事件码**都真的进过映射表分派**（`fx.play evt=N ok=1`，N=1…21）；
  ② 未登记码（99）**被忽略且零报错**，画面照出；
  ③ 全程零 QML 警告 / 零 audio 错误 / 零战报生成错误；
  ④ 每个码都能出一张可核对的画面（`shot.ok=1` + 文件非空）；
  ⑤ 软告警只落日志、不阻断（仍能出画面）。
  它**不**证明：动效好不好看、600ms 节奏对不对、声音是否真的好听 —— 那些是
  §4 的手动项（M10-x）。
"""
import argparse
import hashlib
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
DEFAULT_BIN = os.path.normpath(os.path.join(CLIENT, "..", "install-mock",
                                            "sanguosha_client", "bin"))
DEFAULT_SHOTS = os.path.normpath(os.path.join(CLIENT, "..", "build-mock", "ch10_shots"))

# 10.1 表：21 类事件码
EVT_CODES = list(range(1, 22))
# 与第 2…11 章同口径：这些是环境噪声，不算缺陷。
# ★后四条来自 11.4「渲染后端自动降级」的启动探测：本机无 EGL/opengl32sw，
#   QOpenGLContext 探测失败是**预期路径**（main.cpp 已注释说明），随后自动回退
#   `shot.api=software`。它们既不是 QML 警告也不是本章缺陷，故与第 11 章同白名单。
BENIGN_WARNINGS = ("QStandardPaths:", "setGeometry: Unable to set geometry",
                   "This plugin does not support", "libpng warning",
                   "Failed to load libEGL", "Failed to load and resolve libEGL",
                   "Failed to load opengl32sw", "Failed to load and resolve WGL/OpenGL")
BAD_RE = re.compile(r"(TypeError|ReferenceError|Cannot assign|is not defined|"
                    r"Unable to assign|is not a function)")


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


r = Checker()


def qt_warnings(out):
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


def js_errors(out):
    return [l.strip() for l in out.splitlines() if BAD_RE.search(l)]


def run_shot(bin_dir, shot, delay=2800, evt=None, ms="3000", size="1280x800",
             timeout=120, extra_env=None, hold=True, debug=True):
    """跑一次 `--dump-shot`。evt=None 时不钉事件码（走 1..21 轮转）。"""
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    env.pop("QT_QPA_PLATFORM", None)          # 截图必须是真窗口，不能用 offscreen
    env.setdefault("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    env["SGS_MOCK_DEMO"] = "1"
    env["SGS_MOCK_EVENT_MS"] = str(ms)
    if evt is None:
        env.pop("SGS_MOCK_EVT", None)
    else:
        env["SGS_MOCK_EVT"] = str(evt)
    if debug:
        env["SGS_DEBUG"] = "1"                # 逐事件打点 fx.play evt=..（只读自检）
    else:
        env.pop("SGS_DEBUG", None)
    if extra_env:
        env.update(extra_env)
    args = [exe, "--page", "pages/GamePage.qml", "--mock-pve", "8",
            "--dump-shot", shot, "--shot-delay", str(delay)]
    if size:
        args += ["--shot-size", size]
    if hold:
        args += ["--shot-hold-fx"]            # 600ms 特效驻留，否则采样几乎必错过
    p = subprocess.run(args, cwd=bin_dir, env=env, timeout=timeout,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode("utf-8", "replace")


def digest(path):
    if not os.path.isfile(path):
        return ""
    with open(path, "rb") as f:
        return hashlib.md5(f.read()).hexdigest()


def played_codes(out):
    """从 `fx.play evt=N seq=.. ok=1` 取已分派且命中的事件码。"""
    return set(int(m.group(1)) for m in re.finditer(r"fx\.play evt=(\d+) seq=\S+ ok=1", out))


def ignored_codes(out):
    return set(int(m.group(1)) for m in re.finditer(r"fx\.play evt=(\d+) seq=\S+ ok=0", out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=DEFAULT_BIN)
    ap.add_argument("--shots", default=DEFAULT_SHOTS)
    ap.add_argument("--no-shots", action="store_true")
    args = ap.parse_args()
    bin_dir = os.path.normpath(os.path.abspath(args.bin))
    shots = os.path.normpath(args.shots)
    if not os.path.isdir(shots):
        os.makedirs(shots, exist_ok=True)

    print("=" * 72)
    print("S10 第 10 章 L2 运行期验收：事件表现层 / 战报 / 音频")
    print("bin = %s" % bin_dir)
    print("=" * 72)

    exe = os.path.join(bin_dir, "sgs_qt.exe")
    if not os.path.isfile(exe):
        print("  [FAIL] 找不到 sgs_qt.exe：%s" % bin_dir)
        print("TOTAL passed=0 failed=1")
        return 1

    # ---------------------------------------------------------------- 21 码全跑
    # 事件节拍压到 200ms：一屏内跑完 1..21（10.1 表全覆盖）；截图延时给足
    print("\n[C10-R1 21 个事件码全部进过分派（SGS_MOCK_EVENT_MS=300，轮转 1..21）]")
    shot_all = os.path.join(shots, "roll_21.png")
    # ★这里**不能**开 `--shot-hold-fx`：慢放会把逐事件节拍（anim.fxStep）也放成 8 倍，
    #   一屏只播得完 3 条（实测）；跑全 21 码要用真实节拍。
    # ★时刻算术（避免"看天吃饭"）：Mock 侧 seq=k 的码 = 1+((k)%21)，即码 1 在第 21 条；
    #   客户端逐事件节拍 fxStep=400ms ⇒ 第 21 条在 ≈8.4s 播完。生产端 300ms/条
    #   慢于消费端，队列不积压（队列要到 ≈38s 才会溢出 32）⇒ 采样取 14s 有 ≥5s 余量。
    #   ★仍保留一次「加长重跑」兜底：慢机器上 QML 首帧可能把节拍整体推迟，
    #     漏码就再等 6s 重跑一轮并取并集 —— 不做单次运气判定。
    rc, out = run_shot(bin_dir, shot_all, delay=14000, evt=None, ms="300", hold=False)
    if rc != 0:
        rc, out = run_shot(bin_dir, shot_all, delay=14000, evt=None, ms="300", hold=False)
    codes = played_codes(out)
    if len(codes) < 21:
        rc2, out2 = run_shot(bin_dir, shot_all, delay=20000, evt=None, ms="300", hold=False)
        codes = codes | played_codes(out2)
        out = out + out2
    missing = [c for c in EVT_CODES if c not in codes]
    r.check("C10-R1a/21 个事件码都在运行期被分派（ok=1）",
            not missing, "未观察到: %s" % missing)
    r.check("C10-R1b/运行期登记的码数 = 21（fx.registry.count）",
            "fx.registry.count=21" in out,
            [l for l in out.splitlines() if "fx.registry" in l][:1])
    r.check("C10-R1c/本轮零 QML 警告", not qt_warnings(out), qt_warnings(out)[:3])
    r.check("C10-R1d/本轮零 JS 异常（TypeError / ReferenceError / is not defined 等）",
            not js_errors(out), js_errors(out)[:3])
    r.check("C10-R1e/画面出图正常（shot.ok=1 + shot.api 已报告 + 文件非空）",
            rc == 0 and "shot.ok=1" in out and "shot.api=" in out
            and os.path.getsize(shot_all) > 20000,
            "rc=%d size=%d api=%s" % (rc, os.path.getsize(shot_all)
                                      if os.path.isfile(shot_all) else 0,
                                      ([l for l in out.splitlines()
                                        if l.startswith("qtlog.debug=shot.api=")
                                        or l.startswith("shot.api=")][:1] or ["?"])[0]))

    # ---------------------------------------------------------------- 战报
    print("\n[C10-R2 战报（10.2 方案 B）：本地生成的每一行都来自 i18n.battleLine]")
    logs = [l[len("qtlog.debug=fx.battleLog="):] for l in out.splitlines()
            if l.startswith("qtlog.debug=fx.battleLog=")]
    r.check("C10-R2a/一轮 21 码里确实生成了战报行（不是空列表）",
            len(logs) > 0, "条数=%d" % len(logs))
    r.check("C10-R2b/战报文本是中文可读句（含中文汉字，非英文/非占位）",
            any(re.search(r"[\u4e00-\u9fff]", s) for s in logs),
            logs[:2])
    r.check("C10-R2c/未出现战报生成错误（fx.battleLog.error）",
            "fx.battleLog.error" not in out,
            [l for l in out.splitlines() if "battleLog.error" in l][:2])

    # ---------------------------------------------------------------- 音频
    print("\n[C10-R3 音频（10.5）：映射失败只记日志，不吞事件]")
    r.check("C10-R3a/未出现音频调用错误（fx.audio.error）",
            "fx.audio.error" not in out,
            [l for l in out.splitlines() if "audio.error" in l][:2])

    # ---------------------------------------------------------------- 未知码
    print("\n[C10-R4 未登记事件码：忽略且不报错、不崩溃（10.3.2 第 2 条）]")
    shot_unk = os.path.join(shots, "evt_99.png")
    rc9, out9 = run_shot(bin_dir, shot_unk, delay=2800, evt=99, ms="3000")
    r.check("C10-R4a/evt=99 被分派到注册表且判定为未登记（ok=0）",
            99 in ignored_codes(out9), "ignored=%s" % sorted(ignored_codes(out9)))
    r.check("C10-R4b/evt=99 零 QML 警告 + 零 JS 异常（不报错）",
            not qt_warnings(out9) and not js_errors(out9),
            (qt_warnings(out9) + js_errors(out9))[:3])
    r.check("C10-R4c/evt=99 画面照常出图（不崩、不黑屏）",
            rc9 == 0 and "shot.ok=1" in out9
            and os.path.isfile(shot_unk) and os.path.getsize(shot_unk) > 20000,
            "rc=%d" % rc9)

    # ---------------------------------------------------------------- 逐码截图
    print("\n[C10-R5 逐码画面（SGS_MOCK_EVT=<N> + --shot-hold-fx）]")
    hashes = {}
    bad_codes = []
    if args.no_shots:
        print("  [SKIP] C10-R5 已用 --no-shots 跳过（不得据本行判整章过关）")
        r.skipped += 1
    else:
        for c in EVT_CODES:
            shot = os.path.join(shots, "evt_%02d.png" % c)
            # ★采样时刻：`--shot-size` 会固定多等 400ms（另有窗口显示开销），故截图落在
            #   事件之后约 1–2s —— 配合 `--shot-hold-fx`（动效 ×8 慢放）正好在动画中段。
            #   本组判据只断言「出图 + 零告警 + 真的进了分派」，**不**断言画面里一定
            #   看得见某个字（那要逐效核对，见 §4 手动项 M10-5）。
            rc_i, out_i = run_shot(bin_dir, shot, delay=4100, evt=c, ms="3000")
            ok = (rc_i == 0 and "shot.ok=1" in out_i and not qt_warnings(out_i)
                  and not js_errors(out_i) and os.path.isfile(shot)
                  and os.path.getsize(shot) > 20000
                  and c in played_codes(out_i))
            if not ok:
                bad_codes.append({"evt": c, "rc": rc_i,
                                  "warn": (qt_warnings(out_i) + js_errors(out_i))[:2]})
            hashes[c] = digest(shot)
        r.check("C10-R5a/21 个码逐码出图、零告警、且都进了分派",
                not bad_codes, bad_codes[:4])
        uniq = len(set(hashes.values()))
        r.check("C10-R5b/逐码画面不是同一张兜底图（不同码至少 12 种画面）",
                uniq >= 12, "仅 %d 种画面" % uniq)

    # ---------------------------------------------------------------- 软告警
    print("\n[C10-R6 软告警（10.4 / F-43）：只落日志、给调试提示、不阻断对局]")
    shot_sw = os.path.join(shots, "softwarn.png")
    rcw, outw = run_shot(bin_dir, shot_sw, delay=2600, evt=5, ms="3000",
                         extra_env={"SGS_MOCK_SOFTWARN": "1"})
    r.check("C10-R6a/两条软告警都被记录（softwarn.ask / softwarn.fp）",
            "softwarn.ask" in outw and "softwarn.fp" in outw,
            [l for l in outw.splitlines() if "softwarn" in l][:3])
    r.check("C10-R6b/软告警不阻断：画面照常出图、无模态弹窗遮挡",
            rcw == 0 and "shot.ok=1" in outw
            and os.path.isfile(shot_sw) and os.path.getsize(shot_sw) > 20000,
            "rc=%d" % rcw)
    r.check("C10-R6c/软告警期间零 QML 警告 / 零 JS 异常",
            not qt_warnings(outw) and not js_errors(outw),
            (qt_warnings(outw) + js_errors(outw))[:3])

    # ---------------------------------------------------------------- 五态牌位
    print("\n[C10-R7 中央处理区牌位（10.3.5）：EVT_CARD_USE 入区不崩、可截图核对]")
    shot_stage = os.path.join(shots, "stage_use.png")
    rcs, outs = run_shot(bin_dir, shot_stage, delay=2700, evt=4, ms="3000")
    r.check("C10-R7a/evt=4 入区事件已分派且画面正常",
            rcs == 0 and "shot.ok=1" in outs and 4 in played_codes(outs),
            "rc=%d" % rcs)
    r.check("C10-R7b/入区期间零 QML 警告 / 零 JS 异常",
            not qt_warnings(outs) and not js_errors(outs),
            (qt_warnings(outs) + js_errors(outs))[:3])

    print("\n" + "=" * 72)
    print("第 10 章 L2 运行期验收：%d 通过 / %d 失败 / %d 跳过"
          % (r.passed, r.failed, r.skipped))
    print("TOTAL passed=%d failed=%d skipped=%d" % (r.passed, r.failed, r.skipped))
    print("=" * 72)
    return 1 if (r.failed or r.skipped) else 0


if __name__ == "__main__":
    sys.exit(main())
