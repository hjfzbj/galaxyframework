// sgs_core/include/sgs/hero_db.h —— 武将库（方案书 8.2 / 8.4）
#pragma once
#include <string>
#include <vector>
#include "sgs/event.h"

namespace sgs {

struct HeroSkillDef {
    std::string id;        // 拼音 id（wusheng）
    std::string name;      // 中文名（武圣）
    bool        locked = false;   // 锁定技（描述含"锁定技"）
    bool        lord   = false;   // 主公技（描述以"主公技"开头）
    std::string desc;
};

struct HeroDef {
    std::string            id;        // liubei
    std::string            name;      // 刘备
    Kingdom                kingdom = Kingdom::SHU;
    bool                   male = true;
    int                    max_hp = 4;
    bool                   lord = false;         // 带主公技 → 可进主公候选池
    std::vector<HeroSkillDef> skills;
};

bool load_hero_db(const std::string& json_utf8, std::string* err);

const HeroDef* hero_def(const std::string& id);
std::vector<std::string> all_hero_ids();
std::size_t              hero_db_size();
// 主公候选池：所有带主公技的武将（标准包 3 将）
std::vector<std::string> lord_hero_ids();

}  // namespace sgs
