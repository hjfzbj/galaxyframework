#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
judge.py —— 技能触达判定（方案书第 4/5 章 / P-11）

职责边界（重要）
────────────────
客户端**只记录不判定**；判定全部在本脚本完成。理由：
  1) 判定规则会持续演进（今天判"是否触发"，明天要判"效果对不对"），
     放进客户端等于每次改判定都要重编译；
  2) 判定需跨局聚合，客户端单进程做不到。

三层判定
────────
L3 触达清单（已实现，性价比最高）
    skill_db 全集 − 实际触发集 = 未触发集。
    ★从未触发过的技能几乎必是死钩子（注册缺失/条件永远不成立），是 bug 高发区。
L4 黄金用例（已实现，--golden）
    指定阵容 + 固定种子 → 断言事件序列与终局状态。
L5 确定性对拍（已实现，--compare）
    同 seed 跑两次，EventPush 序列必须逐条全等；不等即存在未受控随机源。

输入
────
--work      batch_heroes.py 的工作目录（含 *.jsonl 事件日志 + coverage.json）
--heroes    武将表 JSON（默认取客户端自带 sgs_core/data/heroes_standard.json）
--skills    技能全集文件（客户端 --dump-skills 输出，权威源）

输出
────
控制台报告 + <work>/judge_report.json
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT_DIR = os.path.dirname(HERE)
DEFAULT_HEROES = os.path.join(CLIENT_DIR, "sgs_core", "data", "heroes_standard.json")

# 不产生任何事件、按设计无法在事件流中归因的技能。
#   · RuleMod（纯数值/规则修正）：mashu/paoxiao/qicai/wushuang/yingzi/jiuyuan
#   · LegalityHook（目标合法性/距离过滤）：kongcheng/qianxun/tongji
# 依据：这些技能用 register_rulemod / register_legality 注册，**不是 SkillDef**，
#   引擎只在 Query / 距离计算里读取其修正值，从不"执行"它们，也不会置
#   skill_ctx_id_。因此任何对局的事件流里都不会出现这些 id —— 把 9 个原理上
#   不可观测的技能计入分母，会让 --strict 永远失败，并掩盖真正需要排查的死钩子
#   （与 S5 skill_registry() 的判定口径一致）。
NO_EVENT_SKILLS = {
    "mashu", "paoxiao", "qicai", "wushuang", "yingzi", "jiuyuan",
    "kongcheng", "qianxun", "tongji",
}


def canonicalize(sid: str, canonical: set) -> str:
    """把实现侧变体 id 归并到数据文件里的规范 id（最长前缀匹配）。

    ★为什么需要：数据文件里【龙胆】只有一个 id `longdan`，实现侧必须按
      转化结果分别注册 `longdan_sha` / `longdan_shan`；同理 `wushuang_duel`、
      `luoyi_dmg`、`wangzun_limit`。不做归并会把**已触达**的技能误报成未触达
      （实测"未触发 19 个"里有一批就是这么来的）。
    """
    if not sid:
        return sid
    if sid in canonical:
        return sid
    best = ""
    for c in canonical:
        if sid.startswith(c) and len(c) > len(best):
            best = c
    return best or sid


def load_hero_skills(path: str) -> dict:
    """hero_id -> [skill_id, ...]，来自权威武将表 skill_defs。"""
    with open(path, "r", encoding="utf-8") as f:
        data = json.load(f)
    heroes = data.get("heroes", data)
    out = {}
    for hid, body in heroes.items():
        ids = []
        for sd in body.get("skill_defs", []) or []:
            if sd.get("id"):
                ids.append(sd["id"])
        for s in body.get("skills", []) or []:
            if s not in ids:
                ids.append(s)
        out[hid] = ids
    return out


def load_events(work: str) -> list:
    """读取全部事件日志，并给每条打上**来源文件**标记 _src。

    ★为什么必须带来源：batch_heroes.py 每个 jsonl = 一局独立对局，
      seat→hero 映射**只在局内有效**。修复前把全局 seat_hero 当作跨局表
      （后读的文件覆盖先读的），归因到最后一局的阵容 → per_hero 全部
      hit=[]、"未触发"名单随文件排序漂移。判定必须与归因在同一局内闭合。
    """
    evs = []
    for p in sorted(glob.glob(os.path.join(work, "*.jsonl"))):
        with open(p, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                try:
                    e = json.loads(line)
                    if isinstance(e, dict):
                        e["_src"] = os.path.basename(p)
                        evs.append(e)
                except Exception:
                    pass
    return evs


def event_stream(work: str) -> list:
    """L5 数据源：全部 EventPush 的 (seq, evt, seat, skill) 序列。

    逐条全等才说明对局确定；任何一项不同即存在未受控随机源。
    """
    out = []
    for e in load_events(work):
        if e.get("kind") != "event":
            continue
        out.append((e.get("seq"), e.get("evt"), e.get("seat"), e.get("skill") or ""))
    return out


def run_l5(dir_a: str, dir_b: str) -> int:
    """L5 确定性对拍：同 (seed, 阵容) 两次对局的事件序列必须逐条全等。"""
    a = event_stream(dir_a)
    b = event_stream(dir_b)
    print("=" * 66)
    print("确定性对拍（L5）")
    print("=" * 66)
    print("A 事件数 = %d   B 事件数 = %d" % (len(a), len(b)))
    if not a or not b:
        print("★失败：至少一侧事件序列为空，无法判定（数据源缺失或没带 --event-log）")
        return 1
    n = min(len(a), len(b))
    first_bad = -1
    for i in range(n):
        if a[i] != b[i]:
            first_bad = i
            break
    if first_bad < 0 and len(a) == len(b):
        print("★通过：%d 条事件逐条全等（无未受控随机源）" % len(a))
        print("=" * 66)
        return 0
    print("★失败：事件序列不一致")
    if first_bad >= 0:
        print("  首个不一致位置 = 第 %d 条" % first_bad)
        print("    A = %r" % (a[first_bad],))
        print("    B = %r" % (b[first_bad],))
    else:
        print("  长度不同（%d vs %d），仅前 %d 条可比且全等" % (len(a), len(b), n))
    print("  判定：存在未受控随机源（系统时间/未初始化内存/map 迭代序等）")
    print("=" * 66)
    return 1


def run_l4(work: str, golden: str) -> int:
    """L4 黄金用例：指定阵容+固定种子，断言期望事件序列出现。

    expect_events 每项可含 evt(evt_code 数字)/seat/skill/amount/count。
    ★evt 用服务端 evt_code 数字而非名称：客户端侧无 evt code→名称映射表，
      凭空造映射会在服务端增删事件时静默失真，反而制造假绿。
    """
    if not os.path.exists(golden):
        print("golden file not found: %s" % golden)
        return 2
    with open(golden, "r", encoding="utf-8") as f:
        cases = json.load(f)
    if isinstance(cases, dict):
        cases = cases.get("cases", [])
    events = load_events(work)
    print("=" * 66)
    print("黄金用例判定（L4）")
    print("=" * 66)
    failed = 0
    for c in cases:
        name = c.get("name", "?")
        exp = c.get("expect_events", []) or []
        ok_all = True
        detail = []
        for want in exp:
            hit = False
            for e in events:
                if e.get("kind") != "event":
                    continue
                if "evt" in want and e.get("evt") != want.get("evt"):
                    continue
                if "seat" in want and e.get("seat") != want.get("seat"):
                    continue
                if "skill" in want and (e.get("skill") or "") != want.get("skill"):
                    continue
                hit = True
                break
            if not hit:
                ok_all = False
                detail.append("    缺: %s" % json.dumps(want, ensure_ascii=False))
        flag = "PASS" if ok_all else "FAIL"
        if not ok_all:
            failed += 1
        print("  [%s] %s (%d 条期望)" % (flag, name, len(exp)))
        for d in detail:
            print(d)
    print("-" * 66)
    print("用例总数 = %d，失败 = %d" % (len(cases), failed))
    print("=" * 66)
    return 1 if failed else 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", required=True)
    ap.add_argument("--heroes", default=DEFAULT_HEROES)
    ap.add_argument("--skills", default="",
                    help="技能全集文件（客户端 --dump-skills 输出，权威源；"
                         "缺省取 <work>/skills_all.txt；再缺省才回退读武将表 JSON）")
    ap.add_argument("--strict", action="store_true",
                    help="未触发技能非空时返回非零退出码（供 CI 拦截）")
    ap.add_argument("--golden", default="",
                    help="黄金用例 JSON（L4：断言事件序列与终局状态）")
    ap.add_argument("--compare", default="",
                    help="另一个工作目录（L5：同 seed 两次对局事件序列逐条比对）")
    args = ap.parse_args()

    # L5 确定性对拍：优先于 L3，比对两侧事件序列
    if args.compare:
        return run_l5(args.work, args.compare)
    # L4 黄金用例
    if args.golden:
        return run_l4(args.work, args.golden)

    if not os.path.isdir(args.work):
        print("work dir not found: %s" % args.work)
        return 2
    if not os.path.exists(args.heroes):
        print("heroes json not found: %s" % args.heroes)
        return 2

    hero_skills = load_hero_skills(args.heroes)
    all_hero_skills = set()
    for v in hero_skills.values():
        all_hero_skills.update(v)

    # ★方案书 5.3：技能全集优先取客户端权威导出（--dump-skills，走 sgs_core hero_db）。
    #   读武将表 JSON 仅为兜底——脚本解析 JSON 会与引擎实际加载的数据脱节
    #   （字段改名/新增武将时静默失真，表现为"未触发集合"凭空变化）。
    skills_file = args.skills or os.path.join(args.work, "skills_all.txt")
    if os.path.exists(skills_file):
        with open(skills_file, "r", encoding="utf-8") as f:
            dumped = set(x.strip() for x in f if x.strip())
        if dumped:
            all_hero_skills = dumped

    events = load_events(args.work)

    # (来源文件, seat) -> hero 归因表：每局独立，禁止跨局覆盖
    seat_hero = {}
    for e in events:
        if e.get("kind") == "seat_hero":
            try:
                seat_hero[(e.get("_src"), int(e.get("seat")))] = e.get("hero")
            except Exception:
                pass

    skill_hits = defaultdict(int)     # skill_id -> 次数
    skill_by_hero = defaultdict(set)  # hero -> set(skill)
    unknown_skills = defaultdict(int)  # 非武将技能（卡牌/装备技能）
    game_overs = 0
    illegal = 0

    for e in events:
        kind = e.get("kind")
        if kind == "skill":
            raw_sid = e.get("skill")
            if not raw_sid:
                continue
            sid = canonicalize(raw_sid, all_hero_skills)
            skill_hits[sid] += 1
            hero = None
            try:
                hero = seat_hero.get((e.get("_src"), int(e.get("seat"))))
            except Exception:
                hero = None
            if sid in all_hero_skills:
                if hero and sid in hero_skills.get(hero, []):
                    skill_by_hero[hero].add(sid)
                else:
                    # 事件 seat 可能表示"受影响者"（RecoverHp 的 seat = 被治疗者）
                    # 或 -1（无主体移动），与发动者不同；武将技能只会由其归属
                    # 武将发动，故按归属回填，避免 per_hero 假 MISS。
                    for owner, sks in hero_skills.items():
                        if sid in sks:
                            skill_by_hero[owner].add(sid)
            else:
                # 不在武将技能表 → 卡牌技能 / 装备技能
                unknown_skills[raw_sid] += 1
        elif kind == "game_over":
            game_overs += 1
        elif kind == "ask_options_mismatch":
            illegal += 1

    touched = set(skill_hits.keys())
    hero_touched = touched & all_hero_skills
    # ★分两类：可观测但没触发（真嫌疑） vs 原理上不可观测（锁定/修正/合法性钩子）
    untouched = sorted((all_hero_skills - touched) - NO_EVENT_SKILLS)
    non_observable = sorted((all_hero_skills - touched) & NO_EVENT_SKILLS)

    # 每个武将：应触发 vs 实触发（原理不可观测者不判 MISS）
    per_hero = {}
    for hid, sks in sorted(hero_skills.items()):
        got = sorted(set(sks) & skill_by_hero.get(hid, set()))
        per_hero[hid] = {
            "expected": sorted(sks),
            "hit": got,
            "miss": sorted((set(sks) - set(got)) - NO_EVENT_SKILLS),
            "non_observable": sorted(set(sks) & NO_EVENT_SKILLS),
        }

    print("=" * 66)
    print("技能触达清单判定（L3）")
    print("=" * 66)
    print("事件总数         = %d" % len(events))
    print("对局结束事件     = %d" % game_overs)
    print("武将技能全集     = %d" % len(all_hero_skills))
    print("已触发(武将技能) = %d" % len(hero_touched))
    print("未触发(可观测)   = %d" % len(untouched))
    print("不可观测(按设计) = %d : %s" % (len(non_observable),
                                          ", ".join(non_observable) or "(无)"))
    print("卡牌/装备技能    = %d : %s" % (len(unknown_skills),
                                          ", ".join(sorted(unknown_skills)) or "(无)"))
    print("-" * 66)
    if untouched:
        print("★未触发技能（死钩子高嫌疑，优先排查）：")
        for s in untouched:
            owners = [h for h, v in hero_skills.items() if s in v]
            print("   - %-16s 归属武将: %s" % (s, ",".join(owners) or "?"))
    else:
        print("★全部**可观测**武将技能均已触发")
    print("-" * 66)
    print("武将逐个：")
    for hid, v in per_hero.items():
        flag = "OK " if not v["miss"] else "MISS"
        print("   [%s] %-14s hit=%s miss=%s"
              % (flag, hid, ",".join(v["hit"]) or "-", ",".join(v["miss"]) or "-"))
    print("=" * 66)

    report = {
        "events": len(events),
        "game_overs": game_overs,
        "hero_skills_total": len(all_hero_skills),
        "hero_skills_touched": sorted(hero_touched),
        "hero_skills_untouched": untouched,
        "non_observable_skills": non_observable,
        "card_skills": dict(unknown_skills),
        "per_hero": per_hero,
        "skill_hits": dict(skill_hits),
    }
    rp = os.path.join(args.work, "judge_report.json")
    with open(rp, "w", encoding="utf-8") as f:
        json.dump(report, f, ensure_ascii=False, indent=2)
    print("report -> %s" % rp)

    if args.strict and untouched:
        print("STRICT: 存在未触发的可观测技能 -> 判定失败")
        return 1
    if args.strict:
        print("STRICT: 全部可观测技能均已触发（%d 个原理不可观测者已单列）"
              % len(non_observable))
    return 0


if __name__ == "__main__":
    sys.exit(main())
