# -*- coding: utf-8 -*-
"""S10 第 13 章 L2 运行期验收：扩展落地演练（EXP-01…EXP-07 / EXP-09）。

用法：python tests/check_s10_ch13_runtime.py
前置：已按方案书安装
  · Mock 构建  examples/install-mock/sanguosha_client/bin/sgs_qt.exe
  · 常规构建  examples/install-release/sanguosha_client/bin/sgs_qt.exe
退出码：0 = 全绿；1 = 有 FAIL；2 = 前置缺失（BLOCKED，不是 PASS）。

判据纪律：
  · **只跑安装目录的可执行文件**，不跑 build 目录产物（项目规则第 6 条）；
  · 每条断言都读进程的真实输出（dump 键 / 文本行 / 退出码），不看截图猜；
  · 进程崩溃、输出缺键、期望项没出现 → FAIL，绝不跳过；
  · 证据文件全部落 examples/build-release/sanguosha_client/ch13_verify/，
    可用 `--keep` 保留，默认每次重建，避免旧证据冒充新结果。
"""
import io
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
EXAMPLES = os.path.dirname(CLIENT)
ROOT = os.path.dirname(EXAMPLES)
MOCK_EXE = os.path.join(EXAMPLES, "install-mock", "sanguosha_client",
                        "bin", "sgs_qt.exe")
REAL_EXE = os.path.join(EXAMPLES, "install-release", "sanguosha_client",
                        "bin", "sgs_qt.exe")
HEADLESS_EXE = os.path.join(EXAMPLES, "install-release", "sanguosha_client",
                            "bin", "sgs_headless.exe")
MOCK_DATA = os.path.join(EXAMPLES, "install-mock", "sanguosha_client",
                         "share", "sanguosha", "data")
WORK = os.path.join(EXAMPLES, "build-release", "sanguosha_client", "ch13_verify")
FIXTURE = os.path.join(WORK, "fixture_data")
CREATED = 0x08000000  # CREATE_NO_WINDOW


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


def read(path):
    with io.open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def write(path, text):
    with io.open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def base_env(extra=None):
    env = dict(os.environ)
    for k in list(env.keys()):
        if k.startswith("SGS_MOCK_") or k in ("SGS_DATA_DIR", "SGS_HERO_DB",
                                              "SGS_CARD_DB"):
            del env[k]
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["SGS_RENDER_BACKEND"] = "software"
    env["QT_LOGGING_RULES"] = "qt.qpa.*=false"
    if extra:
        env.update({k: str(v) for k, v in extra.items()})
    return env


def run(exe, args, env, name, timeout=120):
    """跑安装产物，stdout/stderr 都落证据文件；返回 (rc, out, err)。"""
    out_path = os.path.join(WORK, name + ".out.txt")
    err_path = os.path.join(WORK, name + ".err.txt")
    with io.open(out_path, "wb") as fo, io.open(err_path, "wb") as fe:
        p = subprocess.Popen([exe] + args, env=env, stdout=fo, stderr=fe,
                             creationflags=CREATED)
        try:
            rc = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            p.kill()
            rc = -9
    return rc, read(out_path), read(err_path)


def make_fixture():
    """EXP-02/03/04 数据夹具：标准包从安装目录复制 + 新增包文件由脚本生成。

    复制而非改写安装目录，保证「源码/夹具是唯一源，安装目录只读」。
    """
    if os.path.isdir(FIXTURE):
        shutil.rmtree(FIXTURE)
    os.makedirs(FIXTURE)
    for f in ("cards_standard.json", "cards_desc_identity.json"):
        shutil.copyfile(os.path.join(MOCK_DATA, f), os.path.join(FIXTURE, f))
    # EXP-02d：在**同一个标准包**里注入一名新武将（同包扩充路径，区别于新增包）。
    std_path = os.path.join(MOCK_DATA, "heroes_standard.json")
    std = json.loads(read(std_path))
    std.setdefault("heroes", {})["xunyu_test"] = {
        "name": "荀彧·测试", "kingdom": "WEI", "gender": "male",
        "max_hp": 3, "lord": False, "skills": [], "skill_defs": []}
    write(os.path.join(FIXTURE, "heroes_standard.json"),
          json.dumps(std, ensure_ascii=False, indent=1))
    write(os.path.join(FIXTURE, "heroes_feng.json"), json.dumps({
        "version": "1.0", "pack": "feng",
        "heroes": {"jiaxu_feng": {
            "name": "贾诩·风", "kingdom": "QUN", "gender": "male",
            "max_hp": 3, "lord": False, "skills": ["wansha"],
            "skill_defs": [{"id": "wansha", "name": "完杀", "class": "normal",
                            "locked": False,
                            "desc": "锁定技，你的回合内，不处于濒死状态的其他角色不能使用【桃】。"}]}}
    }, ensure_ascii=False, indent=1))
    write(os.path.join(FIXTURE, "heroes_jxts.json"), json.dumps({
        "version": "1.0", "pack": "jxts",
        "heroes": {"guanyu@jxts": {
            "name": "关羽·界限突破", "kingdom": "SHU", "gender": "male",
            "max_hp": 4, "lord": False, "skills": ["wusheng_jx"],
            "skill_defs": [{"id": "wusheng_jx", "name": "武圣·界",
                            "class": "normal", "locked": False,
                            "desc": "你可以将一张红色牌当【杀】使用或打出。"}]}}
    }, ensure_ascii=False, indent=1))
    write(os.path.join(FIXTURE, "cards_feng.json"), json.dumps({
        "version": "1.0", "pack": "feng", "cards": [
            {"name": "风·杀", "code": "FENG_SHA", "type": "BASIC", "pack": "feng",
             "suit": "SPADE", "rank": "A", "seq": 0, "range": 0},
            {"name": "风·古锭刀", "code": "FENG_WEAPON", "type": "EQUIP_WEAPON",
             "pack": "feng", "suit": "SPADE", "rank": "2", "seq": 0, "range": 2},
            {"name": "风·仁王盾", "code": "FENG_ARMOR", "type": "EQUIP_ARMOR",
             "pack": "feng", "suit": "CLUB", "rank": "2", "seq": 0, "range": 0},
            {"name": "风·的卢", "code": "FENG_HORSE_PLUS", "type": "EQUIP_HORSE_PLUS",
             "pack": "feng", "suit": "CLUB", "rank": "5", "seq": 0, "range": 0},
            {"name": "风·玉玺", "code": "FENG_TREASURE", "type": "EQUIP_TREASURE",
             "pack": "feng", "suit": "HEART", "rank": "Q", "seq": 0, "range": 0},
            {"name": "风·兵粮寸断", "code": "FENG_DELAY", "type": "TRICK_DELAYED",
             "pack": "feng", "suit": "CLUB", "rank": "4", "seq": 0, "range": 0},
            {"name": "风·无懈可击", "code": "FENG_INSTANT", "type": "TRICK_INSTANT",
             "pack": "feng", "suit": "DIAMOND", "rank": "J", "seq": 0, "range": 0}
        ]}, ensure_ascii=False, indent=1))
    # ★故意不给 FENG_INSTANT 描述：验证 tooltip「有描述 / 降级只显牌名」两条分支
    write(os.path.join(FIXTURE, "cards_desc_feng.json"), json.dumps({
        "cards": {
            "FENG_SHA": {"name": "风·杀", "packs": ["feng"],
                         "usages": [{"seq": "1", "text": "出牌阶段，对攻击范围内一名角色使用，造成 1 点伤害。"}]},
            "FENG_WEAPON": {"name": "风·古锭刀", "packs": ["feng"],
                            "usages": [{"seq": "1", "text": "攻击范围 2；目标无手牌时伤害 +1。"}]}
        }}, ensure_ascii=False, indent=1))


def main():
    r = Checker()
    print("== 前置（安装产物） ==")
    missing = [p for p in (MOCK_EXE, REAL_EXE, HEADLESS_EXE) if not os.path.isfile(p)]
    r.check("P0/Mock、常规安装目录 GUI 与无头端可执行文件均存在", not missing, str(missing))
    r.check("P0b/标准数据包存在", os.path.isfile(os.path.join(MOCK_DATA,
                                                              "heroes_standard.json")))
    if missing or r.failed:
        print("\nBLOCKED：先按方案书编译并安装两套客户端；不得以 build 目录产物代替。")
        return 2
    if not os.path.isdir(WORK):
        os.makedirs(WORK)
    make_fixture()
    env_fixture = {"SGS_DATA_DIR": FIXTURE}

    # ------------------------------------------------------------------
    print("\n== EXP-01 加玩法模式（Mock 注入 sanguosha_duel） ==")
    duel = [{"mode_id": "sanguosha_duel", "display_name": "单挑场",
             "min_seats": 2, "max_seats": 2}]
    rc, out, _ = run(MOCK_EXE, ["--dump-modes"], base_env({"SGS_MOCK_MODES": json.dumps(duel)}),
                     "exp01_modes")
    r.check("EXP-01a/exit=0 且 modes.ok=1", rc == 0 and "modes.ok=1" in out)
    r.check("EXP-01b/新玩法出现在模式清单（id/中文名/2 人）",
            any(l.startswith("mode.") and "sanguosha_duel|单挑场|2|2" in l
                for l in out.splitlines()), out[-400:])
    r.check("EXP-01c/人数下拉只剩 2（seatOptions 由 min/max 驱动）",
            "seats.sanguosha_duel=2" in out, out[-400:])

    # ------------------------------------------------------------------
    print("\n== EXP-02 加武将包（数据目录 heroes_feng.json） ==")
    rc, out, _ = run(MOCK_EXE, ["--dump-hero-catalog"], base_env(env_fixture),
                     "exp02_hero_catalog")
    r.check("EXP-02a/exit=0 且 heroCatalog.ok=1", rc == 0 and "heroCatalog.ok=1" in out)
    r.check("EXP-02b/新武将入库（中文名/势力/包/血量/技能数）",
            any(l.startswith("hero.") and "jiaxu_feng|贾诩·风|群|feng|3|1" in l
                for l in out.splitlines()), out[-600:])
    r.check("EXP-02d/同包（standard）新增武将入库",
            any(l.startswith("hero.") and "xunyu_test|荀彧·测试|魏|standard|3|0" in l
                for l in out.splitlines()), out[-600:])
    env_pick = dict(env_fixture)
    env_pick["SGS_MOCK_ASK"] = "17"
    rc, out, _ = run(MOCK_EXE, ["--page", "pages/HeroPickPage.qml", "--mock-pve", "3",
                                "--dump-text", "--shot-delay", "2500"],
                     base_env(env_pick), "exp02_hero_pick")
    texts = [l.split("=", 1)[1] for l in out.splitlines() if l.startswith("text.")]
    r.check("EXP-02c/选将候选出现新武将（无图占位：中文名+势力）",
            rc == 0 and any("贾诩·风" in t for t in texts)
            and any("关羽·界限突破" in t for t in texts)
            and any(t.strip() == "群" for t in texts), str(texts[:12]))

    # ------------------------------------------------------------------
    print("\n== EXP-03 加卡牌包（新 code / 新 CardType 组合） ==")
    env_hand = dict(env_fixture)
    env_hand["SGS_MOCK_HAND_CARDS"] = "FENG_SHA,FENG_INSTANT"
    rc, out, _ = run(MOCK_EXE, ["--dump-hand"], base_env(env_hand), "exp03_hand")
    r.check("EXP-03a/手牌出现新 code 且中文名正确",
            rc == 0 and "hand.count=2" in out
            and any("FENG_SHA|风·杀|0|0|0" in l for l in out.splitlines())
            and any("FENG_INSTANT|风·无懈可击|2|2|2" in l for l in out.splitlines()),
            out[-400:])
    rc, out, _ = run(REAL_EXE, ["--dump-card-db", "FENG_SHA,FENG_INSTANT"],
                     base_env(env_fixture), "exp03_carddesc")
    r.check("EXP-03b/tooltip：有描述取描述，无描述降级只显牌名",
            rc == 0 and "card.FENG_SHA.has_desc=1" in out
            and "card.FENG_INSTANT.has_desc=0" in out, out[-400:])
    env_field = dict(env_fixture)
    env_field.update({"SGS_MOCK_DEMO": "full",
                      "SGS_MOCK_EQUIPS": "FENG_WEAPON,FENG_ARMOR,FENG_HORSE_PLUS,FENG_TREASURE",
                      "SGS_MOCK_JUDGES": "FENG_DELAY"})
    rc, out, _ = run(MOCK_EXE, ["--mock-pve", "3", "--dump-equips", "--dump-judges"],
                     base_env(env_field), "exp03_equip_judge")
    r.check("EXP-03c/装备落 4 个已占用槽（武器/防具/+1 马/宝物），徽标取 slotLabel",
            rc == 0 and "equip.0=FENG_WEAPON|风·古锭刀|3|2|武" in out
            and "equip.1=FENG_ARMOR|风·仁王盾|4|0|防" in out
            and "equip.2=||0|0|−" in out
            and "equip.3=FENG_HORSE_PLUS|风·的卢|6|0|+" in out
            and "equip.4=FENG_TREASURE|风·玉玺|7|0|宝" in out, out[-500:])
    r.check("EXP-03d/判定区出现延时锦囊（类型=TRICK_DELAYED）",
            "judge.0=FENG_DELAY|风·兵粮寸断|1" in out, out[-300:])
    r.check("EXP-03e/全程无崩溃（exit=0）", rc == 0, "rc=%d" % rc)
    # EXP-03f/g：扩展槽演练——只改后端数据，不改 QML，验证「按数组长度渲染」的前提成立。
    env_slots = dict(env_field)
    env_slots["SGS_MOCK_EQUIP_SLOTS"] = "6"
    rc, out, _ = run(MOCK_EXE, ["--mock-pve", "3", "--dump-equips"],
                     base_env(env_slots), "exp03_slots6")
    r.check("EXP-03f/6 槽演练：equip.count=6（后端按数组下发）",
            rc == 0 and "equip.count=6" in out, out[-400:])
    r.check("EXP-03g/扩展槽带 slotLabel（扩展1），原有槽标签不变",
            "equip.5=||0|0|扩展1" in out and "|扩展1" in out
            and "equip.0=FENG_WEAPON|风·古锭刀|3|2|武" in out, out[-500:])

    # ------------------------------------------------------------------
    print("\n== EXP-04 界限突破（guanyu@jxts） ==")
    rc, out, _ = run(MOCK_EXE, ["--mock-pve", "3", "--mock-hero", "0:guanyu@jxts",
                                "--dump-seats"], base_env(env_fixture), "exp04_seats")
    r.check("EXP-04a/座位名不沿用旧武将（覆盖为界限突破中文名）",
            rc == 0 and any(l.startswith("seat.0=")
                            and "guanyu@jxts|关羽·界限突破|0|5|5" in l
                            for l in out.splitlines()), out[-400:])
    r.check("EXP-04b/界限突破无图前置成立（安装目录无 heroes/jxts）",
            not os.path.isdir(os.path.join(os.path.dirname(MOCK_EXE), "..", "share",
                                           "sanguosha", "images", "heroes", "jxts")))

    # ------------------------------------------------------------------
    print("\n== EXP-05 新增 Ask 类型（0x40） ==")
    env_ask = {"SGS_MOCK_ASK": "64"}
    rc, out, _ = run(MOCK_EXE, ["--page", "pages/GamePage.qml", "--mock-pve", "3",
                                "--ask-auto-submit", "2500"],
                     base_env(env_ask), "exp05_ask")
    r.check("EXP-05a/未知 Ask 的通用面板已渲染",
            rc == 0 and "ask.found=1" in out and "ask.active=1" in out, out[-400:])
    r.check("EXP-05b/选中首项后确定键可用（canConfirm=1）",
            "ask.canConfirm=1" in out, out[-400:])
    r.check("EXP-05c/走真实回传路径（submit 已调用 + Mock 收到 answerAsk）",
            "ask.submit.called=1" in out
            and any(l.startswith("mocklog=") and "answerAsk" in l
                    for l in out.splitlines()), out[-400:])

    # ------------------------------------------------------------------
    print("\n== EXP-06 新增事件码（evt=99） ==")
    env_evt = {"SGS_MOCK_EVT": "99", "SGS_MOCK_EVENT_MS": "200"}
    rc, out, err = run(MOCK_EXE, ["--page", "pages/GamePage.qml", "--mock-pve", "3",
                                  "--dump-text", "--shot-delay", "4200"],
                       base_env(env_evt), "exp06_evt99")
    texts = [l.split("=", 1)[1] for l in out.splitlines() if l.startswith("text.")]
    r.check("EXP-06a/进程存活且页面完成渲染", rc == 0 and "text.ok=1" in out,
            "rc=%d" % rc)
    r.check("EXP-06b/无错误日志（qtlog.error 计数=0）", "qtlog.error=" not in out)
    r.check("EXP-06c/对局继续（阶段文本仍在）",
            any("阶段" in t for t in texts), str(texts[:8]))
    r.check("EXP-06d/stderr 无 QML 运行时错误", "is not defined" not in err
            and "TypeError" not in err, err[-300:])

    # ------------------------------------------------------------------
    print("\n== EXP-07 观战开关（allow_spectate） ==")
    rc, out0, _ = run(MOCK_EXE, ["--page", "pages/ModeLobbyPage.qml",
                                 "--lobby-category", "身份局", "--dump-text",
                                 "--shot-delay", "2000"],
                      base_env(), "exp07_off")
    t0 = [l.split("=", 1)[1] for l in out0.splitlines() if l.startswith("text.")]
    rc, out1, _ = run(MOCK_EXE, ["--page", "pages/ModeLobbyPage.qml",
                                 "--lobby-category", "身份局", "--dump-text",
                                 "--shot-delay", "2000"],
                      base_env({"SGS_MOCK_ALLOW_SPECTATE": "1"}), "exp07_on")
    t1 = [l.split("=", 1)[1] for l in out1.splitlines() if l.startswith("text.")]
    r.check("EXP-07a/两次都成功渲染出房间列表（有「加入」）",
            rc == 0 and "加入" in t0 and "加入" in t1)
    r.check("EXP-07b/allow_spectate=false（缺省）时无「旁观」入口",
            "旁观" not in t0, str([t for t in t0 if "旁" in t]))
    r.check("EXP-07c/allow_spectate=true 时「旁观」入口出现",
            "旁观" in t1, str(t1[:20]))

    # ------------------------------------------------------------------
    print("\n== EXP-09 Mock 契约同步（运行期元对象） ==")
    rc0, out_m, _ = run(MOCK_EXE, ["--dump-contract"], base_env(), "exp09_contract_mock")
    rc1, out_r, _ = run(REAL_EXE, ["--dump-contract"], base_env(), "exp09_contract_real")

    def contract(out):
        d = {"property": set(), "signal": set(), "method": set()}
        for line in out.splitlines():
            if not line.startswith("contract."):
                continue
            body = line.split("=", 1)[1] if "=" in line else ""
            if line.startswith("contract.property."):
                d["property"].add(body)
            elif line.startswith("contract.signal."):
                d["signal"].add(body)
            elif line.startswith("contract.method."):
                d["method"].add(body)
        return d

    cm, cr = contract(out_m), contract(out_r)
    r.check("EXP-09a/两端 --dump-contract 均成功",
            rc0 == 0 and rc1 == 0 and "contract.ok=1" in out_m
            and "contract.ok=1" in out_r)
    r.check("EXP-09b/属性全覆盖", not (cr["property"] - cm["property"]),
            str(sorted(cr["property"] - cm["property"])))
    r.check("EXP-09c/信号全覆盖", not (cr["signal"] - cm["signal"]),
            str(sorted(cr["signal"] - cm["signal"])))
    r.check("EXP-09d/可调用方法全覆盖", not (cr["method"] - cm["method"]),
            str(sorted(cr["method"] - cm["method"])))
    r.check("EXP-09e/第 12 章回放镜像存在（replay* 在 Mock 契约里）",
            "replayErrorCode" in cm["property"] and "openReplay(QString)" in cm["method"],
            str(sorted(cm["method"])[:8]))

    # ------------------------------------------------------------------
    print("\n== EXP-10 无头端能力同步（运行期仅验证产物齐备） ==")
    r.check("EXP-10a/无头端可执行文件存在（CLI 覆盖由 L1 断言）",
            os.path.isfile(os.path.join(EXAMPLES, "install-release",
                                        "sanguosha_client", "bin", "sgs_headless.exe"))
            or os.path.isfile(os.path.join(EXAMPLES, "build-release",
                                           "sanguosha_client", "apps", "sgs_headless",
                                           "sgs_headless.exe")))
    rc, out, _ = run(HEADLESS_EXE, ["--help"], base_env(), "exp10_headless_help")
    r.check("EXP-10b/无头端 --help 可运行且 --mode 接受任意 mode_id",
            rc == 0 and "--mode <mode>" in out and "<new_mode>" in out, out[-400:])

    print("\n" + "=" * 66)
    print("第 13 章 L2 运行期验收：%d 通过 / %d 失败" % (r.passed, r.failed))
    print("证据目录：%s" % os.path.relpath(WORK, CLIENT))
    return 0 if r.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
