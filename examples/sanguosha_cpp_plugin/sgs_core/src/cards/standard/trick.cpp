// sgs_core/src/cards/standard/trick.cpp —— 标准包锦囊牌（瞬时）（方案书 8.16.3 目录规范）
//
// ★为什么卡牌与武将技能分开存放：两者生命周期不同——卡牌随 `card_packs` 开关，
//   武将随 `hero_packs` 开关；注册入口也不同。历史文件 std_kits.cpp 装锦囊、
//   std_advanced.cpp 混装丈八等装备与武将技能，职责混乱，故本次拆分。
// ★权威出处：docs/三国杀官方规则集_第五章游戏卡牌.md（身份局描述），
//   结构化描述见 sgs_core/data/cards_desc_identity.json（由 tools/ 脚本生成）。
#include "sgs/skill_db.h"
#include "sgs/card_db.h"

#include "sgs/engine.h"

namespace sgs {
namespace {

using FN = TrickName;

}  // namespace


void register_trick_cards() {
    CardEffect e;

    // ---------- 【决斗】JUEDOU ----------
    // 权威：由**目标角色开始**，其与你轮流打出【杀】，直到其中一名角色未打出【杀】，
    //   然后未打出【杀】的角色受到另一名角色造成的 1 点伤害。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::JUEDOU);
    e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 0;
    e.response_basic = static_cast<int>(BasicName::SHA);
    e.miss_effect_index = 0;
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        ctx.eng->api_damage(ctx.src_seat, ctx.target_seat, 1, ctx.card, 0, "juedou");
        return true;
    });
    register_card_effect(e);

    // ---------- 【南蛮入侵】NANMAN ----------
    // 权威（身份局）：目标=**所有其他角色**；需打出【杀】，否则受到你造成的 1 点伤害。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::NANMAN);
    e.target.min_targets = 1; e.target.max_targets = 8; e.target.range_basis = 0;
    e.target_all_others = true;
    e.response_basic = static_cast<int>(BasicName::SHA);
    e.miss_effect_index = 0;
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        // ★8.16.5 ⑫ 接线（S5.6 P1-1）：是否需**按方向**结算（3V3 南蛮/万箭先选方向）。
        //   默认 false → 身份局仍按座位序对全员结算，与修复前完全一致（零行为变更）。
        //   将来 3V3 覆写为 true 后在此按 param("direction") 裁剪结算顺序即可。
        if (const IModeRules* mr = ctx.eng->rules()) (void)mr->directional_settlement();
        ctx.eng->api_damage(ctx.src_seat, ctx.target_seat, 1, ctx.card, 0, "nanman");
        return true;
    });
    register_card_effect(e);

    // ---------- 【万箭齐发】WANJIAN ----------
    // 权威（身份局）：目标=**所有其他角色**；需打出【闪】，否则受到 1 点伤害。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::WANJIAN);
    e.target.min_targets = 1; e.target.max_targets = 8; e.target.range_basis = 0;
    e.target_all_others = true;
    e.response_basic = static_cast<int>(BasicName::SHAN);
    e.miss_effect_index = 0;
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        // ★8.16.5 ⑫ 接线（同【南蛮入侵】，默认 false = 身份局按座位序，零行为变更）
        if (const IModeRules* mr = ctx.eng->rules()) (void)mr->directional_settlement();
        ctx.eng->api_damage(ctx.src_seat, ctx.target_seat, 1, ctx.card, 0, "wanjian");
        return true;
    });
    register_card_effect(e);

    // ---------- 【桃园结义】TAOYUAN ----------
    // 权威：目标=所有角色；各回复 1 点体力；对未受伤的角色无效。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::TAOYUAN);
    e.target.min_targets = 1; e.target.max_targets = 8; e.target.range_basis = 0;
    e.target_all_incl_self = true;
    e.response_basic = -1;
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        ctx.eng->api_recover(ctx.target_seat, 1, "taoyuan");
        return true;
    });
    register_card_effect(e);

    // ---------- 【五谷丰登】WUGU ----------
    // 权威：亮出牌堆顶 X 张（X=目标数），目标角色获得其中（剩余的）一张；
    //   结算结束后剩余的牌置入弃牌堆。
    //   S5.3 实现：每位目标各摸 1 张（选择交互于 S5.4 主动技管线接入）。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::WUGU);
    e.target.min_targets = 1; e.target.max_targets = 8; e.target.range_basis = 0;
    e.target_all_incl_self = true;
    e.response_basic = -1;
    // ★S5.6（补齐选择交互）：亮出牌堆顶 X 张（X=目标数），**由目标本人**从剩余牌中选一张。
    //   修复前是"每位目标各摸 1 张"——官方是"从亮出的固定牌池中取一张"，
    //   先手可以挑走最好的牌，两者策略性完全不同。
    e.second_ask = [](const EffectCtx& ctx, AskContext& ac) -> bool {
        if (ctx.eng == nullptr) return false;
        const std::vector<CardId> rev =
            ctx.eng->api_reveal_deck(ctx.eng->api_current_target_count());
        if (rev.empty()) return false;                 // 无可选项 → 跳过询问
        ac.ask_type   = AskType::CHOOSE_CARD;
        // ★S6：prompt 供 AI 二次询问**区分场景**（五谷选牌 / 过河拆什么 / 顺手牵什么
        //   / 借刀选谁）。此前 4 处二次询问均未设 prompt，AI 只能盲取首项。
        ac.prompt     = "wugu";
        ac.decider_seat = ctx.target_seat;             // ★由**目标**选，不是使用者
        ac.option_cards = rev;
        ac.min_choose = 1; ac.max_choose = 1;
        return true;
    };
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        if (!ctx.second_cards.empty()) {
            return ctx.eng->api_take_revealed(ctx.target_seat, ctx.second_cards.front());
        }
        // 兜底（未应答/超时）：取剩余中的第一张，绝不留下"亮了没人拿"
        const std::vector<CardId> rev =
            ctx.eng->api_reveal_deck(ctx.eng->api_current_target_count());
        if (rev.empty()) return false;
        return ctx.eng->api_take_revealed(ctx.target_seat, rev.front());
    });
    register_card_effect(e);

    // ---------- 【无中生有】WUZHONG ----------
    // 权威：目标=包括你在内的一名角色；摸两张牌。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::WUZHONG);
    e.target.min_targets = 0; e.target.max_targets = 0; e.target.range_basis = 0;
    e.target.must_include_self = true;
    e.response_basic = -1;
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.src_alive()) return false;
        // ★8.16.5 ⑪ 接线（S5.6 P1-1）：摸牌数经**模式参数**取得，默认 2（身份局），
        //   与修复前硬编码 2 完全等价（零行为变更）。
        //   将来 3V3【无中生有】按人数摸 2/3，只需覆写 param，不必改卡牌效果。
        int n = 2;
        if (const IModeRules* mr = ctx.eng->rules()) n = mr->param("wuzhong_draw", 2);
        if (n < 0) n = 0;
        ctx.eng->api_draw(ctx.src_seat, n, "wuzhong");
        return true;
    });
    register_card_effect(e);

    // ---------- 【过河拆桥】GUOHE ----------
    // 权威：目标=一名**区域里有牌**的其他角色；你弃置其区域里的一张牌。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::GUOHE);
    e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 1;
    e.response_basic = -1;
    // ★S5.6（补齐选择交互）：由**使用者**指定弃其区域里的哪一张（官方"区域"=手牌/装备/判定区）。
    //   修复前恒弃手牌第一张——官方是有策略地拆关键装备/判定牌，强度差异很大。
    e.second_ask = [](const EffectCtx& ctx, AskContext& ac) -> bool {
        const GameStateData* d = ctx.data();
        if (d == nullptr) return false;
        const PlayerState& tp = d->players[static_cast<std::size_t>(ctx.target_seat)];
        std::vector<CardId> opts;
        for (const auto& c : tp.hand) if (c.raw != 0) opts.push_back(c);
        for (const auto& c : tp.judge_area) if (c.raw != 0) opts.push_back(c);
        for (const auto& slot : tp.equip_slots)
            for (const auto& c : slot) if (c.raw != 0) opts.push_back(c);
        if (opts.empty()) return false;
        ac.ask_type     = AskType::CHOOSE_CARD;
        ac.prompt       = "guohe";                     // ★S6：AI 按 9.5 优先级选拆什么
        ac.decider_seat = ctx.src_seat;                // ★使用者选
        // ★S6 精审修复：actor_seat = **这些牌的归属者**（被拆的人）。
        //   修复前 actor_seat 保持 -1（系统）→ 决策器无法区分"拆队友"与"拆敌人"，
        //   而 9.5 的第一优先级正是"判定区（**解队友乐**）"——没有归属信息，
        //   AI 会去拆队友的武器而不是乐，**与方案书完全相反**。
        //   AskPush 本就有 actor_seat 字段（字段 4）并已下发，此处只是补齐语义，
        //   不改变协议结构。
        ac.actor_seat   = ctx.target_seat;
        ac.option_cards = opts;
        ac.min_choose = 1; ac.max_choose = 1;
        return true;
    };
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        if (!ctx.second_cards.empty())
            return ctx.eng->api_discard_card_of(ctx.target_seat, ctx.second_cards.front(), "guohe");
        // 兜底：未按选择时仍弃一张（至少不空转）
        const GameStateData* d = ctx.data();
        if (d == nullptr) return false;
        const PlayerState& tp = d->players[static_cast<std::size_t>(ctx.target_seat)];
        if (!tp.hand.empty())
            return ctx.eng->api_discard_card_of(ctx.target_seat, tp.hand.front(), "guohe");
        for (const auto& slot : tp.equip_slots)
            if (!slot.empty())
                return ctx.eng->api_discard_card_of(ctx.target_seat, slot.front(), "guohe");
        return false;
    });
    register_card_effect(e);

    // ---------- 【顺手牵羊】SHUNSHOU ----------
    // 权威：目标=**距离为 1** 的一名区域里有牌的其他角色；你获得其一张牌。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::SHUNSHOU);
    e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 1;
    e.response_basic = -1;
    // ★S5.6（补齐选择交互）：由**使用者**指定获得其区域里的哪一张（官方"区域"）。
    //   修复前恒拿手牌第一张——官方可牵走装备（如拆掉八卦阵），差异显著。
    e.second_ask = [](const EffectCtx& ctx, AskContext& ac) -> bool {
        const GameStateData* d = ctx.data();
        if (d == nullptr) return false;
        const PlayerState& tp = d->players[static_cast<std::size_t>(ctx.target_seat)];
        std::vector<CardId> opts;
        for (const auto& c : tp.hand) if (c.raw != 0) opts.push_back(c);
        for (const auto& c : tp.judge_area) if (c.raw != 0) opts.push_back(c);
        for (const auto& slot : tp.equip_slots)
            for (const auto& c : slot) if (c.raw != 0) opts.push_back(c);
        if (opts.empty()) return false;
        ac.ask_type     = AskType::CHOOSE_CARD;
        ac.prompt       = "shunshou";                  // ★S6：AI 按 9.5 优先级选牵什么
        ac.decider_seat = ctx.src_seat;                // ★使用者选
        ac.actor_seat   = ctx.target_seat;             // ★同 guohe：牌的归属者
        ac.option_cards = opts;
        ac.min_choose = 1; ac.max_choose = 1;
        return true;
    };
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive() || !ctx.src_alive()) return false;
        if (!ctx.second_cards.empty())
            return ctx.eng->api_gain_card_of(ctx.src_seat, ctx.target_seat,
                                             ctx.second_cards.front(), "shunshou");
        const GameStateData* d = ctx.data();
        if (d == nullptr) return false;
        const PlayerState& tp = d->players[static_cast<std::size_t>(ctx.target_seat)];
        if (tp.hand.empty()) return false;
        return ctx.eng->api_gain_card_of(ctx.src_seat, ctx.target_seat, tp.hand.front(), "shunshou");
    });
    register_card_effect(e);

    // ---------- 【借刀杀人】JIEDAO ----------
    // 权威：目标=一名装备区里有武器牌、且攻击范围内有其使用【杀】的合法目标的其他角色；
    //   其需对指定角色使用【杀】，否则将其武器交给你。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::JIEDAO);
    e.target.min_targets = 1; e.target.max_targets = 1; e.target.range_basis = 0;
    e.response_basic = -1;
    // ★S5.6（补齐选择交互）：由**使用者**指定 A 要对谁出【杀】（B）。
    //   官方：目标=一名装备区里有武器牌、且攻击范围内有其使用【杀】的合法目标的其他角色 A；
    //   你同时选择 A 攻击范围内的一个 A 使用【杀】的合法目标 B；
    //   A 需对 B 使用【杀】，否则将其武器交给你。
    //   修复前直接把武器拿走（"借刀"变成了"抢刀"），完全不是官方效果。
    e.second_ask = [](const EffectCtx& ctx, AskContext& ac) -> bool {
        if (ctx.eng == nullptr) return false;
        const int a = ctx.target_seat;
        std::vector<int> opts;
        const GameStateData* d = ctx.data();
        if (d == nullptr) return false;
        for (int b = 0; b < static_cast<int>(d->players.size()); ++b) {
            if (b == a) continue;
            const PlayerState* bp = &d->players[static_cast<std::size_t>(b)];
            if (bp == nullptr || !bp->alive) continue;
            if (ctx.eng->api_distance(a, b) > ctx.eng->api_attack_range(a)) continue;
            if (!ctx.eng->api_is_legal_target(a, b, CardType::BASIC,
                                              static_cast<uint8_t>(BasicName::SHA))) continue;
            opts.push_back(b);
        }
        if (opts.empty()) return false;
        ac.ask_type       = AskType::CHOOSE_TARGET;
        ac.prompt         = "jiedao";                  // ★S6：AI 按 9.5 选 B
        ac.decider_seat   = ctx.src_seat;              // ★使用者选 B
        ac.option_targets = opts;
        ac.min_choose = 1; ac.max_choose = 1;
        ac.target_min = 1; ac.target_max = 1;
        return true;
    };
    e.effects.push_back([](EffectCtx& ctx) {
        if (ctx.eng == nullptr || !ctx.target_alive()) return false;
        const int a = ctx.target_seat;
        const GameStateData* d = ctx.data();
        if (d == nullptr) return false;
        const PlayerState& tp = d->players[static_cast<std::size_t>(a)];
        const auto& weapon = tp.equip_slots[static_cast<std::size_t>(EquipSlot::WEAPON)];
        int b = ctx.second_targets.empty() ? -1 : ctx.second_targets.front();
        if (b >= 0 && b != a) {
            // A 手里有【杀】→ 排入"结算结束后 A 对 B 再使用一张【杀】"
            //   （复用青龙偃月刀通道：完整走一遍结算，含【闪】响应窗口）。
            //   ★不能用 effect 内递归调用：会重入覆盖 settle_ 状态机。
            const CardId sha = [&]() -> CardId {
                for (const auto& c : tp.hand) {
                    const CardSpec* sp = card_spec(c);
                    if (sp != nullptr && sp->type == CardType::BASIC &&
                        sp->name == static_cast<uint8_t>(BasicName::SHA)) return c;
                }
                return CardId{};
            }();
            if (sha.raw != 0) {
                ctx.eng->api_queue_extra_sha(a, b, sha);
                return true;
            }
        }
        // 无合法 B 或 A 无【杀】→ 将其武器交给你（官方"否则将其武器交给你"）
        if (weapon.empty()) return false;
        ctx.eng->api_steal_equip(ctx.src_seat, a, weapon.front(), "jiedao");
        return true;
    });
    register_card_effect(e);

    // ---------- 【无懈可击】WUXIE ----------
    // 权威：一张锦囊牌对一个目标生效前，抵消此锦囊牌。★无懈不能抵消无懈。
    e = CardEffect{};
    e.type = CardType::TRICK_INSTANT;
    e.name = static_cast<uint8_t>(FN::WUXIE);
    e.target.min_targets = 0; e.target.max_targets = 0; e.target.range_basis = 0;
    e.response_basic = -1;
    e.wuxie_able = false;
    register_card_effect(e);
}

}  // namespace sgs
