// sgs_core/src/heroes/standard/huangyueying.cpp —— 标准包武将技能：huangyueying
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_huangyueying() {
    {
        // ---------- 【奇才】（黄月英）锁定技：你使用锦囊牌无距离限制 ----------
        // 权威：武将牌面。以 TRICK_DISTANCE_FREE 表达（8.6 原 RuleModKind 未列，
        //   S5.3 补充登记并已同步方案书）。仅影响锦囊，不影响【杀】距离。
        RuleMod m{};
        m.id = K_QICAI; m.owner_hero = "huangyueying";
        m.kind = RuleModKind::TRICK_DISTANCE_FREE; m.value = 1;
        register_rulemod(m);

    }
    {
        // ---------- 【集智】（黄月英）"当你使用普通锦囊牌时，你可以摸一张牌" ----------
        // 数据文件 locked=false → 触发技（可询问是否发动），非锁定技。
        SkillDef s;
        s.id = K_JIZHI; s.name_cn = "集智"; s.owner_hero = "huangyueying";
        s.kind = SkillKind::TRIGGERED;
        s.timing = Timing::CardUsing;         // 使用牌时
        // ★A1 归属校验：使用者必须是**自己**（event_src_seat）。
        //   缺此判定时，任何人使用普通锦囊都会触发黄月英的【集智】摸牌。
        s.condition = [](const EffectCtx& ctx) {
            // ★A1 归属校验：**必须最先判**——使用者是自己才触发。
            //   缺此判定时，任何人使用普通锦囊都会触发黄月英的【集智】摸牌。
            if (ctx.event_src_seat != ctx.src_seat) return false;
            // ★A-1：旧版标准"**普通（非延时）锦囊**"必须按**逻辑牌面**判定——
            //   【奇袭】黑牌当【过河拆桥】时实体牌是黑牌，读实体牌会漏触发
            //   （S5 精审 H-04）。逻辑牌面为 TRICK_INSTANT 即为普通锦囊
            //   （延时锦囊的 type 是 TRICK_DELAYED，天然被排除）。
            if (ctx.use_set) return ctx.use_type == CardType::TRICK_INSTANT;
            const CardSpec* sp = card_spec(ctx.card);
            return sp != nullptr && sp->type == CardType::TRICK_INSTANT;
        };
        s.cost = Cost{};                      // 无消耗 → 受"首效果必须可执行"约束
        s.effect_exec_checks.push_back([](const EffectCtx& ctx) {
            return ctx.src_alive();           // 摸牌首效果：自己存活即可执行
        });
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng != nullptr) ctx.eng->api_draw(ctx.src_seat, 1, "jizhi");
            return true;
        });
        s.end_timing = PersistEndTiming::UNTIL_CURRENT_TURN_END;   // 非持续效果
        register_skill(s);

    }
}

}  // namespace sgs
