// src/ai/core/sim_game.cpp —— 离线单局驱动实现（方案书 9.3 sgs_sim，S6a）
//
// ★驱动方式与在线完全一致：经 Engine 的**公开管线**（start / step /
//   inject_answer / inject_hero_pick），AI 决策经 `decide_with_budget` 的
//   同一份降级实现。离线结论因此对线上有效（9.8 S6a 的千局压测即依赖这点）。
//
// ★本文件只依赖 sgs_core + src/ai/core，不含任何 galaxy/框架头文件。

#include "ai/core/sim_game.h"

#include <cstdio>
#include <string>
#include <vector>

#include "ai/core/decide_with_budget.h"
#include "sgs/card_db.h"
#include "sgs/engine.h"
#include "sgs/game_state.h"
#include "sgs/hero_db.h"
#include "sgs/imode_rules.h"
#include "sgs/rng.h"

namespace sgs_ai {
namespace {
// ★把 AskContext 转成"人能读"的标识，供 rejected / deadloop 诊断使用。
//   只读取 POD 字段，不改任何判定逻辑（不是测试代码，是工具可观测性）。
std::string describe_ask_(const sgs::AskContext& a) {
    const char* tn = "ASK_?";
    const sgs::AskTypeNameEntry* m = sgs::ask_type_name_map();
    for (int i = 0; i < sgs::ask_type_name_map_size(); ++i) {
        if (m[i].value == static_cast<std::uint16_t>(a.ask_type)) { tn = m[i].name; break; }
    }
    std::string s = "(seat=" + std::to_string(a.decider_seat) + " " + tn;
    if (!a.prompt.empty()) s += " prompt=" + a.prompt;
    s += " ncard=" + std::to_string(a.option_cards.size());
    s += " nopt=" + std::to_string(a.option_targets.size());
    s += " nidx=" + std::to_string(a.option_ids.size());
    s += " min=" + std::to_string(a.min_choose);
    s += " tmin=" + std::to_string(a.target_min);
    s += " tmax=" + std::to_string(a.target_max) + ")";
    return s;
}
}  // namespace

namespace {

// 9.2 AI 座位命名（希腊字母序列，24 个）。离线全 AI 局仍按座位下标命名，
// 便于与在线人机房的座位表对拍（在线：下标 0 = 真人，1..N-1 = Alpha..）。
const char* const kGreekNames[24] = {
    "Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta", "Eta", "Theta",
    "Iota", "Kappa", "Lambda", "Mu", "Nu", "Xi", "Omicron", "Pi",
    "Rho", "Sigma", "Tau", "Upsilon", "Phi", "Chi", "Psi", "Omega"
};

std::string seat_name(int i) {
    if (i < 0) return std::string("AI");
    return kGreekNames[i % 24];
}

}  // namespace

const Profile& sim_profile_of(int id) {
    switch (id) {
        case 1:  return kProfileTrustee;
        case 2:  return kProfileTest;
        default: return kProfilePve;
    }
}

bool sim_load_data(const std::string& cards_json, const std::string& heroes_json,
                   std::string* err) {
    std::string e1, e2;
    const bool cok = sgs::load_card_db(cards_json, &e1);
    const bool hok = sgs::load_hero_db(heroes_json, &e2);
    if (cok && hok) {
        sgs::init_game_data();
        return true;
    }
    if (err != nullptr) {
        *err = std::string("cards=") + (cok ? "ok" : e1) + " heroes=" + (hok ? "ok" : e2);
    }
    return false;
}

SimResult run_one_game(const AiWeights& weights, const CooperationTable& coop,
                       const SimOptions& opt) {
    SimResult r;
    try {
        sgs::GameConfig cfg;
        cfg.mode_id = "identity_normal";      // 离线压测只跑身份局（S6 唯一模式）
        cfg.seat_count = opt.seats;
        cfg.hero_pick_lord_choice = 3;
        cfg.max_rounds = opt.max_rounds;   // ★S6 回合上限（与在线同口径）

        sgs::XorShift128Plus rng(opt.seed != 0 ? opt.seed : 1);
        std::unique_ptr<sgs::IModeRules> rules =
            sgs::make_mode_rules(cfg.mode_id, cfg.hero_pick_lord_choice, cfg.identity_table);
        sgs::Engine engine(cfg, rng, std::move(rules));

        std::uint64_t seq = 0;
        engine.set_seq_allocator([&seq]() -> std::uint64_t { return ++seq; });

        // 事件监听：①喂给 decider 做身份行为累积（9.3 ①）；②收集能力触达清单
        AiDecider pve_decider(weights, coop);
        AiDecider trustee_decider(weights, coop);
        std::vector<std::string>* touched = opt.collect_touch ? &r.touched : nullptr;
        engine.set_event_listener([&](const sgs::GameEvent& e) {
            pve_decider.observe_event(e);
            trustee_decider.observe_event(e);
            if (touched == nullptr) return;
            if (!e.skill_id.empty()) touched->push_back("skill:" + e.skill_id);
            if (!e.reason.empty()) touched->push_back("reason:" + e.reason);
        });

        std::vector<sgs::SeatInput> inputs;
        inputs.reserve(static_cast<std::size_t>(opt.seats));
        for (int i = 0; i < opt.seats; ++i) {
            sgs::SeatInput si;
            si.player_id = 0;                 // AI 座位 player_id = 0（9.7 第 1 条）
            si.is_ai = true;
            si.nickname = seat_name(i);
            inputs.push_back(si);
        }
        engine.start(inputs);
        if (engine.start_failed()) {
            r.error = "engine start failed: " + engine.last_error();
            return r;
        }
        const Profile& prof = sim_profile_of(opt.profile);
        const bool use_trustee = (opt.profile == 1);

        int steps = 0;
        while (steps < opt.max_steps) {
            ++steps;
            const sgs::StepResult sr = engine.step();
            if (sr == sgs::StepResult::GAME_OVER) { r.finished = true; break; }
            if (sr == sgs::StepResult::HERO_PICK) {
                // ★先拷贝待选座位——inject_hero_pick 会擦除 hero_pick_pending_
                const std::vector<int> pending = engine.hero_pick_pending();
                bool hp_failed = false;
                for (const int seat : pending) {
                    const auto& all = engine.hero_candidates();
                    const auto it = all.find(seat);
                    if (it == all.end() || it->second.empty()) {
                        // ★同上：候选为空的座位永远选不了将 → HERO_PICK 空转死循环。
                        r.error = "hero candidates empty (seat=" + std::to_string(seat) + ")";
                        hp_failed = true;
                        break;
                    }
                    const sgs::GameState view = engine.state().view_for(seat);
                    std::string id;
                    // ★8.13-L5 合法随机走子器：选将也是"合法动作"之一，必须随机。
                    //   修复前 random 档**只随机了技能应答**，选将仍走 AI 评分
                    //   （pick_hero 是确定性的、且偏向高技能数/4血武将）→
                    //   1000 局里永远是同一小批武将上场，8 个技能（克己/洛神/
                    //   观星/结姻/枭姬/反间/反馈/妄尊）**因为拥有者从未被选中**
                    //   而一次都没触发。这不是"需特定局面"，是走子器不完整。
                    if (opt.skill_yes_rate > 0.0 && !it->second.empty()) {
                        id = it->second[static_cast<std::size_t>(
                            rng.next_u64() % it->second.size())];
                    } else if (use_trustee) {
                        // ★trustee 档（9.6 保守档）：选将也走"候选首位"，
                        //   与 S5 简版行为一致，便于同 seed 对拍。
                        id = it->second.front();
                    } else {
                        try {
                            id = pve_decider.pick_hero(view, it->second);
                        } catch (const std::exception&) {
                            id.clear();
                        }
                    }
                    if (id.empty()) id = it->second.front();     // 兜底：候选首位
                    if (!engine.inject_hero_pick(seat, id)) {
                        // ★S6 千局压测（第四轮）：修复前只记 error 却**继续循环**。
                        //   该座位永远留在 hero_pick_pending_ 里 → step() 每拍都返回
                        //   HERO_PICK（且 HERO_PICK 不进 pending_stack_，top_ask() 恒
                        //   为 nullptr）→ 空转到 max_steps → 表现为
                        //   "deadloop without pending ask"，且**无任何 ERROR**。
                        //   立即跳出，让真实原因（seat/id/候选数）可见。
                        r.error = "hero pick rejected (seat=" + std::to_string(seat) +
                                  " id=" + id + " ncand=" +
                                  std::to_string(it->second.size()) + ")";
                        hp_failed = true;
                        break;
                    }
                }
                // ★选将失败必须**跳出主循环**（continue 会让 step() 再次返回
                //   HERO_PICK，空转到 max_steps，把真实原因淹没在 deadloop 里）
                if (hp_failed) break;
                continue;
            }
            if (sr == sgs::StepResult::NEED_ANSWER) {
                const sgs::PendingAsk* pa = engine.top_ask();
                if (pa == nullptr) { r.error = "NEED_ANSWER with empty pending stack"; break; }
                const int seat = pa->ctx.decider_seat;
                // ★8.13-L5 合法随机走子器（--profile random）：
                //   "是否发动技能"是**唯一**会显著改变能力触达面的决策维度——
                //   AI 按评分可能永远不发动某些技能，导致能力触达清单里技能恒为 0，
                //   覆盖率验证形同虚设。这里按概率随机答"是"，让技能真正被执行。
                //   ★随机源用引擎同一条 RNG（已播种），故同 seed 仍可复现（L4 不受影响）。
                if (opt.skill_yes_rate > 0.0
                    && (pa->ctx.ask_type == sgs::AskType::YES_NO
                        || pa->ctx.ask_type == sgs::AskType::USE_SKILL)) {
                    sgs::AnswerPayload ra;
                    const double roll = static_cast<double>(rng.next_u64() % 1000000) / 1000000.0;
                    if (roll < opt.skill_yes_rate) {
                        if (pa->ctx.ask_type == sgs::AskType::USE_SKILL
                            && !pa->ctx.option_skill_ids.empty()) {
                            const std::size_t pick = static_cast<std::size_t>(
                                rng.next_u64() % pa->ctx.option_skill_ids.size());
                            ra.chosen_indices.push_back(static_cast<uint32_t>(pick));
                        } else {
                            ra.chosen_indices.push_back(0);   // YES_NO：[0]=是
                        }
                    }
                    ++r.decisions;
                    ++r.yesno_asks;
                    // ★skill_yes 只统计**真的答了"是"**的次数。
                    //   修复前把"答否"也计进去（空答案引擎必然接受），
                    //   于是 skill_yes 恒等于 yesno（实测 32214/32214），
                    //   看起来"全被接受"，实际约一半是答否 —— 该数因此无诊断价值。
                    const bool answered_yes = !ra.chosen_indices.empty();
                    if (engine.inject_answer(seat, ra)) {
                        if (!answered_yes) continue;          // 答否：不计入技能触达
                        ++r.skill_yes;
                        // ★接受即记触达：这次询问的技能**确实进入了执行链路**。
                        //   仅靠事件里的 stamp_skill_id 不够——若某个技能的执行
                        //   路径不产生带 skill_id 的事件，就会漏记、被误判为"未触达"。
                        if (touched != nullptr) {
                            const std::string sid =
                                (pa->ctx.ask_type == sgs::AskType::USE_SKILL
                                 && !pa->ctx.option_skill_ids.empty())
                                    ? pa->ctx.option_skill_ids[static_cast<std::size_t>(
                                          ra.chosen_indices.front())]
                                    : std::string(pa->ctx.prompt);
                            // ★sid 为空时也要留下痕迹：否则"触达清单里没有 skill"
                            //   无法区分是"没触发"还是"询问没带技能标识"。
                            if (!sid.empty()) touched->push_back("skill:" + sid);
                            else touched->push_back("skill:?empty");
                        }
                        continue;
                    }
                    // 走到这里 = 随机答案被引擎拒绝：退回 AI 评分路径
                    ++r.skill_yes_rej;
                    {
                        // ★这是走子器的试探，不是产品缺陷，故不记 r.rejected
                        const sgs::GameState view = engine.state().view_for(seat);
                        const DecideOutcome oc = decide_with_budget(
                            pve_decider, trustee_decider, use_trustee, prof, view,
                            pa->ctx, opt.budget_ms, &engine);
                        if (!engine.inject_answer(seat, oc.ans)) {
                            r.error = "inject_answer rejected (random+ai fallback) "
                                      + describe_ask_(pa->ctx);
                            r.rejected = true;
                            break;
                        }
                    }
                    continue;
                }
                const sgs::GameState view = engine.state().view_for(seat);
                const DecideOutcome oc = decide_with_budget(
                    pve_decider, trustee_decider, use_trustee, prof, view, pa->ctx,
                    opt.budget_ms, &engine);
                ++r.decisions;
                if (oc.timeout) ++r.timeouts;
                if (oc.degraded) ++r.degraded;
                r.sum_us += oc.elapsed_us;
                if (oc.elapsed_us > r.max_us) r.max_us = oc.elapsed_us;
                {
                    std::size_t bucket = static_cast<std::size_t>(
                        oc.elapsed_us < 0 ? 0 : oc.elapsed_us / 1000);
                    if (bucket > 255) bucket = 255;
                    r.hist_ms[bucket] += 1;
                }
                if (!engine.inject_answer(seat, oc.ans)) {
                    // ★Answer 被拒的兜底（与会话层同口径）：用空 Answer 再试一次，
                    //   仍失败则记录并跳出——绝不静默继续（会把死循环误判为正常）。
                    // ★S6 测试反馈：原 error 只写 seat，千局压测跑完只看到一个
                    //   rejected 计数，**无从知道是哪个交互被拒**。
                    //   带上 ask_type 与 prompt 后可直接定位到具体牌/技能。
                    const std::string who = describe_ask_(pa->ctx);
                    // ★把"被拒的答案"也 dump 出来：只看 Ask 不知道 AI 到底答了什么。
                    // ★补上"答了哪张牌 / 哪个目标"：否则只看数量仍无法定位。
                    std::string ans_dump = " [ans nc=" +
                        std::to_string(oc.ans.chosen_cards.size()) +
                        " nt=" + std::to_string(oc.ans.chosen_targets.size()) +
                        " ni=" + std::to_string(oc.ans.chosen_indices.size()) +
                        " skill=" + (oc.ans.chosen_skill.empty() ? std::string("-")
                                                                 : oc.ans.chosen_skill);
                    if (!oc.ans.chosen_cards.empty()) {
                        if (const sgs::CardSpec* csp = sgs::card_spec(oc.ans.chosen_cards.front()))
                            ans_dump += " card=" + std::string(csp->code);
                    }
                    ans_dump += " tgts=";
                    for (int t : oc.ans.chosen_targets) ans_dump += std::to_string(t) + ",";
                    ans_dump += "]";
                    if (!engine.inject_answer(seat,
                            sgs_ai::AiDecider::minimal_valid_answer(pa->ctx))) {
                        r.rejected = true;
                        r.error = "answer rejected twice " + who + ans_dump;
                        break;
                    }
                    r.rejected = true;
                    if (r.error.empty()) r.error = "answer rejected " + who + ans_dump;
                }
                continue;
            }
            // CONTINUE：继续推进
        }
        if (!r.finished && steps >= opt.max_steps) {
            r.deadloop = true;
            // ★S6 测试反馈：deadloop 只给个计数同样无法定位。记录"卡在哪个 Ask 上"
            //   （step 预算耗尽时引擎多半正挂在这个 Ask 上反复重试）。
            // ★S6 千局压测（第四轮）：只报"无 pending ask"无法定位，
            //   故把引擎关键状态一并 dump 出来（选将期 / 阶段 / 回合 / 存活数）。
            std::string st = " phase=" + std::to_string(
                static_cast<int>(engine.state().data_.current_phase));
            st += " round=" + std::to_string(engine.state().data_.round_no);
            st += " hero_pending=" + std::to_string(engine.hero_pick_pending().size());
            {
                int alive = 0;
                for (const auto& p : engine.state().data_.players)
                    if (p.alive) ++alive;
                st += " alive=" + std::to_string(alive) +
                      "/" + std::to_string(engine.state().data_.players.size());
            }
            if (const sgs::PendingAsk* lp = engine.top_ask())
                r.error = "deadloop at " + describe_ask_(lp->ctx) +
                          " steps=" + std::to_string(steps) + st;
            else
                r.error = "deadloop without pending ask steps=" + std::to_string(steps) + st;
        }

        r.steps = steps;
        r.rounds = engine.state().data_.round_no;
        r.winner_seat = engine.winner_seat();
        r.winner_side = static_cast<int>(engine.winner_side());
        r.final_fp = engine.state().fingerprint64();
        if (opt.collect_log) r.log = pve_decider.decision_log();
        if (!r.finished && r.error.empty()) r.error = "not finished";
        return r;
    } catch (const std::exception& e) {
        r.error = std::string("exception: ") + e.what();
        return r;
    } catch (...) {
        r.error = "unknown exception";
        return r;
    }
}

}  // namespace sgs_ai
