// sgs_core/src/cards/standard/armor.cpp —— 标准包防具（仁王盾 / 八卦阵）（方案书 8.16.3）
//
// ★权威出处：docs/三国杀官方规则集_第五章游戏卡牌.md（身份局描述）。
// ★与武将技能分离的原因：生命周期不同（card_packs vs hero_packs）、注册入口不同。
#include "sgs/skill_db.h"

#include "sgs/card_db.h"
#include "sgs/engine.h"

namespace sgs {
namespace {

// 判定牌是否为红色（红桃 / 方片）。suit 编码见 card.h：0=黑桃 1=红桃 2=梅花 3=方片
bool is_red_card(const CardId& c) {
    const CardSpec* sp = card_spec(c);
    if (sp == nullptr) return false;
    return sp->suit == Suit::HEART || sp->suit == Suit::DIAMOND;
}

}  // namespace

void register_armor_cards() {
    // ---------- 仁王盾 RENWANG（EX）----------
    // 权威："锁定技，黑色【杀】对你无效"。
    // ★无效性钩子（可被指定为目标，但结算时跳过生效前/时/后），
    //   与 LegalityHook 的"不能指定"严格区分（8.6 D）。
    // ★from_armor=true：由**防具**产生，【青釭剑】据此无视之（S5.6）。
    // ★由 std_locked.cpp 搬迁至此（8.16.3：卡牌技能不混在武将技能文件里）。
    {
        InvalidityHook ih;
        ih.id = "renwang_shield"; ih.owner_hero = "RENWANG";
        ih.from_equip = true;
        ih.from_armor = true;
        ih.invalid = [](const EffectCtx& ctx) {
            // ★A-1（S5 精审 H-04）：按**逻辑牌面**判【杀】——【武圣】红牌当【杀】、
            //   【丈八】两牌当【杀】时实体牌不是杀，读实体牌会让仁王盾被轻易绕过。
            if (!ctx_is_sha(ctx)) return false;
            // ★颜色仍取**实体牌**：转化不改变牌色（红牌当杀仍是"黑色杀"之外的红杀）
            return !is_red_card(ctx.card);      // 黑色【杀】无效
        };
        register_invalidity(ih);
    }

    // ---------- 八卦阵 BAGUA ----------
    // 权威："当你需要使用／打出【闪】时，你可判定，
    //        若判定结果为红色，则你视为使用／打出了一张【闪】"。
    // ★S5.6 补齐：引擎已暴露 api_judge_card（S5.3 落地），故本件无需新增引擎能力。
    // ★H-01（S5 精审）：**此前 respond 是全工程零调用点的死代码**——引擎只在
    //   try_lord_call 里读 candidates，导致八卦阵装备后**永不判定、防具完全失效**，
    //   且装与不装行为完全一致、无任何报错（黑盒端到端测不出）。
    //   现由 Engine::try_equip_respond() 在响应窗口接线（按装备 code 匹配本人）。
    // ★简化登记（审查报告 S-06）：官方是"**可以**判定"（玩家可选）；当前为
    //   **自动判定**并登记为已知简化，解除条件是补一次 CHOOSE_OPTIONS 询问。
    {
        NeedUseHook h;
        h.id = "bagua_zhen";
        h.owner_hero = "BAGUA";
        h.from_equip = true;
        h.need_name = static_cast<uint8_t>(BasicName::SHAN);
        h.respond = [](EffectCtx& ctx) {
            if (ctx.eng == nullptr) return false;
            const int seat = ctx.target_seat >= 0 ? ctx.target_seat : ctx.src_seat;
            const CardId jc = ctx.eng->api_judge_card(seat, "bagua");
            if (jc.raw == 0) return false;
            return is_red_card(jc);             // 红色 → 视为打出【闪】
        };
        register_needuse(h);
    }
}

}  // namespace sgs
