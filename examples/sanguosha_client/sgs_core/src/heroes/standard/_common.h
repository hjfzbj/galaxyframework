// sgs_core/src/heroes/standard/_common.h —— 标准包武将技能共享设施
//
// ★8.16.3：武将技能拆成"每武将一个文件"后，公共的颜色/牌种判定与 skill() 构造器
//   集中在本头，避免 27 份重复定义漂移。
//
// ★为什么全部 inline 且放在**具名** namespace：
//   匿名 namespace 内的非 inline 函数在被包含但未使用的 TU 里会触发
//   -Wunused-function（本项目 -Werror，会直接编不过）；inline 函数不会。
//   末尾用 using 把这些名字引入 sgs，使各武将文件内的调用写法保持不变。
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sgs/card.h"
#include "sgs/card_db.h"
#include "sgs/engine.h"
#include "sgs/hero_db.h"
#include "sgs/skill.h"
#include "sgs/skill_db.h"

namespace sgs {

// ---- 技能 id 常量（原 std_locked.cpp）----
inline constexpr const char* K_PAOXIAO   = "paoxiao";
inline constexpr const char* K_MASHU     = "mashu";
inline constexpr const char* K_QICAI     = "qicai";
inline constexpr const char* K_WUSHUANG  = "wushuang";
inline constexpr const char* K_JIZHI     = "jizhi";
inline constexpr const char* K_YAOWU     = "yaowu";
inline constexpr const char* K_KONGCHENG = "kongcheng";
inline constexpr const char* K_QIANXUN   = "qianxun";
inline constexpr const char* K_TONGJI    = "tongji";

namespace stdsk {

// ---- 颜色 / 牌种判定 ----
inline bool is_red(const CardSpec& sp) {
    return sp.suit == Suit::HEART || sp.suit == Suit::DIAMOND;
}
inline bool is_black(const CardSpec& sp) {
    return sp.suit == Suit::SPADE || sp.suit == Suit::CLUB;
}
inline bool is_diamond(const CardSpec& sp) { return sp.suit == Suit::DIAMOND; }
inline bool is_basic(const CardSpec& sp, BasicName n) {
    return sp.type == CardType::BASIC && sp.name == static_cast<uint8_t>(n);
}
// 以下两条按 CardId 判定（与上面按 CardSpec 判定构成重载）
inline bool is_red(const CardId& c) {
    const CardSpec* sp = card_spec(c);
    return sp != nullptr && (sp->suit == Suit::HEART || sp->suit == Suit::DIAMOND);
}
inline bool is_sha(const CardId& c) {
    const CardSpec* sp = card_spec(c);
    return sp != nullptr && sp->type == CardType::BASIC &&
           sp->name == static_cast<uint8_t>(BasicName::SHA);
}
inline bool card_is_sha(const CardId& c) { return is_sha(c); }
inline bool is_trick(const CardId& c, TrickName n) {
    const CardSpec* sp = card_spec(c);
    return sp != nullptr && (sp->type == CardType::TRICK_INSTANT ||
                             sp->type == CardType::TRICK_DELAYED) &&
           sp->name == static_cast<uint8_t>(n);
}

// ★A-1（S5 精审 H-04）：**逻辑牌面**判定助手已统一定义在 sgs/skill.h
//   （ctx_is_sha / ctx_is_trick_instant / ctx_is_trick_delayed / ctx_is_trick_any /
//    ctx_is_red / ctx_is_black），卡牌侧（cards/standard/*.cpp）也要用同一套口径。
//   一切按牌名判定**禁止**再写 `is_sha(ctx.card)` / `card_spec(ctx.card)->name == ...`：
//   转化技产生的牌（武圣/龙胆/倾国/奇袭/国色/丈八/急救）会让这些判定恒 false，
//   导致技能与装备静默失效。
//   ★颜色例外：转化不改变牌色，【仁王盾】黑杀 / 【耀武】红杀仍取**实体牌**颜色。

// ★H-21（S5 精审）：该角色装备区是否还有牌（官方"一张牌"含手牌与装备区）。
inline bool has_any_equip(const PlayerState& p) {
    for (const auto& slot : p.equip_slots)
        for (const CardId& e : slot)
            if (e.raw != 0) return true;
    return false;
}

// ---- 座位 / 回合归属 ----
// ★A1：EffectCtx::src()/target() 只覆盖技能拥有者与外层 target，取不到"事件主体"
//   （伤害来源 / 牌移动主体 / 使用者 / 被判定者），故需按 event_src_seat 直接查表。
inline const PlayerState* state_player_of(const EffectCtx& ctx, int seat) {
    const GameStateData* d = ctx.data();
    if (d == nullptr || seat < 0) return nullptr;
    for (const auto& p : d->players)
        if (p.seat == seat) return &p;
    return nullptr;
}
inline const PlayerState* player_of(const EffectCtx& ctx, int seat) {
    return state_player_of(ctx, seat);
}
// 只对自己的回合生效（避免"闭月/英姿/苦肉"在所有人的回合触发）
inline bool my_turn(const EffectCtx& ctx) {
    const GameStateData* d = ctx.data();
    return d != nullptr && d->current_seat == ctx.src_seat;
}
// 存活的其他角色（首个）
inline int first_other_alive(const EffectCtx& ctx, int me) {
    const GameStateData* d = ctx.data();
    if (d == nullptr) return -1;
    for (const auto& p : d->players)
        if (p.alive && p.seat != me) return p.seat;
    return -1;
}

// ---- 触发技 / 主动技注册构造器 ----
// ★repeat_while_yes：官方"无次数限制"类（【苦肉】）——答"是"后可再发动，答"否"即停止。
//   不能用 once_per_phase=false：那样连"拒绝"都不记录，出牌阶段空闲点会无限重复
//   追问 → 对局卡死（沙箱已复现：同一 Ask 被问 20000 次）。
// ★pre_effect：在 second_ask **之前**执行（【刚烈】判定必须前移，判定红桃时不再询问）。
inline void skill(const char* id, const char* cn, const char* hero, SkillKind kind,
                  Timing timing, ConditionFn cond, Cost cost,
                  std::vector<EffectExecutable> checks, std::vector<EffectFn> fns,
                  bool once_per_phase = true, bool repeat_while_yes = false,
                  std::function<bool(const EffectCtx&, AskContext&)> second = nullptr,
                  std::function<bool(EffectCtx&)> pre = nullptr,
                  // ★H-09（S5 精审）：**第二级**二次询问（在第一次应答回填之后压入）。
                  //   用于【反间】"周瑜先指定一名角色 → 该角色再猜花色"这类
                  //   **两次询问决策者不同**的技能。加在末尾（有默认值）不破坏既有调用。
                  std::function<bool(const EffectCtx&, AskContext&)> second2 = nullptr) {
    SkillDef d;
    d.id = id; d.name_cn = cn; d.owner_hero = hero;
    d.kind = kind; d.timing = timing;
    d.condition = cond; d.cost = cost;
    d.effect_exec_checks = checks;
    d.effects = fns;
    d.once_per_phase = once_per_phase;
    d.repeat_while_yes = repeat_while_yes;
    d.second_ask = second;
    d.pre_effect = pre;
    d.second_ask2 = second2;
    register_skill(d);
}

}  // namespace stdsk

using stdsk::is_red;
using stdsk::is_black;
using stdsk::is_diamond;
using stdsk::is_basic;
using stdsk::is_sha;
using stdsk::card_is_sha;
using stdsk::is_trick;
using stdsk::state_player_of;
using stdsk::player_of;
using stdsk::my_turn;
using stdsk::first_other_alive;
using stdsk::has_any_equip;
using stdsk::skill;

}  // namespace sgs
