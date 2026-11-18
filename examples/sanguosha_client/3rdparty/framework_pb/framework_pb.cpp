// framework_pb —— 实现（纯 C++17，自包含；见 framework_pb.h 顶部说明）
#include "framework_pb.h"

namespace framework_pb {

// ---------------------------------------------------------------------------
// wire 读写
// ---------------------------------------------------------------------------
void put_varint(std::string& o, uint64_t v) {
    while (v >= 0x80) {
        o.push_back(static_cast<char>((v & 0x7F) | 0x80));
        v >>= 7;
    }
    o.push_back(static_cast<char>(v));
}

void put_tag(std::string& o, int field, int wire) {
    put_varint(o, (static_cast<uint64_t>(field) << 3) | static_cast<uint64_t>(wire));
}

void put_len_field(std::string& o, int field, const std::string& v) {
    put_tag(o, field, 2);
    put_varint(o, static_cast<uint64_t>(v.size()));
    o.append(v);
}

void put_int_field(std::string& o, int field, uint64_t v) {
    put_tag(o, field, 0);
    put_varint(o, v);
}

void put_bool_field(std::string& o, int field, bool v) {
    put_int_field(o, field, v ? 1u : 0u);
}

bool read_varint(const std::string& b, size_t& pos, uint64_t* out) {
    uint64_t v = 0;
    int shift = 0;
    for (;;) {
        if (pos >= b.size()) return false;
        uint8_t c = static_cast<uint8_t>(b[pos++]);
        v |= static_cast<uint64_t>(c & 0x7F) << shift;
        if ((c & 0x80) == 0) break;
        shift += 7;
        if (shift > 63) return false;
    }
    *out = v;
    return true;
}

bool field_bytes(const std::string& b, int want, std::string* out) {
    size_t pos = 0;
    while (pos < b.size()) {
        uint64_t key = 0;
        if (!read_varint(b, pos, &key)) return false;
        const int field = static_cast<int>(key >> 3);
        const int wire  = static_cast<int>(key & 0x07);
        if (wire == 2) {
            uint64_t len = 0;
            if (!read_varint(b, pos, &len)) return false;
            if (pos + len > b.size()) return false;
            if (field == want) { out->assign(b, pos, static_cast<size_t>(len)); return true; }
            pos += static_cast<size_t>(len);
        } else if (wire == 0) {
            uint64_t v = 0;
            if (!read_varint(b, pos, &v)) return false;
            if (field == want) {
                // ★必须写入完整 varint 字节：旧实现截成 1 字节，
                //   任何 >255 的字段（player_id/时间戳）都会被静默截断。
                out->clear();
                put_varint(*out, v);
                return true;
            }
        } else if (wire == 1) {
            if (pos + 8 > b.size()) return false;
            pos += 8;
        } else if (wire == 5) {
            if (pos + 4 > b.size()) return false;
            pos += 4;
        } else {
            return false;  // 不支持的 wire type（group 已废弃）
        }
    }
    return false;
}

bool field_u64(const std::string& b, int want, uint64_t* out) {
    size_t pos = 0;
    while (pos < b.size()) {
        uint64_t key = 0;
        if (!read_varint(b, pos, &key)) return false;
        const int field = static_cast<int>(key >> 3);
        const int wire  = static_cast<int>(key & 0x07);
        if (wire == 0) {
            uint64_t v = 0;
            if (!read_varint(b, pos, &v)) return false;
            if (field == want) { *out = v; return true; }
        } else if (wire == 2) {
            uint64_t len = 0;
            if (!read_varint(b, pos, &len)) return false;
            if (pos + len > b.size()) return false;
            pos += static_cast<size_t>(len);
        } else if (wire == 1) {
            if (pos + 8 > b.size()) return false;
            pos += 8;
        } else if (wire == 5) {
            if (pos + 4 > b.size()) return false;
            pos += 4;
        } else {
            return false;
        }
    }
    return false;
}

std::vector<std::string> field_all_bytes(const std::string& b, int want) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < b.size()) {
        uint64_t key = 0;
        if (!read_varint(b, pos, &key)) break;
        const int field = static_cast<int>(key >> 3);
        const int wire  = static_cast<int>(key & 0x07);
        if (wire == 2) {
            uint64_t len = 0;
            if (!read_varint(b, pos, &len)) break;
            if (pos + len > b.size()) break;
            if (field == want) out.emplace_back(b, pos, static_cast<size_t>(len));
            pos += static_cast<size_t>(len);
        } else if (wire == 0) {
            uint64_t v = 0;
            if (!read_varint(b, pos, &v)) break;
            if (field == want) {
                std::string raw;
                put_varint(raw, v);
                out.push_back(std::move(raw));
            }
        } else if (wire == 1) {
            if (pos + 8 > b.size()) break;
            pos += 8;
        } else if (wire == 5) {
            if (pos + 4 > b.size()) break;
            pos += 4;
        } else {
            break;
        }
    }
    return out;
}

std::vector<int32_t> field_i32_list(const std::string& b, int want) {
    std::vector<int32_t> out;
    for (const std::string& raw : field_all_bytes(b, want)) {
        size_t pos = 0;
        while (pos < raw.size()) {
            uint64_t v = 0;
            if (!read_varint(raw, pos, &v)) break;
            out.push_back(static_cast<int32_t>(v));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// 请求编码
// ---------------------------------------------------------------------------
std::string encode_heartbeat(int64_t client_time) {
    std::string o;
    put_int_field(o, 1, static_cast<uint64_t>(client_time));
    return o;
}

std::string encode_version_check(const std::string& client_version) {
    std::string o;
    put_len_field(o, 1, client_version);
    return o;
}

std::string encode_login(const std::string& email, const std::string& password) {
    std::string o;
    put_len_field(o, 1, email);
    put_len_field(o, 2, password);
    return o;
}

std::string encode_register(const std::string& email, const std::string& password) {
    std::string o;   // RegisterRequest 与 LoginRequest 字段号一致
    put_len_field(o, 1, email);
    put_len_field(o, 2, password);
    return o;
}

std::string encode_logout(int32_t reason) {
    std::string o;
    put_int_field(o, 1, static_cast<uint64_t>(reason));
    return o;
}

std::string encode_reconnect(const std::string& access_token) {
    std::string o;
    put_len_field(o, 1, access_token);
    return o;
}

std::string encode_refresh_token(const std::string& refresh_token) {
    std::string o;
    put_len_field(o, 1, refresh_token);
    return o;
}

std::string encode_device_auth(const std::string& device_id) {
    std::string o;
    put_len_field(o, 1, device_id);
    return o;
}

std::string encode_custom_auth(const std::string& custom_id) {
    std::string o;
    put_len_field(o, 1, custom_id);
    return o;
}

std::string encode_change_password(const std::string& old_password,
                                   const std::string& new_password) {
    std::string o;
    put_len_field(o, 1, old_password);
    put_len_field(o, 2, new_password);
    return o;
}

std::string encode_create_room(const std::string& category, int32_t max_players,
                               bool encrypted, const std::string& password,
                               const std::string& metadata, const std::string& label,
                               bool auto_start) {
    std::string o;
    put_len_field(o, 1, category);
    put_int_field(o, 2, static_cast<uint64_t>(max_players));
    put_bool_field(o, 3, encrypted);
    if (!password.empty()) put_len_field(o, 4, password);
    if (!metadata.empty()) put_len_field(o, 5, metadata);
    if (!label.empty())    put_len_field(o, 6, label);
    put_bool_field(o, 7, auto_start);
    return o;
}

std::string encode_join_room(int32_t room_id, const std::string& password) {
    std::string o;
    put_int_field(o, 1, static_cast<uint64_t>(room_id));
    if (!password.empty()) put_len_field(o, 2, password);
    return o;
}

std::string encode_quick_join(const std::string& category) {
    std::string o;
    put_len_field(o, 1, category);
    return o;
}

std::string encode_leave_room() { return std::string(); }

std::string encode_set_ready(bool ready) {
    std::string o;
    put_bool_field(o, 1, ready);
    return o;
}

std::string encode_room_list(const std::string& label, int32_t min_size,
                             int32_t max_size, int32_t limit) {
    std::string o;
    if (!label.empty())   put_len_field(o, 1, label);
    if (min_size > 0)     put_int_field(o, 2, static_cast<uint64_t>(min_size));
    if (max_size > 0)     put_int_field(o, 3, static_cast<uint64_t>(max_size));
    if (limit > 0)        put_int_field(o, 4, static_cast<uint64_t>(limit));
    return o;
}

std::string encode_join_channel(const std::string& channel_id) {
    std::string o;
    put_len_field(o, 1, channel_id);
    return o;
}

std::string encode_leave_channel(const std::string& channel_id) {
    std::string o;
    put_len_field(o, 1, channel_id);
    return o;
}

std::string encode_send_channel_message(const std::string& channel_id,
                                        const std::string& message) {
    std::string o;
    put_len_field(o, 1, channel_id);
    put_len_field(o, 2, message);
    return o;
}

std::string encode_get_channel_history(const std::string& channel_id,
                                       int64_t before_time, int32_t count) {
    std::string o;
    put_len_field(o, 1, channel_id);
    if (before_time != 0) put_int_field(o, 2, static_cast<uint64_t>(before_time));
    if (count > 0)        put_int_field(o, 3, static_cast<uint64_t>(count));
    return o;
}

std::string encode_match_enqueue(int32_t required_players,
                                 const std::string& match_criteria,
                                 const std::string& user_match_data) {
    std::string o;
    put_int_field(o, 1, static_cast<uint64_t>(required_players));
    if (!match_criteria.empty()) put_len_field(o, 2, match_criteria);
    if (!user_match_data.empty()) put_len_field(o, 3, user_match_data);
    return o;
}

std::string encode_match_cancel() { return std::string(); }

std::string encode_get_notifications(int64_t cursor, int32_t limit) {
    std::string o;
    if (cursor != 0) put_int_field(o, 1, static_cast<uint64_t>(cursor));
    if (limit > 0)   put_int_field(o, 2, static_cast<uint64_t>(limit));
    return o;
}

std::string encode_mark_notifications_read(const std::vector<int64_t>& ids) {
    std::string packed;
    for (int64_t id : ids) put_varint(packed, static_cast<uint64_t>(id));
    std::string o;
    // proto3 repeated int64 默认 packed：一个 length-delimited 字段承载全部 varint
    put_len_field(o, 1, packed);
    return o;
}

std::string encode_delete_notifications(int64_t before_time) {
    std::string o;
    if (before_time != 0) put_int_field(o, 1, static_cast<uint64_t>(before_time));
    return o;
}

std::string encode_create_tournament(const std::string& name,
                                     const std::string& sort_order,
                                     int64_t start_time, int32_t duration,
                                     int32_t max_attempts, bool join_required,
                                     int32_t max_players,
                                     const std::string& reset_schedule) {
    std::string o;
    put_len_field(o, 1, name);
    put_len_field(o, 2, sort_order);
    if (start_time != 0) put_int_field(o, 3, static_cast<uint64_t>(start_time));
    put_int_field(o, 4, static_cast<uint64_t>(duration));
    put_int_field(o, 5, static_cast<uint64_t>(max_attempts));
    put_bool_field(o, 6, join_required);
    put_int_field(o, 7, static_cast<uint64_t>(max_players));
    if (!reset_schedule.empty()) put_len_field(o, 8, reset_schedule);
    return o;
}

std::string encode_cancel_tournament(const std::string& tournament_id) {
    std::string o;
    put_len_field(o, 1, tournament_id);
    return o;
}

std::string encode_join_tournament(const std::string& tournament_id) {
    std::string o;
    put_len_field(o, 1, tournament_id);
    return o;
}

std::string encode_submit_tournament_score(const std::string& tournament_id,
                                           int64_t score,
                                           const std::string& metadata) {
    std::string o;
    put_len_field(o, 1, tournament_id);
    put_int_field(o, 2, static_cast<uint64_t>(score));
    if (!metadata.empty()) put_len_field(o, 3, metadata);
    return o;
}

std::string encode_get_tournament_info(const std::string& tournament_id) {
    std::string o;
    put_len_field(o, 1, tournament_id);
    return o;
}

std::string encode_get_tournament_list(int32_t status) {
    std::string o;
    put_int_field(o, 1, static_cast<uint64_t>(status));
    return o;
}

std::string encode_rpc_request(const std::string& rpc_id,
                               const std::string& payload) {
    std::string o;
    if (rpc_id.empty() || rpc_id.size() > 255) return o;
    o.push_back(static_cast<char>(rpc_id.size()));
    o.append(rpc_id);
    o.append(payload);
    return o;
}

// ---------------------------------------------------------------------------
// 响应解析
// ---------------------------------------------------------------------------
LoginResult parse_login_response(const std::string& b) {
    LoginResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.access_token);
    field_bytes(b, 3, &r.refresh_token);
    if (field_u64(b, 4, &v)) r.player_id = static_cast<int32_t>(v);
    field_bytes(b, 5, &r.message);
    return r;
}

VersionResult parse_version_response(const std::string& b) {
    VersionResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.success = (v != 0);
    if (field_u64(b, 2, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 3, &r.message);
    return r;
}

RoomResult parse_create_room_response(const std::string& b) {
    RoomResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    if (field_u64(b, 2, &v)) r.room_id = static_cast<int32_t>(v);
    field_bytes(b, 3, &r.message);
    return r;
}

RoomResult parse_join_room_response(const std::string& b) {
    RoomResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    return r;
}

RoomResult parse_quick_join_response(const std::string& b) {
    RoomResult r;   // QuickJoinResponse{1=error_code 2=room_id 3=message}
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    if (field_u64(b, 2, &v)) r.room_id = static_cast<int32_t>(v);
    field_bytes(b, 3, &r.message);
    return r;
}

ErrorResult parse_error_response(const std::string& b) {
    ErrorResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    return r;
}

std::string parse_change_password_response(const std::string& b, int32_t* code) {
    uint64_t v = 0;
    if (code) {
        *code = 0;
        if (field_u64(b, 1, &v)) *code = static_cast<int32_t>(v);
    }
    std::string message;
    field_bytes(b, 2, &message);
    return message;
}

RoomListResult parse_room_list_response(const std::string& b) {
    RoomListResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);

    // repeated 字段按出现顺序逐条对齐；bool 列表同样走 i32 解析
    // （兼容 proto3 默认 packed 与逐条非 packed 两种编码）。
    const std::vector<int32_t>    ids      = field_i32_list(b, 2);
    const std::vector<std::string> cats    = field_all_bytes(b, 3);
    const std::vector<int32_t>    current  = field_i32_list(b, 4);
    const std::vector<int32_t>    maxp     = field_i32_list(b, 5);
    const std::vector<int32_t>    states   = field_i32_list(b, 6);
    const std::vector<int32_t>    encrypted = field_i32_list(b, 7);
    const std::vector<int32_t>    locked   = field_i32_list(b, 8);
    const std::vector<std::string> labels  = field_all_bytes(b, 9);
    field_bytes(b, 10, &r.message);

    r.rooms.resize(ids.size());
    for (size_t i = 0; i < ids.size(); ++i) {
        RoomListEntry& e = r.rooms[i];
        e.room_id = ids[i];
        if (i < cats.size())      e.category        = cats[i];
        if (i < current.size())   e.current_players = current[i];
        if (i < maxp.size())      e.max_players     = maxp[i];
        if (i < states.size())    e.state           = states[i];
        if (i < encrypted.size()) e.encrypted       = encrypted[i] != 0;
        if (i < locked.size())    e.locked          = locked[i] != 0;
        if (i < labels.size())    e.label           = labels[i];
    }
    return r;
}

namespace {

ChatMessage parse_chat_entry(const std::string& b) {
    ChatMessage m;   // ChatMessageEntry{1=id 2=channel_id 3=sender_id 4=message 5=timestamp}
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) m.id = static_cast<int64_t>(v);
    field_bytes(b, 2, &m.channel_id);
    if (field_u64(b, 3, &v)) m.sender_id = static_cast<int32_t>(v);
    field_bytes(b, 4, &m.message);
    if (field_u64(b, 5, &v)) m.timestamp = static_cast<int64_t>(v);
    return m;
}

NotificationEntry parse_notification_entry(const std::string& b) {
    NotificationEntry n;   // {1=id 2=code 3=content 4=sender_id 5=created_at 6=read}
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) n.id = static_cast<int64_t>(v);
    if (field_u64(b, 2, &v)) n.code = static_cast<int32_t>(v);
    field_bytes(b, 3, &n.content);
    if (field_u64(b, 4, &v)) n.sender_id = static_cast<int32_t>(v);
    if (field_u64(b, 5, &v)) n.created_at = static_cast<int64_t>(v);
    if (field_u64(b, 6, &v)) n.read = (v != 0);
    return n;
}

TournamentEntry parse_tournament_entry(const std::string& b) {
    // TournamentInfoEntry{1=id 2=name 3=status 4=sort_order 5=start_time
    //                     6=duration 7=max_attempts 8=join_required
    //                     9=max_players 10=current_players}
    TournamentEntry t;
    uint64_t v = 0;
    field_bytes(b, 1, &t.tournament_id);
    field_bytes(b, 2, &t.name);
    if (field_u64(b, 3, &v)) t.status = static_cast<int32_t>(v);
    field_bytes(b, 4, &t.sort_order);
    if (field_u64(b, 5, &v)) t.start_time = static_cast<int64_t>(v);
    if (field_u64(b, 6, &v)) t.duration = static_cast<int32_t>(v);
    if (field_u64(b, 7, &v)) t.max_attempts = static_cast<int32_t>(v);
    if (field_u64(b, 8, &v)) t.join_required = (v != 0);
    if (field_u64(b, 9, &v)) t.max_players = static_cast<int32_t>(v);
    if (field_u64(b, 10, &v)) t.current_players = static_cast<int32_t>(v);
    return t;
}

}  // namespace

SendChatResult parse_send_chat_response(const std::string& b) {
    SendChatResult r;   // {1=error_code 2=message 3=timestamp}
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    if (field_u64(b, 3, &v)) r.timestamp = static_cast<int64_t>(v);
    return r;
}

ChatHistoryResult parse_chat_history_response(const std::string& b) {
    ChatHistoryResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    for (const std::string& raw : field_all_bytes(b, 3)) {
        r.messages.push_back(parse_chat_entry(raw));
    }
    return r;
}

ChatMessage parse_chat_message_push(const std::string& b) {
    ChatMessage m;   // ChatMessagePush{1=channel_id 2=sender_id 3=message 4=timestamp}
    uint64_t v = 0;
    field_bytes(b, 1, &m.channel_id);
    if (field_u64(b, 2, &v)) m.sender_id = static_cast<int32_t>(v);
    field_bytes(b, 3, &m.message);
    if (field_u64(b, 4, &v)) m.timestamp = static_cast<int64_t>(v);
    return m;
}

NotificationListResult parse_notification_list_response(const std::string& b) {
    NotificationListResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    for (const std::string& raw : field_all_bytes(b, 3)) {
        r.notifications.push_back(parse_notification_entry(raw));
    }
    return r;
}

NotificationPush parse_notification_push(const std::string& b) {
    NotificationPush n;   // {1=code 2=content 3=sender_id 4=created_at 5=persistent}
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) n.code = static_cast<int32_t>(v);
    field_bytes(b, 2, &n.content);
    if (field_u64(b, 3, &v)) n.sender_id = static_cast<int32_t>(v);
    if (field_u64(b, 4, &v)) n.created_at = static_cast<int64_t>(v);
    if (field_u64(b, 5, &v)) n.persistent = (v != 0);
    return n;
}

TournamentCreateResult parse_create_tournament_response(const std::string& b) {
    TournamentCreateResult r;   // {1=error_code 2=message 3=tournament_id}
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    field_bytes(b, 3, &r.tournament_id);
    return r;
}

TournamentInfoResult parse_tournament_info_response(const std::string& b) {
    TournamentInfoResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    std::string info;
    if (field_bytes(b, 3, &info)) {
        r.has_info = true;
        r.info = parse_tournament_entry(info);
    }
    return r;
}

TournamentListResult parse_tournament_list_response(const std::string& b) {
    TournamentListResult r;
    uint64_t v = 0;
    if (field_u64(b, 1, &v)) r.error_code = static_cast<int32_t>(v);
    field_bytes(b, 2, &r.message);
    for (const std::string& raw : field_all_bytes(b, 3)) {
        r.tournaments.push_back(parse_tournament_entry(raw));
    }
    return r;
}

RpcResponse parse_rpc_response(const std::string& b) {
    RpcResponse r;
    if (b.empty()) return r;
    const size_t len = static_cast<uint8_t>(b[0]);
    if (len == 0 || b.size() < 1 + len) return r;
    r.ok = true;
    r.rpc_id.assign(b, 1, len);
    r.payload.assign(b, 1 + len, b.size() - 1 - len);
    return r;
}

}  // namespace framework_pb
