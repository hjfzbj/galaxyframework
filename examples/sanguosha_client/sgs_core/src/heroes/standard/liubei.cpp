// sgs_core/src/heroes/standard/liubei.cpp —— 标准包武将技能：liubei
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_liubei() {
    {
        // ---------- 【仁德】（刘备）：将任意张手牌交给其他角色，第二张起回复 1 点 ----------
        // 简化：交给"第一个存活的其他角色"1 张；本阶段已给出过则改为回复 1 点。
        skill("rende", "仁德", "liubei", SkillKind::ACTIVE, Timing::TurnPlay,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return c.eng != nullptr && p != nullptr && !p->hand.empty() &&
                         my_turn(c) && first_other_alive(c, c.src_seat) >= 0;
              },
              Cost{},
              {[](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  return p != nullptr && !p->hand.empty();
              }},
              {[](EffectCtx& c) {
                  const PlayerState* p = c.src();
                  if (c.eng == nullptr || p == nullptr || p->hand.empty()) return false;
                  const int dst = c.second_targets.empty() ? first_other_alive(c, c.src_seat)
                                                          : c.second_targets.front();
                  if (dst < 0) return false;
                  std::vector<CardId> give = c.second_cards;
                  if (give.empty()) give.assign(1, p->hand.front());
                  c.eng->api_give_hand(c.src_seat, dst, give, "rende");
                  // ★官方：本阶段以此法给出**第二张或更多**时，回复 1 点体力。
                  //   ★S5.4（补齐）：此前因"每阶段限一次"无法给出第二张；现已允许多次发动
                  //     （repeat_while_yes），故按"本阶段累计已给出张数"判定是否触发回复。
                  // ★H-03（S5 精审）：原实现两处硬伤——
                  //   ①计数写进**全局** skill_counters_，而它全工程**无任何清空点**
                  //     → 跨回合、跨阶段永久累积；
                  //   ②判定为 `counter >= 2` 后**每次给牌都回 1 点**（给 1 张也回）
                  //     → **无限回血**，与官方"本阶段""每第二张"双重不符。
                  //   现改为：阶段作用域计数 + **每满 2 张回 1 点**（余数留到下次）。
                  //   验算：给 1 张回 0；给 2 张回 1；给 3 张仍回 1；给 4 张回 2；
                  //         给 5 张回 2。绝不会因"超过 2 张"而每张回血。
                  const std::string key = "rende";
                  int carry = c.eng->api_phase_counter(c.src_seat, key);
                  carry += static_cast<int>(give.size());
                  int heal = 0;
                  while (carry >= 2) { carry -= 2; ++heal; }
                  c.eng->api_set_phase_counter(c.src_seat, key, carry);   // 保存余数
                  for (int i = 0; i < heal; ++i)
                      c.eng->api_recover(c.src_seat, 1, "rende");
                  return true;
              }},
              // ★改为"可连续发动"：官方允许一阶段给出多张（第二张起回血），
              //   once_per_phase=true 会把"给出第二张"这条路彻底堵死。
              false, true,
              [](const EffectCtx& c, AskContext& ac) {
                  const PlayerState* p = c.src();
                  const GameStateData* d = c.data();
                  if (p == nullptr || d == nullptr || p->hand.empty()) return false;
                  std::vector<int> tg;
                  for (const auto& q : d->players)
                      if (q.alive && q.seat != c.src_seat) tg.push_back(q.seat);
                  if (tg.empty()) return false;
                  ac.ask_type       = AskType::CHOOSE_CARD_AND_TARGET;
                  ac.decider_seat   = c.src_seat;
                  ac.prompt         = "rende";
                  ac.option_cards   = p->hand;
                  ac.option_targets = tg;
                  ac.min_choose     = 1;
                  ac.max_choose     = static_cast<int>(p->hand.size());
                  ac.target_min     = 1;
                  ac.target_max     = 1;
                  return true;
              });

    }
    {
        // ---------- 【激将】（刘备，主公技）：其他蜀势力角色可代替你使用/打出【杀】 ----------
        // 权威：牌面"主公技，其他蜀势力角色可以在你需要时代替你使用或打出【杀】
        //       （视为由你使用或打出）"。
        // ★本阶段落地为"代答钩子"：主公需要【杀】时，同势力角色若有【杀】则代为打出。
        //   完整管线（询问同势力角色是否愿意）需 RESPOND 类 Ask 的多 decider 支持，
        //   已登记 S5.4b 后续。
        NeedUseHook h;
        h.id = "jijiang"; h.owner_hero = "liubei";
        h.is_lord = true;                 // ★P2-1：主公技
        h.need_name = static_cast<uint8_t>(BasicName::SHA);
        // ★H-14（S5 精审）：原此处的 `respond` 回调是**死代码**——
        //   NeedUseHook::respond 全工程零调用点（引擎只读 candidates，
        //   代打实际走 try_lord_call），且其中留有"曾把 ctx.card 置空"的危险残留，
        //   一旦被启用就会制造空牌（与已修的"幻影牌"同类故障）。
        //   代打链路功能不受影响，故删除。装备类 respond（【八卦阵】）已由
        //   Engine::try_equip_respond() 接线生效，二者互不干扰。
        // ★S5.4（补齐）：同上，蜀势力角色自愿代打（拒绝后询问下一位）
        h.candidates = [](const EffectCtx& ctx, std::vector<int>& out) {
            const GameStateData* d = ctx.data();
            if (d == nullptr) return;
            for (const auto& p : d->players) {
                if (!p.alive || p.seat == ctx.src_seat) continue;
                if (p.kingdom != Kingdom::SHU) continue;             // 仅蜀势力
                out.push_back(p.seat);
            }
        };
        register_needuse(h);

    }
}

}  // namespace sgs
