// sgs_core/src/cards/standard/delayed.cpp —— 标准包延时锦囊（乐不思蜀/闪电）（方案书 8.16.3 目录规范）
//
// ★权威出处：docs/三国杀官方规则集_第五章游戏卡牌.md（身份局描述）。
// ★与武将技能分离的原因：生命周期不同（card_packs vs hero_packs）、注册入口不同。
#include "sgs/skill_db.h"

#include "sgs/engine.h"

namespace sgs {
namespace {

using FN = TrickName;

}  // namespace

void register_delayed_cards() {
    // ---------- 【乐不思蜀】LEBUSISHU ----------
    // 权威（身份局）：出牌阶段，目标一名其他角色；其判定，若结果不为♥，跳过出牌阶段。
    // delayed_flow=false：判完即进弃牌堆（官方未要求流转）。
    CardEffect e;
    e.type = CardType::TRICK_DELAYED;
    e.name = static_cast<uint8_t>(FN::LEBUSISHU);
    e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 0;
    e.delayed = true;
    e.delayed_flow = false;
    e.hit_test = [](const CardSpec& jc) { return jc.suit != Suit::HEART; };
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr) return false;
        ctx.eng->api_skip_phase(ctx.target_seat, static_cast<int>(Phase::PLAY), "lebusishu");
        return true;
    });
    register_card_effect(e);

    // ---------- 【闪电】SHANDIAN ----------
    // 权威（身份局）：出牌阶段，目标=你；判定，若结果为♠2～9：受到 3 点**无来源**的
    //   雷电伤害，将此【闪电】置入弃牌堆。
    //   ★流转规则（官方）："【闪电】在使用结算结束后／目标角色被取消后，若对应的实体牌
    //     在处理区／判定区里，须将对应的实体牌置入其下家的判定区。若其下家不是此【闪电】
    //     的合法目标，则将对应的实体牌置入其下家的下家的判定区，以此类推。若所有角色都
    //     不是此【闪电】的合法目标，则将对应的实体牌置入其判定区。"
    //   ★S5 改造：新增 CardEffect::delayed_flow，命中→弃牌堆，未命中→流转下家
    //     （引擎 delayed 判定处已按 delayed_flow 分支，见 engine.cpp）。
    //     修复前判完一律进弃牌堆 →【闪电】只判定一次即离场。
    e = CardEffect{};
    e.type = CardType::TRICK_DELAYED;
    e.name = static_cast<uint8_t>(FN::SHANDIAN);
    e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 0;
    e.delayed = true;
    e.delayed_flow = true;
    e.hit_test = [](const CardSpec& jc) {
        return jc.suit == Suit::SPADE && jc.rank >= Rank::R2 && jc.rank <= Rank::R9;
    };
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        // property=2 = 雷（8.6：属性伤害才触发连环传导）；from=-1 = 无来源
        ctx.eng->api_damage(-1, ctx.target_seat, 3, ctx.card, 2, "shandian");
        return true;
    });
    register_card_effect(e);
}

}  // namespace sgs
