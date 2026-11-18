// sgs_core/src/cards/standard/basic.cpp —— 标准包基本牌（杀/闪/桃）（方案书 8.16.3 目录规范）
//
// ★为什么卡牌与武将技能分开存放：两者生命周期不同——卡牌随 `card_packs` 开关，
//   武将随 `hero_packs` 开关；注册入口也不同。历史文件 std_kits.cpp 装锦囊、
//   std_advanced.cpp 混装丈八等装备与武将技能，职责混乱，故本次拆分。
// ★权威出处：docs/三国杀官方规则集_第五章游戏卡牌.md（身份局描述），
//   结构化描述见 sgs_core/data/cards_desc_identity.json（由 tools/ 脚本生成）。
#include "sgs/skill_db.h"

#include "sgs/engine.h"

namespace sgs {
namespace {

using FN = TrickName;

}  // namespace


void register_basic_cards() {
    // ---------- 【杀】SHA ----------
    // 权威：出牌阶段限一次；目标=攻击范围内一名其他角色；造成 1 点伤害。
    // ★S5.3 审查 A2/B3/C6：修复前【杀】硬编码在 apply_card_effect 内、不走结算状态机，
    //   导致 InvalidityHook（仁王盾）与【无双】①对其完全失效。现统一登记为 CardEffect。
    // ★wuxie_able=false：【无懈可击】只能抵消锦囊，不能抵消【杀】。
    {
        CardEffect e;
        e.type = CardType::BASIC;
        e.name = static_cast<uint8_t>(BasicName::SHA);
        e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 0;
        e.response_basic = static_cast<int>(BasicName::SHAN);
        e.miss_effect_index = 0;
        e.wuxie_able = false;
        e.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr || !ctx.target_alive()) return false;
            ctx.eng->api_damage(ctx.src_seat, ctx.target_seat, 1, ctx.card, 0, "sha");
            return true;
        });
        register_card_effect(e);
    }

    // ---------- 【闪】SHAN ----------
    // 权威：以你为目标的【杀】生效前打出，抵消此【杀】。
    //   【闪】只能响应，不能主动使用（S5.3 审查 C6），故不登记 CardEffect 的
    //   主动使用入口；其响应语义由【杀】的 response_basic 声明。
    //   （此处保留占位注释，便于后续包在此追加【闪】的衍生用途。）

    // ---------- 【桃】TAO ----------
    // 官方（身份局，权威文档"使用方法①"）：
    //   使用时机：出牌阶段。使用目标：**包括你在内的一名已受伤的角色**。
    //   作用效果：目标角色**回复 1 点体力**。
    // ★S5 改造修正：修复前 `must_include_self=true` 且回血恒作用于 src_seat，
    //   导致对他人使用【桃】变成"自己回血"，与权威文档相悖。
    //   现改为作用于**目标**（target_seat），并保留"必须已受伤"的合法性判定
    //   （在 Query::is_legal_target 内）。
    // 注：官方"使用方法②"（濒死状态求桃）走独立的濒死求桃管线，
    //   不经过本 CardEffect，故此处不重复登记。
    {
        CardEffect e;
        e.type = CardType::BASIC;
        e.name = static_cast<uint8_t>(BasicName::TAO);
        e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 0;
        e.response_basic = -1;
        e.wuxie_able = false;
        e.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr || !ctx.target_alive()) return false;
            // ★回复作用于目标，而非使用者
            ctx.eng->api_recover(ctx.target_seat, 1, "tao");
            return true;
        });
        register_card_effect(e);
    }
}

}  // namespace sgs
