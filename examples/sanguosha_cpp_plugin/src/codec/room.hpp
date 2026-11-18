// src/codec/room.hpp —— 房间区 0x1040/0x1042/0x1046/0x1048 编解码封装（方案书 7.4）

#ifndef SGS_PLUGIN_CODEC_ROOM_HPP
#define SGS_PLUGIN_CODEC_ROOM_HPP

#include <cstdint>
#include <string>
#include <vector>

#include "room/mode.h"

namespace sgs_plugin {
namespace codec {

// ---- 0x1040 ----
struct GetModeInfoReq { uint32_t req_id = 0; };
struct GetModeInfoRsp {
    uint32_t req_id = 0;
    int32_t code = 0;
    std::vector<ModeInfo> modes;
};

// ---- 0x1042 ----
struct SeatBrief {
    int32_t seat = 0;
    int64_t player_id = 0;
    std::string nickname;
    bool is_ai = false;
    std::string ai_name;
    bool ready = false;
};
struct QueryRoomReq { uint32_t req_id = 0; int32_t room_id = 0; };
struct QueryRoomRsp {
    uint32_t req_id = 0;
    int32_t code = 0;
    int32_t room_id = 0;
    std::string mode_id;
    int32_t owner_seat = 0;
    int32_t state = 0;      // 0=PREPARING / 1=PLAYING
    bool in_game = false;
    GameConfig cfg;
    std::vector<SeatBrief> seats;
};

// ---- 0x1046 ----
struct UpdateRoomConfigReq {
    uint32_t req_id = 0;
    // ★三态字段语义（方案书 7.4 / 验收清单 1631 行）：
    //   · 数值字段 seat_count / play_time_sec：0 = 不改
    //   · 布尔字段 allow_chat / allow_spectate：-1 = 不改，0 = 关闭，1 = 开启
    //   · **不传 = proto3 默认值 0 = 关闭**（不是"不改"）
    //     故布尔字段的 struct 默认值必须是 0，不能是 -1。
    //     否则"只改 play_time_sec、不传 allow_chat"会被当成"不改"，
    //     与方案书"服务端按 0 解释为关闭"矛盾。
    //   客户端想"不改"必须**显式传 -1**。
    int32_t seat_count = 0;      // 0=不改
    int32_t play_time_sec = 0;   // 0=不改
    int32_t allow_chat = 0;      // 缺省 0（不传即关闭）；-1=不改，1=开启
    int32_t allow_spectate = 0;
};
struct UpdateRoomConfigRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

// ---- 0x1044 开局（S4b）----
struct StartGameReq { uint32_t req_id = 0; };
struct StartGameRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

// ---- 0x104E 踢人（S4b）----
struct KickPlayerReq {
    uint32_t req_id = 0;
    int64_t target_player_id = 0;
    int32_t reason = 0;
};
struct KickPlayerRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

// ---- 0x104A 调试终局（S4b，仅 debug_tools=true 注册）----
struct DebugEndGameReq { uint32_t req_id = 0; int32_t forced_result = 0; };
struct DebugEndGameRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

// ---- 0x1050 创建 PVE 会话（S4b）----
// ★S-16：7–10 为插件自定义协议扩展（MINOR，只增不改）；1–6 与基线逐字一致。
struct PveCreateReq {
    uint32_t req_id = 0;
    int32_t seat_count = 0;
    int32_t play_time_sec = 0;
    int64_t dbg_seed = 0;
    std::string dbg_hero;
    int32_t dbg_seat = 0;
    std::vector<std::string> hero_packs;
    std::vector<std::string> card_packs;
    std::vector<std::string> banned_heroes;
    std::string preferred_hero;
};
struct PveCreateRsp {
    uint32_t req_id = 0;
    int32_t code = 0;
    uint64_t session_id = 0;
    std::vector<SeatBrief> seats;
    std::string reason;
    // ★S-16：回显实际生效值（越权/越界时服务端回落默认，UI 据此校正本地态）
    std::vector<std::string> hero_packs;
    std::vector<std::string> card_packs;
    std::vector<std::string> banned_heroes;
    std::string preferred_hero;
};

// ---- 0x1052 离开 PVE 会话（S4b）----
struct PveLeaveReq { uint32_t req_id = 0; uint64_t session_id = 0; };
struct PveLeaveRsp { uint32_t req_id = 0; int32_t code = 0; std::string reason; };

// ---- PVE 事件负载（0x104C）----
struct SessionStartEvt { uint64_t session_id = 0; std::vector<SeatBrief> seats; };
struct SessionEndEvt { uint64_t session_id = 0; int32_t result = 0; };
struct DismissEvtPve { uint64_t session_id = 0; };

// ---- 事件推送（0x1048 / 0x104C）：事件码 + bytes 负载 ----
enum RoomEventCode : uint32_t {
    kEvtPlayerJoin = 1, kEvtPlayerLeave = 2, kEvtPlayerReady = 3,
    kEvtPlayerKicked = 4, kEvtOwnerChanged = 5, kEvtSameIpMark = 6,
    kEvtConfigChanged = 7,
    // ★S4b 新增（方案书 7.4 事件码表原为 1..7 / 10，8、9 空缺）：
    //   防占位/房主不开始/掉线清座走"三段式降级"，第①段要请玩家主动离场、
    //   第②段要提示房主踢人，二者都需要一个**客户端可识别的事件**，
    //   故补 8/9（事件码方案扩展成本低，只需加常量，不必改 .proto 与 .options）。
    kEvtAskLeave = 8,        // ①推给目标玩家："请离场"（客户端应主动 LeaveRoom）
    kEvtKickSuggest = 9,     // ②推给房主："可踢出"（房主发 0x104E）
    kEvtRoomDismiss = 10,
    // ★S-14 / D-02：房间倒计时条推送，**复用 0x1048 + evt=11**（不新增消息号）。
    //   负载为 RoomTimerEvt，字段号契约「只增不改」，双端逐字对齐 sgs_room.proto。
    kEvtRoomTimer = 11,
};
enum PveEventCode : uint32_t { kEvtSessionStart = 1, kEvtSessionEnd = 2, kEvtDismiss = 3 };

// 事件负载子消息（编码为 bytes 放进 payload）
struct PlayerJoinEvt { SeatBrief seat; std::vector<int32_t> same_ip_with; };
struct PlayerLeaveEvt { int32_t seat = 0; int64_t player_id = 0; };
struct PlayerReadyEvt { int32_t seat = 0; bool ready = false; };
struct PlayerKickedEvt { int32_t seat = 0; int64_t player_id = 0; int32_t reason = 0; };
struct OwnerChangedEvt { int32_t seat = 0; int64_t player_id = 0; };
struct SameIpMarkEvt { int32_t seat = 0; std::vector<int32_t> same_ip_with; };
struct ConfigChangedEvt { GameConfig cfg; };
struct RoomDismissEvt { int32_t room_id = 0; int32_t reason = 0; };
// S4b：三段式降级事件负载（8=AskLeave / 9=KickSuggest）
// ★S-19：field4 auto_action —— true 表示客户端须自动离场/自动踢，不弹确认
//   （stage2 重推 AskLeave 时置 true）。字段号契约「只增不改」。
struct AntiSquatEvt {
    int32_t seat = 0;
    int64_t player_id = 0;
    int32_t stage = 0;
    bool auto_action = false;   // field4
};

// ★S-14 / D-02：房间倒计时条负载（evt=11，复用 0x1048）。
//   全部为**相对剩余毫秒**，不带绝对时间戳。字段号与 sgs_room.proto 一致，
//   契约「只增不改」。
struct RoomTimerEvt {
    std::string kind;       // field1: "unready"|"grace"|"owner"|"offline"
    int32_t seat = 0;       // field2
    int64_t player_id = 0;  // field3
    int32_t remaining_ms = 0;  // field4
    int32_t total_ms = 0;      // field5
    std::string action;     // field6: "" 或 "auto_kick"
    uint32_t seq = 0;       // field7: 进程内单调递增序号
};

bool decode_get_mode_info_req(const uint8_t* d, size_t n, GetModeInfoReq* out);
bool encode_get_mode_info_rsp(const GetModeInfoRsp& in, std::vector<uint8_t>* out);

bool decode_query_room_req(const uint8_t* d, size_t n, QueryRoomReq* out);
bool encode_query_room_rsp(const QueryRoomRsp& in, std::vector<uint8_t>* out);

bool decode_update_config_req(const uint8_t* d, size_t n, UpdateRoomConfigReq* out);
bool encode_update_config_rsp(const UpdateRoomConfigRsp& in, std::vector<uint8_t>* out);

// ---- S4b：0x1044 / 0x104E / 0x104A / 0x1050 / 0x1052 ----
bool decode_start_game_req(const uint8_t* d, size_t n, StartGameReq* out);
bool encode_start_game_rsp(const StartGameRsp& in, std::vector<uint8_t>* out);

bool decode_kick_player_req(const uint8_t* d, size_t n, KickPlayerReq* out);
bool encode_kick_player_rsp(const KickPlayerRsp& in, std::vector<uint8_t>* out);

bool decode_debug_end_game_req(const uint8_t* d, size_t n, DebugEndGameReq* out);
bool encode_debug_end_game_rsp(const DebugEndGameRsp& in, std::vector<uint8_t>* out);

bool decode_pve_create_req(const uint8_t* d, size_t n, PveCreateReq* out);
bool encode_pve_create_rsp(const PveCreateRsp& in, std::vector<uint8_t>* out);

bool decode_pve_leave_req(const uint8_t* d, size_t n, PveLeaveReq* out);
bool encode_pve_leave_rsp(const PveLeaveRsp& in, std::vector<uint8_t>* out);

// 事件帧：RoomEventPush{room_id, evt_code, payload} / PveEventPush{session_id, evt_code, payload}
// ★整包必须非空：evt_code 恒 ≥1，保证 proto3 下必产生字节。
bool encode_room_event(int32_t room_id, uint32_t evt_code,
                       const std::vector<uint8_t>& payload, std::vector<uint8_t>* out);
bool encode_pve_event(uint64_t session_id, uint32_t evt_code,
                      const std::vector<uint8_t>& payload, std::vector<uint8_t>* out);

// 事件负载编码
bool encode_player_join_evt(const PlayerJoinEvt& in, std::vector<uint8_t>* out);
bool encode_player_leave_evt(const PlayerLeaveEvt& in, std::vector<uint8_t>* out);
bool encode_player_ready_evt(const PlayerReadyEvt& in, std::vector<uint8_t>* out);
bool encode_player_kicked_evt(const PlayerKickedEvt& in, std::vector<uint8_t>* out);
bool encode_owner_changed_evt(const OwnerChangedEvt& in, std::vector<uint8_t>* out);
bool encode_same_ip_evt(const SameIpMarkEvt& in, std::vector<uint8_t>* out);
bool encode_config_changed_evt(const ConfigChangedEvt& in, std::vector<uint8_t>* out);
bool encode_room_dismiss_evt(const RoomDismissEvt& in, std::vector<uint8_t>* out);
bool encode_anti_squat_evt(const AntiSquatEvt& in, std::vector<uint8_t>* out);
bool encode_room_timer_evt(const RoomTimerEvt& in, std::vector<uint8_t>* out);
// PVE 事件负载（0x104C）
bool encode_session_start_evt(const SessionStartEvt& in, std::vector<uint8_t>* out);
bool encode_session_end_evt(const SessionEndEvt& in, std::vector<uint8_t>* out);
bool encode_pve_dismiss_evt(const DismissEvtPve& in, std::vector<uint8_t>* out);

// 单事件 payload 上限（方案书 7.4：运行时校验，防止客户端解码失败后静默丢弃）
constexpr size_t kMaxEventPayload = 512;

}  // namespace codec
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CODEC_ROOM_HPP
