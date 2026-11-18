// sgs_core/src/heroes/standard/zhugeliang.cpp —— 标准包武将技能：zhugeliang
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_zhugeliang() {
    {
        // ---------- 【观星】（诸葛亮）：准备阶段观看牌堆顶 X 张并重排 ----------
        // 权威：X = 存活角色数且至多为 5。
        // ★简化：观看后按原序放回（不做重排选择）；重排交互需客户端多选排序 UI，
        //   已登记 S5.4b 后续（引擎侧 api_peek_deck / api_reorder_deck 已就位）。
        skill("guanxing", "观星", "zhugeliang", SkillKind::TRIGGERED, Timing::PhaseStart,
              [](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  return c.eng != nullptr && d != nullptr &&
                         d->current_seat == c.src_seat &&
                         d->current_phase == Phase::PREPARE && my_turn(c);
              },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  int alive = 0;
                  for (const auto& p : d->players) if (p.alive) ++alive;
                  int x = alive > 5 ? 5 : alive;
                  if (x <= 0) return false;
                  // ★H-20（S5 精审）：方案书 8.13-L3「观星 5 张但牌堆+弃牌不足则平局」。
                  //   修复前 api_peek_deck 内部用 min(n, deck.size()) **静默返回较少张数**，
                  //   观星"看不满 X 张"却不判平局 —— 对局继续跑且无任何报错，
                  //   是典型的"不崩溃、黑盒端到端测不出"的静默不一致。
                  if (!c.eng->deck_has_enough(x)) {
                      c.eng->declare_draw_empty("guanxing_draw_empty");
                      return true;
                  }
                  const std::vector<CardId> top = c.eng->api_peek_deck(x);
                  if (top.empty()) return false;
                  // ★S5.4（补齐）：放置位置由玩家选择（0=牌堆顶 / 1=牌堆底）。
                  //   修复前固定放回牌堆顶，玩家无法把废牌压到底。
                  //   ★仍简化：官方是"按**任意顺序**置于顶或底"，完整排序交互需
                  //     客户端排序 UI + 新的排序类 AskType，已登记（见测试文档 8.9）。
                  c.eng->api_reorder_deck(top, c.second_option == 1);
                  return true;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  ac.ask_type      = AskType::CHOOSE_OPTIONS;
                  ac.decider_seat  = c.src_seat;
                  ac.prompt        = "guanxing";
                  ac.option_ids    = {0, 1};
                  ac.option_labels = {"to_top", "to_bottom"};
                  ac.min_choose    = 1;
                  ac.max_choose    = 1;
                  return true;
              });

    }
    {
        // ---------- 【空城】（诸葛亮）锁定技 ----------
        // 牌面："若你没有手牌，你不能成为【杀】或【决斗】的目标"
        // ★合法性钩子（不能指定为目标），不是"令牌无效"——二者区分见 8.6 C/D。
        LegalityHook lh;
        lh.id = K_KONGCHENG; lh.owner_hero = "zhugeliang";
        lh.block = [](const EffectCtx& ctx) {
            const PlayerState* p = ctx.target();
            // ★has_hand_cards：客户端镜像里他人 hand 恒空（只有 hand_count），
            //   直接判 hand.empty() 会让本地把"有手牌的诸葛亮"当成空城 →
            //   与服务端下发的可指定目标分叉（12.6 一致性断言假警）。
            if (p == nullptr || has_hand_cards(*p)) return false;
            return ctx_is_sha(ctx) || ctx_is_trick_any(ctx, TrickName::JUEDOU);
        };
        register_legality(lh);

    }
}

}  // namespace sgs
