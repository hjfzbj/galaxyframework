// sgs_core/include/sgs/cost.h —— 技能消耗（方案书 8.6「技能六要素模型」）
//
// ★★唯一权威（方案书 B-新4 强制约定）：Cost 的字段清单以本文件为唯一权威，
//   禁止在其它头文件/技能文件里凭记忆加字段。新增消耗类型必须**先改本文件**，
//   再同步方案书 8.6 的 Cost 注释。
//
// ★组合语义：多个字段同时非默认 = 多类消耗同时生效，
//   **全部可执行才允许发动**（任一消耗无法执行则该技能不能发动，
//   已执行的消耗不回退——消耗是"执行完毕即算"，不是"先判成功再扣"）。
//
// ★sgs_core 红线：不读时钟、不做 I/O、不引框架头。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "sgs/card.h"
#include "sgs/game_state.h"

namespace sgs {

// 弃置牌时的区域/类型过滤（①弃置牌消耗用）
struct CardFilter {
    bool        from_hand   = true;
    bool        from_equip  = false;
    bool        from_judge  = false;
    CardType    type        = CardType::BASIC;   // 仅 type_only=true 时生效
    bool        type_only   = false;             // true = 只弃指定 type 的牌
    uint8_t     name_only   = 0;                 // 预留：指定牌名（配合 name_filter_on）
    bool        name_filter_on = false;
};

// —— 消耗（11+ 类，可组合）——
struct Cost {
    // ①弃置牌：discard_n 张，按 filter 过滤
    int          discard_n         = 0;
    CardFilter   discard_filter;
    // ②将武将牌上/旁的牌置入弃牌堆
    bool         discard_hero_card = false;
    // ③弃标记（空串=无，如 "ren" / "shenfen"）
    std::string  discard_mark;
    // ④翻面（对自己）
    bool         flip_self         = false;
    // ⑤失去体力 N（★体力=0 的角色不能执行此消耗）
    int          lose_hp           = 0;
    // ⑥跳过（当前）阶段
    bool         skip_phase        = false;
    // ⑦少摸牌 N
    int          draw_minus        = 0;
    // ⑧放弃摸牌（如【突袭】：跳过摸牌阶段并触发额外效果）
    bool         skip_draw_phase   = false;
    // ⑨防止伤害（如【寒冰剑】弃牌防止）
    bool         prevent_damage    = false;
    // ⑩展示手牌/牌
    bool         reveal_hand       = false;
    // ⑪与目标拼点
    bool         pindian           = false;

    // —— 扩展类（S10 起；标准包不用，保持默认）——
    int          give_n            = 0;
    bool         chain_self        = false;
    bool         lose_skill_temp   = false;
    int          hp_limit_minus    = 0;
    bool         place_on_hero     = false;
    std::string  lose_skill_id;

    // 无任何消耗（全部字段取默认）＝"无消耗技能"。
    // ★无消耗技能受引擎硬约束：必须至少**首效果**可执行才允许发动。
    bool empty() const {
        return discard_n == 0 && !discard_hero_card && discard_mark.empty() &&
               !flip_self && lose_hp == 0 && !skip_phase && draw_minus == 0 &&
               !skip_draw_phase && !prevent_damage && !reveal_hand && !pindian &&
               give_n == 0 && !chain_self && !lose_skill_temp &&
               hp_limit_minus == 0 && !place_on_hero;
    }
};

// 消耗可执行性判定（引擎侧实现，见 sgs_core/src/skill_db.cpp）。
// 注意：本判定只回答"消耗能否执行"，**不回答**"效果能否执行"——
//   有消耗技能：消耗可执行即可发动（无论效果能否执行）；
//   无消耗技能：还需首效果可执行（见 Engine 的 can_trigger）。
struct EffectCtx;
bool CostExecutable(const Cost& c, const EffectCtx& ctx);

}  // namespace sgs
