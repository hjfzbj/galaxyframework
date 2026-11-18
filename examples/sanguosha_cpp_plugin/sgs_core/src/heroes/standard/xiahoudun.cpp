// sgs_core/src/heroes/standard/xiahoudun.cpp —— 标准包武将技能：xiahoudun
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_xiahoudun() {
    {
        // 【刚烈】夏侯惇：受到伤害后判定，非红桃 → 伤害来源受到 1 点伤害
        //   （"弃两张手牌或受伤"的二选一交互归 S5.4b，当前取"受伤"分支）
        // ★A1：受伤者是自己，伤害来源 = c.event_src_seat（修复前对自己造成 1 点伤害）
        skill("ganglie", "刚烈", "xiahoudun", SkillKind::TRIGGERED, Timing::DamageEnd,
              [](const EffectCtx& c) {
                  return c.eng != nullptr && c.target_seat == c.src_seat &&
                         c.event_src_seat >= 0 && c.event_src_seat != c.src_seat &&
                         c.src_alive();
              },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  // ★P1-3（S5.4 审查）：判定已**前移**到 pre_effect（见下方）。
                  //   此处 int_arg == 1 表示"判定已通过（非红桃）"。
                  //   若判定红桃，pre_effect 返回 false，本 effect **根本不会执行**，
                  //   也不会去问伤害来源"弃两张还是受伤"（官方顺序）。
                  if (c.int_arg != 1) return false;
                  // ★S5.4（补齐）：官方是"令来源**弃置两张手牌**或**受到 1 点伤害**"二选一，
                  //   由伤害来源自己选（second_option）。修复前固定走"受伤"分支。
                  //   option 0 = 弃两张手牌；1（或未知）= 受伤。
                  if (c.second_option == 0) {
                      const PlayerState* v = state_player_of(c, c.event_src_seat);
                      if (v != nullptr && v->hand.size() >= 2) {
                          std::vector<CardId> drop{v->hand[0], v->hand[1]};
                          c.eng->api_discard_hand(c.event_src_seat, drop, "ganglie");
                          return true;
                      }
                  }
                  // 由夏侯惇对**伤害来源**造成 1 点伤害
                  c.eng->api_damage(c.src_seat, c.event_src_seat, 1, CardId{}, 0, "ganglie");
                  return true;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const PlayerState* v = state_player_of(c, c.event_src_seat);
                  // ★只有手牌 ≥2 的**伤害来源**才有"弃两张"这个选项；
                  //   手牌不足时只给"受伤"，避免出现选了却执行不了的选项。
                  std::vector<int> ids;
                  std::vector<std::string> labels;
                  if (v != nullptr && v->hand.size() >= 2) {
                      ids.push_back(0); labels.push_back("discard2");
                  }
                  ids.push_back(1); labels.push_back("damage1");
                  if (ids.size() < 2) return false;    // 只有一个选项 → 无需询问
                  ac.ask_type      = AskType::CHOOSE_OPTIONS;
                  // ★选择者是**伤害来源**（被刚烈的一方），不是夏侯惇
                  ac.decider_seat  = c.event_src_seat;
                  ac.actor_seat    = c.src_seat;
                  ac.prompt        = "ganglie";
                  ac.option_ids    = ids;
                  ac.option_labels = labels;
                  ac.min_choose    = 1;
                  ac.max_choose    = 1;
                  return true;
              },
              // ★P1-3（S5.4 审查）：**判定前移**到此处（pre_effect）。
              //   官方顺序：受到伤害后 → 判定 → 若**不为红桃** → 令来源二选一。
              //   修复前判定在 effect 内（二选一**之后**），来源会被白问一次，
              //   且"是否给出弃两张选项"依据的是判定前的手牌数。
              [](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  const CardId jc = c.eng->api_judge_card(c.src_seat, "ganglie");
                  const CardSpec* sp = card_spec(jc);
                  if (sp == nullptr) return false;
                  if (sp->suit == Suit::HEART) return false;   // 红桃 → 本次不发动
                  c.int_arg = 1;                                // 标记"判定已通过"
                  return true;
              });

    }
}

}  // namespace sgs
