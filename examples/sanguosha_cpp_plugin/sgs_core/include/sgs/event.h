// sgs_core/include/sgs/event.h —— 事件与时机枚举（方案书 8.6）
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "sgs/card.h"

namespace sgs {

// ★与方案书 8.6 枚举对照：本枚举在 8.6 全集（UseCard…KingdomChange）基础上
//   追加两项，已同步补入方案书 8.6（S5.1 审查 B2 / A5）：
//     · Equip      —— 装备槽变更。方案书原用 MoveCards + Timing::CardsEquip 表达，
//                     但装备必须显式携带**槽位**（5 个槽由卡牌类型推导易错，
//                     每个消费方各推一次更脆），故独立成事件，value = 槽位号。
//     · GameStart  —— 8.5「游戏开始三时机」（GameStartAfterHeroes /
//                     GameStartBeforeDeal / GameStart）的统一事件载体，
//                     value = 对应的 Timing 值，reason 为可读说明。
// S5.3 追加两项（已同步方案书 8.6）：
//     · Chains     —— 横置/重置（连环状态变更），value = 1 横置 / 0 重置。
//                     协议侧 EVT_CHAINS=13（8.9.2）已有对应事件码，C++ 端缺此
//                     枚举则横置无法作为事件下发，客户端看不到连环状态。
//     · Flip       —— 翻面状态变更，value = 1 翻面 / 0 翻回。协议侧 EVT_FLIP=14。
//                     ★必须与 Timing::FlipAfter / ChainAfter 配合：先改状态并
//                     写入本事件，再触发对应时机回调（B16，回调内读到的是新值）。
enum class EventType : uint8_t {
    UseCard, PlayCard, Pindian, Judge, Damage, LoseHp, ReduceHp, RecoverHp,
    HpLimitChange, Dying, Death, MoveCards, PhaseChange, TurnChange, RoundChange,
    KingdomChange, Equip, GameStart, Chains, Flip,
    // ★S9：技能发动事件（协议 EVT_SKILL_FIRE=12 早已定义 SkillFireEvt，但引擎
    //   从未发出）。此前只有**产生状态事件**的技能可被观测：【裸衣】这类只置
    //   回合标记、效果由 RuleMod 承担的技能在事件流里完全不可见（离线靠询问
    //   应答计数、在线 L3 恒判未触达）。发动即发一条，供 L3 归因与 S10 UI 展示。
    SkillFire
};
enum class Timing : uint16_t {
    GameStartAfterHeroes, GameStartBeforeDeal, GameStart,
    TurnBefore, TurnStart, TurnEnd, TurnAfter, RoundStart, RoundEnd,
    PhaseBefore, PhaseStart, PhaseEnd,
    PhaseBetween_Prepare_Judge, PhaseBetween_Judge_Draw, PhaseBetween_Draw_Play,
    PhaseBetween_Play_Discard, PhaseBetween_Discard_End,
    CardChoosingTargets, CardUsing, CardTargeting, CardBecomingTarget,
    CardAfterTargeting, CardAfterBecomingTarget,
    CardEffectBefore, CardEffecting, CardEffected, CardUseEnd, CardUseAfter,
    // ★S5.6：响应已**成功打出**之后（如【杀】被【闪】抵消）。
    //   官方【贯石斧】"目标使用【闪】抵消时，你可弃两张牌令此【杀】依然生效"、
    //   【青龙偃月刀】"你可对其再使用一张【杀】"都挂在此时机；
    //   缺此机则二者无处挂载（此前 Timing 全集里没有"响应成功后"这一节点）。
    CardResponded,
    DamageBegin, DamageCausing, DamageSuffering, DamageCaused, DamageSuffered,
    DamageEnd, DamageAfter_Jiushi, DamageAfter_ChainSpread,
    LoseHpBegin, LoseHpEnd, ReduceHpBegin, ReduceHpEnd,
    RecoverBegin, RecoverEnd, HpLimitChangeBegin, HpLimitChangeEnd,
    JudgeBegin, JudgeResultRevealed, JudgeEnd,
    DyingBegin, DyingPeachWindow, DyingEnd,
    DeathBeforeReveal, DeathAfterReveal, DeathAt, DeathAfter,
    PindianBegin, PindianResult, PindianEnd,
    CardsMoveBegin, CardsMove, CardsMoveAfter,
    CardsEnterDiscard, CardsEnterDeck, CardsEquip, CardsJudging,
    FlipAfter, ChainAfter,               // B16：状态变更**之后**触发
    AskRespondWindow, TurnPlay
};
enum class Phase : uint8_t { PREPARE = 0, JUDGE = 1, DRAW = 2, PLAY = 3, DISCARD = 4, FINISH = 5, SKIPPED = 255 };
enum class Kingdom : uint8_t { SHU, WU, WEI, QUN, JIN, DEMON };
enum class RoleId : uint8_t { LORD = 0, LOYAL = 1, REBEL = 2, SPY = 3, UNKNOWN = 255 };
// ★MoveReason 为**预留枚举**：S5.2 协议固化后由 CardMoveEvt 正式启用。
//   当前 GameEvent.reason 用字符串（因为存在 reshuffle / draw_empty /
//   dying_peach 等本枚举未覆盖的取值，强行用枚举会丢失或扭曲语义）；
//   S5.2 定义 CardMoveEvt 时再把本枚举接到协议字段上（方案书已同步注明）。
enum class MoveReason : uint8_t {
    Draw, Discard, Use, Play, Equip, Judge, Give, Get, Lose, Destroy, Dealt
};

// 牌移动事件（8.3：弃牌堆→牌堆的回洗必须广播，张数公开、cards 留空）
enum class CardArea : uint8_t { DECK = 0, DISCARD = 1, PROCESSING = 2, HAND = 3, EQUIP = 4, JUDGE = 5 };

struct GameEvent {
    EventType type = EventType::MoveCards;
    int       seat = -1;            // 主体座位（−1 = 系统）
    int       target_seat = -1;
    CardId    card;                 // 相关牌（可为空）
    int       value = 0;            // 伤害值 / 摸牌数 / 回复量 等
    uint32_t  property = 0;         // 伤害属性（0=普通 1=火 2=雷）；
                                    //   ★衍生事件（Damage）经 event_stack_ LIFO
                                    //     重入结算时必须携带，否则连环传导丢失属性
    // 牌移动（回洗广播用）
    CardArea  from_area = CardArea::DECK;
    CardArea  to_area   = CardArea::DECK;
    int       count     = 0;
    // ★S9（方案书 8.9.4）：一次移动涉及多张牌时的**牌面集合**（摸牌用）。
    //   修复前摸牌只下发 count，owner 永远看不到自己摸到什么；协议
    //   CardMoveEvt.cards（repeated CardInfo）早已定义，编码侧却只写单张 card。
    //   可见性由服务端 filter_event_for 按视角裁剪：仅 hand owner 非空，
    //   其余视角清空 —— 与协议注释"仅 owner 或公开区填充"一致。
    std::vector<CardId> cards;
    std::string reason;
    // ★P0-3（S5 精审）：阵亡**亮身份**必须随 Death 事件下发。
    //   方案书 8.9.3 `DeathEvt { seat, role, reason }`（role=阵亡亮身份）与 8.9.4
    //   "身份（阵亡后）✓ 全见"。修复前 GameEvent 无 role 字段、编码缺 field 2、
    //   客户端 apply_event 不同步 role_revealed → 客户端看不到阵亡者身份，
    //   且 fp 第 157 行纳入 role_revealed 而客户端恒 false → **重连 fp 校验必失败**。
    RoleId      role = RoleId::UNKNOWN;
    // ★T-2（S5 精审 §13）：**触发技能 id**。
    //   为什么必须加：方案书 §8.13 的验证体系要求"日志可归因"——
    //   没有它就无法区分"这次摸 2 张是【遗计】还是正常摸牌"、"这次伤害是
    //   【反间】还是【杀】"，也就无法断言"某技能本局触发了几次、结果对不对"
    //   （L3 黄金用例 / L5 能力触达清单都依赖它）。
    //   ★填充方式：Engine 在执行技能期间置 skill_ctx_id_，push_event() 统一盖章，
    //     技能文件零改动即可全量归因。
    std::string skill_id;
};

}  // namespace sgs
