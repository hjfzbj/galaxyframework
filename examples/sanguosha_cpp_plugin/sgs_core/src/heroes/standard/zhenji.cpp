// sgs_core/src/heroes/standard/zhenji.cpp —— 标准包武将技能：zhenji
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_zhenji() {
    {
        // 【倾国】甄姬：黑色手牌当【闪】
        {
            ViewAsDef v;
            v.id = "qingguo"; v.owner_hero = "zhenji";
            v.as_type = CardType::BASIC;
            v.as_name = static_cast<uint8_t>(BasicName::SHAN);
            v.need_cards = 1;
            v.filter.from_hand = true;
            v.card_test = [](const CardSpec& sp) { return is_black(sp); };
            register_viewas(v);
        }
    }
    {
        // ---------- 【洛神】（甄姬）：准备阶段判定，黑色则获得并可重复 ----------
        // ★循环判定的终止条件必须显式：非黑即停，且设上限防死循环。
        skill("luoshen", "洛神", "zhenji", SkillKind::TRIGGERED, Timing::PhaseStart,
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
                  int got = 0;
                  // ★S9 验收：判定可能因【鬼才】改判挂起。c.int_arg 记录循环进度，
                  //   引擎恢复后会带着同一份 ctx 重跑效果，从挂起的那次判定继续
                  //   （此前已获得的牌不会重复获得）。
                  // ★上限 20：牌堆耗尽时 run_judge 会回洗，若无上限会无限循环
                  for (int i = c.int_arg; i < 20; ++i) {
                      c.int_arg = i;
                      const CardId jc = c.eng->api_judge_card(c.src_seat, "luoshen");
                      if (jc.raw == 0) break;
                      const CardSpec* sp = card_spec(jc);
                      if (sp == nullptr || !is_black(*sp)) break;
                      c.eng->api_gain_card(c.src_seat, jc);
                      ++got;
                  }
                  return got > 0;
              }});

    }
}

}  // namespace sgs
