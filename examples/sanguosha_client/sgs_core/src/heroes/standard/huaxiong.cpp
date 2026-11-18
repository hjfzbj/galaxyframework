// sgs_core/src/heroes/standard/huaxiong.cpp —— 标准包武将技能：huaxiong
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_huaxiong() {
    {
        // ---------- 【耀武】（华雄）锁定技 ----------
        // 牌面："当一名角色使用红色【杀】对你造成伤害时，其选择回复1点体力或摸一张牌"
        // ★时机说明（H-10）：官方"对你造成伤害时"在权威时机体系里是 DamageSuffered，
        //   但该时机位于**扣血之前**——在此处压 Ask 挂起会使伤害管线 return，
        //   导致本次伤害**永远不会被扣**（ regressions 风险极高）。
        //   而【耀武】的两个选项（回复体力 / 摸牌）都不影响伤害本身，
        //   放到 DamageEnd（伤害已扣完）**效果等价且安全**，与【刚烈】同点位。
        SkillDef s{};
        s.id = K_YAOWU; s.name_cn = "耀武"; s.owner_hero = "huaxiong";
        s.kind = SkillKind::LOCKED;           // 数据文件 locked=true
        s.timing = Timing::DamageEnd;
        // ★A1：受伤者必须是华雄自己（event_src_seat = 伤害来源 = 使杀者）
        // ★H-23（S5 精审）：必须要求**本次真的造成了伤害**。ctx.int_arg 由伤害管线
        //   在扣血前写入最终伤害点数；被【寒冰剑】等防止时该值为 0 → 不触发耀武。
        s.condition = [](const EffectCtx& ctx) {
            return ctx.src_alive() && ctx.target_seat == ctx.src_seat &&
                   ctx.int_arg > 0 && ctx_is_sha(ctx) && ctx_is_red(ctx);
        };
        s.cost = Cost{};
        s.effect_exec_checks.push_back([](const EffectCtx& ctx) {
            // ★H-23（S5 精审）：修复前判的是 `ctx.src_alive()`（**华雄自己**存活），
            //   而真正要做选择的是**伤害来源** —— 来源已阵亡时仍会执行恢复，
            //   且后面还会向一个死者压 Ask。改为判来源存活。
            const PlayerState* v = state_player_of(ctx, ctx.event_src_seat);
            return ctx.event_src_seat >= 0 && v != nullptr && v->alive;
        });
        s.effects.push_back([](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const int from = ctx.event_src_seat;
            if (from < 0) return false;
            // ★H-10（S5 精审）：官方"**其**选择回复 1 点体力或摸一张牌"。
            //   修复前**固定** api_recover(来源)，二选一从未落地（方案书简化登记
            //   S-04 亦漏登记此项）。现按 second_option 分流：1 = 摸一张牌，
            //   其余（含未选/超时兜底）= 回复 1 点体力。
            // ★A1：受益者是**伤害来源**（使用红色【杀】者），不是华雄自己。
            if (ctx.second_option == 1) ctx.eng->api_draw(from, 1, "yaowu");
            else                        ctx.eng->api_recover(from, 1, "yaowu");
            return true;
        });
        // ★H-10：锁定技的二次询问（引擎侧支持见 Engine::execute_skill_now）。
        //   决策者必须是**伤害来源**（官方"其选择"），不是华雄。
        s.second_ask = [](const EffectCtx& c, AskContext& ac) {
            const int from = c.event_src_seat;
            if (from < 0) return false;
            const PlayerState* v = state_player_of(c, from);
            if (v == nullptr || !v->alive) return false;   // 无可选项 → 跳过询问
            ac.ask_type      = AskType::CHOOSE_OPTIONS;
            ac.decider_seat  = from;                       // ★伤害来源自选
            ac.actor_seat    = c.src_seat;
            ac.prompt        = "yaowu";
            ac.option_ids    = {0, 1};
            ac.option_labels = {"recover", "draw"};
            ac.min_choose    = 1;
            ac.max_choose    = 1;
            return true;
        };
        s.end_timing = PersistEndTiming::UNTIL_CURRENT_TURN_END;
        register_skill(s);

    }
}

}  // namespace sgs
