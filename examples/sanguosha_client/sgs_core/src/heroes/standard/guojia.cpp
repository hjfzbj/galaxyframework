// sgs_core/src/heroes/standard/guojia.cpp —— 标准包武将技能：guojia
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_guojia() {
    {
        // 【遗计】郭嘉：受到 1 点伤害后，摸两张牌，然后**交给玩家指定的一名其他角色**
        //   ★S5.4（补齐）：修复前只摸不交（"交给任意角色"被记为未完成）。
        //     现改为摸 2 张后由玩家在二次询问里指定"交哪几张 + 交给谁"。
        //   ★A1：受伤者必须是郭嘉自己
        skill("yiji", "遗计", "guojia", SkillKind::TRIGGERED, Timing::DamageEnd,
              [](const EffectCtx& c) {
                  return c.eng != nullptr && c.target_seat == c.src_seat && c.src_alive();
              },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  // ★H-06（S5 精审）：官方"受到 **1 点**伤害后"→ 受 N 点伤害应触发
                  //   **N 次**（方案书 8.6 把遗计明确列为"计数类"，由 use_limit 配置）。
                  //   修复前固定摸 2 张，受 3 点伤害仍只触发一次。
                  //   伤害点数由 ctx.int_arg 携带（伤害管线在扣血前写入最终值）。
                  //   ★实现取舍：完整形态是"连续 N 次询问、每次各交给一人"，需引擎
                  //     支持循环触发；当前按**一次结算摸 2N 张、统一交牌**落地
                  //     （效果值等价，仅"分别交给不同人"未支持，已登记 S-08）。
                  const int dmg = c.int_arg > 0 ? c.int_arg : 1;
                  c.eng->api_draw(c.src_seat, 2 * dmg, "yiji");
                  // 交牌：目标由二次询问给出；未指定则不交（官方"可以"= 可选）
                  if (!c.second_targets.empty()) {
                      const int dst = c.second_targets.front();
                      std::vector<CardId> give = c.second_cards;
                      if (give.empty()) {
                          // 未指定牌 → 默认交出本次摸到的两张（手牌末尾两张）
                          const PlayerState* p = c.src();
                          if (p != nullptr && p->hand.size() >= 2) {
                              give.assign(p->hand.end() - 2, p->hand.end());
                          }
                      }
                      if (!give.empty()) c.eng->api_give_hand(c.src_seat, dst, give, "yiji");
                  }
                  return true;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  std::vector<int> tg;
                  for (const auto& p : d->players)
                      if (p.alive && p.seat != c.src_seat) tg.push_back(p.seat);
                  if (tg.empty()) return false;               // 无其他角色可交 → 跳过询问
                  ac.ask_type      = AskType::CHOOSE_CARD_AND_TARGET;
                  ac.decider_seat  = c.src_seat;
                  ac.prompt        = "yiji";
                  ac.option_targets = tg;
                  ac.target_min    = 1;
                  ac.target_max    = 1;
                  ac.min_choose    = 0;                        // 可一张都不交（"可以"）
                  // ★H-06：可交出的张数随伤害点数放大（2 张 × 伤害点数）
                  ac.max_choose    = 2 * (c.int_arg > 0 ? c.int_arg : 1);
                  return true;
              });

    }
    {
        // 【天妒】郭嘉：判定牌生效后，获得此牌
        // ★A1：被判定者必须是自己（否则郭嘉会拿走**别人**的判定牌）
        skill("tiandu", "天妒", "guojia", SkillKind::TRIGGERED, Timing::JudgeEnd,
              [](const EffectCtx& c) {
                  return c.eng != nullptr && c.event_src_seat == c.src_seat && c.card.raw != 0;
              },
              Cost{},
              {[](const EffectCtx& c) { return c.card.raw != 0; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  c.eng->api_gain_card(c.src_seat, c.card);
                  return true;
              }});

    }
}

}  // namespace sgs
