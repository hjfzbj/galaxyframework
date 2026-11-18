// sgs_core/src/heroes/standard/diaochan.cpp —— 标准包武将技能：diaochan
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_diaochan() {
    {
        // 【闭月】貂蝉：结束阶段摸一张牌
        skill("biyue", "闭月", "diaochan", SkillKind::TRIGGERED, Timing::TurnEnd,
              [](const EffectCtx& c) { return c.eng != nullptr && my_turn(c); },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  c.eng->api_draw(c.src_seat, 1, "biyue");
                  return true;
              }});

    }
    {
        // ---------- 【离间】（貂蝉）：弃一张牌令一名男性视为对另一名男性使用【决斗】 ----------
        // ★这是本阶段唯一"虚拟牌"场景：无实体牌、不可被无懈（api_virtual_duel）。
        skill("lijian", "离间", "diaochan", SkillKind::ACTIVE, Timing::TurnPlay,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  if (c.eng == nullptr || p == nullptr || p->hand.empty()) return false;
                  if (!my_turn(c)) return false;
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  int males = 0;
                  for (const auto& q : d->players)
                      if (q.alive && q.male && q.seat != c.src_seat) ++males;
                  return males >= 2;
              },
              [] {
                  Cost cs; cs.discard_n = 1; cs.discard_filter.from_hand = true; return cs;
              }(),
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  const GameStateData* d = c.data();
                  if (c.eng == nullptr || d == nullptr) return false;
                  // ★S5.4（补齐）：两名男性由玩家指定（修复前固定取前两名）。
                  int a = -1, b = -1;
                  if (c.second_targets.size() >= 2) {
                      a = c.second_targets[0];
                      b = c.second_targets[1];
                  } else {
                      for (const auto& q : d->players) {
                          if (!q.alive || !q.male || q.seat == c.src_seat) continue;
                          if (a < 0) { a = q.seat; continue; }
                          b = q.seat;
                          break;
                      }
                  }
                  if (a < 0 || b < 0 || a == b) return false;
                  c.eng->api_virtual_duel(a, b, "lijian");
                  return true;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  std::vector<int> tg;
                  for (const auto& q : d->players)
                      if (q.alive && q.male && q.seat != c.src_seat) tg.push_back(q.seat);
                  if (tg.size() < 2) return false;
                  ac.ask_type       = AskType::CHOOSE_TARGET;
                  ac.decider_seat   = c.src_seat;
                  ac.prompt         = "lijian";
                  ac.option_targets = tg;
                  ac.target_min     = 2;                 // 必须选两名
                  ac.target_max     = 2;
                  return true;
              });

    }
}

}  // namespace sgs
