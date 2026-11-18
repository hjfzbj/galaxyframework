// src/ai/data_loader.cpp —— AI 数据文件加载实现（方案书 9.3 / 9.4）

#include "ai/data_loader.h"

#include <cstddef>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace sgs_ai {
namespace {

using nlohmann::json;

// ★已登记的 prefer 前缀（方案书 9.4）：**未登记的 prefer 一律忽略并记 WARN**。
//   与 decider.cpp 实际解释的 prefer 一一对应；新增 prefer 必须同时改这两处。
const char* const kKnownPreferPrefixes[] = {
    "give_priority:",     // 【仁德】给牌偏好：equip / trick / red_or_tao
    "yiji_target:",       // 【遗计】分牌目标
    "qingnang_target:"    // 【青囊】治疗目标
};
constexpr std::size_t kKnownPreferCount =
    sizeof(kKnownPreferPrefixes) / sizeof(kKnownPreferPrefixes[0]);

bool prefer_is_registered(const std::string& prefer) {
    for (std::size_t i = 0; i < kKnownPreferCount; ++i) {
        if (prefer.rfind(kKnownPreferPrefixes[i], 0) == 0) return true;
    }
    return false;
}

// ★解析一律传 ignore_comments=true（2.5 A 表：数据文件允许 // 与 /* */ 注释）
bool parse_json(const std::string& text, json* out, std::string* err) {
    if (text.empty()) {
        if (err) *err = "empty content";
        return false;
    }
    try {
        *out = json::parse(text, nullptr, true /*allow_exceptions*/, true /*ignore_comments*/);
    } catch (const std::exception& e) {
        if (err) *err = std::string("json parse error: ") + e.what();
        return false;
    }
    return true;
}

}  // namespace

bool read_text_file(const std::string& path, std::string* out) {
    if (out == nullptr) return false;
    out->clear();
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}

AiWeights load_weights(const std::string& json_text, LoadResult* out) {
    AiWeights w;
    LoadResult r;
    json j;
    std::string err;
    if (!parse_json(json_text, &j, &err)) {
        r.error = err;
        if (out) *out = r;
        // ★退化：用缺省权重填满，保证 AI 仍可正常对局（9.4 口径）
        for (int i = 0; i < kWeightCount; ++i) w.w[i] = kWeightDefaults[i];
        w.card_value = kDefaultCardValue;
        return w;
    }
    try {
        // weights 对象：键名 → 数值（与 kWeightKeys 一一对应）
        if (j.contains("weights") && j["weights"].is_object()) {
            const json& wo = j["weights"];
            for (int i = 0; i < kWeightCount; ++i) {
                const auto it = wo.find(kWeightKeys[i]);
                if (it == wo.end()) {
                    w.w[i] = kWeightDefaults[i];
                    w.present[i] = false;      // ★B-8：缺键 = 未配置
                    r.warnings.push_back(std::string("weights 缺键 ") + kWeightKeys[i] + "，取缺省值");
                    continue;
                }
                if (!it->is_number()) {
                    w.w[i] = kWeightDefaults[i];
                    w.present[i] = false;      // ★B-8：非数值同样视为未配置
                    r.warnings.push_back(std::string("weights.") + kWeightKeys[i] + " 非数值，取缺省值");
                    continue;
                }
                w.w[i] = it->get<double>();
                // ★B-8：键存在且是数值 → 记为"已显式配置"，**即使值为 0 也照用**，
                //   不再被当成"没配"而回填缺省值。
                w.present[i] = true;
            }
            // 未知键告警（不报错、不影响启动）
            for (auto it = wo.begin(); it != wo.end(); ++it) {
                bool known = false;
                for (int i = 0; i < kWeightCount; ++i) {
                    if (it.key() == kWeightKeys[i]) { known = true; break; }
                }
                if (!known) r.warnings.push_back("weights 未知键（已忽略）：" + it.key());
            }
        } else {
            r.warnings.push_back("weights 段缺失，全部取缺省值");
            for (int i = 0; i < kWeightCount; ++i) w.w[i] = kWeightDefaults[i];
        }
        // card_value 表（键 = 卡牌 code）
        if (j.contains("card_value") && j["card_value"].is_object()) {
            for (auto it = j["card_value"].begin(); it != j["card_value"].end(); ++it) {
                if (!it->is_number()) {
                    r.warnings.push_back("card_value." + it.key() + " 非数值（已忽略）");
                    continue;
                }
                w.card_value[it.key()] = it->get<double>();
            }
        } else {
            r.warnings.push_back("card_value 段缺失，取缺省牌价值表");
            w.card_value = kDefaultCardValue;
        }
        if (w.card_value.empty()) w.card_value = kDefaultCardValue;
        r.ok = true;
    } catch (const std::exception& e) {
        r.error = std::string("weights field error: ") + e.what();
        for (int i = 0; i < kWeightCount; ++i) w.w[i] = kWeightDefaults[i];
        w.card_value = kDefaultCardValue;
    }
    if (out) *out = r;
    return w;
}

CooperationTable load_cooperation(const std::string& json_text, LoadResult* out) {
    CooperationTable t;
    LoadResult r;
    json j;
    std::string err;
    if (!parse_json(json_text, &j, &err)) {
        r.error = err;
        if (out) *out = r;
        return t;                      // 空表：AI 退化为纯效用评分（9.4）
    }
    try {
        if (!j.is_object()) {
            r.error = "root is not an object";
            if (out) *out = r;
            return t;
        }
        for (auto it = j.begin(); it != j.end(); ++it) {
            const std::string hero = it.key();
            if (!it->is_array()) {
                r.warnings.push_back("配合库 hero " + hero + " 不是数组（已忽略）");
                continue;
            }
            std::vector<CoopRule> rules;
            for (const auto& item : *it) {
                if (!item.is_object()) {
                    r.warnings.push_back("配合库 hero " + hero + " 含非对象规则（已忽略）");
                    continue;
                }
                CoopRule cr;
                if (item.contains("when") && item["when"].is_string()) cr.when = item["when"].get<std::string>();
                if (item.contains("prefer") && item["prefer"].is_string()) cr.prefer = item["prefer"].get<std::string>();
                if (cr.when.empty() || cr.prefer.empty()) {
                    r.warnings.push_back("配合库 hero " + hero + " 规则字段不全（已忽略）");
                    continue;
                }
                // ★9.4：未登记的 prefer 一律忽略**并记 WARN**
                //   （★S6 精审补齐：修复前只登记不校验，配置写错时静默失效——
                //    表现为"配合库配了但 AI 没按它做"，且不报错、黑盒测不出）。
                if (!prefer_is_registered(cr.prefer)) {
                    r.warnings.push_back("配合库 hero " + hero + " prefer 未登记（已忽略）：" + cr.prefer);
                    continue;
                }
                rules.push_back(cr);
            }
            if (!rules.empty()) t.by_hero[hero] = rules;
        }
        r.ok = true;
    } catch (const std::exception& e) {
        r.error = std::string("cooperation field error: ") + e.what();
    }
    if (out) *out = r;
    return t;
}

}  // namespace sgs_ai
