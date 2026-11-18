// sgs_core/src/cards/standard/weapon.cpp —— 标准包武器（9 张）（方案书 8.16.3 目录规范）
//
// ★权威出处：docs/三国杀官方规则集_第五章游戏卡牌.md（身份局描述）。
// ★与武将技能分离的原因：生命周期不同（card_packs vs hero_packs）、注册入口不同。
// ★攻击范围来自 cards_standard.json 的 range 字段（数据），本文件只实现**技能**部分。
#include "sgs/skill_db.h"

#include "sgs/card_db.h"
#include "sgs/engine.h"

namespace sgs {
namespace {

using FN = TrickName;

bool is_sha_card(const CardId& c) {
    const CardSpec* sp = card_spec(c);
    return sp != nullptr && sp->type == CardType::BASIC &&
           sp->name == static_cast<uint8_t>(BasicName::SHA);
}
// ★A-1（S5 精审 H-04）：武器技能一律用 ctx_is_sha(ctx) 读**逻辑牌面**。
//   上面 is_sha_card(CardId) 只保留给"在手牌里找一张杀"这类**选牌**场景
//   （青龙偃月刀追加出杀），不用于判定"本次结算的牌是不是杀"。

// 取该座位手牌中第一张【杀】（青龙偃月刀追加使用用）
CardId first_sha_in_hand(const PlayerState& p) {
    for (const auto& c : p.hand) {
        const CardSpec* sp = card_spec(c);
        if (sp != nullptr && sp->type == CardType::BASIC &&
            sp->name == static_cast<uint8_t>(BasicName::SHA)) return c;
    }
    return CardId{};
}

}  // namespace

void register_weapon_cards() {
    // ============================================================
    //  A. 无主动技能 / 纯修正类武器
    // ============================================================

    // ---------- 诸葛连弩 ZHUGELIAN（攻1）----------
    // 权威："你使用【杀】无次数限制"。
    // ★由 std_locked.cpp 搬迁至此（8.16.3：卡牌技能不混在武将技能文件里）。
    {
        RuleMod zm;
        zm.id = "zhugeliannu"; zm.owner_hero = "ZHUGELIAN"; zm.from_equip = true;
        zm.kind = RuleModKind::SHA_BYPASS_EXTRA; zm.value = 1;
        register_rulemod(zm);
    }

    // ---------- 丈八蛇矛 ZHANGBA（攻3）----------
    // 权威："你可以将两张手牌当【杀】使用或打出"。
    // ★由 std_advanced.cpp 搬迁至此。need_cards=2 是本包唯一的多牌转化，
    //   引擎枚举选项时必须按 2 张组合（option_group_id）。
    {
        ViewAsDef v;
        v.id = "ZHANGBA"; v.owner_hero = "ZHANGBA"; v.from_equip = true;
        v.as_type = CardType::BASIC;
        v.as_name = static_cast<uint8_t>(BasicName::SHA);
        v.need_cards = 2;
        v.filter.from_hand = true;
        register_viewas(v);
    }

    // ---------- 方天画戟 FANGTIAN（攻4）----------
    // 权威："若你使用的【杀】是你最后的手牌，则你可以额外指定两名角色为目标"。
    // ★EXTRA_TARGET_COUNT：由 run_phase_play 在构造 USE_CARD 时读取并加到 target_max。
    //   condition 判据 = 该牌是【杀】且**手牌恰为 1 张**（此时必然是最后的手牌）。
    {
        RuleMod m;
        m.id = "fangtian_extra_target"; m.owner_hero = "FANGTIAN"; m.from_equip = true;
        m.kind = RuleModKind::EXTRA_TARGET_COUNT; m.value = 2;
        m.condition = [](const EffectCtx& ctx) {
            if (!ctx_is_sha(ctx)) return false;
            const PlayerState* p = ctx.src();
            return p != nullptr && p->hand.size() == 1;
        };
        register_rulemod(m);
    }

    // ---------- 麒麟弓 QILIN（攻5）----------
    // 权威："当你使用【杀】对目标角色造成伤害时，你可弃置其装备区里的一张坐骑牌"。
    {
        SkillDef s;
        s.id = "qilin_bow";
        s.name_cn = "麒麟弓";
        s.owner_hero = "QILIN";
        s.from_equip = true;
        s.kind = SkillKind::TRIGGERED;
        s.timing = Timing::DamageEnd;
        s.condition = [](const EffectCtx& ctx) {
            const GameStateData* d = ctx.data();
            if (d == nullptr || ctx.target_seat < 0) return false;
            const PlayerState& tp = d->players[static_cast<std::size_t>(ctx.target_seat)];
            return !tp.equip_slots[static_cast<std::size_t>(EquipSlot::HORSE_MINUS)].empty()
                || !tp.equip_slots[static_cast<std::size_t>(EquipSlot::HORSE_PLUS)].empty();
        };
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const GameStateData* d = ctx.data();
            if (d == nullptr || ctx.target_seat < 0) return false;
            const PlayerState& tp = d->players[static_cast<std::size_t>(ctx.target_seat)];
            for (auto slot : {EquipSlot::HORSE_MINUS, EquipSlot::HORSE_PLUS}) {
                const auto& v = tp.equip_slots[static_cast<std::size_t>(slot)];
                if (!v.empty()) {
                    ctx.eng->api_move_to_discard(v.front(), "qilin_bow");
                    return true;
                }
            }
            return false;
        });
        register_skill(s);
    }

    // ============================================================
    //  B. 锁定/触发类武器（S5.6 补齐）
    // ============================================================

    // ---------- 青釭剑 QINGGANG（攻2）----------
    // 权威："锁定技，你使用【杀】时无视目标角色的防具"。
    // ★实现：CardAfterTargeting（已按目标逐个 fire）内置位 ignore_armor_target，
    //   card_invalid_for 据此跳过所有 InvalidityHook.from_armor 的钩子。
    //   ★必须是"来自防具的钩子"而非全部钩子——否则【空城】等武将技也被无视。
    {
        SkillDef s;
        s.id = "qinggang_jian";
        s.name_cn = "青釭剑";
        s.owner_hero = "QINGGANG";
        s.from_equip = true;
        s.kind = SkillKind::LOCKED;
        s.timing = Timing::CardAfterTargeting;
        s.condition = [](const EffectCtx& ctx) {
            return ctx.eng != nullptr && ctx.target_seat >= 0 && ctx_is_sha(ctx);
        };
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            ctx.eng->api_set_ignore_armor(ctx.target_seat);
            return true;
        });
        register_skill(s);
    }

    // ---------- 寒冰剑 HANBING（攻2）----------
    // 权威："当你使用【杀】对目标角色造成伤害时，你可防止此伤害，
    //        改为依次弃置其两张牌"。
    // ★时机取 DamageCausing（"造成伤害时"），在③受到伤害时之后由引擎读取
    //   damage_prevented_ 判定 prevented，从而跳过④扣血。
    {
        SkillDef s;
        s.id = "hanbing_jian";
        s.name_cn = "寒冰剑";
        s.owner_hero = "HANBING";
        s.from_equip = true;
        s.kind = SkillKind::TRIGGERED;
        s.timing = Timing::DamageCausing;
        s.condition = [](const EffectCtx& ctx) {
            if (!ctx_is_sha(ctx)) return false;
            const PlayerState* tp = ctx.target();
            if (tp == nullptr || !tp->alive) return false;
            // 目标必须至少有一张牌可弃（手牌或装备），否则"防止伤害"无意义
            if (!tp->hand.empty()) return true;
            for (const auto& sl : tp->equip_slots) if (!sl.empty()) return true;
            return false;
        };
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const PlayerState* tp = ctx.target();
            if (tp == nullptr) return false;
            ctx.eng->api_prevent_damage();      // ★先防止伤害
            // ★P0-1（S5.6 审查）：**先收集待弃牌 id，循环结束后再逐个弃**。
            //   修复前在 `for (const auto& c : tp->hand)` 内直接调 api_move_to_discard，
            //   而该 API 内部 detach_card 会从**正在遍历的同一个 hand** 里 erase：
            //   ① erase 后元素前移、++it 跳过一张 → 手牌 [A,B,C] 弃 2 张实际弃 A、C；
            //   ② 末尾元素被 erase 后 ++it 越过 end() → 迭代器失效（UB）。
            //   编译无任何告警（-Wall/-Wextra/-Wpedantic 均不覆盖运行时 UB），
            //   黑盒也测不出，属静默错误，故必须以"先收集后删除"的形态固化。
            std::vector<CardId> to_discard;
            to_discard.reserve(2);
            // ①先弃手牌
            for (const auto& c : tp->hand) {
                if (to_discard.size() >= 2) break;
                to_discard.push_back(c);
            }
            // ②手牌不足再弃装备（官方"其两张牌"含装备区）
            if (to_discard.size() < 2) {
                for (const auto& sl : tp->equip_slots) {
                    if (to_discard.size() >= 2) break;
                    if (!sl.empty()) to_discard.push_back(sl.front());
                }
            }
            for (const CardId& c : to_discard) ctx.eng->api_move_to_discard(c, "hanbing");
            return true;
        });
        register_skill(s);
    }

    // ---------- 贯石斧 GUANSHI（攻3）----------
    // 权威："当你使用的【杀】被目标角色使用的【闪】抵消时，
    //        你可弃置两张牌，令此【杀】依然对其生效"。
    // ★时机 CardResponded（S5.6 新增："响应已成功打出之后"）。
    {
        SkillDef s;
        s.id = "guanshi_fu";
        s.name_cn = "贯石斧";
        s.owner_hero = "GUANSHI";
        s.from_equip = true;
        s.kind = SkillKind::TRIGGERED;
        s.timing = Timing::CardResponded;
        s.condition = [](const EffectCtx& ctx) {
            if (!ctx_is_sha(ctx)) return false;
            const PlayerState* p = ctx.src();
            // 需弃两张牌：手牌 ≥2，或手牌 + 装备 ≥2
            if (p == nullptr) return false;
            std::size_t n = p->hand.size();
            for (const auto& sl : p->equip_slots) n += sl.size();
            return n >= 2;
        };
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const PlayerState* p = ctx.src();
            if (p == nullptr) return false;
            // ★P0-1（S5.6 审查）：同【寒冰剑】，先收集后删除，避免遍历中 erase
            //   → 迭代器失效（UB）/ 跳过一张牌。
            std::vector<CardId> to_discard;
            to_discard.reserve(2);
            for (const auto& c : p->hand) {
                if (to_discard.size() >= 2) break;
                to_discard.push_back(c);
            }
            if (to_discard.size() < 2) {
                for (const auto& sl : p->equip_slots) {
                    if (to_discard.size() >= 2) break;
                    if (!sl.empty()) to_discard.push_back(sl.front());
                }
            }
            for (const CardId& c : to_discard) ctx.eng->api_move_to_discard(c, "guanshi");
            ctx.eng->api_force_effect();        // ★令此【杀】依然生效
            return true;
        });
        register_skill(s);
    }

    // ---------- 青龙偃月刀 QINGLONG（攻3）----------
    // 权威："当你使用的【杀】被目标角色使用的【闪】抵消时，
    //        你可对其再使用一张【杀】"。
    // ★second_ask 让玩家选要用的那张【杀】；effect 只做**登记**，
    //   真正的重入由 continue_settlement 末尾发起（避免重入覆盖 settle_）。
    {
        SkillDef s;
        s.id = "qinglong_dao";
        s.name_cn = "青龙偃月刀";
        s.owner_hero = "QINGLONG";
        s.from_equip = true;
        s.kind = SkillKind::TRIGGERED;
        s.timing = Timing::CardResponded;
        s.condition = [](const EffectCtx& ctx) {
            if (!ctx_is_sha(ctx)) return false;
            const PlayerState* p = ctx.src();
            return p != nullptr && first_sha_in_hand(*p).raw != 0;
        };
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const PlayerState* p = ctx.src();
            if (p == nullptr) return false;
            CardId c;
            if (!ctx.second_cards.empty()) c = ctx.second_cards.front();
            else c = first_sha_in_hand(*p);
            if (c.raw == 0) return false;
            ctx.eng->api_queue_extra_sha(ctx.src_seat, ctx.target_seat, c);
            return true;
        });
        s.second_ask = [](const EffectCtx& c, AskContext& ac) {
            const PlayerState* p = c.src();
            if (p == nullptr) return false;
            std::vector<CardId> shas;
            for (const auto& x : p->hand)
                if (is_sha_card(x)) shas.push_back(x);
            if (shas.empty()) return false;     // 无可选项 → 跳过询问
            ac.ask_type     = AskType::CHOOSE_CARD;
            ac.decider_seat = c.src_seat;
            ac.prompt       = "qinglong";
            ac.option_cards = shas;
            ac.min_choose   = 1;
            ac.max_choose   = 1;
            return true;
        };
        register_skill(s);
    }

    // ---------- 雌雄双股剑 CIXIONG（攻2）----------
    // 权威："当你使用【杀】指定一名**异性**角色为目标后，
    //        你可令其弃置一张手牌，或令你摸一张牌"（由**目标**二选一）。
    // ★CardAfterTargeting 已按目标逐个 fire（S5.4a 审查 A4），故此处可拿到目标。
    // ★decider 是**目标**（不是装备者）——官方由被指定者选择。
    {
        SkillDef s;
        s.id = "cixiong_jian";
        s.name_cn = "雌雄双股剑";
        s.owner_hero = "CIXIONG";
        s.from_equip = true;
        s.kind = SkillKind::TRIGGERED;
        s.timing = Timing::CardAfterTargeting;
        s.condition = [](const EffectCtx& ctx) {
            if (!ctx_is_sha(ctx)) return false;
            const PlayerState* me = ctx.src();
            const PlayerState* tp = ctx.target();
            if (me == nullptr || tp == nullptr || !tp->alive) return false;
            return me->male != tp->male;        // ★异性
        };
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const PlayerState* tp = ctx.target();
            if (tp == nullptr) return false;
            // option 0 = 目标弃一张手牌；option 1 = 装备者摸一张
            const bool discard_opt = (ctx.second_option != 1);
            if (discard_opt && !tp->hand.empty()) {
                ctx.eng->api_move_to_discard(tp->hand.front(), "cixiong");
                return true;
            }
            ctx.eng->api_draw(ctx.src_seat, 1, "cixiong");
            return true;
        });
        s.second_ask = [](const EffectCtx& c, AskContext& ac) {
            const PlayerState* tp = c.target();
            if (tp == nullptr) return false;
            ac.ask_type     = AskType::CHOOSE_OPTIONS;
            ac.decider_seat = c.target_seat;    // ★由**目标**选择（官方口径）
            ac.prompt       = "cixiong";
            ac.option_ids   = {0, 1};
            ac.option_labels = {"discard_one", "source_draw_one"};
            ac.min_choose   = 1;
            ac.max_choose   = 1;
            return true;
        };
        register_skill(s);
    }
}

}  // namespace sgs
