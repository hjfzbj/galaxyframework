// sgs_core/src/heroes/standard/lvmeng.cpp —— 标准包武将技能：lvmeng
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_lvmeng() {
    {
        // 【克己】吕蒙：若本回合出牌阶段未使用/打出过【杀】，跳过弃牌阶段
        skill("keji", "克己", "lvmeng", SkillKind::TRIGGERED, Timing::PhaseStart,
              [](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  const PlayerState* p = c.src();
                  return d != nullptr && p != nullptr && d->current_phase == Phase::DISCARD &&
                         d->current_seat == c.src_seat && p->sha_used == 0;
              },
              [] {
                  Cost c; c.skip_phase = true; return c;
              }(),
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) { (void)c; return true; }});
    }
}

}  // namespace sgs
