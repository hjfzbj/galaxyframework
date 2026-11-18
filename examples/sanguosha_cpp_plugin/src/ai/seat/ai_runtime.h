// src/ai/seat/ai_runtime.h —— AI 运行时（方案书 9.1 / 9.3，S6b 交付）
//
// ★分层定位（9.1）：`src/ai/core/` 是**纯逻辑模块**（只依赖 sgs_core，不接触
//   框架）；本文件所在的 `src/ai/seat/` 才是**唯一接触 SDK 的胶水层**——
//   数据文件加载（I/O）与日志（g_api_->log）。
//
// ★进程级单例只持有**只读数据**（权重表 + 配合关系库）。
//
// ★★为什么 AI 决策实例不能是单例（★S6 审查发现并修复）：
//   身份推测表（9.3 ①）是**行为累积**状态（"谁打了谁" → 谁更像反贼）。
//   若把它挂在进程级单例上，房间 A 的伤害事件会污染房间 B 的 AI 判断
//   ——两个房间的座位号都是 0..7，累积计数互相叠加，AI 会"凭空猜出"身份。
//   这属于"不崩溃、不报错、黑盒端到端也测不出来"的静默缺陷，只能靠审查发现。
//   故：单例只放只读数据，每场对局由 `create_session()` 派生一份 `AiSession`。
//
// ★失败口径（9.4）：数据文件缺失/非法 → 空表 + ERROR 日志，**不阻断启动**；
//   此时 AI 退化为纯效用评分，对局仍可正常进行。

#ifndef SGS_PLUGIN_AI_SEAT_RUNTIME_H
#define SGS_PLUGIN_AI_SEAT_RUNTIME_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "ai/core/decider.h"
#include "ai/seat/ai_session.h"

namespace sgs_ai {

class AiRuntime {
public:
    // 进程级单例（插件 .so 内唯一；权重与配合库只加载一次）
    static AiRuntime& instance();

    // 加载数据文件（在 galaxy_plugin_init 内调用一次）。
    bool init(const std::string& weights_path, const std::string& coop_path,
              std::int32_t budget_ms, std::string* err);

    bool ready() const { return ready_; }
    std::int32_t budget_ms() const { return budget_ms_; }

    // ★派生一场对局的 AI 实例（内含**独立的身份推测表**与统计）。
    //   未就绪（数据加载失败）返回 nullptr —— 调用方回退 S5 简版 trustee_answer。
    std::shared_ptr<AiSession> create_session();

    // ★S6 二轮精审：PVE 会话在 global strand 创建、普通场会话在各自 room strand
    //   创建，二者**并发**调用 create_session()。计数器若为普通整型即数据竞争
    //   （形式上是 UB；实测无害但不可接受），故用 atomic。
    std::uint64_t sessions_created() const { return sessions_created_.load(); }

private:
    AiRuntime() = default;

    bool ready_ = false;
    std::int32_t budget_ms_ = 25;
    AiWeights        weights_;
    CooperationTable coop_;
    std::atomic<std::uint64_t> sessions_created_{0};
};

}  // namespace sgs_ai

#endif  // SGS_PLUGIN_AI_SEAT_RUNTIME_H
