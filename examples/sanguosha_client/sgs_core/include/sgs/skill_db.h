// sgs_core/include/sgs/skill_db.h —— 技能注册表（方案书 8.6 八类注册入口）
//
// ★唯一注册中心：所有技能/卡牌效果/钩子在此注册，引擎只消费注册表，
//   不 hardcode 任何具体技能（8.15：扩展包只加文件不改引擎）。
// ★load_skill_db 为 8.2 已声明的预留接口，S5.3 正式落地。
//
// ★sgs_core 红线：不读时钟、不做 I/O。数据文件由插件层读入字符串后传入，
//   本模块只做解析（与 card_db / hero_db 同构）。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "sgs/card.h"
#include "sgs/event.h"
#include "sgs/skill.h"

namespace sgs {

// 注册（幂等：同 id 重复注册会覆盖，便于测试与热重载）
void register_skill(const SkillDef& d);
void register_rulemod(const RuleMod& m);
void register_legality(const LegalityHook& h);
void register_invalidity(const InvalidityHook& h);
void register_viewas(const ViewAsDef& v);
void register_cardsource(const CardSource& s);
void register_needuse(const NeedUseHook& h);
void register_card_effect(const CardEffect& e);

// 查询（返回引用集合，生命周期=进程，禁止在遍历中注册）
const std::vector<SkillDef>&        skills();
const std::vector<RuleMod>&         rule_mods();
const std::vector<LegalityHook>&    legality_hooks();
const std::vector<InvalidityHook>&  invalidity_hooks();
const std::vector<ViewAsDef>&       view_as_defs();
const std::vector<CardSource>&      card_sources();
const std::vector<NeedUseHook>&     need_use_hooks();

// 卡牌效果查找（未注册返回 nullptr）
const CardEffect* card_effect(CardType type, uint8_t name);

// ★S5.4：按 id 精确查找（触发技应答恢复 / ViewAs 归属判定需要）。
//   未注册返回 nullptr。
const SkillDef*   skill_by_id(const std::string& id);
const ViewAsDef*  viewas_by_id(const std::string& id);

// 按武将 id 取其所有技能（含 owner_hero == "*" 的通用技能）
std::vector<const SkillDef*> skills_of_hero(const std::string& hero_id);

// ★结算顺序②（8.6）："武将技能 → 装备技能 → 使用/打出牌操作"——
//   取某座位当前可用的技能，**先武将技后装备技**（装备技 = from_equip 且已装备），
//   引擎 fire_timing 一律走本函数，禁止各处自行拼装（否则优先级会被绕过）。
std::vector<const SkillDef*> skills_of_seat(const GameStateData& d, int seat);

// 数据文件加载（8.2 预留接口落地）。
// ⚠️当前标准包技能全部由 C++ 注册（skills/*.cpp），JSON 文件仅作**对账与查询**用途：
//   解析 heroes_standard.json 中的 skills 数组，返回 (武将, 技能id, 技能名, 分类) 列表，
//   供 L1 对账脚本核对"代码注册的技能集合 == 数据文件声明的技能集合"。
struct SkillRow {
    std::string hero_id;
    std::string skill_id;
    std::string skill_cn;
    std::string kind;      // locked / triggered / active / zhugong
};
bool load_skill_db(const std::string& json, std::string* err);
const std::vector<SkillRow>& skill_rows();

// 清空（仅供测试）
void clear_skill_db();

// Cost 可执行性判定（声明在 cost.h，实现在此）
class Engine;
bool CostExecutable(const Cost& c, const EffectCtx& ctx);

// 内置技能注册入口（由 engine 构造时调用一次；S5.3 起逐步扩充）
void register_builtin_skills();
// —— 分批注册（便于按阶段扩充，互不干扰）——
void register_locked_skills();   // S5.3：锁定技 / 合法性·无效性钩子
void register_cards_standard();  // S5 改造：标准包卡牌总入口（cards/standard/register.cpp）
void register_heroes_standard(); // S5 改造：标准包武将总入口（skills/standard/register.cpp）
void register_active_and_triggered();  // S5.4a：转化技 + 简单触发/主动技 + RuleMod
void register_advanced_skills();      // S5.4b：复杂交互 + 主公技代打 + 虚拟牌

// ============================================================
//  RuleMod 求值（引擎/Query 共用；禁止各处自行扫表以免口径分叉）
// ============================================================
// 汇总某座位上所有生效的 RuleMod：
//   - 武将技能：owner_hero == 该座位 hero_id（或 "*"）
//   - 装备产生：owner_hero == 已装备牌的 code
// condition 为空视为恒生效；非空则按 ctx 判定。
//   ctx 可为 nullptr：表示"不评估 condition（视为恒生效）"——用于距离/攻击范围
//   这类与上下文无关的量（标准包无条件型距离修正）。
int  rule_mod_sum(const GameStateData& d, int seat, RuleModKind kind,
                  const EffectCtx* ctx = nullptr);
bool rule_mod_flag(const GameStateData& d, int seat, RuleModKind kind,
                   const EffectCtx* ctx = nullptr);
// 座位上是否有指定 code 的已装备牌（装备型 RuleMod/InvalidityHook 判定用）
bool has_equip_code(const GameStateData& d, int seat, const std::string& code);

}  // namespace sgs
