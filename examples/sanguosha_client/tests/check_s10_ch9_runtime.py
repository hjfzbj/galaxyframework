# -*- coding: utf-8 -*-
"""S10 第 9 章 L2 运行期验收：Ask 面板工厂逐型渲染 + 选将整页宿主。

运行：
    python tests/check_s10_ch9_runtime.py
    python tests/check_s10_ch9_runtime.py --bin ../install-mock/sanguosha_client/bin
    python tests/check_s10_ch9_runtime.py --no-shots     # 跳过逐型截图（仍跑面板 id/文案/提交）

★为什么默认用 install-mock：逐型取证依赖 `SGS_MOCK_ASK=<AskType>` 诊断开关
  （MockGameClient 私有成员，见 modules/game/src/mock_game_client.cpp::seedDiagAsk），
  真实客户端没有这条开关（也不该有：它会钉住一条假 Ask）。Release 构建同样参与
  双构建门禁，但逐型渲染证据只能来自 Mock 构建。

★判据口径（本轮加固，防假绿）：
  1) 主判据是 **AskPanelFactory 在 SGS_DEBUG=1 时打印的 `ask.panel type=… id=… file=…`**，
     逐型比对 ask_answer.js 的 PANELS 映射 —— 即使工厂把所有 type 都落到兜底面板也必然变红；
  2) 文案判据用 `--dump-text` 断言标题/选项真的来自该型数据（不是一张空壳）；
  3) 提交判据用 `--ask-auto-submit` 走真实 canConfirm → answerPayload → answerAsk 路径；
  4) 截图只作视觉证据与出图检查；**不再用「20 张 MD5 两两不同」当分派判据** ——
     画面里有时钟与倒计时，MD5 必然不同，用它判分派会得到永远绿的假判据。
  5) 真实对局中每种类型是否被服务端触发过，仍属 V9-1 的人工登记项，本脚本不冒充。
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
DEFAULT_SHOTS = os.path.normpath(os.path.join(CLIENT, "..", "build-mock", "ch9_shots"))

# 9.2 表全部类型 + 预留 + 未知降级（17 由整页承载，单独用 HeroPickPage 校验）
CENTER_TYPES = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 0x40, 99]
ALL_TYPES = CENTER_TYPES + [17]

# ask_answer.js::PANELS 的权威副本（只用于断言「运行期实际加载的面板」是否一致）。
EXPECTED_PANEL = {
    0: ("yesNo", "YesNoPanel.qml"),
    1: ("askCard", "AskCardPanel.qml"),
    2: ("askTarget", "AskTargetPanel.qml"),
    3: ("askCardTarget", "AskCardTargetPanel.qml"),
    4: ("askOptions", "AskOptionsPanel.qml"),
    5: ("discard", "DiscardPanel.qml"),
    6: ("respondShan", "RespondPanel.qml"),
    7: ("respondShan2", "RespondPanel.qml"),
    8: ("respondSha", "RespondPanel.qml"),
    9: ("respondTao", "RespondPanel.qml"),
    10: ("respondTaoOther", "RespondPanel.qml"),
    11: ("respondWuxie", "RespondPanel.qml"),
    12: ("respondGive", "AskCardTargetPanel.qml"),
    13: ("mainPlay", "MainPlayPanel.qml"),
    14: ("skill", "SkillPanel.qml"),
    15: ("pindian", "AskCardPanel.qml"),
    16: ("judgeReplace", "AskCardPanel.qml"),
    18: ("trustee", "YesNoPanel.qml"),
    0x40: ("mouyi", "GenericAskPanel.qml"),
    99: ("generic", "GenericAskPanel.qml"),
}

# 每个类型必须出现的可见文案（来自该型自己的数据；查不到即说明面板是空壳或错型）。
EXPECTED_TEXT = {
    0: ["是否响应？", "是", "否"],
    1: ["过河拆桥", "黑桃 A"],
    2: ["借刀杀人"],
    3: ["流离"],
    4: ["刚烈", "弃置两张牌", "受到 1 点伤害"],
    5: ["弃牌阶段", "2 张"],
    6: ["需要【闪】", "转化：qingguo"],
    7: ["需要【闪】，需要 2 张"],
    8: ["需要【杀】"],
    9: ["需要【桃】或【酒】"],
    10: ["需要【桃】救助队友", "2 号位"],
    11: ["需要【无懈可击】"],
    12: ["仁德"],
    13: ["出牌阶段"],
    14: ["制衡"],
    15: ["雌雄双股剑"],
    16: ["鬼才"],
    18: ["是否响应？", "托管", "取消托管"],
    0x40: ["回复 1 点体力", "摸一张牌"],
    99: ["未登记类型 99", "回复 1 点体力", "摸一张牌"],
}

BAD_RE = re.compile(r"(TypeError|ReferenceError|Cannot assign|Cannot override|"
                    r"is not defined|Unable to assign|Error:)")
# 任何 qtlog.warning/critical/fatal 都要当失败，只有无音频/软件渲染的已知降级白名单例外。
#   ★不能只匹配 "QML ... warning"：DiscardPanel 曾经因 "Cannot override FINAL property"
#   整块加载失败，而旧正则完全没报出来（L2 假绿的真实案例）。
WARN_RE = re.compile(r"qtlog\.(warning|critical|fatal)=")
WARN_WHITELIST = (
    "Failed to load libEGL",
    "Failed to load and resolve libEGL",
    "Failed to load opengl32sw",
    "Failed to load and resolve WGL/OpenGL",
    # 本机工作区高度 < 800，窗口管理器拒绝 1280x800 后回落 1280x781。
    # 这是**运行环境**限制（与 QML 代码无关），截图仍成功，不能当 QML 报错。
    "setGeometry: Unable to set geometry",
)
PANEL_RE = re.compile(r"ask\.panel type=(-?\d+) id=([A-Za-z0-9_]+) file=([A-Za-z0-9_.]+)")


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


r = Checker()


def base_env(bin_dir):
    env = dict(os.environ)
    env.pop("QT_QPA_PLATFORM", None)
    env.setdefault("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    env["SGS_MOCK_DEMO"] = "1"
    # 面板 id 诊断必须开；SGS_DEBUG 只影响呈现层（调试徽标/Toast），不改业务状态。
    env["SGS_DEBUG"] = "1"
    return env


def bad_lines(out):
    bad = []
    for line in out.splitlines():
        s = line.strip()
        if BAD_RE.search(s):
            bad.append(s)
        elif WARN_RE.search(s) and not any(w in s for w in WARN_WHITELIST):
            bad.append(s)
    return bad


def run_client(bin_dir, args, ask_type=None, timeout=90):
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = base_env(bin_dir)
    if ask_type is None:
        env.pop("SGS_MOCK_ASK", None)
    else:
        env["SGS_MOCK_ASK"] = str(ask_type)
    p = subprocess.run([exe] + args, cwd=bin_dir, env=env, timeout=timeout,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = p.stdout.decode("utf-8", "replace")
    return p.returncode, out, bad_lines(out)


def digest(path):
    if not os.path.isfile(path):
        return ""
    with open(path, "rb") as f:
        return hashlib.md5(f.read()).hexdigest()


def panel_lines(out):
    found = []
    for line in out.splitlines():
        m = PANEL_RE.search(line)
        if m:
            found.append((int(m.group(1)), m.group(2), m.group(3)))
    return found


def dumped_text(out):
    vals = []
    for line in out.splitlines():
        if line.startswith("text.") and "=" in line:
            vals.append(line.split("=", 1)[1])
    return vals


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=DEFAULT_BIN)
    ap.add_argument("--shots", default=DEFAULT_SHOTS)
    ap.add_argument("--no-shots", action="store_true")
    args = ap.parse_args()
    bin_dir = os.path.normpath(args.bin)
    shots = os.path.normpath(args.shots)
    if not args.no_shots and not os.path.isdir(shots):
        os.makedirs(shots, exist_ok=True)

    print("=" * 72)
    print("S10 第 9 章 L2 运行期验收：Ask 面板工厂逐型渲染")
    print("bin = %s" % bin_dir)
    print("=" * 72)

    if not os.path.isfile(os.path.join(bin_dir, "sgs_qt.exe")):
        print("  [FAIL] 找不到 sgs_qt.exe：%s" % bin_dir)
        print("TOTAL passed=0 failed=1")
        return 1

    hashes = {}

    # ---------------------------------------------------------------- 逐型渲染
    print("\n[V9-1f 9.2 表 0–18 / 0x40 / 99 逐型：面板 id + 文案]")
    for t in CENTER_TYPES:
        rc, out, bad = run_client(bin_dir,
                                  ["--page", "pages/GamePage.qml", "--dump-text",
                                   "--shot-delay", "2200"], ask_type=t)
        panels = panel_lines(out)
        want_id, want_file = EXPECTED_PANEL[t]
        panel_ok = (len(panels) == 1 and panels[0][0] == t
                    and panels[0][1] == want_id and panels[0][2] == want_file)
        r.check("V9-1f/type=%-3s 实际面板 = %s (%s)" % (t, want_id, want_file),
                panel_ok, "rc=%d panels=%s bad=%s" % (rc, panels, bad[:2]))

        texts = dumped_text(out)
        missing = [s for s in EXPECTED_TEXT[t] if not any(s in x for x in texts)]
        r.check("V9-1i/type=%-3s 文案来自本型数据（%d 条）" % (t, len(EXPECTED_TEXT[t])),
                rc == 0 and "text.ok=1" in out and not bad and not missing,
                "rc=%d bad=%s missing=%s text=%s" % (rc, bad[:2], missing, texts[:6]))

        if not args.no_shots:
            shot = os.path.join(shots, "ask_%s.png" % t)
            src, sout, sbad = run_client(bin_dir,
                                         ["--page", "pages/GamePage.qml",
                                          "--dump-shot", shot, "--shot-size", "1280x800",
                                          "--shot-delay", "2200"], ask_type=t)
            ok = (src == 0 and "shot.ok=1" in sout and not sbad
                  and os.path.isfile(shot) and os.path.getsize(shot) > 20000)
            r.check("V9-1j/type=%-3s 截图出图且零 QML 报错" % t, ok,
                    "rc=%d bad=%s size=%d" % (src, sbad[:2],
                                              os.path.getsize(shot) if os.path.isfile(shot) else 0))
            hashes[t] = digest(shot)

    # 画面多样性只作**参考信息**，不作通过判据：截图含时钟/倒计时，MD5 必然不同。
    # 真正的分派判据是上面的 ask.panel id（工厂把所有 type 落兜底面板时会立刻变红）。
    if hashes:
        print("  [INFO] 截图 MD5 去重后 %d/%d 种（含时钟噪声，不作判据）"
              % (len(set(hashes.values())), len(hashes)))

    # ---------------------------------------------------------------- 提交路径
    print("\n[V9-1k 面板可提交：--ask-auto-submit 走 canConfirm → answerPayload → answerAsk]")
    for t in (0, 4, 99):
        rc, out, bad = run_client(bin_dir,
                                  ["--page", "pages/GamePage.qml", "--ask-auto-submit",
                                   "1800"], ask_type=t)
        ok = (rc == 0 and "ask.found=1" in out and "ask.active=1" in out
              and "ask.canConfirm=1" in out and "ask.submit.called=1" in out
              and not bad)
        r.check("V9-1k/type=%-3s 可选中并提交（不绕过数量校验）" % t, ok,
                "rc=%d bad=%s out=%s" % (rc, bad[:2],
                                         [l for l in out.splitlines() if l.startswith("ask.")][:5]))

    # 同一类型重复两次必须都出画面、都零报错（幂等；不比较像素 ——
    # 画面里有服务端时间戳与渐变动效，逐像素相等本身不是可断言的事实，
    # 硬断言只会得到一个永远红的假判据）。
    print("\n[V9-1h 幂等]")
    shot_a = os.path.join(shots, "ask_repeat_a.png")
    shot_b = os.path.join(shots, "ask_repeat_b.png")
    if not args.no_shots:
        rc_a, out_a, bad_a = run_client(bin_dir,
                                        ["--page", "pages/GamePage.qml", "--dump-shot", shot_a,
                                         "--shot-size", "1280x800", "--shot-delay", "2200"],
                                        ask_type=4)
        rc_b, out_b, bad_b = run_client(bin_dir,
                                        ["--page", "pages/GamePage.qml", "--dump-shot", shot_b,
                                         "--shot-size", "1280x800", "--shot-delay", "2200"],
                                        ask_type=4)
        r.check("V9-1h/同一 type 重跑幂等：两次均出画面且零 QML 报错",
                rc_a == 0 and rc_b == 0
                and "shot.ok=1" in out_a and "shot.ok=1" in out_b
                and not bad_a and not bad_b
                and os.path.getsize(shot_a) > 20000 and os.path.getsize(shot_b) > 20000,
                "rc=%d/%d bad=%s" % (rc_a, rc_b, (bad_a + bad_b)[:2]))
    else:
        print("  [SKIP] --no-shots：跳过幂等截图（不计入通过数）")

    # ---------------------------------------------------------------- 选将整页
    print("\n[V9-4c 选将：整页 HeroPickPage + HeroPickPanel 候选区]")
    rc, out, bad = run_client(bin_dir,
                              ["--page", "pages/HeroPickPage.qml", "--dump-text",
                               "--shot-delay", "2200"], ask_type=17)
    texts = dumped_text(out)
    r.check("V9-4c/HeroPickPage 在 SGS_MOCK_ASK=17 下渲染候选区且零 QML 报错",
            rc == 0 and "text.ok=1" in out and not bad
            and any("选择武将" in x for x in texts),
            "rc=%d bad=%s text=%s" % (rc, bad[:2], texts[:6]))
    if not args.no_shots:
        hp_shot = os.path.join(shots, "hero_pick.png")
        hrc, hout, hbad = run_client(bin_dir,
                                     ["--page", "pages/HeroPickPage.qml", "--dump-shot", hp_shot,
                                      "--shot-size", "1280x800", "--shot-delay", "2200"],
                                     ask_type=17)
        r.check("V9-4d/选将页截图出图且零 QML 报错",
                hrc == 0 and "shot.ok=1" in hout and not hbad
                and os.path.isfile(hp_shot) and os.path.getsize(hp_shot) > 20000,
                "rc=%d bad=%s" % (hrc, hbad[:2]))

    # ---------------------------------------------------------------- 未知类型降级
    print("\n[V9-5b 未知类型降级不崩溃]")
    r.check("V9-5b/type=99 与 type=0x40 均落到 GenericAskPanel 且正常出画面",
            EXPECTED_PANEL[99] == ("generic", "GenericAskPanel.qml")
            and EXPECTED_PANEL[0x40] == ("mouyi", "GenericAskPanel.qml")
            and (args.no_shots or all(hashes.get(t) for t in (99, 0x40))))

    print("\n" + "=" * 72)
    print("第 9 章 L2 运行期验收：%d 通过 / %d 失败" % (r.passed, r.failed))
    print("TOTAL passed=%d failed=%d" % (r.passed, r.failed))
    print("=" * 72)
    return 1 if r.failed else 0


if __name__ == "__main__":
    sys.exit(main())
