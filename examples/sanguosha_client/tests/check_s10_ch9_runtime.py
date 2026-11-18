# -*- coding: utf-8 -*-
"""S10 第 9 章 L2 运行期验收：Ask 面板工厂逐型渲染 + 选将整页宿主。

运行：
    python tests/check_s10_ch9_runtime.py
    python tests/check_s10_ch9_runtime.py --bin ../install-mock/sanguosha_client/bin

★为什么默认用 install-mock：逐型取证依赖 `SGS_MOCK_ASK=<AskType>` 诊断开关
  （MockGameClient 私有成员，见 modules/game/src/mock_game_client.cpp::seedDiagAsk），
  真实客户端没有这条开关（也不该有：它会钉住一条假 Ask）。Release 构建同样参与
  双构建门禁，但逐型渲染证据只能来自 Mock 构建。

★判据口径（不冒充已验）：本脚本只证明「每个 AskType 都能被面板工厂渲染出来、零 QML
  报错、画面各不相同」；真实对局中每种类型是否被服务端触发过，属 V9-1 的人工登记项。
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

BAD_RE = re.compile(r"(TypeError|ReferenceError|Cannot assign|is not defined|"
                    r"Unable to assign|QML .*(warning|critical)|Error:)")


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


def run_shot(bin_dir, shot, page, ask_type=None, size="1280x800", timeout=90):
    exe = os.path.join(bin_dir, "sgs_qt.exe")
    env = dict(os.environ)
    env.pop("QT_QPA_PLATFORM", None)
    env.setdefault("QT_QPA_FONTDIR", r"C:\Windows\Fonts")
    env["SGS_MOCK_DEMO"] = "1"
    if ask_type is None:
        env.pop("SGS_MOCK_ASK", None)
    else:
        env["SGS_MOCK_ASK"] = str(ask_type)
    p = subprocess.run([exe, "--page", page, "--dump-shot", shot, "--shot-size", size],
                       cwd=bin_dir, env=env, timeout=timeout,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = p.stdout.decode("utf-8", "replace")
    bad = [l.strip() for l in out.splitlines() if BAD_RE.search(l)]
    return p.returncode, out, bad


def digest(path):
    if not os.path.isfile(path):
        return ""
    with open(path, "rb") as f:
        return hashlib.md5(f.read()).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=DEFAULT_BIN)
    ap.add_argument("--shots", default=DEFAULT_SHOTS)
    ap.add_argument("--no-shots", action="store_true")
    args = ap.parse_args()
    bin_dir = os.path.normpath(args.bin)
    shots = os.path.normpath(args.shots)
    if not os.path.isdir(shots):
        os.makedirs(shots, exist_ok=True)

    print("=" * 72)
    print("S10 第 9 章 L2 运行期验收：Ask 面板工厂逐型渲染")
    print("bin = %s" % bin_dir)
    print("=" * 72)

    if not os.path.isfile(os.path.join(bin_dir, "sgs_qt.exe")):
        print("  [FAIL] 找不到 sgs_qt.exe：%s" % bin_dir)
        print("TOTAL passed=0 failed=1")
        return 1

    # ---------------------------------------------------------------- 逐型渲染
    print("\n[V9-1f 9.2 表 0–18 / 0x40 / 99 逐型渲染（SGS_MOCK_ASK）]")
    hashes = {}
    for t in ALL_TYPES:
        shot = os.path.join(shots, "ask_%s.png" % t)
        rc, out, bad = run_shot(bin_dir, shot, "pages/GamePage.qml", t)
        ok = (rc == 0 and "shot.ok=1" in out and not bad
              and os.path.isfile(shot) and os.path.getsize(shot) > 20000)
        r.check("V9-1f/type=%-3s 加载零 QML 报错且出画面" % t, ok,
                "rc=%d bad=%s size=%d" % (rc, bad[:2],
                                          os.path.getsize(shot) if os.path.isfile(shot) else 0))
        hashes[t] = digest(shot)

    # 每个中央面板类型的画面必须两两不同：若工厂没按 type 分派（例如全落同一个面板），
    # 20 张截图会退化成 1–2 张重复图 —— 只看「文件存在」查不出来。
    center_hashes = {t: hashes[t] for t in CENTER_TYPES if hashes.get(t)}
    uniq = len(set(center_hashes.values()))
    dup = {}
    for k, v in center_hashes.items():
        dup.setdefault(v, []).append(k)
    same = [v for v in dup.values() if len(v) > 1]
    r.check("V9-1g/20 个中央面板类型截图两两不同（证明工厂按 type 真分派）",
            uniq == len(center_hashes),
            "仅 %d 种画面，重复: %s" % (uniq, same[:3]))

    # 同一类型重复两次必须都出画面、都零报错（幂等；不比较像素 ——
    # 画面里有服务端时间戳与渐变动效，逐像素相等本身不是可断言的事实，
    # 硬断言只会得到一个永远红的假判据）。
    shot_a = os.path.join(shots, "ask_repeat_a.png")
    shot_b = os.path.join(shots, "ask_repeat_b.png")
    rc_a, out_a, bad_a = run_shot(bin_dir, shot_a, "pages/GamePage.qml", 4)
    rc_b, out_b, bad_b = run_shot(bin_dir, shot_b, "pages/GamePage.qml", 4)
    r.check("V9-1h/同一 type 重跑幂等：两次均出画面且零 QML 报错",
            rc_a == 0 and rc_b == 0
            and "shot.ok=1" in out_a and "shot.ok=1" in out_b
            and not bad_a and not bad_b
            and os.path.getsize(shot_a) > 20000 and os.path.getsize(shot_b) > 20000,
            "rc=%d/%d bad=%s" % (rc_a, rc_b, (bad_a + bad_b)[:2]))

    # ---------------------------------------------------------------- 选将整页
    print("\n[V9-4c 选将：整页 HeroPickPage + HeroPickPanel 候选区]")
    hp_shot = os.path.join(shots, "hero_pick.png")
    rc, out, bad = run_shot(bin_dir, hp_shot, "pages/HeroPickPage.qml", 17)
    r.check("V9-4c/HeroPickPage 在 SGS_MOCK_ASK=17 下渲染候选区且零 QML 报错",
            rc == 0 and "shot.ok=1" in out and not bad
            and os.path.isfile(hp_shot) and os.path.getsize(hp_shot) > 20000,
            "rc=%d bad=%s" % (rc, bad[:2]))
    r.check("V9-4d/选将页画面与对局页逐型画面均不同（不是同一张兜底图）",
            digest(hp_shot) not in [hashes[t] for t in CENTER_TYPES],
            "选将页与某个 Ask 面板画面相同")

    # ---------------------------------------------------------------- 未知类型降级
    print("\n[V9-5b 未知类型降级不崩溃]")
    r.check("V9-5b/type=99 与 type=0x40 均正常出画面（GenericAskPanel 兜底）",
            all(hashes.get(t) for t in (99, 0x40)))

    print("\n" + "=" * 72)
    print("第 9 章 L2 运行期验收：%d 通过 / %d 失败" % (r.passed, r.failed))
    print("TOTAL passed=%d failed=%d" % (r.passed, r.failed))
    print("=" * 72)
    return 1 if r.failed else 0


if __name__ == "__main__":
    sys.exit(main())
