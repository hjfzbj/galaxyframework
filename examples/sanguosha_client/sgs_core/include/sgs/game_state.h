// sgs_core/include/sgs/game_state.h —— 权威状态（方案书 8.2 A-2 / 8.6）
//
// ★A-2 门面拆分：GameStateData = 纯 POD 权威状态（参与 fingerprint）；
//   GameState = 门面类，额外持有临时调度态（pending ask、处理区临时牌），不参与 fp。
// ★fp 白名单式逐字段列举，禁止整块序列化结构体（新增字段必须显式声明纳入/不纳入）。
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>
#include "sgs/card.h"
#include "sgs/event.h"

namespace sgs {

// ★P2-1（S5 精审）：身份配比表的一行 {主公, 忠臣, 反贼, 内奸}。
//   方案书 8.8 / 7.5 要求 identity_table **配置化**；2.5.4「数值配置驱动、禁硬编码」
//   是红线条款。修复前配比硬编码在 identity_rules.cpp 的 switch 里。
//   ★为何放在 game_state.h（而不是 engine.h）：imode_rules.h 的 make_mode_rules()
//   签名要用到它，而 engine.h 包含 imode_rules.h —— 放在 engine.h 会成环编译不过。
//   game_state.h 处于包含链最底层，两者都能看见。
//   ★sgs_core 有"零 I/O"红线，不能自己读 JSON，故由插件层解析
//     config/sanguosha_rooms.json 后**注入** GameConfig.identity_table。
struct IdentityRow {
    int lord  = 1;
    int loyal = 0;
    int rebel = 0;
    int spy   = 0;
};

struct PlayerState {
    int         seat = 0;
    int64_t     player_id = 0;      // 真实玩家 = 框架 playerId；AI = 0
    bool        is_ai = false;
    std::string nickname;
    // ★S5 改造（方案书 8.16.6）国战结构预留：固定长度 2。
    //   [0] = 主武将（身份局/1V1/欢乐成双 等单将模式恒用 [0]）；
    //   [1] = 副武将（国战双将专用，其余模式恒空）。
    //   访问器 hero_id() 返回 hero_ids[0]，使现有 43 处使用点语义不变。
    std::string hero_ids[2];
    std::string&        hero_id()       { return hero_ids[0]; }
    const std::string&  hero_id() const { return hero_ids[0]; }
    Kingdom     kingdom = Kingdom::SHU;
    bool        male    = true;     // ★S5.4a 审查 A3：【结姻】需判定"男性角色"；
                                    //   由 hero_db 的 HeroDef::male 在选将时填入。
    int         hp = 4;
    int         max_hp = 4;
    int         armor = 0;          // 护甲（S10；标准包恒 0）
    int32_t     hand_count = 0;     // UI 提示：他人手牌张数（不进 fp；手牌 id 不可见）
    RoleId      role = RoleId::UNKNOWN;
    bool        role_revealed = false;
    int         team = 0;
    std::vector<CardId> hand;
    std::vector<CardId> equip_slots[5];   // WEAPON/ARMOR/HORSE_MINUS/HORSE_PLUS/TREASURE
    std::vector<CardId> judge_area;
    std::vector<CardId> personal_pile;
    std::map<std::string, int> marks;
    std::vector<std::string>   granted_skills;
    bool        chained = false;
    bool        flipped = false;
    bool        alive = true;
    bool        online = true;          // UI 展示用（不进 fp）
    bool        left_after_death = false;
    bool        fled = false;
    bool        trustee = false;
    int         sha_used = 0;       // 本回合已用【杀】次数
};

// ★双端一致性（S9 12.6 一致性断言实测）：**"手里有没有牌"必须走本函数**。
//   服务端：hand 是权威、hand_count 恒 0（引擎不维护它）；
//   客户端镜像：他人手牌 id 不可见（8.9.4 可见性过滤），hand 恒空，
//               只有 SeatStatePush / MoveCards 维护的 hand_count 有值。
//   直接判 `hand.empty()` 会让客户端把"有手牌的角色"看成空手，于是
//   【过河拆桥】/【顺手牵羊】（目标区域里有牌）与【空城】（自己没有手牌）
//   在本地算出与服务端相反的结论，AskPush.options ⊆ 本地合法集合的断言
//   就会稳定假警。取 OR 后：服务端口径完全不变，客户端与权威对齐。
inline bool has_hand_cards(const PlayerState& p) {
    return !p.hand.empty() || p.hand_count > 0;
}

struct GameStateData {
    int              seat_count = 0;
    int              current_seat = 0;
    Phase            current_phase = Phase::PREPARE;
    int              round_no = 0;
    int              starting_hand_count = 4;
    int              lord_seat = -1;
    std::deque<int>  round_queue;
    std::vector<Phase> phase_list;
    std::vector<CardId> deck_pile;       // 尾 = 堆顶
    std::vector<CardId> discard_pile;
    std::vector<CardId> processing_area;
    std::vector<PlayerState> players;
    CardId           last_damage_source_card;
    int              last_damage_source_seat = -1;
    int              self_seat_ = -1;    // 视角：客户端=本人 seat；服务端权威态 = −1
    uint64_t         next_seq = 0;
};

// ============================================================
//  ★P1-6（S5 精审）：客户端状态镜像**四件套**所需的三个 POD。
//   方案书 8.2 要求 GameState 对客户端暴露四个方法且"禁止任何绕过路径"：
//     apply_start / apply_event / apply_snapshot / apply_seat_state
//   apply_event 早已存在，其余三个**连同其入参 POD 全部缺失**——
//   sgs_core 里没有 GameStartInfo/SnapshotInfo/PlayerPublicInfo
//   （后者只存在于插件 src/codec/game.hpp），客户端无从初始化/校正镜像态。
//  ★为什么放在 sgs_core 而不是插件层：客户端与服务端必须走**同一份**状态推进
//    代码，否则 fp 校验（8.16.6）没有意义。这些是纯 POD 消费，不引序列化，
//    不违反"sgs_core 零 I/O / 零框架头"红线。
// ============================================================

// 单座位的公开状态（8.9.4：他人可见的全部信息）
struct PlayerPublicInfo {
    int32_t     seat       = -1;
    std::string hero_id;                 // 主武将（双将时为 [0]）
    std::string hero_id_2;               // 副武将（国战；单将模式恒空）
    uint32_t    kingdom    = 0;
    int32_t     hp         = 0;
    int32_t     max_hp     = 0;
    int32_t     armor      = 0;
    uint32_t    role       = 255;        // 未亮身份恒 255（UNKNOWN）
    bool        role_revealed = false;
    bool        alive      = true;
    bool        flipped    = false;
    bool        chained    = false;
    bool        fled       = false;
    bool        trustee    = false;      // ★不进 fp（8.16.6），仅展示用
    int32_t     hand_count = 0;          // 他人手牌**张数**（非具体牌）
    std::vector<CardId> judge_area;
    std::vector<CardId> equips;          // 已装备的牌（扁平化）
    // 展示身份（协议 PlayerPublicInfo 的 2/3/4/15/16 字段）：
    // 均不参与 fp，仅由 UI 模型消费。
    int64_t     player_id  = 0;
    std::string nickname;
    bool        is_ai      = false;
    bool        online     = true;
    bool        left_after_death = false;
};

// 对局开始快照（GameStartPush 的镜像侧入参）
struct GameStartInfo {
    int32_t                    seat_count = 0;
    int32_t                    lord_seat  = -1;
    std::vector<PlayerPublicInfo> seats;
};

// 断线重连全量快照（SnapshotPush 的镜像侧入参）
struct SnapshotInfo {
    int32_t                    seat_count = 0;
    int32_t                    lord_seat  = -1;
    int32_t                    self_seat  = -1;   // 重连者座位（−1 = 观战/服务端）
    uint32_t                   round_no   = 0;
    int32_t                    current_seat = -1;
    int32_t                    current_phase = 0;
    std::vector<PlayerPublicInfo> seats;
    std::vector<CardId>        self_hand;         // 仅 self_seat >= 0 时有效
};

class GameState {
public:
    GameStateData data_;

    // 增量事件应用（纯函数：无 RNG、无 I/O；服务端与客户端走同一实现）
    void apply_event(const GameEvent& evt);

    // ★P1-6：①对局开始 —— 由 GameStartPush 初始化镜像态
    void apply_start(const GameStartInfo& info);
    // ★P1-6：②全量快照 —— 断线重连后一次性对齐（8.9.1 SnapshotPush）
    void apply_snapshot(const SnapshotInfo& snap);
    // ★P1-6：③单座位状态校正 —— SeatStatePush（fled/trustee/online 变更与心跳）
    void apply_seat_state(const PlayerPublicInfo& p);

    // 状态指纹（白名单式；self_seat_ >= 0 时纳入本人私有信息）
    std::array<uint8_t, 32> fingerprint() const;
    uint64_t                fingerprint64() const;
    std::array<uint8_t, 32> fingerprint_for(int viewer_seat) const;
    uint64_t                fingerprint64_for(int viewer_seat) const;

    // 只读视角副本（AI 决策 / 观战唯一入口；返回值 = 深拷贝）
    GameState view_for(int seat) const;

    // 便利访问
    PlayerState*       player(int seat);
    const PlayerState* player(int seat) const;
    int                alive_count() const;

private:
    // 临时调度态（不参与 fp）
    std::vector<CardId> pending_processing_;
};

}  // namespace sgs
