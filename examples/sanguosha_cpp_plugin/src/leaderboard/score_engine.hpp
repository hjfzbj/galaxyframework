// src/leaderboard/score_engine.hpp
//
// 积分结算引擎（S7，方案书 10.1 / 10.2）。
//
// 【分层】
//   ① `compute_deltas()` —— **纯计算**，不调任何框架 API，可在 room strand 执行。
//      输入座位身份/逃跑/胜负，输出每个座位的 score_delta。
//   ② `apply_score()` —— **global strand only**（getScore/updateScore/remove
//      全部是 global-only）。读写榜单"读旧分→算新分→写入"三步必须**整体**
//      在 global strand 内完成，禁止在 room strand 先算 new_score 再投递。
//
// 【★best policy 陷阱（方案书 10.1 必读，本项目最大的静默故障点）】
//   框架 `Leaderboard::updateScore()` 对**已在榜**玩家应用 best policy：
//     desc 榜下 `isBetter(new, old)` 即 `new > old`；新分数不比旧分数"更好"时
//     **直接 return false，不写入**。
//   而 `incrementScore(delta)` 内部最终也是 `updateScore(current+delta)`，
//   因此**传负 delta 同样被静默丢弃**，且 SDK 返回 void、无任何失败信号。
//   → 后果：按 `updateScore(new_score)` 直写，扣分场景（输局/逃跑）**完全不生效**，
//     玩家分数只涨不跌。
//   → 落地：`apply_score()` 一律先 `removePlayerFromLeaderboard` 再 `updateScore`，
//     走 "New player" 分支直接 putScore，加分扣分语义一致。
//
// 【★禁止用 incrementScore 表达扣分】：负 delta 在 best policy 下静默丢弃。

#ifndef SGS_PLUGIN_SCORE_ENGINE_HPP
#define SGS_PLUGIN_SCORE_ENGINE_HPP

#include <cstdint>
#include <vector>

#include "sgs/event.h"
#include "sgs/imode_rules.h"

#include "../plugin_config.hpp"

namespace sgs_plugin {

// 单个座位的结算输入。
struct ScoreSeatInput {
    int32_t seat      = 0;
    int32_t player_id = 0;   // 0 或负 = AI / 无效
    bool    is_ai     = false;
    uint8_t role      = 255; // sgs::RoleId
    bool    fled      = false;
};

// 单个座位的结算输出。
struct ScoreSeatResult {
    int32_t seat        = 0;
    int32_t player_id   = 0;
    int32_t delta       = 0;     // 本次积分变动（0 = 不计分：AI / PVE / 平局）
    bool    counted     = false; // 是否计入战绩统计（仅真人对局）
    bool    win         = false; // 该座位是否获胜（战绩用）
};

// ①-pre：按模式取积分规则。
//   ★模式串由**调用方注入**（不在这里硬编码映射表之外的东西），本函数内部匹配；
//     这样 src/game/session.cpp 可以不出现任何模式标识字面量，符合 8.6.2 CI 红线。
//   pve=true 时恒返回 PVE 规则（enabled=false，人机不积分）。
const ScoreRuleSet& rules_for_mode(const std::string& mode_key, bool pve);

// ① 纯计算：按配置与胜负给每个座位算 delta。
//   - winner_side == DRAW(3) 或 NONE(255) → 全 0（平局/未结束无人加减分）
//   - rules.enabled == false（PVE）→ 全 0
//   - AI 座位 → delta 0 且 counted=false（不调任何榜单 API、不计战绩）
//   - fled → 按 rules.flee_delta()（等同输局）扣分，与阵营胜负无关
//   - 其余：按 role × winner_side 取 win / lose / spy_win / spy_lose
std::vector<ScoreSeatResult> compute_deltas(const ScoreRuleSet& rules,
                                            uint8_t winner_side,
                                            const std::vector<ScoreSeatInput>& seats);

// ② global strand only：把 delta 落到榜单。
//   new_score = max(floor, old + delta)；old 取不到（不在榜）时按 0 计。
//   内部走 remove + updateScore 规避 best policy；写后复核，仍不在榜记 ERROR。
//   返回写入后的分数（-1 = API 不可用）。
int64_t apply_score(const char* board, int32_t player_id, int64_t delta, int32_t floor);

// ③ 战绩统计（仅真实玩家对局；PVE 与 AI 跳过）。
//   在 global strand 调用（要写 ProfileStore 并 markDirty）。
void record_stats(int32_t player_id, uint8_t role, bool win, bool fled);

// 便捷：取玩家当前分数（global strand only）。不在榜返回 0。
int64_t get_score_or_zero(const char* board, int32_t player_id);

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_SCORE_ENGINE_HPP
