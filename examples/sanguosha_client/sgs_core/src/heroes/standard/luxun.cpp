// sgs_core/src/heroes/standard/luxun.cpp —— 标准包武将技能：luxun
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_luxun() {
    {
        // 【连营】陆逊：失去最后的手牌后，摸一张牌
        //   ★挂 CardsMoveAfter（牌移动三时机的最后一环），不能只挂 CardsMove。
        // ★A2：必须校验"本次牌移动的主体是自己"——否则别人弃牌/打牌都会触发陆逊摸牌。
        // ★H-08（S5 精审）：原 condition 只判 `p->hand.empty()`，
        //   **缺 from_area == CardArea::HAND** —— 手牌本就为 0 时**失去装备**
        //   同样满足"手牌为空"，会误触发连营（与【枭姬】混淆，官方连营只认手牌）。
        //   ★另：官方连营**无次数限制**，而 once_per_phase（默认 true）会把它限制成
        //   "每结算窗口一次"。改为 repeat_while_yes=true（与【枭姬】同一手法）：
        //   答"是"后可再发动，答"否"即登记停止。
        //   ★严禁写 once_per_phase=false：CardsMoveAfter 是高频时机，连"拒绝"都不
        //   登记会无限追问同一问题，直接把对局卡死（沙箱已复现同类故障）。
        skill("lianying", "连营", "luxun", SkillKind::TRIGGERED, Timing::CardsMoveAfter,
              [](const EffectCtx& c) {
                  const PlayerState* p = c.src();
                  if (c.eng == nullptr || p == nullptr) return false;
                  if (c.event_src_seat != c.src_seat) return false;   // 牌移动主体是自己
                  // ★必须是**失去手牌**（HAND → 其它区域），失去装备不算
                  if (c.from_area != CardArea::HAND) return false;
                  if (c.to_area == CardArea::HAND) return false;      // 是获得不是失去
                  return p->hand.empty();                             // 且已无手牌
              },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr; }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  c.eng->api_draw(c.src_seat, 1, "lianying");
                  return true;
              }},
              true, /*once_per_phase*/ true /*repeat_while_yes：无次数限制但答否即停*/);

    }
    {
        // ---------- 【谦逊】（陆逊）锁定技 ----------
        // 牌面："你不能成为【顺手牵羊】和【乐不思蜀】的目标"
        LegalityHook lh{};
        lh.id = K_QIANXUN; lh.owner_hero = "luxun";
        lh.block = [](const EffectCtx& ctx) {
            return ctx_is_trick_any(ctx, TrickName::SHUNSHOU) ||
                   ctx_is_trick_any(ctx, TrickName::LEBUSISHU);
        };
        register_legality(lh);

    }
}

}  // namespace sgs
