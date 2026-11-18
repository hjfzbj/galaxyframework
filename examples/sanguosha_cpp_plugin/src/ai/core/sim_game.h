// src/ai/core/sim_game.h —— 离线单局驱动（方案书 9.3「离线压测工具 sgs_sim」，S6a）
//
// ★定位：`sgs_sim`（独立可执行）的**驱动内核**。本文件属于 `src/ai/core/`
//   （纯逻辑，只依赖 sgs_core），因此 `sgs_sim` 与在线人机房共用**同一份**
//   决策引擎实现（AiDecider）与**同一份**降级实现（decide_with_budget）。
//
// ★白盒禁令（1.5 第 5 条 / 9.3）：调用方（sgs_sim 的 main）**不得**直接
//   `AiDecider::decide()`。本文件只暴露 POD 进 / POD 出的两个入口：
//     · sim_load_data(cards_json, heroes_json) —— 装卡牌/武将库
//     · run_one_game(weights, coop, opt)        —— 跑完整一局，返回 SimResult
//   sgs_sim 只负责解析命令行、加载 JSON、汇总统计、落盘报告。
//
// ★驱动方式与在线一致：经 Engine 的公开管线（start / step / inject_answer /
//   inject_hero_pick），**不走任何内部捷径**，故离线结论对线上有效。

#ifndef SGS_PLUGIN_AI_CORE_SIM_GAME_H
#define SGS_PLUGIN_AI_CORE_SIM_GAME_H

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ai/core/decider.h"

namespace sgs_ai {

// 单局选项（全部由命令行/任务文件注入，禁止硬编码）
struct SimOptions {
    int         seats        = 5;        // 座位数（3~8）
    std::uint64_t seed       = 1;        // RNG 种子
    int         profile      = 0;        // 0=pve 1=trustee 2=test（见 sim_profile_of）
    std::int32_t budget_ms   = 25;       // 单次决策硬预算
    int         max_steps    = 200000;   // 单局 step 预算（防死循环）
    // ★S6：回合上限（与在线同口径，读 GameConfig.max_rounds；0=不启用）
    int         max_rounds   = 100;
    bool        collect_touch = true;    // 是否收集"能力触达"清单
    bool        collect_log   = false;   // 是否收集决策日志（test 档，9.6）
    // ★8.13-L5 合法随机走子器：对"是否发动技能"（YES_NO / USE_SKILL）按此概率
    //   随机答"是"。0 = 关闭（沿用 AI 评分）。>0 时其余 AskType 仍走 AI 评分。
    //   ★用引擎同一条 RNG（已播种），故 L4 确定性不受影响。
    double      skill_yes_rate = 0.0;
};

// 单局结果（POD，便于汇总与落盘）
struct SimResult {
    bool        finished  = false;   // 是否走到 GAME_OVER
    bool        deadloop  = false;   // step 预算耗尽（疑似死锁/死循环）
    bool        rejected  = false;   // 出现过 inject_answer 被引擎拒绝
    int         steps     = 0;
    int         rounds    = 0;
    std::uint64_t decisions = 0;     // 本局 AI 决策次数
    std::uint64_t timeouts  = 0;     // 抛 DecisionTimeout 次数
    std::uint64_t degraded  = 0;     // 触发降级次数
    std::int64_t  sum_us    = 0;     // 决策累计耗时（微秒）
    std::int64_t  max_us    = 0;     // 本局决策峰值耗时（微秒）
    // 决策耗时直方图（毫秒桶，255 号桶为 >=255ms 的溢出桶）。
    // ★为什么是直方图而不是逐次采样：1000 局 × 每局数千次决策会产生百万级样本，
    //   离线工具不该为此占用内存；1ms 粒度足以算出 avg / p50 / p95 / p99（9.7 第 4 条）。
    std::array<std::uint64_t, 256> hist_ms{};
    int         winner_seat = -1;
    int         winner_side = 0;
    std::uint64_t final_fp  = 0;     // 终局权威态 fingerprint64（公开态）
    std::vector<std::string> touched;  // 能力触达（skill_id / 卡牌 code / 事件原因）
    std::vector<std::string> log;      // test 档决策日志（9.6：供离线复现决策链）
    std::string error;                // 开局失败等原因（空 = 无异常）
    // ★随机走子器诊断计数（8.13-L5）：为什么技能触达可能是 0，必须能自证。
    std::uint64_t yesno_asks     = 0;  // 遇到"是否发动技能"类 Ask 的次数
    std::uint64_t skill_yes      = 0;  // 随机答"是"并被引擎接受的次数
    std::uint64_t skill_yes_rej  = 0;  // 随机答"是"被引擎拒绝（退回 AI）的次数
};

// 档位 id → Profile 常量（0/1/2；越界回退 pve）
const Profile& sim_profile_of(int id);

// 装卡牌库 / 武将库（文本由调用方读入后传入——sgs_core 零 I/O 红线）。
// 失败返回 false 并把原因写入 err。
bool sim_load_data(const std::string& cards_json, const std::string& heroes_json,
                   std::string* err);

// 跑完整一局。★不抛异常（异常一律转成 SimResult::error）。
SimResult run_one_game(const AiWeights& weights, const CooperationTable& coop,
                       const SimOptions& opt);

}  // namespace sgs_ai

#endif  // SGS_PLUGIN_AI_CORE_SIM_GAME_H
