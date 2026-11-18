// src/ai/seat/ai_session.h —— 单场对局的 AI 实例（方案书 9.1 / 9.3，S6b）
//
// ★为什么必须"每场对局一份"（★S6 审查发现并修复）：
//   身份推测表（9.3 ①）是**行为累积**状态（谁打了谁 → 谁更像反贼）。
//   若把它挂在进程级单例上，房间 A 的伤害事件会污染房间 B 的 AI 判断
//   ——两个房间的座位号都是 0..7，累积计数互相叠加，AI 会"凭空猜出"身份。
//   这属于"不崩溃、不报错、黑盒端到端也测不出来"的静默缺陷，必须靠审查发现。
//   故：单例 `AiRuntime` 只持有**只读的权重表与配合库**，每个 GameSession
//   由它派生一份 `AiSession`（内含两个 decider 实例与各自的身份累积）。
//
// ★C ABI 异常红线（2.5 第 9 条 / 9.7 第 7 条）：tick() **绝不抛任何异常**。

#ifndef SGS_PLUGIN_AI_SEAT_SESSION_H
#define SGS_PLUGIN_AI_SEAT_SESSION_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ai/core/decider.h"
#include "sgs/ask.h"
#include "sgs/event.h"
#include "sgs/game_state.h"

namespace sgs { class Engine; }

namespace sgs_ai {

class AiSession {
public:
    AiSession(const AiWeights& weights, const CooperationTable& coop, std::int32_t budget_ms);

    // 主决策（★绝不抛异常）：trustee=true 时恒走 trustee 保守档。
    // ★eng：透传给 sgs::Query（LegalityHook 需要引擎指针，否则【同疾】等钩子
    //   在 AI 侧被放行、在引擎侧生效 → 判定不一致 → 整条 Answer 被拒）。
    sgs::AnswerPayload tick(int seat, bool trustee,
                            const sgs::GameState& view,
                            const sgs::AskContext& ctx,
                            const sgs::Engine* eng = nullptr);

    // 选将：返回 hero_id；失败（数据缺失）回退候选首位（字典序稳定，B6）。
    std::string pick_hero(int seat, const sgs::GameState& view,
                          const std::vector<std::string>& candidates);

    // 行为累积（身份置信度）：由会话层在事件推送时转发，**仅影响本场对局**。
    void observe_event(const sgs::GameEvent& e);

    struct Stats {
        std::uint64_t decisions = 0;
        std::uint64_t timeouts  = 0;
        std::uint64_t degraded  = 0;
        std::int64_t  sum_us    = 0;
        std::int64_t  max_us    = 0;
    };
    const Stats& stats() const { return stats_; }

private:
    std::unique_ptr<AiDecider> pve_decider_;
    std::unique_ptr<AiDecider> trustee_decider_;
    std::int32_t budget_ms_ = 25;
    Stats stats_;
};

}  // namespace sgs_ai

#endif  // SGS_PLUGIN_AI_SEAT_SESSION_H
