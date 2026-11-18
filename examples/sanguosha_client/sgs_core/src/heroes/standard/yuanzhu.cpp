// sgs_core/src/heroes/standard/yuanzhu.cpp —— 标准包武将技能：yuanzhu
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_yuanzhu() {
    {
        // ---------- 【妄尊】（标袁术）：令主公本回合手牌上限 -1 ----------
        // ★P1-2（S5.4 审查）：【妄尊】注释里承诺了"令其本回合手牌上限-1"，
        //   但从未注册 HAND_LIMIT → 只实现了"摸一张"，是半截功能。
        //   condition 读回合标记（由 wangzun 的 effect 打上），保证只影响主公、只限本回合。
        RuleMod m{};
        m.id = "wangzun_limit"; m.owner_hero = "yuanzhu";
        m.kind = RuleModKind::HAND_LIMIT; m.value = -1;
        m.condition = [](const EffectCtx& ctx) {
            return ctx.eng != nullptr &&
                   ctx.eng->api_has_turn_flag("wangzun#" + std::to_string(ctx.src_seat));
        };
        register_rulemod(m);

    }
    {
        // ---------- 【妄尊】（标袁术）：主公的准备阶段摸一张，令其手牌上限 -1 ----------
        // 权威：牌面"主公的准备阶段，你可以摸一张牌，然后令其本回合手牌上限-1"。
        skill("wangzun", "妄尊", "yuanzhu", SkillKind::TRIGGERED, Timing::PhaseStart,
              [](const EffectCtx& c) {
                  const GameStateData* d = c.data();
                  if (c.eng == nullptr || d == nullptr || d->lord_seat < 0) return false;
                  // 主公的准备阶段（不是自己的回合）
                  return d->current_seat == d->lord_seat &&
                         d->current_phase == Phase::PREPARE &&
                         c.src_seat != d->lord_seat;
              },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr && c.src_alive(); }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  c.eng->api_draw(c.src_seat, 1, "wangzun");
                  // ★P1-2（S5.4 审查）：注释承诺的"令其本回合手牌上限-1"此前**从未注册**
                  //   （全工程 HAND_LIMIT 注册点为零），等于只做了半件事。
                  //   ★"本回合"用回合标记表达（随 begin_turn 自动清空）；
                  //     RuleMod 是静态注册的，本身无法按回合失效。
                  const GameStateData* d = c.data();
                  if (d != nullptr && d->lord_seat >= 0)
                      c.eng->api_set_turn_flag("wangzun#" + std::to_string(d->lord_seat));
                  return true;
              }});

    }
    {
        // ---------- 【同疾】（标袁术）锁定技 ----------
        // 牌面："若你的手牌数大于体力值，攻击范围内包含你的其他角色使用【杀】
        //       不能指定除你外的角色为目标"
        LegalityHook lh{};
        lh.id = K_TONGJI; lh.owner_hero = "yuanzhu";
        lh.block = [](const EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const GameStateData* d = ctx.data();
            if (d == nullptr) return false;
            // ★A-1：按**逻辑牌面**判【杀】（【武圣】红牌当杀同样受同疾限制）
            if (!ctx_is_sha(ctx)) return false;
            // ★H-02（S5 精审）：修复前取 `me = ctx.target()`（**被指定为目标的人**）
            //   并要求"目标必须是袁术"，判定方向**完全相反**——官方是
            //   "**只能**指定袁术"（除袁术外的目标全部非法），代码却成了
            //   "**不能**指定袁术"。正确做法：**先找到袁术本人**，再判断
            //   本次被指定的目标是不是他。
            const PlayerState* yz = nullptr;
            for (const auto& p : d->players) {
                if (p.alive && p.hero_id() == "yuanzhu") { yz = &p; break; }
            }
            if (yz == nullptr) return false;                              // 袁术不在场/已阵亡
            if (static_cast<int>(yz->hand.size()) <= yz->hp) return false; // 需 手牌数 > 体力值
            if (ctx.src_seat == yz->seat) return false;                    // 袁术自己不受限
            // 使用者的攻击范围内是否**包含袁术**（有向距离：我到他）
            if (ctx.eng->api_distance(ctx.src_seat, yz->seat) >
                ctx.eng->api_attack_range(ctx.src_seat)) return false;
            // 被指定的目标**不是**袁术 → 非法（"不能指定除你外的角色"）
            return ctx.target_seat != yz->seat;
        };
        register_legality(lh);

        // ★S5.6（8.16.3）：仁王盾/诸葛连弩已迁 cards/standard/，此处不重复注册。
    }
}

}  // namespace sgs
