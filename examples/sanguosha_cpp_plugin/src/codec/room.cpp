// src/codec/room.cpp —— 房间区编解码（protozero 手写，字段号对齐 sgs_room.proto）

#include "codec/room.hpp"

#include <protozero/pbf_reader.hpp>
#include <protozero/pbf_writer.hpp>

namespace sgs_plugin {
namespace codec {
namespace {

void write_cfg(protozero::pbf_writer& w, uint32_t tag, const GameConfig& c) {
    protozero::pbf_writer sub(w, tag);
    sub.add_int32(1, c.seat_count);
    sub.add_int32(2, c.play_time_sec);
    if (c.allow_chat) sub.add_bool(3, true);
    if (c.allow_spectate) sub.add_bool(4, true);
    if (!c.mode_id.empty()) sub.add_string(5, c.mode_id);
    // ★S-12：GameConfigBrief field6/7 repeated string（牌堆/武将包）。
    //   ModeInfo.default_cfg / QueryRoomRsp.cfg / ConfigChangedEvt.cfg 三处
    //   cfg 共用本函数，故在此一次性写入。缺失（空 vector）回落既定默认，
    //   不编造其它包名。字段号契约「只增不改」。
    static const std::vector<std::string> kDefHero = {"standard"};
    static const std::vector<std::string> kDefCard = {"standard", "standard_ex"};
    const auto& heroes = c.hero_packs.empty() ? kDefHero : c.hero_packs;
    const auto& cards  = c.card_packs.empty() ? kDefCard : c.card_packs;
    for (const auto& p : heroes) sub.add_string(6, p);
    for (const auto& p : cards)  sub.add_string(7, p);
}

void write_seat(protozero::pbf_writer& w, uint32_t tag, const SeatBrief& s) {
    protozero::pbf_writer sub(w, tag);
    sub.add_int32(1, s.seat);
    sub.add_int64(2, s.player_id);
    if (!s.nickname.empty()) sub.add_string(3, s.nickname);
    if (s.is_ai) sub.add_bool(4, true);
    if (!s.ai_name.empty()) sub.add_string(5, s.ai_name);
    if (s.ready) sub.add_bool(6, true);
}

}  // namespace

bool decode_get_mode_info_req(const uint8_t* d, size_t n, GetModeInfoReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else r.skip();
        }
    } catch (...) { return false; }
    return true;
}

bool encode_get_mode_info_rsp(const GetModeInfoRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            for (const auto& m : in.modes) {
                protozero::pbf_writer mw(w, 3);
                if (!m.mode_id.empty()) mw.add_string(1, m.mode_id);
                if (!m.display_name.empty()) mw.add_string(2, m.display_name);
                mw.add_int32(3, m.min_seats);
                mw.add_int32(4, m.max_seats);
                write_cfg(mw, 5, m.default_cfg);
            }
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool decode_query_room_req(const uint8_t* d, size_t n, QueryRoomReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else if (r.tag() == 2) out->room_id = r.get_int32();
            else r.skip();
        }
    } catch (...) { return false; }
    return true;
}

bool encode_query_room_rsp(const QueryRoomRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            w.add_int32(3, in.room_id);
            if (!in.mode_id.empty()) w.add_string(4, in.mode_id);
            w.add_int32(5, in.owner_seat);
            w.add_int32(6, in.state);
            if (in.in_game) w.add_bool(7, true);
            write_cfg(w, 8, in.cfg);
            for (const auto& s : in.seats) write_seat(w, 9, s);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool decode_update_config_req(const uint8_t* d, size_t n, UpdateRoomConfigReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            switch (r.tag()) {
                case 1: out->req_id = r.get_uint32(); break;
                case 2: out->seat_count = r.get_int32(); break;
                case 3: out->play_time_sec = r.get_int32(); break;
                case 4: out->allow_chat = r.get_int32(); break;
                case 5: out->allow_spectate = r.get_int32(); break;
                default: r.skip(); break;
            }
        }
    } catch (...) { return false; }
    return true;
}

bool encode_update_config_rsp(const UpdateRoomConfigRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            if (!in.reason.empty()) w.add_string(3, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ---- S4b：0x1044 开局 ----
bool decode_start_game_req(const uint8_t* d, size_t n, StartGameReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else r.skip();
        }
    } catch (...) { return false; }
    return true;
}

bool encode_start_game_rsp(const StartGameRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            if (!in.reason.empty()) w.add_string(3, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ---- S4b：0x104E 踢人 ----
bool decode_kick_player_req(const uint8_t* d, size_t n, KickPlayerReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            switch (r.tag()) {
                case 1: out->req_id = r.get_uint32(); break;
                case 2: out->target_player_id = r.get_int64(); break;
                case 3: out->reason = r.get_int32(); break;
                default: r.skip(); break;
            }
        }
    } catch (...) { return false; }
    return true;
}

bool encode_kick_player_rsp(const KickPlayerRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            if (!in.reason.empty()) w.add_string(3, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ---- S4b：0x104A 调试终局 ----
bool decode_debug_end_game_req(const uint8_t* d, size_t n, DebugEndGameReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else if (r.tag() == 2) out->forced_result = r.get_int32();
            else r.skip();
        }
    } catch (...) { return false; }
    return true;
}

bool encode_debug_end_game_rsp(const DebugEndGameRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            if (!in.reason.empty()) w.add_string(3, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ---- S4b：0x1050 创建 PVE ----
bool decode_pve_create_req(const uint8_t* d, size_t n, PveCreateReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            switch (r.tag()) {
                case 1: out->req_id = r.get_uint32(); break;
                case 2: out->seat_count = r.get_int32(); break;
                case 3: out->play_time_sec = r.get_int32(); break;
                case 4: out->dbg_seed = r.get_int64(); break;
                case 5: out->dbg_hero = r.get_string(); break;
                case 6: out->dbg_seat = r.get_int32(); break;
                // ★S-16：7–10 为可选扩展字段
                case 7: out->hero_packs.push_back(r.get_string()); break;
                case 8: out->card_packs.push_back(r.get_string()); break;
                case 9: out->banned_heroes.push_back(r.get_string()); break;
                case 10: out->preferred_hero = r.get_string(); break;
                default: r.skip(); break;
            }
        }
    } catch (...) { return false; }
    return true;
}

bool encode_pve_create_rsp(const PveCreateRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            w.add_uint64(3, in.session_id);
            for (const auto& s : in.seats) write_seat(w, 4, s);
            if (!in.reason.empty()) w.add_string(5, in.reason);
            // ★S-16：回显实际生效值
            for (const auto& p : in.hero_packs)    w.add_string(6, p);
            for (const auto& p : in.card_packs)    w.add_string(7, p);
            for (const auto& h : in.banned_heroes) w.add_string(8, h);
            if (!in.preferred_hero.empty()) w.add_string(9, in.preferred_hero);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ---- S4b：0x1052 离开 PVE ----
bool decode_pve_leave_req(const uint8_t* d, size_t n, PveLeaveReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else if (r.tag() == 2) out->session_id = r.get_uint64();
            else r.skip();
        }
    } catch (...) { return false; }
    return true;
}

bool encode_pve_leave_rsp(const PveLeaveRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            if (!in.reason.empty()) w.add_string(3, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ---- 事件帧 ----
bool encode_room_event(int32_t room_id, uint32_t evt_code,
                       const std::vector<uint8_t>& payload, std::vector<uint8_t>* out) {
    if (out == nullptr || evt_code == 0) return false;
    if (payload.size() > kMaxEventPayload) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, room_id);
            w.add_uint32(2, evt_code);   // ★恒 ≥1，保证整包非空
            if (!payload.empty()) {
                w.add_bytes(3, reinterpret_cast<const char*>(payload.data()), payload.size());
            }
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_pve_event(uint64_t session_id, uint32_t evt_code,
                      const std::vector<uint8_t>& payload, std::vector<uint8_t>* out) {
    if (out == nullptr || evt_code == 0) return false;
    if (payload.size() > kMaxEventPayload) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, session_id);
            w.add_uint32(2, evt_code);
            if (!payload.empty()) {
                w.add_bytes(3, reinterpret_cast<const char*>(payload.data()), payload.size());
            }
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ---- 事件负载 ----
bool encode_player_join_evt(const PlayerJoinEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            {
                // SeatBrief 作为 field 1 的嵌套消息（tag=1）
                protozero::pbf_writer sub(w, 1);
                sub.add_int32(1, in.seat.seat);
                sub.add_int64(2, in.seat.player_id);
                if (!in.seat.nickname.empty()) sub.add_string(3, in.seat.nickname);
                if (in.seat.is_ai) sub.add_bool(4, true);
                if (!in.seat.ai_name.empty()) sub.add_string(5, in.seat.ai_name);
                if (in.seat.ready) sub.add_bool(6, true);
            }
            for (int32_t s : in.same_ip_with) w.add_int32(2, s);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_player_leave_evt(const PlayerLeaveEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.seat);
            w.add_int64(2, in.player_id);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_player_ready_evt(const PlayerReadyEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.seat);
            if (in.ready) w.add_bool(2, true);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_player_kicked_evt(const PlayerKickedEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.seat);
            w.add_int64(2, in.player_id);
            w.add_int32(3, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_owner_changed_evt(const OwnerChangedEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.seat);
            w.add_int64(2, in.player_id);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_same_ip_evt(const SameIpMarkEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.seat);
            for (int32_t s : in.same_ip_with) w.add_int32(2, s);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_config_changed_evt(const ConfigChangedEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            write_cfg(w, 1, in.cfg);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_room_dismiss_evt(const RoomDismissEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.room_id);
            w.add_int32(2, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_anti_squat_evt(const AntiSquatEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.seat);
            w.add_int64(2, in.player_id);
            w.add_int32(3, in.stage);
            // ★S-19：field4 auto_action（true 时客户端自动离场/自动踢，不弹确认）。
            if (in.auto_action) w.add_bool(4, true);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

// ★S-14 / D-02：RoomTimerEvt（evt=11，复用 0x1048）。字段号契约「只增不改」。
bool encode_room_timer_evt(const RoomTimerEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            if (!in.kind.empty()) w.add_string(1, in.kind);
            w.add_int32(2, in.seat);
            w.add_int64(3, in.player_id);
            w.add_int32(4, in.remaining_ms);
            w.add_int32(5, in.total_ms);
            if (!in.action.empty()) w.add_string(6, in.action);
            w.add_uint32(7, in.seq);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_session_start_evt(const SessionStartEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.session_id);
            for (const auto& s : in.seats) write_seat(w, 2, s);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_session_end_evt(const SessionEndEvt& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.session_id);
            w.add_int32(2, in.result);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

bool encode_pve_dismiss_evt(const DismissEvtPve& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.session_id);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return true;
}

}  // namespace codec
}  // namespace sgs_plugin
