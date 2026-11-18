// sgs_core/src/heroes/standard/simayi.cpp —— 标准包武将技能：simayi
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_simayi() {
    {
        // 【反馈】司马懿：受到伤害后，获得伤害来源的一张牌
        // ★A1：受伤者是自己（c.target_seat==c.src_seat），伤害来源是 c.event_src_seat。
        //   修复前用 c.target_seat 当"来源"，等同从自己手里偷牌给自己。
        skill("fankui", "反馈", "simayi", SkillKind::TRIGGERED, Timing::DamageEnd,
              [](const EffectCtx& c) {
                  const PlayerState* v = state_player_of(c, c.event_src_seat);
                  if (c.eng == nullptr || v == nullptr) return false;
                  return c.target_seat == c.src_seat &&
                         c.event_src_seat >= 0 && c.event_src_seat != c.src_seat &&
                         (!v->hand.empty() || has_any_equip(*v));
              },
              Cost{},
              {[](const EffectCtx& c) {
                  const PlayerState* v = state_player_of(c, c.event_src_seat);
                  return v != nullptr && (!v->hand.empty() || has_any_equip(*v));
              }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  // ★S5.4（补齐）：玩家已在二次询问中指定要抽的那张牌；
                  //   未指定（如超时/AI 未选）时退回随机一张，保证技能不会空转。
                  // ★H-21（S5 精审）：改用 api_steal_any_specified —— 官方"获得其
                  //   **一张牌**"包含**装备区**，修复前只能偷手牌（简化项 S-09）。
                  if (!c.second_cards.empty())
                      return c.eng->api_steal_any_specified(c.src_seat, c.event_src_seat,
                                                            c.second_cards.front()) > 0;
                  return c.eng->api_steal_random_hand(c.src_seat, c.event_src_seat, 1) > 0;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const PlayerState* v = state_player_of(c, c.event_src_seat);
                  if (v == nullptr) return false;
                  // ★H-21：选项 = 手牌 **+ 装备区**（官方"一张牌"的完整范围）
                  std::vector<CardId> opts = v->hand;
                  for (const auto& slot : v->equip_slots)
                      for (const CardId& e : slot)
                          if (e.raw != 0) opts.push_back(e);
                  if (opts.empty()) return false;          // 无牌可选 → 跳过询问
                  ac.ask_type     = AskType::CHOOSE_CARD;
                  ac.decider_seat = c.src_seat;
                  ac.prompt       = "fankui";
                  ac.option_cards = opts;     // ★含他人手牌+装备（validate_answer 已放宽）
                  ac.min_choose   = 1;
                  ac.max_choose   = 1;
                  return true;
              });

    }
    {
        // ---------- 【鬼才】（司马懿）：判定牌生效前用手牌代替 ----------
        // ★挂 JudgeResultRevealed（改判窗口）；effect 里做"用手牌替换"的简化：
        //   弃 1 张手牌并重判（精确替换需 JUDGE_REPLACE Ask，已登记后续）。
        skill("guicai", "鬼才", "simayi", SkillKind::TRIGGERED, Timing::JudgeResultRevealed,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return c.eng != nullptr && p != nullptr && !p->hand.empty() &&
                         c.event_src_seat >= 0;
              },
              Cost{},
              {[](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return p != nullptr && !p->hand.empty();
              }},
              {[](EffectCtx& c) {
                  const PlayerState* p = c.src();
                  if (c.eng == nullptr || p == nullptr || p->hand.empty()) return false;
                  // ★S5.4（补齐）：官方是"用一张手牌**替换**判定牌"（结果由玩家挑选的牌决定）。
                  //   修复前是"弃一张后重新翻一张"，玩家对结果没有控制力。
                  const CardId rep = c.second_cards.empty() ? p->hand.front() : c.second_cards.front();
                  return c.eng->api_judge_replace(c.src_seat, rep, "guicai").raw != 0;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const PlayerState* p = c.src();
                  if (p == nullptr || p->hand.empty()) return false;
                  ac.ask_type     = AskType::CHOOSE_CARD;
                  ac.decider_seat = c.src_seat;
                  ac.prompt       = "guicai";
                  ac.option_cards = p->hand;
                  ac.min_choose   = 1;
                  ac.max_choose   = 1;
                  return true;
              });

    }
}

}  // namespace sgs
