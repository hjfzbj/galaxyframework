// src/ai/seat/ai_runtime.cpp —— AI 运行时实现（方案书 9.1 / 9.3）
//
// ★本文件是 src/ai/ 下**唯一接触 SDK（g_api_）的实现**，src/ai/core/ 保持纯逻辑。

#include "ai/seat/ai_runtime.h"

#include <memory>
#include <string>

#include "ai/data_loader.h"
#include "plugin_internal.hpp"

namespace sgs_ai {
namespace {

// 单次决策硬预算（9.3）：25ms。超过即降级到 trustee 档。
constexpr std::int32_t kDefaultBudgetMs = 25;

}  // namespace

AiRuntime& AiRuntime::instance() {
    static AiRuntime inst;
    return inst;
}

bool AiRuntime::init(const std::string& weights_path, const std::string& coop_path,
                     std::int32_t budget_ms, std::string* err) {
    budget_ms_ = (budget_ms > 0) ? budget_ms : kDefaultBudgetMs;

    {
        std::string text;
        sgs_ai::LoadResult lr;
        if (read_text_file(weights_path, &text)) {
            weights_ = load_weights(text, &lr);
        } else {
            lr.error = "weights file not readable: " + weights_path;
            // ★B-8：整表重置（w 全 0 + present 全 false），由 AiDecider 构造
            //   **统一**按 present 回填缺省值——避免此处与构造两处各写一份
            //   回填逻辑而分叉（前者按 `==0`、后者按 present）。
            weights_ = AiWeights{};
            weights_.card_value = kDefaultCardValue;
        }
        if (!lr.error.empty()) {
            sgs_plugin::log_error("[ai] weights load failed: %s", lr.error.c_str());
        }
        for (const auto& wn : lr.warnings) {
            sgs_plugin::log_warn("[ai] weights: %s", wn.c_str());
        }
    }
    {
        std::string text;
        sgs_ai::LoadResult lr;
        if (read_text_file(coop_path, &text)) {
            coop_ = load_cooperation(text, &lr);
        } else {
            lr.error = "cooperation file not readable: " + coop_path;
        }
        if (!lr.error.empty()) {
            sgs_plugin::log_error("[ai] cooperation load failed (empty table): %s", lr.error.c_str());
        }
        for (const auto& wn : lr.warnings) {
            sgs_plugin::log_warn("[ai] cooperation: %s", wn.c_str());
        }
    }

    // ★数据缺失**不阻断启动**（9.4）：仍置 ready_，AI 退化为纯效用评分。
    //   真正的"不可用"只有一种：连缺省权重都构造不出来（内存耗尽等）。
    try {
        AiSession probe(weights_, coop_, budget_ms_);   // 构造一次验证可用
        (void)probe;
    } catch (const std::exception& e) {
        ready_ = false;
        if (err != nullptr) *err = std::string("ai session construct failed: ") + e.what();
        return false;
    }
    ready_ = true;
    sgs_plugin::log_info("[ai] runtime ready (weights=%s coop_rules=%zu budget=%dms)",
                         weights_path.c_str(), coop_.by_hero.size(),
                         static_cast<int>(budget_ms_));
    return true;
}

std::shared_ptr<AiSession> AiRuntime::create_session() {
    if (!ready_) return nullptr;
    try {
        auto s = std::make_shared<AiSession>(weights_, coop_, budget_ms_);
        sessions_created_.fetch_add(1);
        return s;
    } catch (const std::exception& e) {
        sgs_plugin::log_error("[ai] create_session failed: %s", e.what());
        return nullptr;
    } catch (...) {
        sgs_plugin::log_error("[ai] create_session failed (unknown)");
        return nullptr;
    }
}

}  // namespace sgs_ai
