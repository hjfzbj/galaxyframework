// sgs_core/src/heroes/standard/ganning.cpp —— 标准包武将技能：ganning
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_ganning() {
    {
        // 【奇袭】甘宁：黑色牌当【过河拆桥】
        {
            ViewAsDef v;
            v.id = "qixi"; v.owner_hero = "ganning";
            v.as_type = CardType::TRICK_INSTANT;
            v.as_name = static_cast<uint8_t>(TrickName::GUOHE);
            v.need_cards = 1;
            v.filter.from_hand = true;
            v.card_test = [](const CardSpec& sp) { return is_black(sp); };
            register_viewas(v);
        }
    }
}

}  // namespace sgs
