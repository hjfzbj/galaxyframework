// sgs_core/src/heroes/standard/machao.cpp —— 标准包武将技能：machao
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_machao() {
    {
        // 【铁骑】马超：使用【杀】指定目标后判定，红色 → 其不能使用【闪】响应
        skill("tieqi", "铁骑", "machao", SkillKind::TRIGGERED, Timing::CardAfterTargeting,
              [](const EffectCtx& c) {
                  // ★P1-6（S5.4 审查）：c.data() 必须**显式判空**后再取 current_seat。
                  //   红线 2.5.8 要求"空指针一律显式处理"；修复前依赖前面的条件
                  //   隐式兜底（eng!=nullptr 才返回非空的 data()），属隐式安全。
                  const GameStateData* d = c.data();
                  // ★A-1（S5 精审 H-04）：按**逻辑牌面**判【杀】——【武圣】红牌当
                  //   【杀】、【丈八】两牌当【杀】时实体牌不是杀，读实体牌会失效。
                  return c.eng != nullptr && d != nullptr &&
                         ctx_is_sha(c) &&
                         c.target_seat >= 0 && c.src_seat == d->current_seat;
              },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  const CardId jc = c.eng->api_judge_card(c.src_seat, "tieqi");
                  const CardSpec* sp = card_spec(jc);
                  if (sp == nullptr) return false;
                  if (!is_red(*sp)) return false;
                  // ★A4：只对**这一个目标**生效（多目标【杀】时其余目标仍可出【闪】）
                  c.eng->api_set_no_respond_target(c.target_seat);
                  return true;
              }});

    }
    {
        // ---------- 【马术】（马超）锁定技：你计算与其他角色的距离 -1 ----------
        // 权威：8.7 距离有向性——只减"我到别人"，不影响"别人到我"。
        RuleMod m{};
        m.id = K_MASHU; m.owner_hero = "machao";
        m.kind = RuleModKind::MY_DISTANCE_TO_OTHERS; m.value = -1;
        register_rulemod(m);

    }
}

}  // namespace sgs
