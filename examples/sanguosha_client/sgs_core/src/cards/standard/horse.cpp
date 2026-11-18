// sgs_core/src/cards/standard/horse.cpp —— 标准包坐骑（−1/+1，6 张）（方案书 8.16.3 目录规范）
//
// ★权威出处：docs/三国杀官方规则集_第五章游戏卡牌.md（身份局描述）。
// ★与武将技能分离的原因：生命周期不同（card_packs vs hero_packs）、注册入口不同。
#include "sgs/skill_db.h"

#include "sgs/engine.h"

namespace sgs {
namespace {

using FN = TrickName;

}  // namespace

void register_horse_cards() {
    // 权威：所有【－1坐骑】的效果都是相同的（你与其他角色的距离－1）；
    //       所有【＋1坐骑】的效果都是相同的（其他角色与你的距离＋1）。
    // ★实现说明：距离修正不是"每张牌一个效果"，而是按**装备槽位**通用计算——
    //   Query::distance() 直接读 EquipSlot::HORSE_MINUS / HORSE_PLUS 的占用情况，
    //   与官方"所有±1坐骑效果相同"完全一致（见 query.cpp）。
    //   因此本文件**无需注册任何 CardEffect / SkillDef**：
    //   6 张坐骑（赤兔/大宛/紫骍 = −1；的卢/绝影/爪黄飞电 = +1）共用同一份逻辑。
    //   ★若在此为每张坐骑各注册一份效果，反而会造成"6 份重复且必然漂移"。
    //
    // 保留本文件是为了让"标准包坐骑"在目录上有明确归属，
    //   并在接入新包坐骑时提供放置位置。
}

}  // namespace sgs
