// sgs_core/src/skill_db.cpp —— 技能注册表实现（方案书 8.6 八类注册入口）
//
// ★注册中心：引擎只消费本表，不 hardcode 任何具体技能。
// ★load_skill_db 解析 heroes JSON 的 skills 数组，供 L1 对账脚本核对
//   "代码注册的技能集合 == 数据文件声明的技能集合"。
#include "sgs/skill_db.h"

#include <algorithm>

#include "nlohmann/json.hpp"
#include "sgs/card_db.h"
#include "sgs/engine.h"

namespace sgs {

// ---- 注册表单例（函数内静态，避免跨 TU 初始化顺序问题）----
namespace {
struct Registry {
    std::vector<SkillDef>       skills;
    std::vector<RuleMod>        mods;
    std::vector<LegalityHook>   legality;
    std::vector<InvalidityHook> invalidity;
    std::vector<ViewAsDef>      viewas;
    std::vector<CardSource>     sources;
    std::vector<NeedUseHook>    needuse;
    std::vector<CardEffect>     effects;
    std::vector<SkillRow>       rows;
};
Registry& reg() { static Registry r; return r; }

void upsert_skill(const SkillDef& d) {
    auto it = std::find_if(reg().skills.begin(), reg().skills.end(),
                           [&](const SkillDef& x) { return x.id == d.id; });
    if (it != reg().skills.end()) *it = d;
    else reg().skills.push_back(d);
}
}  // namespace

void register_skill(const SkillDef& d) { upsert_skill(d); }
void register_rulemod(const RuleMod& m) { reg().mods.push_back(m); }
void register_legality(const LegalityHook& h) { reg().legality.push_back(h); }
void register_invalidity(const InvalidityHook& h) { reg().invalidity.push_back(h); }
void register_viewas(const ViewAsDef& v) { reg().viewas.push_back(v); }
void register_cardsource(const CardSource& s) { reg().sources.push_back(s); }
void register_needuse(const NeedUseHook& h) { reg().needuse.push_back(h); }

void register_card_effect(const CardEffect& e) {
    auto it = std::find_if(reg().effects.begin(), reg().effects.end(),
                           [&](const CardEffect& x) {
                               return x.type == e.type && x.name == e.name;
                           });
    if (it != reg().effects.end()) *it = e;
    else reg().effects.push_back(e);
}

const std::vector<SkillDef>&       skills()          { return reg().skills; }
const std::vector<RuleMod>&        rule_mods()       { return reg().mods; }
const std::vector<LegalityHook>&   legality_hooks()  { return reg().legality; }
const std::vector<InvalidityHook>& invalidity_hooks(){ return reg().invalidity; }
const std::vector<ViewAsDef>&      view_as_defs()    { return reg().viewas; }
const std::vector<CardSource>&     card_sources()    { return reg().sources; }
const std::vector<NeedUseHook>&    need_use_hooks()  { return reg().needuse; }

const SkillDef* skill_by_id(const std::string& id) {
    for (const auto& s : reg().skills) if (s.id == id) return &s;
    return nullptr;
}

const ViewAsDef* viewas_by_id(const std::string& id) {
    for (const auto& v : reg().viewas) if (v.id == id) return &v;
    return nullptr;
}

const CardEffect* card_effect(CardType type, uint8_t name) {
    for (const auto& e : reg().effects) {
        if (e.type == type && e.name == name) return &e;
    }
    return nullptr;
}

std::vector<const SkillDef*> skills_of_hero(const std::string& hero_id) {
    std::vector<const SkillDef*> out;
    for (const auto& s : reg().skills) {
        if (s.from_equip) continue;                 // 装备技由 skills_of_seat 单独收集
        if (s.owner_hero == hero_id || s.owner_hero == "*") out.push_back(&s);
    }
    return out;
}

void clear_skill_db() { reg() = Registry(); }

// ---- EffectCtx 便捷查询 ----
const GameStateData* EffectCtx::data() const {
    return (eng != nullptr) ? &eng->state().data_ : nullptr;
}
const PlayerState* EffectCtx::src() const {
    const GameStateData* d = data();
    if (d == nullptr || src_seat < 0 || src_seat >= static_cast<int>(d->players.size()))
        return nullptr;
    return &d->players[static_cast<std::size_t>(src_seat)];
}
const PlayerState* EffectCtx::target() const {
    const GameStateData* d = data();
    if (d == nullptr || target_seat < 0 || target_seat >= static_cast<int>(d->players.size()))
        return nullptr;
    return &d->players[static_cast<std::size_t>(target_seat)];
}
bool EffectCtx::src_alive() const { const PlayerState* p = src(); return p != nullptr && p->alive; }
bool EffectCtx::target_alive() const { const PlayerState* p = target(); return p != nullptr && p->alive; }
bool EffectCtx::valid_seat(int s) const {
    const GameStateData* d = data();
    return d != nullptr && s >= 0 && s < static_cast<int>(d->players.size());
}

// ---- 消耗可执行性（8.6：全部消耗必须一次性可执行）----
bool CostExecutable(const Cost& c, const EffectCtx& ctx) {
    if (c.empty()) return true;                    // 无消耗技能：另有"首效果可执行"约束
    const PlayerState* p = ctx.src();
    if (p == nullptr || !p->alive) return false;

    // ①弃置 N 张（按过滤）
    if (c.discard_n > 0) {
        int avail = 0;
        if (c.discard_filter.from_hand) {
            for (const CardId& id : p->hand) {
                if (c.discard_filter.type_only || c.discard_filter.name_filter_on) {
                    const CardSpec* sp = card_spec(id);
                    if (sp == nullptr) continue;
                    if (c.discard_filter.type_only && sp->type != c.discard_filter.type) continue;
                    if (c.discard_filter.name_filter_on && sp->name != c.discard_filter.name_only)
                        continue;
                }
                ++avail;
            }
        }
        if (c.discard_filter.from_equip) {
            for (const auto& slot : p->equip_slots) {
                for (const CardId& id : slot) {
                    if (id.raw != 0) ++avail;
                }
            }
        }
        if (c.discard_filter.from_judge) {
            for (const CardId& id : p->judge_area) if (id.raw != 0) ++avail;
        }
        if (avail < c.discard_n) return false;
    }

    // ⑤失去体力：体力必须 > 0（体力=0 不能执行此消耗）
    if (c.lose_hp > 0 && p->hp <= 0) return false;

    // ③弃标记：必须持有该标记且数量 > 0
    if (!c.discard_mark.empty()) {
        auto it = p->marks.find(c.discard_mark);
        if (it == p->marks.end() || it->second <= 0) return false;
    }

    // ⑪拼点：必须至少 1 张手牌，且目标存活
    if (c.pindian) {
        if (p->hand.empty()) return false;
        if (!ctx.target_alive()) return false;
    }

    // ⑩展示手牌：至少 1 张
    if (c.reveal_hand && p->hand.empty()) return false;

    return true;
}

// ---- 数据文件加载（对账用途）----
bool load_skill_db(const std::string& text, std::string* err) {
    try {
        const auto j = nlohmann::json::parse(text, nullptr, true /*ignore_comments*/);
        reg().rows.clear();
        auto it = j.find("heroes");
        if (it == j.end()) {
            // 兼容：顶层即数组
            if (j.is_array()) it = j.begin();
            else { if (err) *err = "load_skill_db: missing 'heroes'"; return false; }
        }
        for (const auto& h : *it) {
            std::string hero_id = h.value("id", "");
            auto sit = h.find("skills");
            if (sit == h.end() || !sit->is_array()) continue;
            for (const auto& s : *sit) {
                SkillRow r;
                r.hero_id  = hero_id;
                r.skill_id = s.value("id", "");
                r.skill_cn = s.value("name", "");
                // 分类：数据文件 type 字段恒为空串（见 S5.1 审查），
                // 只能按描述前缀判定（锁定技 / 主公技）
                const std::string desc = s.value("desc", "");
                if (desc.rfind("锁定技", 0) == 0)      r.kind = "locked";
                else if (desc.rfind("主公技", 0) == 0) r.kind = "zhugong";
                else                                   r.kind = "active";
                reg().rows.push_back(r);
            }
        }
        return true;
    } catch (const std::exception& e) {
        if (err) *err = std::string("load_skill_db: ") + e.what();
        return false;
    }
}

const std::vector<SkillRow>& skill_rows() { return reg().rows; }

// ---- RuleMod 求值（引擎/Query 共用的唯一口径）----
bool has_equip_code(const GameStateData& d, int seat, const std::string& code) {
    if (seat < 0 || seat >= static_cast<int>(d.players.size())) return false;
    const PlayerState& p = d.players[static_cast<std::size_t>(seat)];
    for (const auto& slot : p.equip_slots) {
        for (const CardId& id : slot) {
            const CardSpec* sp = card_spec(id);
            if (sp != nullptr && sp->code == code) return true;
        }
    }
    return false;
}

namespace {
// 该座位是否"拥有"某条 mod（武将技能 或 已装备的装备）
bool mod_applies(const GameStateData& d, int seat, const RuleMod& m) {
    if (seat < 0 || seat >= static_cast<int>(d.players.size())) return false;
    const PlayerState& p = d.players[static_cast<std::size_t>(seat)];
    if (!p.alive && !m.from_equip) {
        // 阵亡角色的武将技能不再生效（S5.3：装备牌已随死亡弃置，from_equip 自然为假）
        return false;
    }
    if (m.from_equip) return has_equip_code(d, seat, m.owner_hero);
    if (m.owner_hero == "*") return true;
    return p.hero_id() == m.owner_hero;
}
}  // namespace

int rule_mod_sum(const GameStateData& d, int seat, RuleModKind kind, const EffectCtx* ctx) {
    int sum = 0;
    for (const auto& m : reg().mods) {
        if (m.kind != kind) continue;
        if (!mod_applies(d, seat, m)) continue;
        if (m.condition && ctx != nullptr && !m.condition(*ctx)) continue;
        sum += m.value;
    }
    return sum;
}

bool rule_mod_flag(const GameStateData& d, int seat, RuleModKind kind, const EffectCtx* ctx) {
    for (const auto& m : reg().mods) {
        if (m.kind != kind) continue;
        if (!mod_applies(d, seat, m)) continue;
        if (m.condition && ctx != nullptr && !m.condition(*ctx)) continue;
        if (m.value != 0) return true;
    }
    return false;
}

// ---- 内置注册（幂等：重复调用只注册一次）----
std::vector<const SkillDef*> skills_of_seat(const GameStateData& d, int seat) {
    std::vector<const SkillDef*> out;
    if (seat < 0 || seat >= static_cast<int>(d.players.size())) return out;
    const PlayerState& p = d.players[static_cast<std::size_t>(seat)];
    // ① 武将技能（kind 层级 1）
    for (const auto& s : reg().skills) {
        if (s.from_equip) continue;
        if (s.owner_hero == p.hero_id() || s.owner_hero == "*") out.push_back(&s);
    }
    // ② 装备技能（kind 层级 2）：owner_hero 为装备 code，失去装备即失效
    for (const auto& s : reg().skills) {
        if (!s.from_equip) continue;
        if (!has_equip_code(d, seat, s.owner_hero)) continue;
        out.push_back(&s);
    }
    return out;
}

void register_builtin_skills() {
    static bool done = false;
    if (done) return;
    done = true;
    register_cards_standard();   // 标准包卡牌（cards/standard/，方案书 8.16.3）
    register_heroes_standard();  // 标准包武将技能（skills/standard/register.cpp 汇总）
}

}  // namespace sgs
