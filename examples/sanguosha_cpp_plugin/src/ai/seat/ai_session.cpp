// src/ai/seat/ai_session.cpp —— 单场对局的 AI 实例实现（方案书 9.1 / 9.3）

#include "ai/seat/ai_session.h"

#include <string>
#include <vector>

#include "ai/core/decide_with_budget.h"   // ★25ms 降级唯一实现（与 sgs_sim 共用）
#include "plugin_internal.hpp"

namespace sgs_ai {

AiSession::AiSession(const AiWeights& weights, const CooperationTable& coop,
                     std::int32_t budget_ms)
    : budget_ms_((budget_ms > 0) ? budget_ms : 25) {
    // ★两个 decider 实例（9.3）：pve 档与 trustee 档共用同一份权重与配合库，
    //   避免为每档各构造一份数据；但**状态各自独立**（身份累积互不干扰）。
    pve_decider_.reset(new AiDecider(weights, coop));
    trustee_decider_.reset(new AiDecider(weights, coop));
}

sgs::AnswerPayload AiSession::tick(int seat, bool trustee,
                                   const sgs::GameState& view,
                                   const sgs::AskContext& ctx,
                                   const sgs::Engine* eng) {
    try {
        if (!pve_decider_ || !trustee_decider_) return conservative_answer(ctx, view, eng);
        const DecideOutcome oc = decide_with_budget(
            *pve_decider_, *trustee_decider_, trustee, kProfilePve, view, ctx,
            budget_ms_, eng);

        stats_.decisions += 1;
        stats_.sum_us    += oc.elapsed_us;
        if (oc.elapsed_us > stats_.max_us) stats_.max_us = oc.elapsed_us;
        if (oc.timeout)  stats_.timeouts += 1;
        if (oc.degraded) stats_.degraded += 1;

        // ★超过预算 80% 记 WARN（黑盒测试据此断言"降级路径被触发过"）。
        //   框架 log 只有 (level, message) 两个参数，故用插件层 log_warn 变参封装。
        if (oc.elapsed_us > static_cast<std::int64_t>(budget_ms_) * 800) {
            sgs_plugin::log_warn("[ai] decide seat=%d elapsed=%lldus (degraded)",
                                 seat, static_cast<long long>(oc.elapsed_us));
        }
        return oc.ans;
    } catch (const std::exception& e) {
        sgs_plugin::log_error("[ai] session tick exception (seat=%d): %s — fallback conservative",
                              seat, e.what());
        return conservative_answer(ctx, view, eng);
    } catch (...) {
        sgs_plugin::log_error("[ai] session tick unknown exception (seat=%d) — fallback conservative",
                              seat);
        return conservative_answer(ctx, view, eng);
    }
}

std::string AiSession::pick_hero(int seat, const sgs::GameState& view,
                                 const std::vector<std::string>& candidates) {
    if (candidates.empty()) return std::string();
    if (!pve_decider_) return candidates.front();
    try {
        const std::string id = pve_decider_->pick_hero(view, candidates);
        if (id.empty()) return candidates.front();
        // ★必须回传候选池内的 id（引擎按候选池校验），不在池内则回退首位
        for (const auto& c : candidates) {
            if (c == id) return id;
        }
        return candidates.front();
    } catch (const std::exception& e) {
        sgs_plugin::log_error("[ai] pick_hero exception (seat=%d): %s", seat, e.what());
        return candidates.front();
    } catch (...) {
        sgs_plugin::log_error("[ai] pick_hero unknown exception (seat=%d)", seat);
        return candidates.front();
    }
}

void AiSession::observe_event(const sgs::GameEvent& e) {
    if (pve_decider_) pve_decider_->observe_event(e);
    if (trustee_decider_) trustee_decider_->observe_event(e);
}

}  // namespace sgs_ai
