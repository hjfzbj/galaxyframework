// sgs_core/src/heroes/standard/huatuo.cpp —— 标准包武将技能：huatuo
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_huatuo() {
    {
        // ---------- 【急救】（华佗）：回合外红色牌当【桃】 ----------
        // 权威：牌面"在你的回合外，你可以将一张红色牌当【桃】使用"。
        // ★"回合外"是硬约束：缺此判定会在自己回合把红牌当桃用（官方不允许）。
        ViewAsDef v{};
        v.id = "jijiu"; v.owner_hero = "huatuo";
        v.as_type = CardType::BASIC;
        v.as_name = static_cast<uint8_t>(BasicName::TAO);
        v.need_cards = 1;
        v.filter.from_hand = true;
        v.card_test = [](const CardSpec& sp) { return is_red(sp); };
        v.extra_condition = [](const EffectCtx& ctx) {
            const GameStateData* d = ctx.data();
            return d != nullptr && d->current_seat != ctx.src_seat;   // 回合外
        };
        register_viewas(v);

    }
    {
        // ---------- 【青囊】（华佗）：出牌阶段限一次，弃一张手牌令一名角色回复 1 点 ----------
        skill("qingnang", "青囊", "huatuo", SkillKind::ACTIVE, Timing::TurnPlay,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return c.eng != nullptr && p != nullptr && !p->hand.empty() && my_turn(c);
              },
              [] {
                  Cost cs; cs.discard_n = 1; cs.discard_filter.from_hand = true; return cs;
              }(),
              // ★必须校验"存在受伤角色"：否则全员满血时也能发动（弃牌却无效果），
              //   AI 会无脑弃牌，导致手牌消耗与回血循环、对局无限延长。
              {[](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  for (const auto& q : d->players)
                      if (q.alive && q.hp < q.max_hp) return true;
                  return false;
              }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  // ★S5.4（补齐）：目标由玩家指定（修复前固定"自己优先、否则第一个"）。
                  const int dst = c.second_targets.empty() ? -1 : c.second_targets.front();
                  if (dst >= 0) {
                      const PlayerState* q = player_of(c, dst);
                      if (q == nullptr || !q->alive || q->hp >= q->max_hp) return false;
                      c.eng->api_recover(dst, 1, "qingnang");
                      return true;
                  }
                  const PlayerState* self = c.src();
                  if (self != nullptr && self->hp < self->max_hp) {
                      c.eng->api_recover(c.src_seat, 1, "qingnang");
                      return true;
                  }
                  for (const auto& p : d->players) {
                      if (p.alive && p.hp < p.max_hp) {
                          c.eng->api_recover(p.seat, 1, "qingnang");
                          return true;
                      }
                  }
                  return false;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  std::vector<int> tg;
                  for (const auto& q : d->players)
                      if (q.alive && q.hp < q.max_hp) tg.push_back(q.seat);
                  if (tg.empty()) return false;
                  ac.ask_type       = AskType::CHOOSE_TARGET;
                  ac.decider_seat   = c.src_seat;
                  ac.prompt         = "qingnang";
                  ac.option_targets = tg;
                  ac.target_min     = 1;
                  ac.target_max     = 1;
                  return true;
              });

    }
}

}  // namespace sgs
