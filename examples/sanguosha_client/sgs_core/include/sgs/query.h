// sgs_core/include/sgs/query.h —— 只读合法性查询（方案书 8.7；Query 与 Engine 共用同一实现）
#pragma once
#include <vector>
#include "sgs/ask.h"
#include "sgs/card.h"
#include "sgs/game_state.h"

namespace sgs {

class Engine;   // 前向声明：LegalityHook 的 ctx 需要引擎指针做距离/攻击范围反查

struct UseSpec {
    CardId   card;            // 实体牌（raw=0 表示虚拟/视为使用）
    uint8_t  name = 0;        // BasicName / TrickName / EquipName
    CardType type = CardType::BASIC;
    bool     is_virtual = false;
};

class Query {
public:
    // eng 可为 nullptr：纯校验场景（无引擎时 LegalityHook 内需要引擎的判定会放行）
    explicit Query(const GameState& st, const Engine* eng = nullptr) : st_(st), eng_(eng) {}

    // 座位距离：环座最小步数（仅存活座位）+ 有向坐骑修正
    //   −1 马 = 我算别人 −1；+1 马 = 别人算我 +1（禁止用一个无向值表达）
    int distance(int from, int to) const;
    // 攻击范围：默认 1；装备武器时 = 武器 range（技能修正以加减叠加，S5.3 起）
    int attack_range(int seat) const;

    // 是否可使用该牌（阶段/次数/距离/目标）
    bool can_use(int seat, const UseSpec& use) const;
    // 目标合法性（基础目标规则 + 距离 + LegalityHook）
    bool is_legal_target(int src, const UseSpec& use, int tgt) const;
    // 合法目标集合
    std::vector<int> legal_targets(int src, const UseSpec& use) const;

    // ★S9（方案书 12.3 / 12.6）：客户端状态镜像侧的**只读合法集合**。
    //   实现一律复用 can_use / PlayerState，**不再写第二套规则** —— 客户端自带一套
    //   合法性判定必然与服务端分叉（这正是 fp 校验要对拍的东西）。
    //   ① 本回合可主动打出的手牌：遍历手牌复用 can_use（已含阶段/次数/距离/目标）
    std::vector<CardId> legal_cards(int seat) const;
    //   ② 可弃的手牌：弃牌阶段手牌**全部可弃**（装备弃置走 Equip 事件，不在此列）
    std::vector<CardId> legal_discards(int seat) const;
    //   ③ 抽象选项（CHOOSE_OPTIONS.option_id）由服务端在 AskPush.options 下发，
    //      GameState 无从推导 —— 选项集合以 AskPush 为准（服务端权威，见方案书 12.3 注）。

    // ★方案书 12.6「AskPush.options 与本地 Query 一致性断言」
    //   客户端收到 AskPush 后要能拿本地合法集合与服务端下发的 options 对拍，
    //   用于发现"UI 高亮可点但服务端判非法"这类协议/引擎漂移。
    //   ★B2 限定：只有**公开信息可推导**的 Ask 类型才 applicable；
    //     仅服务端可见的选择（HERO_PICK 候选、CHOOSE_OPTIONS 的 option_id、
    //     JUDGE_REPLACE 涉及他人手牌等）返回 applicable=false，客户端侧只软 WARN。
    struct LegalOptions {
        bool             applicable = false;  // false = 本地推不出，客户端不得硬断言
        std::vector<int> ids;                 // applicable 时为本地合法 id 集合
    };
    LegalOptions legal_options(int seat, AskType at) const;

private:
    const GameState& st_;
    const Engine*    eng_ = nullptr;
};

}  // namespace sgs
