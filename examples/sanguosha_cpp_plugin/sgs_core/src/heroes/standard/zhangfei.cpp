// sgs_core/src/heroes/standard/zhangfei.cpp —— 标准包武将技能：zhangfei
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_zhangfei() {
    {
        // ---------- 【咆哮】（张飞）锁定技：你使用【杀】无次数限制 ----------
        // 权威：8.6「【杀】次数限制规则」第 2 类"无次数限制"——仍消耗额定，
        //   但达到额定上限后仍可继续使用且不消耗额外（bypass_extra=true）。
        RuleMod m;
        m.id = K_PAOXIAO; m.owner_hero = "zhangfei";
        m.kind = RuleModKind::SHA_BYPASS_EXTRA; m.value = 1;
        register_rulemod(m);

    }
}

}  // namespace sgs
