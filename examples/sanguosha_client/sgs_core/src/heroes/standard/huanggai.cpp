// sgs_core/src/heroes/standard/huanggai.cpp —— 标准包武将技能：huanggai
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_huanggai() {
    {
        // 【苦肉】黄盖：失去 1 点体力，摸两张牌（消耗 = lose_hp，由引擎 apply_cost 扣除）
        skill("kurou", "苦肉", "huanggai", SkillKind::TRIGGERED, Timing::TurnPlay,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  // ★P2-4（S5.4 审查）：`p->hp > 1` 与官方有差异——官方允许体力为 1 时
                  //   发动（失去 1 点体力 → 濒死 → 可用【桃】自救）。
                  //   **有意保留**该限制：本阶段 AI 对 YES_NO 一律答"是"，
                  //   放开后黄盖会在每个空闲点连续自扣至死（对局必然崩）。
                  //   待 S6 AI 具备"是否值得发动"的判断力后再放开，已在方案书登记。
                  return c.eng != nullptr && p != nullptr && p->hp > 1 && my_turn(c);
              },
              [] {
                  Cost c; c.lose_hp = 1; return c;
              }(),
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  c.eng->api_draw(c.src_seat, 2, "kurou");
                  return true;
              }},
              /*once_per_phase=*/true, /*repeat_while_yes=*/true);

    }
}

}  // namespace sgs
