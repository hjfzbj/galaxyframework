// sgs_core/include/sgs/ask.h —— Ask/Answer 契约（方案书 8.9.2，S5.2 固化）
//
// ★AskType 的编号是**双端契约**：必须与 sgs_core/src/proto/sgs_game.proto 的
//   `enum AskType` 逐项一致（名称→编号），禁止双端各写一份。
//   本文件的 `kAskTypeNameMap` 用于 CI 静态断言比对（见 S5.2 测试脚本 L2）。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "sgs/card.h"

namespace sgs {

enum class AskType : uint16_t {
    // 通用
    YES_NO = 0,
    CHOOSE_CARD,
    CHOOSE_TARGET,
    CHOOSE_CARD_AND_TARGET,
    CHOOSE_OPTIONS,
    DISCARD,
    // 响应类
    RESPOND_SHAN,
    RESPOND_SHAN_DUAL,
    RESPOND_SHA_FOR_DUEL,
    RESPOND_TAO_SELF,
    RESPOND_TAO_OTHER,
    RESPOND_WUXIE,
    RESPOND_GIVE,
    // 主动技
    USE_CARD,
    USE_SKILL,
    // 特殊
    PLAY_CARD_PINDIAN,
    JUDGE_REPLACE,
    HERO_PICK,
    TRUSTEE_CONFIRM,
    MOUYI = 0x40,            // 谋弈（S10 预留）
    MISSION_CHOICE = 0x41    // 使命技（S10 预留）
};

// 名称 → 编号映射（与 proto 的 enum AskType 一一对应，供双端一致性校验）
struct AskTypeNameEntry { const char* name; uint16_t value; };
inline const AskTypeNameEntry* ask_type_name_map() {
    static const AskTypeNameEntry kMap[] = {
        {"ASK_YES_NO", 0},
        {"ASK_CHOOSE_CARD", 1},
        {"ASK_CHOOSE_TARGET", 2},
        {"ASK_CHOOSE_CARD_AND_TARGET", 3},
        {"ASK_CHOOSE_OPTIONS", 4},
        {"ASK_DISCARD", 5},
        {"ASK_RESPOND_SHAN", 6},
        {"ASK_RESPOND_SHAN_DUAL", 7},
        {"ASK_RESPOND_SHA_FOR_DUEL", 8},
        {"ASK_RESPOND_TAO_SELF", 9},
        {"ASK_RESPOND_TAO_OTHER", 10},
        {"ASK_RESPOND_WUXIE", 11},
        {"ASK_RESPOND_GIVE", 12},
        {"ASK_USE_CARD", 13},
        {"ASK_USE_SKILL", 14},
        {"ASK_PLAY_CARD_PINDIAN", 15},
        {"ASK_JUDGE_REPLACE", 16},
        {"ASK_HERO_PICK", 17},
        {"ASK_TRUSTEE_CONFIRM", 18},
        {"ASK_MOUYI", 0x40},
        {"ASK_MISSION_CHOICE", 0x41},
    };
    return kMap;
}
inline constexpr int ask_type_name_map_size() { return 21; }

// 一次询问的完整上下文（引擎构造 → 经 ask_listener_ 交给上层转 AskPush）
struct AskContext {
    AskType     ask_type = AskType::YES_NO;
    int         decider_seat = -1;   // 应答者座位
    int         actor_seat = -1;     // 发起者座位（−1 = 系统）
    std::string prompt;
    std::vector<CardId> option_cards;      // 可选牌（CHOOSE_CARD / USE_CARD / RESPOND_*）
    // ★S5.4：USE_CARD 的 option_cards 可能来自**转化技**（ViewAs）。
    //   option_viewas_skill 与 option_cards 一一对应：空串 = 原牌使用；
    //   非空 = 该牌经此技能转化后的虚拟牌（as_type/as_name 见另外两个平行数组）。
    //   不提供"平行数组 + 空串哨兵"就无法区分"原牌"与"转化牌"。
    std::vector<std::string> option_viewas_skill;
    std::vector<uint8_t>     option_as_type;   // 仅 option_viewas_skill[i] 非空时有效
    std::vector<uint8_t>     option_as_name;
    // ★P0-2（S5.4 审查）：**多牌转化**的分组号（【丈八蛇矛】两张手牌当【杀】）。
    //   同一 group_id（≥1）的连续多条 option_cards 属于同一个转化组合，
    //   必须一起打出；0 = 单牌转化。与 option_cards 平行。
    //   缺此字段客户端无法知道"哪两张是一组"，多牌转化在协议层不可表达。
    std::vector<uint32_t>    option_group_id;
    // USE_SKILL 专用：可选主动技（值为 skills_ 下标对应的 skill_id）
    std::vector<std::string> option_skill_ids;
    std::vector<int>    option_targets;    // 可选目标座位
    std::vector<int>    option_ids;        // 多选选项 id（CHOOSE_OPTIONS）
    // ★S5.4b：CHOOSE_OPTIONS 的**可读选项名**（如【反间】的花色 黑桃/红桃/梅花/方片）。
    //   此前只有 option_ids（裸编号），客户端无法渲染，玩家只能盲选。
    std::vector<std::string> option_labels;
    std::vector<std::string> candidates;   // HERO_PICK 专用：hero_id 列表（已按字典序排序）
    int         min_choose = 0;
    int         max_choose = 0;
    int         target_min = 0;
    int         target_max = 0;
    uint32_t    timeout_ms = 15000;
};

// 应答负载（协议 AnswerReq 的服务端等价物）
struct AnswerPayload {
    std::vector<uint32_t> chosen_indices;   // YES_NO=[0]=yes / []=no；HERO_PICK=候选下标
    std::vector<CardId>   chosen_cards;
    std::vector<int>      chosen_targets;
    // ★S5.4：转化技归属（空 = 原牌使用）。与 proto AnswerReq.chosen_skill 对应。
    std::string           chosen_skill;
};

// 引擎侧待答栈帧（与 8.11 的 ActiveAsk 一一对应）
struct PendingAsk {
    uint64_t   ask_seq = 0;
    int        decider_seat = -1;
    AskContext ctx;
    uint32_t   depth = 0;             // 嵌套深度，顶层 = 0
    // ★S5.6：true = 本次 Ask 是**卡牌效果**的二次询问（非技能二次询问）。
    //   两者应答回填目标不同：技能回填到 pending_trigger_.ctx，
    //   卡牌回填到 settle_（见 Engine::inject_answer）。
    bool       card_second_ask = false;
};

}  // namespace sgs
