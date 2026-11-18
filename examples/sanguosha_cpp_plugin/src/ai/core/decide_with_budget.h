// src/ai/core/decide_with_budget.h —— 单次决策的 25ms 预算与三级降级（方案书 9.3）
//
// ★为什么单独成文件（单一实现原则）：
//   25ms 预算 + 三级降级 + 异常兜底这段逻辑被**两个调用方**共用——
//     ① `src/ai/seat/ai_runtime.cpp`（在线人机房/托管，SDK 层，负责日志）
//     ② `src/ai/core/sim_game.cpp`（离线压测 sgs_sim，纯逻辑层）
//   若各写一份必然漂移，而"漂移"在黑盒测试里**测不出来**（两边行为都合法，
//   只是不一样），因此必须收敛成同一份实现（与 conservative.cpp 同一原则）。
//
// ★C ABI 异常红线（2.5 第 9 条 / 9.7 第 7 条）：本函数**绝不抛任何异常**。
//   异常一旦穿过 room strand 的 C 边界，框架侧无 catch → std::terminate
//   → 服务端进程整体退出，且 core 里看不到业务日志。
//
// ★降级链路（9.3 骨架原样实现）：
//   ① pve 档（lookahead=1、use_active_skills=true）
//   ② decider 内部按 deadline 逐步降级；抛 DecisionTimeout → 用"从现在起"的
//      宽限窗口重跑 trustee 档（★原样传入已过期的 deadline 会立即再抛）
//   ③ trustee 档仍超时 → 返回空 Answer（由 run_timeout_default 走该 Ask 的默认行为）

#ifndef SGS_PLUGIN_AI_CORE_DECIDE_WITH_BUDGET_H
#define SGS_PLUGIN_AI_CORE_DECIDE_WITH_BUDGET_H

#include <cstdint>

#include "ai/core/decider.h"

namespace sgs_ai {

struct DecideOutcome {
    sgs::AnswerPayload ans;
    std::int64_t elapsed_us = 0;   // 本次决策实测耗时（微秒）
    bool         degraded   = false;  // 是否触发过降级（超时 或 超预算硬保护）
    bool         timeout    = false;  // decider 是否抛过 DecisionTimeout
    bool         hard_cut   = false;  // 是否走了"超预算硬切 trustee"这条硬保护
};

// trustee 档兜底的宽限窗口（ms）：保守档无枚举无前瞻，5ms 足够。
constexpr std::int32_t kTrusteeGraceMs = 5;

// ★唯一实现：pve/trustee 两个 decider 实例由调用方持有并传入
//   （9.3：★两个 decider 实例——ai_decider_ 走 pve 档，trustee_decider_ 恒 trustee 档）。
// use_trustee_profile=true 时（托管座位）跳过 primary_profile，直接走 trustee 档。
// primary_profile 一般传 kProfilePve（在线）或 kProfileTest（离线压测，带决策日志）。
DecideOutcome decide_with_budget(AiDecider& pve_decider,
                                 AiDecider& trustee_decider,
                                 bool use_trustee_profile,
                                 const Profile& primary_profile,
                                 const sgs::GameState& view,
                                 const sgs::AskContext& ask,
                                 std::int32_t budget_ms,
                                 const sgs::Engine* eng = nullptr);

}  // namespace sgs_ai

#endif  // SGS_PLUGIN_AI_CORE_DECIDE_WITH_BUDGET_H
