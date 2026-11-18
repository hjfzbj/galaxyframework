// src/ai/data_loader.h —— AI 数据文件加载（方案书 9.3 权重表 / 9.4 配合关系库）
//
// ★归属：本文件属于**插件层 / 工具层**（src/ai/），不在 sgs_core 内——
//   sgs_core 有"零 I/O"红线（2.5 / 8.2），读文件必须由调用方完成。
//   加权后的纯 POD（AiWeights / CooperationTable）才交给纯逻辑的 AiDecider。
//
// ★失败口径（9.4）：文件缺失或 JSON 非法 → **加载为空表 + ERROR 日志，
//   不阻断启动**（AI 退化为纯效用评分，仍可正常对局）。
//   `when` / `prefer` 未登记的值一律忽略并记 WARN（不允许因配置写错导致决策异常）。

#ifndef SGS_PLUGIN_AI_DATA_LOADER_H
#define SGS_PLUGIN_AI_DATA_LOADER_H

#include <string>
#include <vector>

#include "ai/core/decider.h"

namespace sgs_ai {

struct LoadResult {
    bool                     ok = false;      // 是否成功构造出非空数据
    std::string              error;           // 致命原因（缺失/非法 JSON），供调用方记 ERROR
    std::vector<std::string> warnings;        // 缺键/未知键等，供调用方记 WARN
};

// 读取文本文件内容（失败返回 false；调用方负责记日志）
bool read_text_file(const std::string& path, std::string* out);

// ai_weights.json → AiWeights。任何异常都被捕获并转成 LoadResult（绝不抛出）
AiWeights load_weights(const std::string& json_text, LoadResult* out);

// ai_cooperation.json → CooperationTable
CooperationTable load_cooperation(const std::string& json_text, LoadResult* out);

}  // namespace sgs_ai

#endif  // SGS_PLUGIN_AI_DATA_LOADER_H
