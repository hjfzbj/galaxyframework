# -*- coding: utf-8 -*-
# tests/check_s10_ch8_runtime.py —— S10 第 8 章「运行期黑盒」L2 验收
#
# 与 check_s10_ch8.py（L1 纯静态）互补：本脚本**真的启动 sgs_qt.exe**，只用只读诊断开关：
#
#   V8-R1  --dump-seat-layout 3…8 人：ok / 座位数 = N-1 / 无重叠 / 无越界 / 不与 stage 相交
#   V8-R2  3…8 人座位矩形逐项对齐 8.1.4 基准表（±1dp）
#   V8-R3  分区形态：3 人顶 2；4 人顶 1+左右各 1；6 人顶 3+左右各 1；7/8 人顶 2-3+左右各 2
#   V8-R4  3–8 人 seatW 恒等（官方牌尺寸不随人数变，V8-32）
#   V8-R5  四档视口加载 GamePage 零 QML 告警
#   V8-R6  四区几何齐备且 stage 落在中央区之内
#   V8-R7  实测座位卡与 stage 禁入矩形不相交（V8-23 / 27）
#   V8-R8  SeatTurnStrip 实测紧挨：文字底边 == 计时条顶边（±0.5dp），breathGap ∈ [3,6]（V8-43）
#   V8-R11 信息条 / 计时条与座位卡零交叠（D8-17 顶部条横向让位）
#
# 用法：
#   python examples/sanguosha_client/tests/check_s10_ch8_runtime.py [--bin <dir>]
# 退出码 0 = 全绿；1 = 有 FAIL；2 = 环境不满足。
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_BIN = os.path.normpath(os.path.join(CLIENT, "..", "install-release",
                                            "sanguosha_client", "bin"))

# 8.1.4 基准（centerW=1024 / centerH=516 / r_h=0.75 / padX=16 / padY=12 / gap=12）
BASE_W, BASE_H = 1024, 516
SEAT_W, SEAT_H = 127, 169
STAGE = (327.5, 206.3, 369.0, 124.0)
# N -> [(k, x1, y1), ...]（x2 = x1 + 127，y2 = y1 + 169）
TABLE = {
    3: [("k1", 548, 25), ("k2", 349, 25)],
    4: [("k1", 865, 173), ("k2", 448, 25), ("k3", 32, 173)],
    5: [("k1", 865, 173), ("k2", 548, 25), ("k3", 349, 25), ("k4", 32, 173)],
    6: [("k1", 865, 173), ("k2", 647, 25), ("k3", 448, 25), ("k4", 250, 25),
        ("k5", 32, 173)],
    7: [("k1", 865, 286), ("k2", 865, 61), ("k3", 548, 25), ("k4", 349, 25),
        ("k5", 32, 61), ("k6", 32, 286)],
    8: [("k1", 865, 286), ("k2", 865, 61), ("k3", 647, 25), ("k4", 448, 25),
        ("k5", 250, 25), ("k6", 32, 61), ("k7", 32, 286)],
}
PART = {3: (2, 0), 4: (1, 1), 5: (2, 1), 6: (3, 1), 7: (2, 2), 8: (3, 2)}
SIZES = [(1024, 640), (1280, 800), (1600, 900), (1920, 1080)]
TOL = 1.0
BENIGN_WARNINGS = ("QStandardPaths:", "setGeometry: Unable to set geometry")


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
        # ★2026-11-15 复审：SKIP 必须计入退出码，否则 `--no-live` 在无桌面环境下
        #   只跑 27 项就回 rc=0，会被当成「整章全绿」——与第 3 章同款假绿。
        self.skipped += 1
        print("  [SKIP] %s  %s" % (name, why))


r = Checker()


def run(bin_dir, args, timeout=120):
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["QT_QPA_FONTDIR"] = r"C:\Windows\Fonts"
    try:
        p = subprocess.run([exe] + args, cwd=bin_dir, env=env, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        out = p.stdout.decode("utf-8", "replace") + p.stderr.decode("utf-8", "replace")
        return p.returncode, out
    except subprocess.TimeoutExpired:
        return -1, ""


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


def kv(out, prefix):
    d = {}
    for line in out.splitlines():
        if not line.startswith(prefix):
            continue
        body = line[len(prefix):]
        if "=" in body:
            k, v = body.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def slots(out):
    """取 seatlayout.slot.<N>.<i>=x,y,w,h → {N: [(x,y,w,h), ...]}"""
    res = {}
    for line in out.splitlines():
        m = re.match(r"seatlayout\.slot\.(\d+)\.(\d+)=([\d.\-]+),([\d.\-]+),"
                     r"([\d.\-]+),([\d.\-]+)", line)
        if not m:
            continue
        n = int(m.group(1))
        res.setdefault(n, []).append((float(m.group(3)), float(m.group(4)),
                                      float(m.group(5)), float(m.group(6))))
    return res


def overlaps(a, b):
    return (a[0] < b[0] + b[2] and b[0] < a[0] + a[2]
            and a[1] < b[1] + b[3] and b[1] < a[1] + a[3])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=DEFAULT_BIN)
    ap.add_argument("--no-live", action="store_true", help="只跑座位求解，不启动窗口")
    args = ap.parse_args()
    bin_dir = os.path.abspath(args.bin)
    if not os.path.isfile(os.path.join(bin_dir, "sgs_qt.exe")):
        print("sgs_qt.exe 不在 %s" % bin_dir)
        return 2

    print("\n[V8-R1/R2/R3/R4 3…8 人座位求解（--dump-seat-layout %dx%d）]"
          % (BASE_W, BASE_H))
    by_n = {}
    for n in range(3, 9):
        rc, out = run(bin_dir, ["--dump-seat-layout",
                                "--seat-size", "%dx%d" % (BASE_W, BASE_H),
                                "--seat-count", str(n)])
        sl = kv(out, "seatlayout.")
        by_n[n] = (rc, out, sl)
        # `seatlayout.n` 是**总人数**；槽位数 = N-1（本人坐在用户区，不在座位环里）
        ok = (rc == 0 and sl.get("ok") == "1" and int(sl.get("n", "-1")) == n
              and len(slots(out).get(n, [])) == n - 1)
        r.check("V8-R1.%d/%d 人：求解成功，槽位数 = %d" % (n, n, n - 1),
                ok, "rc=%s ok=%s n=%s slots=%d"
                % (rc, sl.get("ok"), sl.get("n"), len(slots(out).get(n, []))))

    print("\n[V8-R2 座位矩形对齐 8.1.4 基准表（±%.1fdp）]" % TOL)
    for n in range(3, 9):
        _rc, out, _sl = by_n[n]
        got = slots(out).get(n, [])
        exp = TABLE[n]
        if len(got) != len(exp):
            r.check("V8-R2.%d/%d 人槽位数 = %d" % (n, n, len(exp)), False,
                    "实测 %d" % len(got))
            continue
        bad = []
        for i, (_k, x1, y1) in enumerate(exp):
            gx, gy, gw, gh = got[i]
            if (abs(gx - x1) > TOL or abs(gy - y1) > TOL
                    or abs(gw - SEAT_W) > TOL or abs(gh - SEAT_H) > TOL):
                bad.append("%s 期望(%d,%d,%d,%d) 实测(%.1f,%.1f,%.1f,%.1f)"
                           % (_k, x1, y1, SEAT_W, SEAT_H, gx, gy, gw, gh))
        r.check("V8-R2.%d/%d 人 k1…k%d 全部对齐基准表" % (n, n, n - 1),
                not bad, "; ".join(bad[:3]))

    print("\n[V8-R3/R4 分区形态与 seatW 一致性]")
    for n in range(3, 9):
        _rc, _out, sl = by_n[n]
        ntop, nside = PART[n]
        r.check("V8-R3.%d/%d 人分区 = 顶 %d + 左右各 %d" % (n, n, ntop, nside),
                int(sl.get("nTop", "-1")) == ntop and int(sl.get("nSide", "-1")) == nside,
                "实测 nTop=%s nSide=%s" % (sl.get("nTop"), sl.get("nSide")))
    widths = sorted({round(float(by_n[n][2].get("seatW", 0)), 1) for n in range(3, 9)})
    r.check("V8-R4/3–8 人 seatW 恒等（官方牌尺寸不随人数变）",
            len(widths) == 1 and abs(widths[0] - SEAT_W) <= TOL, "实测 %s" % widths)

    print("\n[V8-R1b 无重叠 / 无越界 / 不与 stage 相交]")
    for n in range(3, 9):
        _rc, out, _sl = by_n[n]
        rects = slots(out).get(n, [])
        bad = []
        for i in range(len(rects)):
            a = rects[i]
            if a[0] < -TOL or a[1] < -TOL or \
                    a[0] + a[2] > BASE_W + TOL or a[1] + a[3] > BASE_H + TOL:
                bad.append("k%d 越界 %s" % (i + 1, a))
            if overlaps(a, STAGE):
                bad.append("k%d 压 stage" % (i + 1))
            for j in range(i + 1, len(rects)):
                if overlaps(a, rects[j]):
                    bad.append("k%d×k%d 重叠" % (i + 1, j + 1))
        r.check("V8-R1b.%d/%d 人：无重叠、无越界、零压 stage" % (n, n),
                not bad, "; ".join(bad[:4]))

    # ★V8-1 判据同时要求「1v1（2 人）」预演正确：8.1.4 基准表只覆盖 3–8 人，
    #   2 人局按 8.1.2 退化为「顶排 1 + 左右各 0」，故单列一组判据，不参与基准表比对。
    print("\n[V8-R9 1v1（2 人）预演：单槽居中、不压 stage、不越界]")
    rc2, out2 = run(bin_dir, ["--dump-seat-layout",
                              "--seat-size", "%dx%d" % (BASE_W, BASE_H),
                              "--seat-count", "2"])
    sl2 = kv(out2, "seatlayout.")
    rects2 = slots(out2).get(2, [])
    bad2 = []
    if rc2 != 0 or sl2.get("ok") != "1":
        bad2.append("rc=%s ok=%s" % (rc2, sl2.get("ok")))
    if len(rects2) != 1:
        bad2.append("槽位数=%d（期望 1）" % len(rects2))
    if sl2.get("nTop") != "1" or sl2.get("nSide") != "0":
        bad2.append("分区 nTop=%s nSide=%s（期望 1/0）"
                    % (sl2.get("nTop"), sl2.get("nSide")))
    for a in rects2:
        if overlaps(a, STAGE):
            bad2.append("k1 压 stage")
        if (a[0] < -TOL or a[1] < -TOL
                or a[0] + a[2] > BASE_W + TOL or a[1] + a[3] > BASE_H + TOL):
            bad2.append("k1 越界 %s" % (a,))
        if abs(a[2] - SEAT_W) > TOL or abs(a[3] - SEAT_H) > TOL:
            bad2.append("k1 尺寸 %.1fx%.1f（期望 %dx%d）"
                        % (a[2], a[3], SEAT_W, SEAT_H))
    r.check("V8-R9/1v1（2 人）单槽居中、不压 stage、不越界、尺寸同基准",
            not bad2, "; ".join(bad2[:4]))

    # ★V8-29 / 8.2.3 比例常量是唯一来源：改 r_h 后 unitH 必须自动跟随（unitH = seatW/r_h），
    #   而 stage（由视口派生的禁入矩形）**不得**跟随——否则等于把比例写死到别处。
    print("\n[V8-R10 改 r_h 后派生尺寸跟随、stage 不跟随（8.2.3 比例唯一来源）]")
    ratios = [0.80, 0.65]
    bad3 = []
    base_stage = None
    got_r = {}
    for rt in ratios:
        rcr, outr = run(bin_dir, ["--dump-seat-layout",
                                  "--seat-size", "%dx%d" % (BASE_W, BASE_H),
                                  "--seat-count", "8", "--ratio-hero", "%.2f" % rt])
        slr = kv(outr, "seatlayout.")
        got_r[rt] = slr
        if rcr != 0 or slr.get("ok") != "1":
            bad3.append("r_h=%.2f rc=%s" % (rt, rcr))
            continue
        sw = float(slr.get("seatW", 0))
        sh = float(slr.get("unitH", 0))
        if sw <= 0 or abs(sw - SEAT_W) <= TOL:
            bad3.append("r_h=%.2f seatW=%.1f 未随之变化" % (rt, sw))
        if abs(sh - sw / rt) > 0.6:
            bad3.append("r_h=%.2f unitH=%.2f ≠ seatW/r_h=%.2f" % (rt, sh, sw / rt))
        if base_stage is None:
            base_stage = slr.get("stage")
        elif slr.get("stage") != base_stage:
            bad3.append("r_h=%.2f stage 变了（%s ≠ %s）"
                        % (rt, slr.get("stage"), base_stage))
    r.check("V8-R10/r_h 变更后 unitH=seatW/r_h 自动跟随，stage 保持不变",
            not bad3, "; ".join(bad3[:4]))

    if args.no_live:
        print("\n[SKIP] --no-live：跳过视口加载与紧挨量测")
        # ★逐项登记（不能只打一行说明）：SKIP 计入退出码，见 Checker.skip()
        for _nm in (["V8-R5.%dx%d" % s for s in SIZES]
                    + ["V8-R6a.%dx%d" % s for s in SIZES]
                    + ["V8-R6b.%dx%d" % s for s in SIZES]
                    + ["V8-R7a", "V8-R7b", "V8-R8a", "V8-R8b", "V8-R8c", "V8-R8d"]
                    + ["V8-R11.3", "V8-R11.4", "V8-R11.8"]):
            r.skip(_nm, "无桌面会话（--no-live）")
    else:
        print("\n[V8-R5/R6 四档视口加载 GamePage（零 QML 告警 + 四区齐备）]")
        live = {}
        # ★2026-11-15 复审：R7 / R8 原先只在 1280×800 一档跑，等于「四档视口」的红线
        #   只验了 1/4。改为四档都量、按档累积失败，判据条目数不变（仍是 6 条），
        #   但覆盖面从 1 档扩到 4 档。
        acc_r7a, acc_r7b, acc_r8a = [], [], []
        acc_r8b, acc_r8c, acc_r8d = [], [], []
        for (w, h) in SIZES:
            rc, out = run(bin_dir, ["--page", "pages/GamePage.qml", "--dump-geometry",
                                    "--shot-size", "%dx%d" % (w, h),
                                    "--seat-count", "8"], timeout=180)
            live[(w, h)] = out
            probs = qt_problems(out)
            r.check("V8-R5.%dx%d/零 QML 告警" % (w, h),
                    rc == 0 and not probs, "rc=%s %s" % (rc, probs[:2]))
            geo = kv(out, "geometry.")
            need = ["sgs.menuBar", "sgs.centerArea", "sgs.chatArea",
                    "sgs.userArea", "sgs.stage"]
            miss = [k for k in need if k not in geo]
            r.check("V8-R6a.%dx%d/四区 + stage 几何齐备" % (w, h), not miss,
                    "缺 %s" % miss)

            def rect(name):
                v = [float(x) for x in geo[name].split(",")]
                return (v[0], v[1], v[2], v[3])

            ca, st = rect("sgs.centerArea"), rect("sgs.stage")
            inside = (st[0] >= ca[0] - TOL and st[1] >= ca[1] - TOL
                      and st[0] + st[2] <= ca[0] + ca[2] + TOL
                      and st[1] + st[3] <= ca[1] + ca[3] + TOL)
            r.check("V8-R6b.%dx%d/stage 完整落在中央区内" % (w, h), inside,
                    "center=%s stage=%s" % (ca, st))

            seats = []
            i = 0
            while "seat.%d" % i in geo:
                seats.append(rect("seat.%d" % i))
                i += 1
            tag = "%dx%d" % (w, h)
            acc_r7a.append((tag, len(seats)))
            for idx, s in enumerate(seats):
                if overlaps((s[0], s[1], s[2], s[3]),
                            (st[0], st[1], st[2], st[3])):
                    acc_r7b.append("%s seat.%d 压 stage" % (tag, idx))
                if (s[0] < ca[0] - TOL or s[1] < ca[1] - TOL
                        or s[0] + s[2] > ca[0] + ca[2] + TOL
                        or s[1] + s[3] > ca[1] + ca[3] + TOL):
                    acc_r7b.append("%s seat.%d 出中央区" % (tag, idx))

            # V8-R8：SeatTurnStrip 三段紧挨（实测绝对坐标）
            glow = []
            bar = []
            gap = []
            j = 0
            while "phaseGlow.%d" % j in geo:
                glow.append(rect("phaseGlow.%d" % j))
                j += 1
            j = 0
            while "timerBar.%d" % j in geo:
                bar.append(rect("timerBar.%d" % j))
                j += 1
            j = 0
            while "breathGap.%d" % j in geo:
                gap.append(rect("breathGap.%d" % j))
                j += 1
            acc_r8a.append((tag, len(seats), len(glow), len(bar), len(gap)))
            for idx in range(min(len(glow), len(bar))):
                gb = glow[idx][1] + glow[idx][3]
                bt = bar[idx][1]
                if abs(gb - bt) > 0.5:
                    acc_r8b.append("%s seat.%d 文字底 %.2f ≠ 条顶 %.2f"
                                   % (tag, idx, gb, bt))
            for idx, gp in enumerate(gap):
                if not (3.0 - 0.01 <= gp[3] <= 6.0 + 0.01):
                    acc_r8c.append("%s seat.%d breathGap=%.2f" % (tag, idx, gp[3]))
            for idx, s in enumerate(seats):
                if idx >= len(gap):
                    break
                if abs(gap[idx][1] - (s[1] + 0.72 * s[3])) > 0.6:
                    acc_r8d.append("%s seat.%d 条区 y=%.2f 期望 %.2f"
                                   % (tag, idx, gap[idx][1], s[1] + 0.72 * s[3]))

        # ---- R7 / R8 汇总（四档视口全量，判据条目数不变）
        # ★原实现「全部为 0 也算相等」会让 R8a 在完全量不到控件时假绿；
        #   这里要求每档都真的量到 7 组，并显式要求四档都跑过。
        _sizes_ok = len(acc_r7a) == len(SIZES)
        r.check("V8-R7a/8 人实测座位数 = 7（四档视口）",
                _sizes_ok and all(n == 7 for _t, n in acc_r7a),
                "实测 %s" % acc_r7a)
        r.check("V8-R7b/座位卡零压 stage、零出中央区（四档视口）",
                _sizes_ok and not acc_r7b, "; ".join(acc_r7b[:4]))
        r.check("V8-R8a/每个座位都有 阶段文字 + 计时条 + breathGap（每档 7 组）",
                _sizes_ok and len(acc_r8a) == len(SIZES)
                and all(n == 7 and g == 7 and b == 7 and p == 7
                        for _t, n, g, b, p in acc_r8a),
                "实测 %s" % acc_r8a)
        r.check("V8-R8b/阶段文字底边 == 计时条顶边（±0.5dp，间距 0，四档）",
                _sizes_ok and not acc_r8b, "; ".join(acc_r8b[:4]))
        r.check("V8-R8c/breathGap 高度 ∈ [3,6]dp（四档）",
                _sizes_ok and not acc_r8c, "; ".join(acc_r8c[:4]))
        r.check("V8-R8d/SeatTurnStrip 起点 = 座位 y + 0.72·H（四档）",
                _sizes_ok and not acc_r8d, "; ".join(acc_r8d[:4]))

    # ★D8-17：顶部两条常驻条（8.1.1 信息条 / 8.6.1 计时条）改为「横向让位」后，
    #   必须实测「不压任何座位卡」——原先信息条全宽，1280×800 实测压顶排 19dp。
    if not args.no_live:
        print("\n[V8-R11 顶部常驻条（信息条 / 计时条）与座位卡零交叠（D8-17）]")
        for cnt in (3, 4, 8):
            rc, out = run(bin_dir, ["--page", "pages/GamePage.qml", "--dump-geometry",
                                    "--shot-size", "1280x800", "--seat-count", str(cnt)],
                          timeout=180)
            geo = kv(out, "geometry.")
            bad = []
            bars = []
            for tag, label in (("sgs.gameInfoBar", "信息条"),
                               ("sgs.playTimerBar", "计时条")):
                v = geo.get(tag)
                if not v or v.startswith("<"):
                    bad.append("%s 未量到" % label)
                    continue
                bars.append((label, tuple(float(x) for x in v.split(","))))
            seats = []
            i = 0
            while "seat.%d" % i in geo:
                seats.append(tuple(float(x) for x in geo["seat.%d" % i].split(",")))
                i += 1
            if rc != 0:
                bad.append("rc=%s" % rc)
            if not seats:
                bad.append("座位未量到（--seat-count %d）" % cnt)
            for label, b in bars:
                if b[2] <= 0 or b[3] <= 0:
                    bad.append("%s 尺寸为 0" % label)
                for idx, s in enumerate(seats):
                    if overlaps(b, s):
                        bad.append("%s 压 seat.%d（条 %s / 座 %s）" % (label, idx, b, s))
            r.check("V8-R11.%d 人局/信息条与计时条零压座位" % cnt, not bad,
                    "; ".join(bad[:3]))

    print("\n" + "=" * 72)
    print("TOTAL passed=%d failed=%d skipped=%d" % (r.passed, r.failed, r.skipped))
    if r.skipped:
        print("★跳过 ≠ 通过：--no-live 只跑座位求解，其余项必须人工补跑并登记"
              "（见验收文档 §2.3 / §4.3）。")
    print("=" * 72)
    # ★2026-11-15 复审：原实现只看 failed，`--no-live` 下 21 项 SKIP 仍回 rc=0，
    #   会被误当「整章全绿」。改为 SKIP 一并计入退出码（与第 3 章 L2 同口径）。
    return 0 if (r.failed == 0 and r.skipped == 0) else 1


if __name__ == "__main__":
    sys.exit(main())
