// src/ai/core/decide_with_budget.cpp —— 25ms 预算与三级降级的唯一实现（方案书 9.3）
//
// 详见 decide_with_budget.h 的"为什么单独成文件"。本文件不得出现任何
// galaxy/框架头文件——它同时被在线 SDK 层与离线 sgs_sim 链接。

#include "ai/core/decide_with_budget.h"

#include <chrono>

#include "ai/core/decider.h"

namespace sgs_ai {

using sgs::AnswerPayload;

DecideOutcome decide_with_budget(AiDecider& pve_decider,
                                 AiDecider& trustee_decider,
                                 bool use_trustee_profile,
                                 const Profile& primary_profile,
                                 const sgs::GameState& view,
                                 const sgs::AskContext& ask,
                                 std::int32_t budget_ms,
                                 const sgs::Engine* eng) {
    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();
    DecideOutcome out;
    // ★S6 测试反馈修复：原写法 `(budget_ms > 0) ? budget_ms : 25` 会把 **0 也当成
    //   非法值**并回退成 25ms。后果是压测里**没有任何办法**制造超时：
    //   实测 AI 决策是微秒级（avg≈4~7us、p95=500us），1ms 预算都绰绰有余，
    //   于是降级分支（超时 → 5ms 宽限切 trustee → 仍超时则空 Answer）
    //   **一次都不会执行**，9.7 第 4 条形同没验收。
    //   改为 0 是合法值（预算 0 = 必须降级），仅负数回退默认 25ms。
    const std::int32_t budget = (budget_ms >= 0) ? budget_ms : 25;

    // ★最外层兜底：任何异常（含非 std::exception）都在此收敛，绝不逃逸到 C ABI。
    try {
        AnswerPayload ans;
        if (use_trustee_profile) {
            // 托管座位（9.6）：恒走保守档，不做 pve 档尝试
            try {
                ans = trustee_decider.decide(view, ask,
                                             t0 + std::chrono::milliseconds(budget),
                                             kProfileTrustee, eng);
            } catch (const DecisionTimeout&) {
                out.timeout = true;
                out.degraded = true;
                // ★最小合法 Answer（空 Answer 会被 min_choose>0 的 Ask 拒绝）
                ans = AiDecider::minimal_valid_answer(ask);
            }
        } else {
            try {
                ans = pve_decider.decide(view, ask,
                                         t0 + std::chrono::milliseconds(budget),
                                         primary_profile, eng);
            } catch (const DecisionTimeout&) {
                out.timeout = true;
                out.degraded = true;
                // ★降级调用必须**重新给 deadline 并再包一层 try/catch**：
                //   此处 `t0 + budget` 很可能已经过去（正是它触发了上一次超时），
                //   若原样传入，trustee_decider 会在入口检查时**立即再抛**；
                //   而这一句若不在 try 块内，异常会逃出 tick_ai → 逃出 on_tick →
                //   穿过 room strand 的 C ABI 边界 → **进程终止**（2.5 第 9 条）。
                //   ★S6 四轮精审修复：降级调用**漏传了 eng**（主调用传了、降级没传）。
                //     保守档内部 `sgs::Query q(st, nullptr)` → 需要引擎的
                //     LegalityHook（【同疾】）被**放行** → 引擎判该 Answer 非法
                //     → **rejected**。这正是 decider.h 与 trustee.h 反复强调的
                //     同一根因，只是修主路径时漏了降级路径（预算 0 压测必现）。
                try {
                    ans = trustee_decider.decide(
                        view, ask,
                        clock::now() + std::chrono::milliseconds(kTrusteeGraceMs),
                        kProfileTrustee, eng);
                } catch (const DecisionTimeout&) {
                    ans = AiDecider::minimal_valid_answer(ask);
                }
            }
        }

        const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    clock::now() - t0).count();
        out.elapsed_us = static_cast<std::int64_t>(elapsed_us);

        // 硬保护：即使 decider 未抛超时异常，超过预算一律降级（防止死循环）
        const std::int64_t budget_us = static_cast<std::int64_t>(budget) * 1000;
        // ★`>=` 而非 `>`：budget=0 时 elapsed_us 恰为 0（决策极快）也要判定超时，
        //   否则"预算 0 必降级"的语义不成立。`!out.degraded` 避免与上面的
        //   DecisionTimeout 路径重复降级（两次结果一致，白白多算一次 trustee）。
        if (!out.degraded && out.elapsed_us >= budget_us) {
            out.degraded = true;
            out.hard_cut = true;
            // ★S6 四轮精审修复：同上，硬保护分支同样漏传 eng。
            try {
                ans = trustee_decider.decide(
                    view, ask,
                    clock::now() + std::chrono::milliseconds(kTrusteeGraceMs),
                    kProfileTrustee, eng);
            } catch (const DecisionTimeout&) {
                ans = AiDecider::minimal_valid_answer(ask);
            }
        }
        out.ans = ans;
        return out;
    } catch (const std::exception&) {
        // ★异常路径也必须给出合法返回（绝不重抛）。
        //   ★同样不能用空 Answer：min_choose>0 的 Ask 会拒掉它。
        out.degraded = true;
        out.ans = AiDecider::minimal_valid_answer(ask);
        const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    clock::now() - t0).count();
        out.elapsed_us = static_cast<std::int64_t>(elapsed_us);
        return out;
    } catch (...) {
        out.degraded = true;
        out.ans = AiDecider::minimal_valid_answer(ask);
        const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    clock::now() - t0).count();
        out.elapsed_us = static_cast<std::int64_t>(elapsed_us);
        return out;
    }
}

}  // namespace sgs_ai
