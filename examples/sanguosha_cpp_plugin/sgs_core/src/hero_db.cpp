// sgs_core/src/hero_db.cpp —— 武将库加载（方案书 8.2 / 8.4）
#include "sgs/hero_db.h"

#include <map>

#include "nlohmann/json.hpp"

namespace sgs {
namespace {

// ★用有序容器（std::map）而非 unordered_map：武将 id 的迭代顺序必须是
//   **确定的**，否则 all_hero_ids() 的返回顺序会随哈希实现/插入顺序变化，
//   导致同 seed 重放得到不同的选将候选池 → 破坏 L4 确定性回放红线
//   （S5.1 审查 A3）。
std::map<std::string, HeroDef> g_heroes;

Kingdom parse_kingdom(const std::string& s) {
    if (s == "SHU") return Kingdom::SHU;
    if (s == "WU")  return Kingdom::WU;
    if (s == "WEI") return Kingdom::WEI;
    if (s == "QUN") return Kingdom::QUN;
    if (s == "JIN") return Kingdom::JIN;
    return Kingdom::DEMON;
}

}  // namespace

// ★技能分类（锁定技/主公技）不能读源文件的 type 字段——恒为空串，
//   必须从 description 前缀判定（8.13 L1 说明）。本文件只读派生后的字段。
bool load_hero_db(const std::string& json_utf8, std::string* err) {
    nlohmann::json j = nlohmann::json::parse(json_utf8, nullptr, true);  // ignore_comments
    if (!j.contains("heroes") || !j["heroes"].is_object()) {
        if (err) *err = "heroes_standard.json: missing 'heroes' object";
        return false;
    }
    g_heroes.clear();
    for (auto it = j["heroes"].begin(); it != j["heroes"].end(); ++it) {
        const nlohmann::json& v = it.value();
        HeroDef h;
        h.id = it.key();
        h.name = v.value("name", "");
        h.kingdom = parse_kingdom(v.value("kingdom", "SHU"));
        h.male = (v.value("gender", "male") == "male");
        h.max_hp = v.value("max_hp", 4);
        h.lord = v.value("lord", false);
        if (v.contains("skill_defs")) {
            for (const auto& s : v["skill_defs"]) {
                HeroSkillDef sd;
                sd.id = s.value("id", "");
                sd.name = s.value("name", "");
                sd.locked = s.value("locked", false);
                sd.lord = s.value("lord", false) || (s.value("class", "") == "lord");
                sd.desc = s.value("desc", "");
                h.skills.push_back(sd);
            }
        } else if (v.contains("skills")) {
            for (const auto& s : v["skills"]) {
                HeroSkillDef sd;
                sd.id = s.is_string() ? s.get<std::string>() : s.value("id", "");
                h.skills.push_back(sd);
            }
        }
        g_heroes[h.id] = h;
    }
    return true;
}

const HeroDef* hero_def(const std::string& id) {
    auto it = g_heroes.find(id);
    return it == g_heroes.end() ? nullptr : &it->second;
}
std::vector<std::string> all_hero_ids() {
    std::vector<std::string> out;
    for (const auto& kv : g_heroes) out.push_back(kv.first);
    return out;
}
std::size_t hero_db_size() { return g_heroes.size(); }
std::vector<std::string> lord_hero_ids() {
    std::vector<std::string> out;
    for (const auto& kv : g_heroes) if (kv.second.lord) out.push_back(kv.first);
    return out;
}

}  // namespace sgs
