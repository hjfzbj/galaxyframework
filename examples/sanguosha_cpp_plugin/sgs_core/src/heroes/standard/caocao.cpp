// sgs_core/src/heroes/standard/caocao.cpp —— 标准包武将技能：caocao
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_caocao() {
    {
        // 【奸雄】曹操：受到伤害后，获得造成此伤害的牌
        // ★A1 归属校验：受伤者必须是**自己**（c.target_seat 沿用外层 = dc.to）。
        //   缺此判定时，任何人受伤都会触发曹操的【奸雄】。
        skill("jianxiong", "奸雄", "caocao", SkillKind::TRIGGERED, Timing::DamageEnd,
              [](const EffectCtx& c) {
                  return c.target_alive() && c.target_seat == c.src_seat && c.card.raw != 0;
              },
              Cost{},
              {[](const EffectCtx& c) { return c.eng != nullptr && c.card.raw != 0; }},
              {[](EffectCtx& c) {
                  return c.eng != nullptr && c.eng->api_take_from_discard(c.src_seat, c.card);
              }});

    }
    {
        // ---------- 【护驾】（曹操，主公技）：其他魏势力角色可代替你使用/打出【闪】 ----------
        NeedUseHook h{};
        h.id = "hujia"; h.owner_hero = "caocao";
        h.is_lord = true;                 // ★P2-1：主公技
        h.need_name = static_cast<uint8_t>(BasicName::SHAN);
        // ★H-14（S5 精审）：原此处的 `respond` 回调是**死代码**——
        //   NeedUseHook::respond 全工程零调用点（引擎只读 candidates，
        //   代打实际走 try_lord_call），且其中留有"曾把 ctx.card 置空"的危险残留，
        //   一旦被启用就会制造空牌（与已修的"幻影牌"同类故障）。
        //   代打链路功能不受影响，故删除。装备类 respond（【八卦阵】）已由
        //   Engine::try_equip_respond() 接线生效，二者互不干扰。
        // ★S5.4（补齐）：同势力角色是**自愿**代打，必须给拒绝的机会。
        //   填了 candidates 后引擎会在响应窗口前逐个询问这些人（try_lord_call），
        //   全部拒绝才回落到本人响应；修复前是无条件自动代答。
        h.candidates = [](const EffectCtx& ctx, std::vector<int>& out) {
            const GameStateData* d = ctx.data();
            if (d == nullptr) return;
            for (const auto& p : d->players) {
                if (!p.alive || p.seat == ctx.src_seat) continue;
                if (p.kingdom != Kingdom::WEI) continue;             // 仅魏势力
                out.push_back(p.seat);
            }
        };
        register_needuse(h);
    }
}

}  // namespace sgs
