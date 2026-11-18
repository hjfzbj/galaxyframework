// sgs_core/src/heroes/standard/sunquan.cpp —— 标准包武将技能：sunquan
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_sunquan() {
    {
        // ---------- 【救援】（孙权，主公技·锁定）----------
        // 牌面："主公技，锁定技，其他吴势力角色对你使用【桃】的回复值 +1"
        RuleMod m{};
        m.id = "jiuyuan"; m.owner_hero = "sunquan";
        m.is_lord = true;                 // ★P2-1：主公技（主公技·锁定）
        // ★P0-6（S5.4 审查）：此前复用 DAMAGE_BONUS 是**语义错配**——
        //   DAMAGE_BONUS = "本角色使用杀/决斗造成的伤害+N"（走伤害管线），
        //   而救援 = "**他人**对你使用桃的回复+1"（走濒死求桃回复路径）。
        //   改用专用 kind TAO_RECOVER_BONUS，由引擎在濒死求桃回复处读取。
        m.kind = RuleModKind::TAO_RECOVER_BONUS;
        m.value = 1;
        m.condition = [](const EffectCtx& ctx) {
            const GameStateData* d = ctx.data();
            if (d == nullptr || d->lord_seat != ctx.target_seat) return false;
            const PlayerState* src = player_of(ctx, ctx.event_src_seat);
            return src != nullptr && src->kingdom == Kingdom::WU &&
                   ctx.event_src_seat != ctx.target_seat;
        };
        register_rulemod(m);
    }
    {
        // ---------- 【制衡】（孙权）：出牌阶段限一次，弃任意张牌然后摸等量 ----------
        // 简化：弃全部手牌中的前 N 张（N = 手牌数），摸等量。
        //   ★登记 S5.4b 后续：官方允许**玩家自选**要弃的牌（需 CHOOSE_CARD 多选择）。
        skill("zhiheng", "制衡", "sunquan", SkillKind::ACTIVE, Timing::TurnPlay,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return c.eng != nullptr && p != nullptr && !p->hand.empty() && my_turn(c);
              },
              Cost{},
              {[](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return p != nullptr && !p->hand.empty();
              }},
              {[](EffectCtx& c) {
                  const PlayerState* p = c.src();
                  if (c.eng == nullptr || p == nullptr) return false;
                  // ★S5.4（补齐）：官方是"弃置**任意数量**的手牌"，由玩家自选。
                  //   修复前固定弃全部手牌（玩家无法只弃一张换一张）。
                  std::vector<CardId> drop = c.second_cards;
                  if (drop.empty()) drop = p->hand;         // 未指定 → 全部（旧行为）
                  const int n = static_cast<int>(drop.size());
                  c.eng->api_discard_hand(c.src_seat, drop, "zhiheng");
                  c.eng->api_draw(c.src_seat, n, "zhiheng");
                  return true;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const PlayerState* p = c.src();
                  if (p == nullptr || p->hand.empty()) return false;
                  ac.ask_type     = AskType::CHOOSE_CARD;
                  ac.decider_seat = c.src_seat;
                  ac.prompt       = "zhiheng";
                  ac.option_cards = p->hand;
                  ac.min_choose   = 1;                       // 至少弃 1 张
                  ac.max_choose   = static_cast<int>(p->hand.size());
                  return true;
              });

    }
}

}  // namespace sgs
