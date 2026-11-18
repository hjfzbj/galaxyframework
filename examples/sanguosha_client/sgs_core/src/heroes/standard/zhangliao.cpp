// sgs_core/src/heroes/standard/zhangliao.cpp —— 标准包武将技能：zhangliao
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include <algorithm>
#include "_common.h"

namespace sgs {

void register_hero_zhangliao() {
    {
        // ---------- 【突袭】（张辽）：摸牌阶段改为获得至多两名角色的各一张手牌 ----------
        // 权威：牌面"摸牌阶段，你可以改为获得至多两名角色的各一张手牌"。
        // ★"改为"= 替代摸牌，故须同时"跳过摸牌"（skip_draw）+ 偷牌。
        skill("tuxi", "突袭", "zhangliao", SkillKind::TRIGGERED,
              Timing::PhaseBetween_Judge_Draw,
              [](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  return c.eng != nullptr && d != nullptr &&
                         d->current_seat == c.src_seat && my_turn(c);
              },
              [] {
                  Cost cs; cs.skip_draw_phase = true; return cs;
              }(),
              {[](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  int n = 0;
                  for (const auto& p : d->players)
                      if (p.alive && p.seat != c.src_seat && !p.hand.empty()) ++n;
                  return n > 0;
              }},
              {[](EffectCtx& c) {
                  const GameStateData* d = c.data();
                  if (c.eng == nullptr || d == nullptr) return false;
                  // ★S5.4（补齐）：官方是"至多**两名**角色"，由玩家选谁。
                  //   修复前固定取前两名（玩家无法选择偷谁）。
                  std::vector<int> picks = c.second_targets;
                  if (picks.empty()) {
                      // ★L3 黄金用例 A3（权威 游戏规则 L45）：兜底顺序必须是
                      //   "从张辽开始按逆时针"，修复前按 players 数组（座位号升序），
                      //   与权威不符。
                      for (int seat : c.eng->counter_clockwise_from(c.src_seat)) {
                          if (picks.size() >= 2) break;
                          const PlayerState* q = player_of(c, seat);
                          if (q == nullptr || !q->alive || seat == c.src_seat
                              || q->hand.empty()) continue;
                          picks.push_back(seat);
                      }
                  }
                  // ★权威 L45："依次获得每名目标角色的一张手牌"——
                  //   即使由玩家点选，执行顺序仍须归位为逆时针（点选顺序不代表结算顺序）。
                  {
                      const std::vector<int> order =
                          c.eng->counter_clockwise_from(c.src_seat);
                      std::vector<int> sorted;
                      for (int seat : order)
                          if (std::find(picks.begin(), picks.end(), seat) != picks.end())
                              sorted.push_back(seat);
                      picks = std::move(sorted);
                  }
                  int taken = 0;
                  for (int seat : picks) {
                      if (taken >= 2) break;
                      const PlayerState* q = player_of(c, seat);
                      if (q == nullptr || !q->alive || q->hand.empty()) continue;
                      if (c.eng->api_steal_random_hand(c.src_seat, seat, 1) > 0) ++taken;
                  }
                  return taken > 0;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  std::vector<int> tg;
                  if (c.eng == nullptr) return false;
                  // ★同 A3：候选项按逆时针给出，使 UI 顺序与结算顺序一致。
                  for (int seat : c.eng->counter_clockwise_from(c.src_seat)) {
                      const PlayerState* q = player_of(c, seat);
                      if (q != nullptr && q->alive && seat != c.src_seat
                          && !q->hand.empty()) tg.push_back(seat);
                  }
                  if (tg.empty()) return false;
                  ac.ask_type       = AskType::CHOOSE_TARGET;
                  ac.decider_seat   = c.src_seat;
                  ac.prompt         = "tuxi";
                  ac.option_targets = tg;
                  ac.target_min     = 1;
                  ac.target_max     = tg.size() >= 2 ? 2 : 1;   // 至多两名
                  return true;
              });

    }
}

}  // namespace sgs
