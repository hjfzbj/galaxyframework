// sgs_core/src/cards/standard/register.cpp —— 标准包卡牌注册总入口
//
// ★方案书 8.16.3：卡牌按"包目录 + 类别文件"组织，本文件是唯一汇总入口。
//   接入新包时新增 cards/<pack>/register.cpp，并在 register_all_cards() 登记。
#include "sgs/skill_db.h"

namespace sgs {

void register_basic_cards();
void register_trick_cards();
void register_delayed_cards();
void register_weapon_cards();
void register_armor_cards();
void register_horse_cards();

void register_cards_standard() {
    register_basic_cards();      // 杀/闪/桃
    register_trick_cards();      // 锦囊·瞬时
    register_delayed_cards();    // 锦囊·延时（乐不思蜀/闪电）
    register_weapon_cards();     // 武器
    register_armor_cards();      // 防具
    register_horse_cards();      // 坐骑（距离逻辑在 Query，本文件仅作归属登记）
}

}  // namespace sgs
