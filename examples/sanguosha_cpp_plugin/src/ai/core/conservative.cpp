// src/ai/core/conservative.cpp —— 保守档（trustee）入口（方案书 9.6 / 8.10）
//
// ★单一实现原则（S6a 决策）：保守档的**唯一实现仍在 `src/game/trustee.cpp`**
//   （S5 交付物，tests/test_s5_5_stability.py 的 A 组对其做了 12 条源码字面量
//   回归锁）。本文件只是把该实现**桥接**进 `sgs_ai` 命名空间，供纯逻辑的
//   AiDecider（trustee profile）与离线工具 sgs_sim 使用——
//   **绝不复制第二份实现**，否则两份 trustee 必然漂移且黑盒测不出。
//
// ★分层说明：trustee.{h,cpp} 只依赖 sgs_core（不含任何 galaxy/框架头文件），
//   故本桥接不破坏"AI 决策核心仅依赖 sgs_core、可被 sgs_sim 直接链接"的红线
//   （9.1）；sgs_sim 构建时需一并链接 src/game/trustee.cpp。
//
// ★两套语义不得混用（trustee.h）：
//   1) conservative_answer()  —— AI 座位 / 托管玩家的**代答**：保守但会出牌，
//                                目的是让对局能推进（AI 不出闪会让对局无法推进）。
//   2) timeout_default_answer()—— 真人**超时**的默认结果：一律"不出/不发动"。

#include "ai/core/decider.h"

#include "game/trustee.h"

namespace sgs_ai {

sgs::AnswerPayload conservative_answer(const sgs::AskContext& ctx, const sgs::GameState& st,
                                       const sgs::Engine* eng) {
    return sgs_plugin::trustee_answer(ctx, st, eng);
}

sgs::AnswerPayload conservative_discard(const sgs::AskContext& ctx, const sgs::GameState& st) {
    return sgs_plugin::trustee_discard(ctx, st);
}

sgs::AnswerPayload timeout_default_answer(const sgs::AskContext& ctx, const sgs::GameState& st) {
    return sgs_plugin::timeout_default_answer(ctx, st);
}

}  // namespace sgs_ai
