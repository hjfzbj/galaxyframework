// sgs_core/src/heroes/standard/xuchu.cpp —— 标准包武将技能：xuchu
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_xuchu() {
    {
        // ---------- 【裸衣】（许褚）：少摸一张牌，本回合【杀】/【决斗】伤害 +1 ----------
        // 官方是摸牌阶段的可选替代（"你可以少摸一张牌"），本阶段按 RuleMod 表达
        //   "摸牌数 -1 + 伤害 +1"的**持续**部分；"少摸"的可选性由触发技 luoyi 承担。
        RuleMod m;
        m.id = "luoyi_dmg"; m.owner_hero = "xuchu";
        m.kind = RuleModKind::DAMAGE_BONUS; m.value = 1;
        // 仅对【杀】/【决斗】生效（引擎在伤害管线按 ctx.card 判定，见 condition）
        m.condition = [](const EffectCtx& ctx) {
            // ★A-1（S5 精审 H-04）：按**逻辑牌面**判【杀】/【决斗】——
            //   【武圣】红牌当【杀】时实体牌是红牌，读实体牌会让裸衣加伤失效。
            const bool is_sha  = ctx_is_sha(ctx);
            const bool is_duel = ctx_is_trick_instant(ctx, TrickName::JUEDOU);
            if (!is_sha && !is_duel) return false;
            // ★P0-5（S5.4 审查）：必须再判"**本回合已发动**裸衣"。
            //   只判牌种会导致许褚【杀】伤害**永久 +1**（不发动裸衣也加），
            //   比"完全无效"更糟——这正是"修 bug 反而引入新 bug"的典型。
            //   伤害管线里 ctx.src_seat = 伤害来源（= 裸衣发动者），故按此查标记。
            return ctx.eng != nullptr &&
                   ctx.eng->api_has_turn_flag("luoyi#" + std::to_string(ctx.src_seat));
        };
        register_rulemod(m);

    }
    {
        // ---------- 【裸衣】（许褚）：摸牌阶段少摸一张（伤害 +1 由 RuleMod 承担）----------
        skill("luoyi", "裸衣", "xuchu", SkillKind::TRIGGERED,
              Timing::PhaseBetween_Judge_Draw,
              [](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  return c.eng != nullptr && d != nullptr &&
                         d->current_seat == c.src_seat && my_turn(c);
              },
              // ★S5.4（补齐）：官方是"摸牌阶段**少摸一张牌**"。
              //   修复前用"弃 1 张手牌"近似——净手牌数相同，但**摸的牌不同**，
              //   且会让手牌上限结算时机错位（弃牌发生在摸牌之后）。
              //   Cost::draw_minus 会被 apply_cost 写入 draw_mod_，
              //   而 run_phase_draw 在 fire_timing 之后才用 draw_mod_ 计算摸牌数，时序正确。
              [] {
                  Cost cs; cs.draw_minus = 1; return cs;
              }(),
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  // 效果本体是"本回合【杀】/【决斗】伤害 +1"，由 RuleMod luoyi_dmg 承担。
                  // ★P0-5：此处必须**打上回合标记**，否则 luoyi_dmg 的 condition
                  //   无法区分"本回合发动过"与"没发动过"，会退化成永久 +1。
                  //   该标记随 begin_turn 自动清空，不会跨回合。
                  c.eng->api_set_turn_flag("luoyi#" + std::to_string(c.src_seat));
                  return true;
              }});

    }
}

}  // namespace sgs
