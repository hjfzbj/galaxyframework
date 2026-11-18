// src/game/trustee.h —— S5 简版托管策略（方案书 8.10「S5 简版 trustee 策略」）
//
// ★模块归属：托管/AI 代答是**插件层**能力（S6 由 src/ai/ 的 AiDecider 替换），
//   不进 sgs_core——sgs_core 红线：零 I/O、零框架头、不含任何策略性决策。
//
// ★两套语义必须分开（8.10 / 8.9.3），不得混用：
//   1) trustee_answer()      —— AI 座位 / 托管玩家的**代答**：保守但会出牌，
//                                目的是让对局能推进（AI 不出闪会让对局无法推进）。
//   2) timeout_default_answer() —— 真人**超时**的默认结果：一律"不出/不发动"，
//                                仅 DISCARD 由 trustee 代弃（不弃会卡住对局）。
//   二者混用会让"真人掉线超时"被系统替他打出关键牌，既违反 8.10，
//   也让"超时=弃权"这一玩家预期落空。
//
// ★trustee 档硬约束（8.10 / 9.6）：
//   ① use_active_skills=false —— 不主动发动主动技（YES_NO / USE_SKILL 一律不发动）；
//   ② Answer 一律用**语义 id** 引用选择对象：选牌用 CardInfo.card_id、
//      选目标用 target_seat；**禁止用「第 N 个选项」下标**——隐藏信息场景下
//      （他人手牌 CHOOSE_CARD 选项对客户端不可见）枚举顺序可能与服务端不一致。
//      下标语义仅允许三处：YES_NO 的 [0]=是、CHOOSE_OPTIONS 的 option_id、
//      HERO_PICK 的 hero_candidates 下标。

#ifndef SGS_PLUGIN_GAME_TRUSTEE_H
#define SGS_PLUGIN_GAME_TRUSTEE_H

#include "sgs/ask.h"
#include "sgs/game_state.h"

namespace sgs { class Engine; }

namespace sgs_plugin {

// AI / 托管代答（保守档）。只依赖 AskContext 与公开状态，不做智能决策。
// ★eng：透传给 sgs::Query——缺了它，需要引擎的 LegalityHook（【同疾】）会被
//   **放行**，导致本函数返回的 Answer 被引擎判非法而拒绝（千局压测 rejected）。
sgs::AnswerPayload trustee_answer(const sgs::AskContext& ctx, const sgs::GameState& st,
                                  const sgs::Engine* eng = nullptr);

// 弃牌策略（8.10：按点数从小到大弃，保留基本牌优先）
sgs::AnswerPayload trustee_discard(const sgs::AskContext& ctx, const sgs::GameState& st);

// 真人超时默认结果（一律"不出/不发动"，DISCARD 除外）
sgs::AnswerPayload timeout_default_answer(const sgs::AskContext& ctx, const sgs::GameState& st);

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_GAME_TRUSTEE_H
