// sgs_core/include/sgs/skill.h —— 八类注册入口（方案书 8.6）
//
// ★所有卡牌效果与武将技能统一走此模型，扩展包**只加文件不改引擎**（8.15 SOP）。
//   八类入口：
//     A. SkillDef        触发/主动/锁定技（时机订阅 + 条件 + 消耗 + 目标 + 效果）
//     B. RuleMod         声明式规则修改器（距离/攻击范围/杀次数/摸牌数/手牌上限）
//     C. LegalityHook    合法性钩子——影响"是否为合法目标"，不合法则不能被指定
//     D. InvalidityHook  令牌无效钩子——可被指定，但结算时跳过生效前/时/后
//     E. ViewAsDef       转化牌（X 张牌当 A 牌）
//     F. CardSource      附加可用牌源
//     G. NeedUseHook     "需要使用/打出 X 时"代答
//     H. CardEffect      卡牌基本效果（挂在 card_name 上，与 SkillDef 同形）
//
// ★B16 强制约定：翻面相关技能统一挂 FlipAfter（状态已变**之后**触发）；
//   横置/重置统一挂 ChainAfter。禁止挂在"翻面前"。
//
// ★sgs_core 红线：不读时钟、不做 I/O、不引框架头/网络类型。
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sgs/ask.h"
#include "sgs/card.h"
#include "sgs/cost.h"
#include "sgs/event.h"
#include "sgs/game_state.h"

namespace sgs {

// ============================================================
//  持续效果元数据（权威 §5；每个产生持续效果的技能/卡牌**必须显式填写**）
// ============================================================
enum class PersistEndTiming : uint8_t {
    TURN_END_OF_SOURCE,       // 直到发动者回合结束（如【鸡肋】）
    UNTIL_CURRENT_TURN_END,   // 直到当前回合结束（如【裸衣】/【天义】，不因失去技能而消失）
    TURN_BEFORE, TURN_START, PHASE_BEFORE, PHASE_START, DRAW_BEFORE, DRAW_AFTER,
    PLAY_BEFORE, IDLE,
    USE_CARD_BEFORE, TARGET_BEFORE, TARGET_AFTER, DAMAGE_BEGIN, DAMAGE_BEFORE,
    DAMAGE_APPLY, DAMAGE_AFTER, DAMAGE_END,
    DYING, DEATH, JUDGE_BEFORE, JUDGE_AFTER, PHASE_END, TURN_END,
    FLIP_AFTER, CHAIN_AFTER, EQUIP_AFTER, NEXT_TURN_START_OF_SOURCE,
    WHILE_SOURCE_ALIVE,       // 只要发动者存活就持续（状态类锁定技）
    PERMANENT_UNTIL_REMOVED,  // 显式移除才消失
    CUSTOM                    // 由技能自行注册清理回调
};

// ============================================================
//  效果上下文（引擎在调用 EffectFn/LegalityHook 等之前构造好）
// ============================================================
class Engine;   // 前向声明：EffectCtx 只持指针，避免头文件成环

struct EffectCtx {
    Engine*              eng        = nullptr;   // 可为 nullptr（纯校验场景）
    int32_t              src_seat    = -1;       // 发动者/来源
    int32_t              target_seat = -1;       // 主目标（多目标时为当前结算目标）
    std::vector<int32_t> targets;                // 全部目标
    CardId               card;                   // 相关实体牌（虚拟牌时 raw=0）
    // ★A-1（S5 精审 H-04）：**逻辑牌面**——本次使用/打出的牌"被当作什么牌"。
    //   为什么需要：ctx.card 恒为**实体牌**。转化技（【武圣】红牌当【杀】、
    //   【国色】方片当【乐不思蜀】、【龙胆】【倾国】【奇袭】【丈八】【急救】）
    //   下实体牌与"被当作的牌"不一致，而一切**按牌名判定**的技能与装备
    //   （空城/同疾/铁骑/谦逊/集智/无双/青釭剑/贯石斧/寒冰剑/青龙偃月刀/
    //   雌雄双股剑/方天画戟/仁王盾）若读 ctx.card 就会**全部静默失效**。
    //   典型必错场景：大乔【国色】方片当乐不思蜀 → 陆逊【谦逊】失效
    //   （官方明确禁止）。
    //   ★契约：一切"是不是【杀】/是不是某锦囊"的判定一律读**逻辑牌面**
    //     （用 ctx_is_sha() / ctx_is_trick_any() 等辅助，就定义在**本文件**下方）；
    //     ctx.card 只保留"实体牌来源"语义，仅供【奸雄】【天妒】等
    //     "获得**这张**牌"类效果使用。
    //   ★颜色（红/黑）仍取**实体牌**——转化不改变牌的颜色，
    //     【仁王盾】"黑色杀无效"、【耀武】"红色杀"均按实体牌颜色判定。
    //   use_set=false = 尚未填入逻辑牌面（回退到 card_spec(card)）。
    bool                 use_set   = false;
    CardType             use_type  = CardType::BASIC;
    uint8_t              use_name  = 0;
    std::string          view_as_skill;          // 转化技能 id（空=非转化）
    std::string          skill_id;               // 当前技能 id（CardEffect 时为空）
    int32_t              chained_depth = 0;      // 连环传导深度（0=非传导）
    Timing               timing = Timing::TurnPlay;
    int32_t              int_arg = 0;            // 通用整型参数（伤害值/张数等）

    // ★S5.4a 审查 A1：事件主体座位 = fire_timing 外层 ctx.src_seat 的快照，
    //   **不被 fire_timing 覆盖**（fire_timing 会把 src_seat 改为技能拥有者）。
    //   含义随时机而变：
    //     · Damage*        → 伤害来源（dc.from）
    //     · CardsMove*     → 牌移动主体
    //     · CardUsing 等    → 使用者
    //     · Judge*         → 被判定者
    //   ★技能的 condition/effect 必须用它做**归属判定**：
    //     直接比较 src_seat 会把"事件主体"误当成技能拥有者，导致
    //     【反馈】偷自己、【刚烈】伤自己（S5.4a 审查 A1）。
    int32_t              event_src_seat = -1;
    // ★S5.4b：牌移动时机（CardsMove*）的来源/去向区域。
    //   【枭姬】"失去装备区里的一张牌后"必须据此判定；缺此字段无法区分
    //   "失去手牌"与"失去装备"，会把【连营】和【枭姬】混为一谈。
    CardArea             from_area = CardArea::HAND;
    CardArea             to_area   = CardArea::DISCARD;

    // ★S5.4（补齐）：**二次询问**的应答结果回填区。
    //   为什么需要：官方大量技能在"是否发动"之后还要玩家**再选一次**
    //   （交给谁 / 弃哪几张 / 二选一 / 选花色）。effect 是一次性执行的，
    //   若在 effect 执行中途挂起，需要保存整个执行位置（续延），复杂度极高。
    //   故改为"先问清参数、再一次性执行"：引擎在玩家答"是"后压入一次
    //   CHOOSE_* 询问，应答回填到这三个字段，然后才执行 effect。
    //   · CHOOSE_TARGET / CHOOSE_CARD_AND_TARGET → second_targets
    //   · CHOOSE_CARD    → second_cards（可能来自**他人**手牌，如【反馈】）
    //   · CHOOSE_OPTIONS → second_option（选项 id，−1 = 未选）
    std::vector<CardId>  second_cards;
    std::vector<int32_t> second_targets;
    int32_t              second_option = -1;

    // ---- 便捷只读查询（实现在 sgs_core/src/skill_db.cpp）----
    const GameStateData* data() const;
    const PlayerState*   src() const;
    const PlayerState*   target() const;
    bool                 src_alive() const;
    bool                 target_alive() const;
    bool                 valid_seat(int s) const;
};

// ★A-1（S5 精审 H-04）：**逻辑牌面**判定助手（全项目唯一权威实现）。
//   放在公共头是为了让**卡牌**（cards/standard/*.cpp）与**武将**（heroes/standard/*.cpp）
//   共用同一套口径，避免两边各写一份而漂移。
//   card_spec 定义于 card_db.h（后者包含本头，故此处只前向声明，避免循环依赖）。
const CardSpec* card_spec(CardId id);

// 逻辑牌面 == (type, name)：优先读 ctx.use_type/use_name，未填时回退实体牌。
inline bool ctx_is_type_name(const EffectCtx& c, CardType t, uint8_t n) {
    if (c.use_set) return c.use_type == t && c.use_name == n;
    const CardSpec* sp = card_spec(c.card);
    return sp != nullptr && sp->type == t && sp->name == n;
}
inline bool ctx_is_sha(const EffectCtx& c) {
    return ctx_is_type_name(c, CardType::BASIC,
                            static_cast<uint8_t>(BasicName::SHA));
}
inline bool ctx_is_trick_instant(const EffectCtx& c, TrickName n) {
    return ctx_is_type_name(c, CardType::TRICK_INSTANT, static_cast<uint8_t>(n));
}
inline bool ctx_is_trick_delayed(const EffectCtx& c, TrickName n) {
    return ctx_is_type_name(c, CardType::TRICK_DELAYED, static_cast<uint8_t>(n));
}
// 逻辑牌面为任意锦囊（非延时/延时皆可）——【谦逊】"顺手牵羊/乐不思蜀"需用
inline bool ctx_is_trick_any(const EffectCtx& c, TrickName n) {
    return ctx_is_trick_instant(c, n) || ctx_is_trick_delayed(c, n);
}
// ★颜色仍取**实体牌**：转化不改变牌的颜色（【仁王盾】黑杀 / 【耀武】红杀按实体色判定）
inline bool ctx_is_red(const EffectCtx& c) {
    const CardSpec* sp = card_spec(c.card);
    return sp != nullptr && (sp->suit == Suit::HEART || sp->suit == Suit::DIAMOND);
}
inline bool ctx_is_black(const EffectCtx& c) {
    const CardSpec* sp = card_spec(c.card);
    return sp != nullptr && (sp->suit == Suit::SPADE || sp->suit == Suit::CLUB);
}


// 返回 true = 此效果在当前 ctx 下**可执行**（不是"已执行"）
using EffectExecutable = std::function<bool(const EffectCtx&)>;
// 返回 executed=true 表示确实执行了操作；false = 因前置条件变化跳过
//   （如目标已死亡/牌已被移动）。引擎据此记录效果执行轨迹。
using EffectFn = std::function<bool(EffectCtx&)>;
using ConditionFn = std::function<bool(const EffectCtx&)>;

// ============================================================
//  目标声明
// ============================================================
struct TargetSpec {
    int32_t     min_targets       = 0;
    int32_t     max_targets       = 1;
    uint32_t    range_basis       = 1;    // 距离基准（0 = 不限距离）
    bool        must_include_self = false;
    bool        must_include_source = false;
    std::string extra_filter;            // 预留：额外过滤表达式
};

// ============================================================
//  A. SkillDef —— 触发/主动/锁定技
// ============================================================
enum class SkillKind : uint8_t {
    LOCKED = 0,     // 锁定技：满足条件必须发动（无询问）
    TRIGGERED,      // 触发技：时机到了可询问是否发动
    ACTIVE          // 主动技：玩家主动发起（走 TurnPlay 空闲点）
};

struct SkillDef {
    std::string      id;               // 英文 id（如 "paoxiao"）
    std::string      name_cn;          // 中文名（如 "咆哮"）
    std::string      owner_hero;       // 所属武将 id（"*" = 通用/装备技能）
    bool             from_equip = false;  // ★S5.3：由装备产生的技能
                                       //   （owner_hero 填装备 code；失去装备即失效，
                                     //     用于结算顺序②"武将技 → 装备技"分层）
    bool             is_lord = false;     // ★主公技标记（S5.4 激将/护驾/救援需要）
    SkillKind        kind = SkillKind::LOCKED;
    Timing           timing = Timing::TurnPlay;   // 订阅时机
    ConditionFn      condition;        // 非空则参与判定；空=无条件
    Cost             cost;             // 消耗（empty() = 无消耗）
    TargetSpec       target;
    std::vector<EffectExecutable> effect_exec_checks;  // 逐效果可执行性（[0] = 首效果）
    std::vector<EffectFn>         effects;

    // ★持续效果元数据（每个产生持续效果的技能必须显式填写，引擎统一清理，
    //   禁止技能自写定时器/自写清理逻辑）
    bool              persist_after_skill_lost = false;  // 失去技能后效果是否持续
    PersistEndTiming  end_timing = PersistEndTiming::UNTIL_CURRENT_TURN_END;
    // ★B1（S5.4a 审查）：每时机触发次数上限。修复前该字段**从未被读取**
    //   （"每时机一次"实际由 resolved_triggers_ 隐式实现），计数类技能无处安放。
    int32_t           use_limit = 1;
    // ★B2（S5.4a 审查）：true = 每个阶段/每次结算窗口只询问一次（官方"出牌阶段限一次"）。
    bool              once_per_phase = true;
    // ★【苦肉】类"无次数限制"技能：false 时**不按次数封顶**，
    //   但**答"否"即记录已处理**（否则出牌阶段空闲点会无限重复追问，对局卡死——
    //   这是 S5.4a 整改 v2 引入的回归，已在沙箱进程内复现：黄盖被问 20000 次）。
    //   语义：答"是"后可再问（允许连续发动），答"否"后本阶段不再问。
    bool              repeat_while_yes = false;
    int32_t           use_per_game = 0;   // ★限定技/觉醒技：整局次数上限（0=不限，S5.4）

    // ★S5.4（补齐）：发动后的**二次询问**规格。
    //   空 = 不需要二次询问（答"是"即执行 effect）。
    //   非空 = 玩家答"是"后，引擎先调用它构造一次 CHOOSE_* 询问；
    //          · 返回 true  = 有可选项，压入 Ask 等待应答（挂起）；
    //          · 返回 false = 无可选项（如没有合法目标），**跳过询问直接执行**，
    //            避免"必须选但没得选"把对局卡死。
    //   ★build 内必须自行设置 decider_seat（默认 = 技能拥有者；但【反间】的
    //     花色选择者是**目标玩家**，不是周瑜本人）。
    std::function<bool(const EffectCtx&, AskContext&)> second_ask;
    // ★P1-3（S5.4 审查）：**预执行钩子**——在"是否发动"答"是"之后、
    //   second_ask 之前执行（如【刚烈】的判定）。
    //   为什么必须单独一个钩子：second_ask 的语义是"先问参数、再一次性执行"，
    //   无法表达"执行到一半再问"；而【刚烈】官方顺序是
    //     「受到伤害后 → 判定 → **若不为红桃** → 令来源弃两张或受伤（来源自选）」
    //   判定必须在询问**之前**，否则来源会被问一个可能无意义的问题
    //   （判定红桃时白问），且"是否给出弃两张选项"依据的是判定**前**的手牌数。
    //   返回 false = 本次不发动（如判定红桃）→ 跳过询问、也不执行 effect。
    //   结果可通过写入 ctx.int_arg / ctx.judge_card 传给 second_ask 与 effect。
    std::function<bool(EffectCtx&)> pre_effect;
    // ★P1-1（S5.4 审查）：**第二次**二次询问（在第一次应答回填之后压入）。
    //   为什么需要两级：【反间】官方流程是"周瑜**指定一名角色** → **该角色**
    //   猜花色"，两次询问的 decider 不同（周瑜 vs 被反间者），单次询问无法表达。
    //   ★build 内可读取 ctx.second_targets（第一次的结果）来决定 decider_seat。
    //   返回 false = 跳过（直接执行 effect），绝不留下"必须应答但没得选"的死 Ask。
    std::function<bool(const EffectCtx&, AskContext&)> second_ask2;

    bool is_persistent() const {
        return end_timing != PersistEndTiming::UNTIL_CURRENT_TURN_END ||
               persist_after_skill_lost;
    }
};

// ============================================================
//  B. RuleMod —— 声明式规则修改器
// ============================================================
enum class RuleModKind : uint8_t {
    DISTANCE_TO_ME = 0,        // 别人算"到我"的距离 +N（+1 马 / 飞影）
    MY_DISTANCE_TO_OTHERS,     // "我算到别人"的距离 +N（-1 马 / 马术，传负值）
    ATTACK_RANGE,              // 攻击范围 +N（加减叠加，不取 max）
    SHA_BASE_LIMIT,            // 额定【杀】次数上限 +N（司敌②传 -1）
    SHA_EXTRA_LIMIT,           // 额外【杀】次数 +N
    SHA_BYPASS_EXTRA,          // 达到额定上限仍可继续且不消耗额外（诸葛连弩/咆哮）
    SHA_CONSUME_BOTH,          // false = 不计入次数限制（不消耗额定也不消耗额外）
    DRAW_COUNT,                // 摸牌数 +N
    HAND_LIMIT,                // 手牌上限 +N
    // —— S5.3 补充登记（标准包必需，方案书 8.6 原枚举未列，已同步方案书）——
    TRICK_DISTANCE_FREE,       // 使用锦囊牌无距离限制（【奇才】）：value>0 生效
    NEED_DOUBLE_SHAN,          // 本角色使用的【杀】需 2 张【闪】抵消（【无双】①）
    NEED_DOUBLE_SHA_DUEL,      // 与本角色【决斗】者每次需打出 2 张【杀】（【无双】②）
    // —— S5.4b 补充登记（标准包必需）——
    DAMAGE_BONUS,              // 本角色使用【杀】/【决斗】造成的伤害 +N（【裸衣】）
    // ★P0-6（S5.4 审查）：【救援】"其他吴势力角色对你使用【桃】的回复值 +1"。
    //   此前错误地**复用** DAMAGE_BONUS：二者语义完全不同——DAMAGE_BONUS 是
    //   "**本角色**使用杀/决斗造成的**伤害**+N"（走伤害管线、主体是使用方），
    //   而救援是"**他人**对你使用桃的**回复**+N"（走 api_recover、主体是受伤者、
    //   加成取决于**使用者**的势力）。混用会导致即使接通伤害管线，回复时也读不到。
    TAO_RECOVER_BONUS,         // 对本角色使用【桃】的回复值 +N（【救援】）
    // ★S5.6【方天画戟】：【杀】的**额外目标数上限** +N。
    //   官方："若你使用的【杀】是你最后的手牌，则你可以额外指定两名角色为目标"。
    //   此前 CardEffect::target.max_targets 是静态值，无法表达"条件性 +2"。
    EXTRA_TARGET_COUNT
};

struct RuleMod {
    std::string   id;
    std::string   owner_hero;      // 武将 id，或装备 code（如 "ZHUGELIAN"）
    RuleModKind   kind = RuleModKind::ATTACK_RANGE;
    int32_t       value = 0;       // 增减值（SHA_CONSUME_BOTH 时 0=false / 1=true）
    ConditionFn   condition;       // 空=恒生效
    bool          from_equip = false;   // true = 由装备产生（失去装备即失效）
    // ★P2-1（S5.4 审查）：主公技标记。此前 RuleMod / NeedUseHook **没有**该字段，
    //   导致【救援】（RuleMod）与【激将】【护驾】（NeedUseHook）无处标记主公技，
    //   而 SkillDef::is_lord 又是零读取的死字段——三者口径不一致。
    //   当前引擎不按主公技做特殊分派（主公身份由 state_.data_.lord_seat 判定），
    //   故本字段用于**数据自描述**（供后续 UI 提示/客户端展示），不做逻辑分支。
    bool          is_lord = false;
};

// ============================================================
//  C. LegalityHook —— 影响"是否为合法目标"（不合法则不能被指定）
//     例：空城/谦逊/帷幕/同疾/完杀/享乐/无言/智迟
//     返回 true = 否决（不是合法目标）；false = 放行
// ============================================================
struct LegalityHook {
    std::string  id;
    std::string  owner_hero;
    // 返回 true = 目标非法（不能被指定）
    std::function<bool(const EffectCtx&)> block;
};

// ============================================================
//  D. InvalidityHook —— 令牌对目标无效（可被指定，但跳过生效前/时/后）
//     例：仁王盾/藤甲①/毅重/贞烈/啖酪/祸首①
//     ⚠️与 C 的区别：C 是"不能被指定为目标"，D 是"能被指定但结算时跳过生效"
// ============================================================
struct InvalidityHook {
    std::string  id;
    std::string  owner_hero;                 // 武将 id 或装备 code
    bool         from_equip = false;
    // ★S5.6【青釭剑】：true = 本钩子由**防具**产生（仁王盾/八卦阵/藤甲…）。
    //   青釭剑"无视目标角色的防具"要求能识别"哪些无效性钩子来自防具"，
    //   否则要么连【空城】类武将技一起无视，要么根本无法表达。
    bool         from_armor = false;
    // 参数：ctx（含 card / src / target）；返回 true = 该牌对此目标无效
    std::function<bool(const EffectCtx&)> invalid;
};

// ============================================================
//  E. ViewAsDef —— 转化牌（X 张 B 当 A 牌使用）
// ============================================================
struct ViewAsDef {
    std::string  id;
    std::string  owner_hero;      // 武将 id 或装备 code
    bool         from_equip = false;
    CardType     as_type = CardType::BASIC;   // 转化后的牌类型
    uint8_t      as_name = 0;                 // 转化后的牌名（按 as_type 解释）
    int32_t      need_cards = 1;              // 需要几张实体牌
    CardFilter   filter;                      // 可被转化的牌过滤
    // 可选：自定义合法性（返回 false 则不可转化）
    ConditionFn  extra_condition;
    // ★S5.4：牌面测试（CardFilter **没有颜色/花色字段**，无法表达"红色牌"
    //   "黑色手牌""方片牌"）。返回 true = 该实体牌可被本技能转化。
    //   为空 = 只看 CardFilter。
    std::function<bool(const CardSpec&)> card_test;
};

// ============================================================
//  F. CardSource —— 附加可用牌源（木牛流马/傲才等；S5.3 仅落地接口）
// ============================================================
struct CardSource {
    std::string id;
    std::string owner_hero;
    // 追加到 out（可使用的牌）；引擎在枚举可用牌时调用
    std::function<void(const EffectCtx&, std::vector<CardId>& out)> collect;
};

// ============================================================
//  G. NeedUseHook —— "需要使用/打出 X 时"代答（护驾/激将/八卦阵/急救/神速）
// ============================================================
struct NeedUseHook {
    std::string id;
    std::string owner_hero;
    bool        from_equip = false;
    // 需要响应的牌名（BasicName 值：SHA=0 / SHAN=1 / TAO=2）
    uint8_t     need_name = 0;
    // 返回 true = 本 hook 已代答（引擎据此不再向玩家询问）
    std::function<bool(EffectCtx&)> respond;
    // ★S5.4（补齐）：可代打的**同势力其他角色**候选（激将=蜀 / 护驾=魏）。
    //   非空 = 引擎在响应窗口前先逐个询问这些角色"是否代为打出"；
    //   空 = 维持原行为（hook 内自动代答）。
    //   官方规则下同势力角色是**自愿**的，必须给拒绝的机会。
    std::function<void(const EffectCtx&, std::vector<int>& out_seats)> candidates;
    // ★P2-1（S5.4 审查）：主公技标记（数据自描述，供后续 UI/客户端使用）。
    //   【激将】【护驾】均为"主公技，其他同势力角色可代为使用/打出"。
    bool          is_lord = false;
};

// ============================================================
//  H. CardEffect —— 卡牌基本效果（挂在 card 的 type+name 上）
// ============================================================
//  响应需求（生效前窗口需要打出的基本牌）：
//    -1 = 无需响应；0 = 【杀】(BasicName::SHA)；1 = 【闪】；2 = 【桃】
//  ★多目标声明（8.6「群体锦囊结算规则」）：
//    target_all_others = 除使用者外的全体（南蛮/万箭）；
//    target_all_incl_self = 含使用者的全体（桃园/五谷）。
//    使用者本人是目标之一时，**从使用者开始逆时针**依次结算。
//  ★无双②（决斗双杀）等特例由 RuleModKind::NEED_DOUBLE_SHA_DUEL 表达，
//    引擎在响应窗口读取该 mod 决定需打出的张数。
struct CardEffect {
    CardType     type = CardType::BASIC;
    uint8_t      name = 0;                 // 按 type 解释
    TargetSpec   target;
    std::vector<EffectExecutable> effect_exec_checks;
    std::vector<EffectFn>         effects;
    // 延时锦囊：判定时机与判定结果处理
    bool         delayed = false;
    // ★S5 改造（方案书 8.16.2）延时锦囊判定**未命中**时是否**流转到下家判定区**。
    //   官方【闪电】："…须将对应的实体牌置入其下家的判定区。若其下家不是此【闪电】的
    //   合法目标，则置入其下家的下家的判定区，以此类推。若所有角色都不是合法目标，
    //   则将对应的实体牌置入其判定区。"
    //   修复前：判完一律 move_to_discard →【闪电】只判定一次即离场。
    //   false（默认）= 判完进弃牌堆（【乐不思蜀】）；true = 流转下家（【闪电】）。
    bool         delayed_flow = false;
    // 判定结果判定：返回 true = 判定生效（如闪电：黑桃2~9 生效）
    std::function<bool(const CardSpec& judge_card)> hit_test;
    // 是否可被【无懈可击】响应
    bool         wuxie_able = true;
    // 生效前需打出的基本牌（-1 = 无）
    int          response_basic = -1;
    // 未响应（或响应失败）时的效果下标（-1 = 无，如桃园/五谷无需响应）
    int          miss_effect_index = -1;
    bool         target_all_others = false;
    bool         target_all_incl_self = false;

    // ★S5.6（补齐 4 个选择交互）：卡牌生效前的**二次询问**。
    //   为什么需要：官方有 4 张牌在"生效"之前还要**再选一次**
    //   （【五谷丰登】选拿哪张、【过河拆桥】/【顺手牵羊】选弃/获得哪张、
    //     【借刀杀人】选 A 要对谁出【杀】）。effect 是一次性执行的，无法中途挂起。
    //   语义与 SkillDef::second_ask 完全一致：
    //     · 返回 true  = 有可选项，压入 Ask 等待应答（挂起）；
    //     · 返回 false = 无可选项 → **跳过询问直接执行 effect**，
    //       绝不留下"必须应答但没得选"的死 Ask（此类缺陷会导致对局永久冻结、
    //       不报错、无 ERROR 日志——本项目已三次栽在此处：苦肉无限追问、
    //       AI 冻结、离间幻影牌）。
    //   ★build 内必须自行设置 decider_seat：
    //     五谷=目标本人；过河/顺手/借刀=**使用者**（是你选，不是目标选）。
    std::function<bool(const EffectCtx&, AskContext&)> second_ask;
};

}  // namespace sgs
