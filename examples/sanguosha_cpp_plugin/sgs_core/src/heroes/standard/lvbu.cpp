// sgs_core/src/heroes/standard/lvbu.cpp —— 标准包武将技能：lvbu
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_lvbu() {
    {
        // ---------- 【无双】（吕布）锁定技 ----------
        // 权威：牌面"你使用的【杀】需两张【闪】才能抵消；
        //       与你【决斗】的角色每次需打出两张【杀】"
        RuleMod m{};
        m.id = K_WUSHUANG; m.owner_hero = "lvbu";
        m.kind = RuleModKind::NEED_DOUBLE_SHAN; m.value = 1;
        register_rulemod(m);
        m = RuleMod{};
        m.id = "wushuang_duel"; m.owner_hero = "lvbu";
        m.kind = RuleModKind::NEED_DOUBLE_SHA_DUEL; m.value = 1;
        register_rulemod(m);

    }
}

}  // namespace sgs
