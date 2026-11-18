// sgs_core/src/heroes/standard/zhouyu.cpp —— 标准包武将技能：zhouyu
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_zhouyu() {
    {
        // 【英姿】周瑜：摸牌阶段多摸一张
        //   ★走 RuleMod 而非触发技：它是"持续修正摸牌数"，不占 timing 槽位，
        //     与方案书 8.6.1「持续型修正不参与时机回调排序」一致。
        RuleMod m;
        m.id = "yingzi"; m.owner_hero = "zhouyu";
        m.kind = RuleModKind::DRAW_COUNT;
        m.value = 1;
        register_rulemod(m);
    }
    {
        // ---------- 【反间】（周瑜）：令一名角色选花色，展示手牌，花色不同则伤害 ----------
        // ★简化：自动展示第一张手牌，按"花色不同则伤害"结算；
        //   "选花色"需 CHOOSE_OPTIONS（AskContext.option_labels 已就位），登记后续。
        skill("fanjian", "反间", "zhouyu", SkillKind::ACTIVE, Timing::TurnPlay,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  const GameStateData* d = c.data();
                  return c.eng != nullptr && p != nullptr && !p->hand.empty() &&
                         my_turn(c) && d != nullptr && first_other_alive(c, c.src_seat) >= 0;
              },
              Cost{},
              {[](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return p != nullptr && !p->hand.empty();
              }},
              {[](EffectCtx& c) {
                  const PlayerState* p = c.src();
                  if (c.eng == nullptr || p == nullptr || p->hand.empty()) return false;
                  // ★P1-1（S5.4 审查）：目标由周瑜在二次询问中**指定**。
                  //   修复前固定为"第一个存活的其他角色"，周瑜没有选择权。
                  int dst = c.second_targets.empty() ? -1 : c.second_targets.front();
                  if (dst < 0) dst = first_other_alive(c, c.src_seat);   // 未指定 → 兜底
                  if (dst < 0) return false;
                  const CardId shown = p->hand.front();
                  const CardSpec* sp = card_spec(shown);
                  if (sp == nullptr) return false;
                  // ★S5.4（补齐）：花色由**目标玩家自选**（官方核心交互）。
                  //   修复前按"目标手牌中最多的花色"代选，玩家没有博弈选择权。
                  //   second_option 为 0..3（黑桃/红桃/梅花/方片），−1 = 未选（按未猜中处理）。
                  const int guessed = c.second_option;
                  const bool differ = (guessed < 0) ||
                                      (static_cast<int>(sp->suit) != guessed);
                  // 目标获得这张手牌（官方：令其获得并展示）
                  std::vector<CardId> give{shown};
                  c.eng->api_give_hand(c.src_seat, dst, give, "fanjian");
                  if (differ) c.eng->api_damage(c.src_seat, dst, 1, CardId{}, 0, "fanjian");
                  return true;
              }},
              true, false,
              // ★H-09（S5 精审）：官方【反间】是**两级询问且决策者不同**——
              //   ① **周瑜**先指定一名其他角色；② **该角色**再猜花色。
              //   修复前只有一级询问，且 dst = first_other_alive() 是**兜底值**，
              //   周瑜完全没有选择权（源码注释声称"目标由周瑜指定"，与实现自相矛盾）。
              //   现补第一级 CHOOSE_TARGET（decider = 周瑜），第二级读
              //   ctx.second_targets[0] 作为猜花色的决策者。
              [](const EffectCtx& c, AskContext& ac) {
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  std::vector<int> tg;
                  for (const auto& q : d->players)
                      if (q.alive && q.seat != c.src_seat) tg.push_back(q.seat);
                  if (tg.empty()) return false;                 // 无其他角色 → 跳过询问
                  ac.ask_type       = AskType::CHOOSE_TARGET;
                  ac.decider_seat   = c.src_seat;               // ★周瑜选人
                  ac.actor_seat     = c.src_seat;
                  ac.prompt         = "fanjian_target";
                  ac.option_targets = tg;
                  ac.target_min     = 1;
                  ac.target_max     = 1;
                  ac.min_choose     = 1;
                  ac.max_choose     = 1;
                  return true;
              },
              nullptr,
              // 第二级：由被指定的角色猜花色
              [](const EffectCtx& c, AskContext& ac) {
                  int dst = c.second_targets.empty() ? -1 : c.second_targets.front();
                  if (dst < 0) dst = first_other_alive(c, c.src_seat);
                  if (dst < 0) return false;
                  ac.ask_type      = AskType::CHOOSE_OPTIONS;
                  // ★选择者是**被反间者**（第一级询问的结果），不是周瑜
                  ac.decider_seat  = dst;
                  ac.actor_seat    = c.src_seat;
                  ac.prompt        = "fanjian";
                  ac.option_ids    = {0, 1, 2, 3};
                  ac.option_labels = {"spade", "heart", "club", "diamond"};
                  ac.min_choose    = 1;
                  ac.max_choose    = 1;
                  return true;
              });

    }
}

}  // namespace sgs
