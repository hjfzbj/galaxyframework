// src/codec/game.hpp —— 对局区 0x1100/0x1200 编解码封装（方案书 8.9，S5.2 固化）
//
// ★字段号与 sgs_core/src/proto/sgs_game.proto 逐项一致（双端唯一契约）。
// ★proto3 默认值不编码：Req 的 req_id 恒 ≥1（保证 payload 非空）；
//   推送以 seq / ask_seq / event_seq 打头。
// ★0x1100 / 0x1104 / 0x110A 三条推送的 seq **合法地为 0**
//   （8.9.3 硬约束），靠其他必填字段保证 payload 非空，不得为凑非零而编造 seq。

#ifndef SGS_PLUGIN_CODEC_GAME_HPP
#define SGS_PLUGIN_CODEC_GAME_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {
namespace codec {

// ---- 事件码（对应 proto 的 GameEventCode）----
enum GameEventCode : uint32_t {
    EVT_TURN_CHANGE = 1, EVT_PHASE_CHANGE = 2, EVT_CARD_MOVE = 3, EVT_CARD_USE = 4,
    EVT_DAMAGE = 5, EVT_HP_CHANGE = 6, EVT_RECOVER = 7, EVT_DYING = 8, EVT_DEATH = 9,
    EVT_JUDGE = 10, EVT_PINDIAN = 11, EVT_SKILL_FIRE = 12, EVT_CHAINS = 13, EVT_FLIP = 14,
    EVT_MARK_CHANGE = 15, EVT_EQUIP_CHANGE = 16, EVT_KINGDOM_CHANGE = 17,
    EVT_CARD_SHOWN = 18, EVT_ASK_ANSWERED = 19, EVT_MESSAGE = 20, EVT_GAME_START = 21
};

// ---- 字段长度/数量上限（8.9.3 上限表，解码时校验）----
enum : uint32_t {
    kMaxEventPayloadBytes = 2048,   // ★取 2048：64 张 CardInfo ≈ 1.2KB 已超原定 1024
    kMaxHandCount = 64,
    kMaxSeats = 8,
    kMaxLogText = 512,
    kMaxPrompt = 256,
    kMaxHeroId = 32,
    kMaxSnapshotEvents = 32
};

struct CardInfo {
    uint32_t id = 0;          // CardId.raw
    uint32_t suit = 0;
    uint32_t rank = 0;
    uint32_t type = 0;
    uint32_t name = 0;
};

struct PlayerPublicInfo {
    int32_t  seat = 0;
    int64_t  player_id = 0;
    std::string nickname;
    bool     is_ai = false;
    std::string hero_id;
    uint32_t kingdom = 0;
    int32_t  hp = 0;
    int32_t  max_hp = 0;
    int32_t  armor = 0;
    uint32_t role = 255;            // 其他身份阵亡前恒 255 UNKNOWN
    bool     role_revealed = false;
    bool     alive = true;
    bool     fled = false;
    bool     trustee = false;
    bool     online = true;
    bool     left_after_death = false;
    bool     chained = false;
    bool     flipped = false;
    std::vector<CardInfo> equips;
    std::vector<CardInfo> judge_area;
    int32_t  hand_count = 0;
};

struct PlayerSelfInfo {
    int32_t  seat = 0;
    std::vector<CardInfo> hand;     // 仅自己可见
    uint32_t self_role = 255;
    std::vector<std::string> marks;
    std::vector<std::string> granted_skills;
};

// ---- 0x1100 GameVersionBindPush（seq 恒 0）----
struct GameVersionBindPush {
    uint64_t seq = 0;
    std::string sgs_core_version;
    std::string sgs_protocol_version;
    std::string client_version_min;
};

// ---- 0x1104 GameStartPush（seq 恒 0）----
struct GameStartPush {
    uint64_t seq = 0;
    int32_t  room_id = -1;
    std::string mode_key;
    uint64_t rng_seed = 0;
    uint32_t lord_seat = 0;
    int32_t  seat_count = 0;
    int32_t  play_time_sec = 0;
    uint32_t ask_time_ms_preset = 15000;
    std::vector<PlayerPublicInfo> public_info;
    PlayerSelfInfo self;
    uint32_t ask_time_ms_default = 15000;
    uint64_t next_seq = 1;
    std::string sgs_core_version;
    std::string sgs_protocol_version;
    uint64_t session_id = 0;
};

// ---- 0x110C AskPush ----
struct AskOption {
    bool     has_card = false;
    CardInfo card;
    bool     has_target = false;
    int32_t  target_seat = -1;
    // ★S5.4（补齐）：转化技 id（空 = 原牌使用），客户端须原样回传 chosen_skill。
    std::string viewas_skill;
    // ★S5.4（补齐）：多牌转化分组号（【丈八蛇矛】两张当杀）；0 = 单牌。
    uint32_t group_id = 0;
    // ★S10（G-09）：CHOOSE_OPTIONS 的选项编号（proto field 3，proto 早已定义
    //   但服务端从未写入 —— 5 处 CHOOSE_OPTIONS（耀武/刚烈/反间/观星/寒冰剑类）
    //   的选项因此全部不下发，GUI 下 options 为空、玩家无法操作）。
    bool     has_option_id = false;
    uint32_t option_id = 0;
    // ★S10（G-09）：选项可读名（英文 label，如 spade/heart/recover/draw）。
    //   UI 经 i18n.js 映射为中文，禁止直接展示。
    std::string option_label;
    // ★S10（G-10）：USE_SKILL 的技能 id（AskContext::option_skill_ids）。
    std::string skill_id;
};
struct AskPush {
    uint64_t ask_seq = 0;
    uint32_t ask_type = 0;
    int32_t  decider_seat = -1;
    int32_t  actor_seat = -1;
    std::string prompt;
    std::vector<AskOption> options;
    int32_t  min_choose = 0;
    int32_t  max_choose = 0;
    uint32_t timeout_ms = 15000;
    int32_t  target_min = 0;
    int32_t  target_max = 0;
    uint32_t depth = 0;
    std::vector<std::string> hero_candidates;
    // ★2026-11-24 官方选将流程：仅 HERO_PICK 填值
    uint32_t self_role = 0;              // 本人身份（sgs::RoleId）
    int32_t  lord_seat = -1;             // 主公座位号（−1 = 无主公）
    std::string lord_hero_id;            // 主公已选武将（主公未选完为空）
    uint32_t hero_pick_phase = 0;        // 1=主公选将；2=其余玩家选将
};

// ---- 0x110E EventPush ----
struct EventPush {
    uint64_t event_seq = 0;
    uint32_t evt_code = 0;
    std::vector<uint8_t> payload;
};

// ---- 0x1106 GameOverPush ----
struct SeatResult { int32_t seat = 0; uint32_t role = 255; int32_t score_delta = 0; bool fled = false; };
struct GameOverPush {
    uint64_t seq = 0;
    uint32_t winner_side = 3;
    std::vector<SeatResult> results;
};

// ---- 0x1108 SeatStatePush ----
struct SeatStatePush { uint64_t seq = 0; std::vector<PlayerPublicInfo> seats; };

// ---- 0x1110 AskTimeoutPush ----
struct AskTimeoutPush { uint64_t seq = 0; uint64_t ask_seq = 0; };

// ---- 0x1112 GameLogPush ----
struct GameLogPush { uint64_t seq = 0; std::string text; };

// ---- 0x1114 AskStatePush（脱敏的 Ask 展示态广播，S10 / C-06 / D-01）----
// ★仅此 7 字段，禁止携带任何私有信息（options / option_ids / option_labels /
//   skill_id / hero_candidates / 任何 card id / prompt 明文 / 手牌 / 判定区内容）。
//   字段号 1..7 与 sgs_core/src/proto/sgs_game.proto 逐项一致，零值也写。
struct AskStatePush {
    uint64_t ask_seq = 0;
    int32_t  decider_seat = -1;
    int32_t  actor_seat = -1;
    uint32_t ask_type = 0;
    uint32_t timeout_ms = 0;
    int32_t  turn_seat = -1;
    int32_t  phase_id = 0;
};

// ---- 0x110A SnapshotPush ----
struct SnapshotPush {
    uint64_t seq = 0;
    uint64_t next_seq = 1;
    GameStartPush start;
    std::vector<PlayerPublicInfo> public_info;
    PlayerSelfInfo self;
    std::vector<EventPush> recent_events;
    bool     has_pending_ask = false;
    AskPush  pending_ask;
    std::vector<uint8_t> state_fp;      // 32B SHA-256（per-viewer）
};

// ===================== 入站（Req 解码）=====================
struct AnswerReq {
    uint64_t ask_seq = 0;
    std::vector<uint32_t> chosen_indices;
    std::vector<CardInfo> chosen_cards;
    std::vector<int32_t>  chosen_targets;
    std::string           chosen_skill;   // ★S5.4 转化技归属（空 = 原牌使用）
};
struct AnswerRsp { int32_t code = 0; uint64_t ask_seq = 0; std::string reason; };

struct SetTrusteeReq { uint32_t req_id = 0; bool enter = false; };
struct SetTrusteeRsp { uint32_t req_id = 0; int32_t code = 0; bool trustee = false; std::string reason; };

struct RequestSnapshotReq { uint32_t req_id = 0; };
struct RequestSnapshotRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

struct DebugSetHeroReq { uint32_t req_id = 0; std::string hero_id; int32_t force_seat = -1; };
struct DebugSetHeroRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

struct DebugSetSeedReq { uint32_t req_id = 0; uint64_t seed = 0; };
struct DebugSetSeedRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

// ===================== 出站编码 =====================
bool encode_game_version_bind(const GameVersionBindPush& in, std::vector<uint8_t>* out);
bool encode_game_start_push(const GameStartPush& in, std::vector<uint8_t>* out);
bool encode_ask_push(const AskPush& in, std::vector<uint8_t>* out);
bool encode_event_push(const EventPush& in, std::vector<uint8_t>* out);
bool encode_game_over_push(const GameOverPush& in, std::vector<uint8_t>* out);
bool encode_seat_state_push(const SeatStatePush& in, std::vector<uint8_t>* out);
bool encode_ask_timeout_push(const AskTimeoutPush& in, std::vector<uint8_t>* out);
bool encode_game_log_push(const GameLogPush& in, std::vector<uint8_t>* out);
bool encode_ask_state_push(const AskStatePush& in, std::vector<uint8_t>* out);
bool encode_snapshot_push(const SnapshotPush& in, std::vector<uint8_t>* out);

bool encode_answer_rsp(const AnswerRsp& in, std::vector<uint8_t>* out);
bool encode_set_trustee_rsp(const SetTrusteeRsp& in, std::vector<uint8_t>* out);
bool encode_request_snapshot_rsp(const RequestSnapshotRsp& in, std::vector<uint8_t>* out);
bool encode_debug_set_hero_rsp(const DebugSetHeroRsp& in, std::vector<uint8_t>* out);
bool encode_debug_set_seed_rsp(const DebugSetSeedRsp& in, std::vector<uint8_t>* out);

// ===================== 入站解码 =====================
bool decode_answer_req(const uint8_t* d, size_t n, AnswerReq* out);
bool decode_set_trustee_req(const uint8_t* d, size_t n, SetTrusteeReq* out);
bool decode_request_snapshot_req(const uint8_t* d, size_t n, RequestSnapshotReq* out);
bool decode_debug_set_hero_req(const uint8_t* d, size_t n, DebugSetHeroReq* out);
bool decode_debug_set_seed_req(const uint8_t* d, size_t n, DebugSetSeedReq* out);
bool decode_event_push(const uint8_t* d, size_t n, EventPush* out);

}  // namespace codec
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CODEC_GAME_HPP
