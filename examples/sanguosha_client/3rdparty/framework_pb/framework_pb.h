// framework_pb —— 框架内置消息（0x0000–0x0FFF）手写编解码薄封装
//
// 方案书 12.7：客户端 third_party 只嵌入 zlib 子集；框架消息的编解码在
// 3rdparty/framework_pb/ 手写，构建期零 protoc、不链接 protobuf 运行时。
//
// 设计要点：
//   ① 纯 C++17 自包含：不依赖 Qt、不依赖 protozero，只吃 std::string。
//      因此可被 gcsdk（Qt 侧）与任何非 Qt 客户端复用，也可离线单独校验。
//   ② 字段号/消息号以 proto/framework/*.proto 为**唯一权威**，下方逐条标注出处。
//      任何一侧改动都必须同步本文件（测试脚本有契约级断言锁住）。
//   ③ 只做"薄封装"：不生成完整 message 类，只提供客户端实际用到的请求编码与响应解析。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace framework_pb {

// ---------------------------------------------------------------------------
// 消息号（权威：proto/framework/framework.proto、account.proto、room.proto）
// ---------------------------------------------------------------------------
// framework.proto
constexpr uint16_t kMsgHeartbeat    = 0x0001;  // Heartbeat{int64 client_time=1}
constexpr uint16_t kMsgVersionCheck = 0x0002;  // VersionCheckRequest{string client_version=1}
constexpr uint16_t kMsgLogout       = 0x0004;  // Logout{int32 reason=1}
// account.proto
constexpr uint16_t kMsgLogin        = 0x0010;  // LoginRequest{1=email 2=password}
constexpr uint16_t kMsgRegister     = 0x0011;  // RegisterRequest{1=email 2=password}
constexpr uint16_t kMsgReconnect    = 0x0012;  // Reconnect{1=access_token}
constexpr uint16_t kMsgRefreshToken = 0x0013;  // RefreshToken{1=refresh_token}
constexpr uint16_t kMsgDeviceAuth   = 0x0014;  // DeviceAuthRequest{1=device_id}
constexpr uint16_t kMsgCustomAuth   = 0x0015;  // CustomAuthRequest{1=custom_id}
constexpr uint16_t kMsgChangePassword = 0x0016;// ChangePasswordRequest{1=old 2=new}
// room.proto
constexpr uint16_t kMsgCreateRoom    = 0x0020;
constexpr uint16_t kMsgCreateRoomRsp = 0x0021;
constexpr uint16_t kMsgJoinRoom      = 0x0022;
constexpr uint16_t kMsgJoinRoomRsp   = 0x0023;
constexpr uint16_t kMsgQuickJoin     = 0x0024;  // QuickJoinRequest{1=category}
constexpr uint16_t kMsgQuickJoinRsp  = 0x0025;  // QuickJoinResponse{1=code 2=room_id 3=msg}
constexpr uint16_t kMsgLeaveRoom     = 0x0026;
constexpr uint16_t kMsgLeaveRoomRsp  = 0x0027;
constexpr uint16_t kMsgSetReady      = 0x0028;  // SetReadyRequest{bool ready=1}
constexpr uint16_t kMsgSetReadyRsp   = 0x0029;
constexpr uint16_t kMsgRoomList      = 0x002A;
constexpr uint16_t kMsgRoomListRsp   = 0x002B;
// chat.proto
constexpr uint16_t kMsgJoinChannel        = 0x0040;
constexpr uint16_t kMsgJoinChannelRsp     = 0x0041;
constexpr uint16_t kMsgLeaveChannel       = 0x0042;
constexpr uint16_t kMsgLeaveChannelRsp    = 0x0043;
constexpr uint16_t kMsgSendChannelMessage = 0x0044;
constexpr uint16_t kMsgSendChannelMessageRsp = 0x0045;
constexpr uint16_t kMsgGetChannelHistory  = 0x0046;
constexpr uint16_t kMsgGetChannelHistoryRsp = 0x0047;
constexpr uint16_t kMsgChatMessagePush    = 0x0048;
// match.proto
constexpr uint16_t kMsgMatchEnqueue     = 0x0060;
constexpr uint16_t kMsgMatchEnqueueRsp  = 0x0061;
constexpr uint16_t kMsgMatchCancel      = 0x0062;
constexpr uint16_t kMsgMatchCancelRsp   = 0x0063;
// notification.proto
constexpr uint16_t kMsgGetNotifications      = 0x0080;
constexpr uint16_t kMsgGetNotificationsRsp   = 0x0081;
constexpr uint16_t kMsgMarkNotificationsRead = 0x0082;
constexpr uint16_t kMsgMarkNotificationsReadRsp = 0x0083;
constexpr uint16_t kMsgDeleteNotifications   = 0x0084;
constexpr uint16_t kMsgDeleteNotificationsRsp = 0x0085;
constexpr uint16_t kMsgNotificationPush      = 0x0086;
// tournament.proto
constexpr uint16_t kMsgCreateTournament       = 0x00A0;
constexpr uint16_t kMsgCreateTournamentRsp    = 0x00A1;
constexpr uint16_t kMsgCancelTournament       = 0x00A2;
constexpr uint16_t kMsgCancelTournamentRsp    = 0x00A3;
constexpr uint16_t kMsgJoinTournament         = 0x00A4;
constexpr uint16_t kMsgJoinTournamentRsp      = 0x00A5;
constexpr uint16_t kMsgSubmitTournamentScore  = 0x00A6;
constexpr uint16_t kMsgSubmitTournamentScoreRsp = 0x00A7;
constexpr uint16_t kMsgGetTournamentInfo      = 0x00A8;
constexpr uint16_t kMsgGetTournamentInfoRsp   = 0x00A9;
constexpr uint16_t kMsgGetTournamentList      = 0x00AA;
constexpr uint16_t kMsgGetTournamentListRsp   = 0x00AB;
// RPC unified entry (src/net/protocol_constants.hpp / galaxy_service dispatch_rpc)
// wire: [1B rpcId len][rpcId][payload]；响应同号回显 rpcId。
constexpr uint16_t kMsgRpcRequest = 0x0F00;

// ---------------------------------------------------------------------------
// 最小 protobuf wire 读写（proto3；仅支持 varint / length-delimited）
// ---------------------------------------------------------------------------
void put_varint(std::string& o, uint64_t v);
void put_tag(std::string& o, int field, int wire);
void put_len_field(std::string& o, int field, const std::string& v);
void put_int_field(std::string& o, int field, uint64_t v);
void put_bool_field(std::string& o, int field, bool v);

bool read_varint(const std::string& b, size_t& pos, uint64_t* out);
// 取指定字段的首个值；wire type 2 → bytes，wire type 0 → varint 字节
bool field_bytes(const std::string& b, int want, std::string* out);
bool field_u64(const std::string& b, int want, uint64_t* out);
// 取指定字段的**全部**值（repeated / packed repeated 通用）
std::vector<std::string> field_all_bytes(const std::string& b, int want);
std::vector<int32_t>     field_i32_list(const std::string& b, int want);

// ---------------------------------------------------------------------------
// 结构化结果
// ---------------------------------------------------------------------------
struct LoginResult {
    int32_t     error_code    = 0;
    std::string access_token;
    std::string refresh_token;
    int32_t     player_id     = 0;
    std::string message;
};

struct VersionResult {
    bool        success    = false;
    int32_t     error_code = 0;
    std::string message;
};

struct RoomResult {
    int32_t     error_code = 0;
    int32_t     room_id    = 0;   // 无 room_id 的响应保持 0
    std::string message;
};

struct ErrorResult {
    int32_t     error_code = 0;
    std::string message;
};

struct RoomListEntry {
    int32_t     room_id         = 0;
    std::string category;
    int32_t     current_players = 0;
    int32_t     max_players     = 0;
    int32_t     state           = 0;   // 0=PREPARING 1=PLAYING
    bool        encrypted       = false;
    bool        locked          = false;
    std::string label;
};

struct RoomListResult {
    int32_t                  error_code = 0;
    std::vector<RoomListEntry> rooms;
    std::string              message;
};

struct ChatMessage {
    int64_t     id         = 0;
    std::string channel_id;
    int32_t     sender_id  = 0;
    std::string message;
    int64_t     timestamp  = 0;
};

struct SendChatResult {
    int32_t     error_code = 0;
    std::string message;
    int64_t     timestamp  = 0;
};

struct ChatHistoryResult {
    int32_t                  error_code = 0;
    std::string              message;
    std::vector<ChatMessage> messages;
};

struct NotificationEntry {
    int64_t     id         = 0;
    int32_t     code       = 0;
    std::string content;
    int32_t     sender_id  = 0;
    int64_t     created_at = 0;
    bool        read       = false;
};

struct NotificationListResult {
    int32_t                        error_code = 0;
    std::string                    message;
    std::vector<NotificationEntry> notifications;
};

struct NotificationPush {
    int32_t     code       = 0;
    std::string content;
    int32_t     sender_id  = 0;
    int64_t     created_at = 0;
    bool        persistent = false;
};

struct TournamentEntry {
    std::string tournament_id;
    std::string name;
    int32_t     status          = 0;
    std::string sort_order;
    int64_t     start_time      = 0;
    int32_t     duration        = 0;
    int32_t     max_attempts    = 0;
    bool        join_required   = false;
    int32_t     max_players     = 0;
    int32_t     current_players = 0;
};

struct TournamentInfoResult {
    int32_t         error_code = 0;
    std::string     message;
    bool            has_info = false;
    TournamentEntry info;
};

struct TournamentListResult {
    int32_t                     error_code = 0;
    std::string                 message;
    std::vector<TournamentEntry> tournaments;
};

struct TournamentCreateResult {
    int32_t     error_code = 0;
    std::string message;
    std::string tournament_id;
};

struct RpcResponse {
    bool        ok = false;        // wire 合法（非业务成功标志）
    std::string rpc_id;
    std::string payload;
};

// ---------------------------------------------------------------------------
// 请求编码
// ---------------------------------------------------------------------------
std::string encode_heartbeat(int64_t client_time);
std::string encode_version_check(const std::string& client_version);
std::string encode_login(const std::string& email, const std::string& password);
std::string encode_register(const std::string& email, const std::string& password);
std::string encode_logout(int32_t reason);
std::string encode_reconnect(const std::string& access_token);
std::string encode_refresh_token(const std::string& refresh_token);
std::string encode_device_auth(const std::string& device_id);
std::string encode_custom_auth(const std::string& custom_id);
std::string encode_change_password(const std::string& old_password,
                                   const std::string& new_password);

// CreateRoomRequest{1=category 2=max_players 3=encrypted 4=password
//                   5=metadata 6=label 7=auto_start}
std::string encode_create_room(const std::string& category, int32_t max_players,
                               bool encrypted, const std::string& password,
                               const std::string& metadata, const std::string& label,
                               bool auto_start);
// JoinRoomRequest{1=room_id 2=password}
std::string encode_join_room(int32_t room_id, const std::string& password);
std::string encode_quick_join(const std::string& category);
std::string encode_leave_room();
std::string encode_set_ready(bool ready);
// RoomListRequest{1=label 2=min_size 3=max_size 4=limit}
std::string encode_room_list(const std::string& label, int32_t min_size = 0,
                             int32_t max_size = 0, int32_t limit = 0);

// Chat
std::string encode_join_channel(const std::string& channel_id);
std::string encode_leave_channel(const std::string& channel_id);
std::string encode_send_channel_message(const std::string& channel_id,
                                        const std::string& message);
// GetChannelHistoryRequest{1=channel_id 2=before_time 3=count}
std::string encode_get_channel_history(const std::string& channel_id,
                                       int64_t before_time, int32_t count);

// Match
// MatchEnqueueRequest{1=required_players 2=match_criteria 3=user_match_data}
std::string encode_match_enqueue(int32_t required_players,
                                 const std::string& match_criteria,
                                 const std::string& user_match_data);
std::string encode_match_cancel();

// Notification
// GetNotificationsRequest{1=cursor 2=limit}
std::string encode_get_notifications(int64_t cursor, int32_t limit);
// MarkNotificationsReadRequest{1=repeated int64 notification_ids}（packed）
std::string encode_mark_notifications_read(const std::vector<int64_t>& ids);
// DeleteNotificationsRequest{1=before_time}
std::string encode_delete_notifications(int64_t before_time);

// Tournament
std::string encode_create_tournament(const std::string& name,
                                     const std::string& sort_order,
                                     int64_t start_time, int32_t duration,
                                     int32_t max_attempts, bool join_required,
                                     int32_t max_players,
                                     const std::string& reset_schedule);
std::string encode_cancel_tournament(const std::string& tournament_id);
std::string encode_join_tournament(const std::string& tournament_id);
std::string encode_submit_tournament_score(const std::string& tournament_id,
                                           int64_t score,
                                           const std::string& metadata);
std::string encode_get_tournament_info(const std::string& tournament_id);
std::string encode_get_tournament_list(int32_t status);

// RPC wire: [1B rpcId len][rpcId][payload]
std::string encode_rpc_request(const std::string& rpc_id,
                               const std::string& payload);
// ---------------------------------------------------------------------------
// 响应解析
// ---------------------------------------------------------------------------
// LoginResponse / RegisterResponse / DeviceAuthResponse / CustomAuthResponse：
// 1=error_code 2=access_token 3=refresh_token 4=player_id 5=message
LoginResult  parse_login_response(const std::string& b);
// VersionCheckResponse{1=success(bool) 2=error_code 3=message}
VersionResult parse_version_response(const std::string& b);
// CreateRoomResponse{1=error_code 2=room_id 3=message}
RoomResult   parse_create_room_response(const std::string& b);
// JoinRoomResponse{1=error_code 2=message}（无 room_id）
RoomResult   parse_join_room_response(const std::string& b);
RoomResult   parse_quick_join_response(const std::string& b);
// 通用 {1=error_code 2=message}
ErrorResult  parse_error_response(const std::string& b);
// ChangePasswordResponse{1=error_code 2=message}
std::string  parse_change_password_response(const std::string& b, int32_t* code);
// RoomListResponse{1=error_code 2=room_ids 3=categories 4=current_players
//                  5=max_players 6=states 7=encrypted 8=locked 9=labels 10=message}
RoomListResult parse_room_list_response(const std::string& b);

// Chat responses
SendChatResult     parse_send_chat_response(const std::string& b);
ChatHistoryResult  parse_chat_history_response(const std::string& b);
ChatMessage        parse_chat_message_push(const std::string& b);

// Notification
NotificationListResult parse_notification_list_response(const std::string& b);
NotificationPush       parse_notification_push(const std::string& b);

// Tournament
TournamentCreateResult parse_create_tournament_response(const std::string& b);
TournamentInfoResult   parse_tournament_info_response(const std::string& b);
TournamentListResult   parse_tournament_list_response(const std::string& b);

// RPC response: [1B rpcId len][rpcId][payload]
RpcResponse parse_rpc_response(const std::string& b);

}  // namespace framework_pb
