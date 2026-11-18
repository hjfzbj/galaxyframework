// sgs_core/src/heroes/standard/sunshangxiang.cpp —— 标准包武将技能：sunshangxiang
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_sunshangxiang() {
    {
        // 【结姻】孙尚香：弃两张手牌，与一名已受伤男性各回复 1 点体力
        skill("jieyin", "结姻", "sunshangxiang", SkillKind::TRIGGERED, Timing::TurnPlay,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return c.eng != nullptr && p != nullptr && p->hand.size() >= 2 && my_turn(c);
              },
              [] {
                  Cost c; c.discard_n = 2; return c;
              }(),
              // ★A3：目标须为**已受伤的男性**角色（牌面原文）；PlayerState::male 由选将时填入
              {[](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  for (const auto& q : d->players)
                      if (q.alive && q.male && q.seat != c.src_seat && q.hp < q.max_hp) return true;
                  return false;
              }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  // ★S5.4（补齐）：目标由玩家在二次询问中指定（修复前自动选第一个）。
                  //   未指定时退回"第一个符合条件的"，保证技能不空转。
                  int dst = c.second_targets.empty() ? -1 : c.second_targets.front();
                  for (const auto& q : d->players) {
                      if (!q.alive || !q.male || q.seat == c.src_seat || q.hp >= q.max_hp) continue;
                      if (dst >= 0 && q.seat != dst) continue;
                      c.eng->api_recover(c.src_seat, 1, "jieyin");
                      c.eng->api_recover(q.seat, 1, "jieyin");
                      return true;
                  }
                  return false;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  std::vector<int> tg;
                  for (const auto& q : d->players)
                      if (q.alive && q.male && q.seat != c.src_seat && q.hp < q.max_hp)
                          tg.push_back(q.seat);
                  if (tg.empty()) return false;
                  ac.ask_type       = AskType::CHOOSE_TARGET;
                  ac.decider_seat   = c.src_seat;
                  ac.prompt         = "jieyin";
                  ac.option_targets = tg;
                  ac.target_min     = 1;
                  ac.target_max     = 1;
                  return true;
              });

    }
    {
        // ---------- 【枭姬】（孙尚香）：失去装备区里的一张牌后，摸两张 ----------
        // ★必须校验 from_area == EQUIP（S5.4b 新增 ctx.from_area）：
        //   缺此判定会把"失去手牌"也算进来，与【连营】混淆。
        skill("xiaoji", "枭姬", "sunshangxiang", SkillKind::TRIGGERED, Timing::CardsMoveAfter,
              [](const EffectCtx& c) {
                  return c.eng != nullptr && c.src_alive() &&
                         c.from_area == CardArea::EQUIP &&
                         c.event_src_seat == c.src_seat;
              },
              Cost{},
              {[](const EffectCtx& c) { return c.src_alive(); }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  c.eng->api_draw(c.src_seat, 2, "xiaoji");
                  return true;
              }},
              // ★P1-4（S5.4 审查）：官方是"每失去装备区里的**一张**牌"都可摸两张，
              //   **没有**每阶段一次的限制。修复前默认 once_per_phase=true
              //   → 一次丢 3 件装备只触发 1 次。
              //   ★必须用 repeat_while_yes=true（答"是"后可再问、答"否"即登记），
              //     绝不能用 once_per_phase=false：CardsMoveAfter 是高频时机，
              //     连"拒绝"都不登记会**无限重复追问**把对局卡死（【苦肉】教训）。
              false, true);

    }
}

}  // namespace sgs
