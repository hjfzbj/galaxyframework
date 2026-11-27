// src/codec/game.cpp —— 对局区编解码（protozero 手写，字段号对齐 sgs_game.proto）

#include "codec/game.hpp"

#include <protozero/pbf_reader.hpp>
#include <protozero/pbf_writer.hpp>

namespace sgs_plugin {
namespace codec {
namespace {

void write_card(protozero::pbf_writer& w, uint32_t tag, const CardInfo& c) {
    protozero::pbf_writer sub(w, tag);
    sub.add_fixed32(1, c.id);
    if (c.suit) sub.add_uint32(2, c.suit);
    if (c.rank) sub.add_uint32(3, c.rank);
    if (c.type) sub.add_uint32(4, c.type);
    if (c.name) sub.add_uint32(5, c.name);
}

void write_public(protozero::pbf_writer& w, uint32_t tag, const PlayerPublicInfo& p) {
    protozero::pbf_writer sub(w, tag);
    sub.add_int32(1, p.seat);
    sub.add_int64(2, p.player_id);
    if (!p.nickname.empty()) sub.add_string(3, p.nickname);
    if (p.is_ai) sub.add_bool(4, true);
    if (!p.hero_id.empty()) sub.add_string(5, p.hero_id);
    if (p.kingdom) sub.add_uint32(6, p.kingdom);
    sub.add_int32(7, p.hp);
    sub.add_int32(8, p.max_hp);
    if (p.armor) sub.add_int32(9, p.armor);
    sub.add_uint32(10, p.role);
    if (p.role_revealed) sub.add_bool(11, true);
    if (p.alive) sub.add_bool(12, true);
    if (p.fled) sub.add_bool(13, true);
    if (p.trustee) sub.add_bool(14, true);
    if (p.online) sub.add_bool(15, true);
    if (p.left_after_death) sub.add_bool(16, true);
    if (p.chained) sub.add_bool(17, true);
    if (p.flipped) sub.add_bool(18, true);
    for (const auto& c : p.equips) write_card(sub, 19, c);
    for (const auto& c : p.judge_area) write_card(sub, 20, c);
    sub.add_int32(21, p.hand_count);
}

void write_self(protozero::pbf_writer& w, uint32_t tag, const PlayerSelfInfo& s) {
    protozero::pbf_writer sub(w, tag);
    sub.add_int32(1, s.seat);
    for (const auto& c : s.hand) write_card(sub, 2, c);
    sub.add_uint32(3, s.self_role);
    for (const auto& m : s.marks) sub.add_string(4, m);
    for (const auto& g : s.granted_skills) sub.add_string(5, g);
}

void write_start(protozero::pbf_writer& w, uint32_t tag, const GameStartPush& s) {
    protozero::pbf_writer sub(w, tag);
    if (s.seq) sub.add_uint64(1, s.seq);
    sub.add_int32(2, s.room_id);
    if (!s.mode_key.empty()) sub.add_string(3, s.mode_key);
    if (s.rng_seed) sub.add_fixed64(4, s.rng_seed);
    sub.add_uint32(5, s.lord_seat);
    sub.add_int32(6, s.seat_count);
    if (s.play_time_sec) sub.add_int32(7, s.play_time_sec);
    sub.add_uint32(8, s.ask_time_ms_preset);
    for (const auto& p : s.public_info) write_public(sub, 9, p);
    write_self(sub, 10, s.self);
    sub.add_uint32(11, s.ask_time_ms_default);
    sub.add_uint64(12, s.next_seq);
    if (!s.sgs_core_version.empty()) sub.add_string(13, s.sgs_core_version);
    if (!s.sgs_protocol_version.empty()) sub.add_string(14, s.sgs_protocol_version);
    if (s.session_id) sub.add_uint64(15, s.session_id);
}

void write_ask(protozero::pbf_writer& w, uint32_t tag, const AskPush& a) {
    protozero::pbf_writer sub(w, tag);
    sub.add_uint64(1, a.ask_seq);
    sub.add_uint32(2, a.ask_type);
    sub.add_int32(3, a.decider_seat);
    sub.add_int32(4, a.actor_seat);
    if (!a.prompt.empty()) sub.add_string(5, a.prompt);
    for (const auto& o : a.options) {
        protozero::pbf_writer ow(sub, 6);
        if (o.has_card) write_card(ow, 1, o.card);
        if (o.has_target) ow.add_int32(2, o.target_seat);
        // ★S5.4（补齐）：下发转化技 id 与多牌分组号（proto field 5 / 6）
        if (!o.viewas_skill.empty()) ow.add_string(5, o.viewas_skill);
        if (o.group_id) ow.add_uint32(6, o.group_id);
        // ★S10（G-09/G-10）：选项编号 / 可读名 / 技能 id（proto field 3 / 7 / 8）
        if (o.has_option_id) ow.add_uint32(3, o.option_id);
        if (!o.option_label.empty()) ow.add_string(7, o.option_label);
        if (!o.skill_id.empty()) ow.add_string(8, o.skill_id);
    }
    if (a.min_choose) sub.add_int32(7, a.min_choose);
    if (a.max_choose) sub.add_int32(8, a.max_choose);
    sub.add_uint32(9, a.timeout_ms);
    if (a.target_min) sub.add_int32(10, a.target_min);
    if (a.target_max) sub.add_int32(11, a.target_max);
    if (a.depth) sub.add_uint32(12, a.depth);
    for (const auto& h : a.hero_candidates) sub.add_string(13, h);
    // ★2026-11-24 官方选将流程（快照内的 pending_ask 也必须带同样字段）
    // ★2026-11-24：HERO_PICK 的 self_role 允许为 0（主公），不能用「非 0 才写」，
    //   否则主公选将时客户端拿到默认 255（身份未知）。
    if (a.self_role || a.hero_pick_phase) sub.add_uint32(14, a.self_role);
    if (a.lord_seat >= 0) sub.add_int32(15, a.lord_seat);
    if (!a.lord_hero_id.empty()) sub.add_string(16, a.lord_hero_id);
    if (a.hero_pick_phase) sub.add_uint32(17, a.hero_pick_phase);
}

void write_event(protozero::pbf_writer& w, uint32_t tag, const EventPush& e) {
    protozero::pbf_writer sub(w, tag);
    sub.add_uint64(1, e.event_seq);
    sub.add_uint32(2, e.evt_code);
    if (!e.payload.empty())
        sub.add_bytes(3, reinterpret_cast<const char*>(e.payload.data()), e.payload.size());
}

}  // namespace

// ===================== 出站 =====================

bool encode_game_version_bind(const GameVersionBindPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            if (in.seq) w.add_uint64(1, in.seq);
            w.add_string(2, in.sgs_core_version);      // ★必然非空 → payload 非空
            w.add_string(3, in.sgs_protocol_version);
            if (!in.client_version_min.empty()) w.add_string(4, in.client_version_min);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_game_start_push(const GameStartPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            if (in.seq) w.add_uint64(1, in.seq);
            w.add_int32(2, in.room_id);
            if (!in.mode_key.empty()) w.add_string(3, in.mode_key);
            if (in.rng_seed) w.add_fixed64(4, in.rng_seed);
            w.add_uint32(5, in.lord_seat);
            w.add_int32(6, in.seat_count);
            if (in.play_time_sec) w.add_int32(7, in.play_time_sec);
            w.add_uint32(8, in.ask_time_ms_preset);
            for (const auto& p : in.public_info) write_public(w, 9, p);
            write_self(w, 10, in.self);
            w.add_uint32(11, in.ask_time_ms_default);
            w.add_uint64(12, in.next_seq);
            if (!in.sgs_core_version.empty()) w.add_string(13, in.sgs_core_version);
            if (!in.sgs_protocol_version.empty()) w.add_string(14, in.sgs_protocol_version);
            if (in.session_id) w.add_uint64(15, in.session_id);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_ask_push(const AskPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.ask_seq);
            w.add_uint32(2, in.ask_type);
            w.add_int32(3, in.decider_seat);
            w.add_int32(4, in.actor_seat);
            if (!in.prompt.empty()) w.add_string(5, in.prompt);
            for (const auto& o : in.options) {
                protozero::pbf_writer ow(w, 6);
                if (o.has_card) write_card(ow, 1, o.card);
                if (o.has_target) ow.add_int32(2, o.target_seat);
                // ★S9 精审（与 write_ask 同口径）：option 的 field5=viewas_skill、
                //   field6=group_id **必须下发**，否则客户端无法原样回传 chosen_skill，
                //   转化技（【倾国】【龙胆】【丈八蛇矛】等）应答一律被判非法/不生效。
                //   ★历史缺陷：本函数与 write_ask 是同一消息的两份编码实现，
                //     补齐字段只加在 write_ask（嵌套用），而**实际出站**走的是本函数
                //     （session.cpp:631 issue_ask → encode_ask_push），
                //     于是"协议文档写有、线上从不下发"，属典型静默不一致。
                if (!o.viewas_skill.empty()) ow.add_string(5, o.viewas_skill);
                if (o.group_id) ow.add_uint32(6, o.group_id);
                // ★S10（G-09/G-10）：与 write_ask 同口径，出站编码必须同样下发
                if (o.has_option_id) ow.add_uint32(3, o.option_id);
                if (!o.option_label.empty()) ow.add_string(7, o.option_label);
                if (!o.skill_id.empty()) ow.add_string(8, o.skill_id);
            }
            if (in.min_choose) w.add_int32(7, in.min_choose);
            if (in.max_choose) w.add_int32(8, in.max_choose);
            w.add_uint32(9, in.timeout_ms);
            if (in.target_min) w.add_int32(10, in.target_min);
            if (in.target_max) w.add_int32(11, in.target_max);
            if (in.depth) w.add_uint32(12, in.depth);
            for (const auto& h : in.hero_candidates) w.add_string(13, h);
            // ★2026-11-24 官方选将流程（与 write_ask 同口径，出站必须下发）
            if (in.self_role || in.hero_pick_phase) w.add_uint32(14, in.self_role);
            if (in.lord_seat >= 0) w.add_int32(15, in.lord_seat);
            if (!in.lord_hero_id.empty()) w.add_string(16, in.lord_hero_id);
            if (in.hero_pick_phase) w.add_uint32(17, in.hero_pick_phase);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_event_push(const EventPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    if (in.evt_code == 0) return false;                    // evt_code 恒 ≥1
    if (in.payload.size() > kMaxEventPayloadBytes) return false;
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.event_seq);
            w.add_uint32(2, in.evt_code);
            if (!in.payload.empty())
                w.add_bytes(3, reinterpret_cast<const char*>(in.payload.data()), in.payload.size());
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_game_over_push(const GameOverPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.seq);
            w.add_uint32(2, in.winner_side);
            for (const auto& r : in.results) {
                protozero::pbf_writer rw(w, 3);
                rw.add_int32(1, r.seat);
                rw.add_uint32(2, r.role);
                if (r.score_delta) rw.add_int32(3, r.score_delta);
                if (r.fled) rw.add_bool(4, true);
            }
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_seat_state_push(const SeatStatePush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.seq);
            for (const auto& p : in.seats) write_public(w, 2, p);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_ask_timeout_push(const AskTimeoutPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.seq);
            w.add_uint64(2, in.ask_seq);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_game_log_push(const GameLogPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint64(1, in.seq);
            w.add_string(2, in.text);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_ask_state_push(const AskStatePush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            // ★脱敏白名单：只写 field 1..7，零值也写（保证字段号集合稳定，
            //   便于 V2-24 静态白名单检查）；严禁追加任何私有信息字段。
            w.add_uint64(1, in.ask_seq);
            w.add_int32(2, in.decider_seat);
            w.add_int32(3, in.actor_seat);
            w.add_uint32(4, in.ask_type);
            w.add_uint32(5, in.timeout_ms);
            w.add_int32(6, in.turn_seat);
            w.add_int32(7, in.phase_id);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_snapshot_push(const SnapshotPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            if (in.seq) w.add_uint64(1, in.seq);
            w.add_uint64(2, in.next_seq);
            write_start(w, 3, in.start);              // ★保证 payload 非空
            for (const auto& p : in.public_info) write_public(w, 4, p);
            write_self(w, 5, in.self);
            for (const auto& e : in.recent_events) write_event(w, 6, e);
            if (in.has_pending_ask) write_ask(w, 7, in.pending_ask);
            if (!in.state_fp.empty())
                w.add_bytes(8, reinterpret_cast<const char*>(in.state_fp.data()), in.state_fp.size());
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_answer_rsp(const AnswerRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_int32(1, in.code);
            w.add_uint64(2, in.ask_seq);
            if (!in.reason.empty()) w.add_string(3, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_set_trustee_rsp(const SetTrusteeRsp& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    try {
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            w.add_uint32(1, in.req_id);
            w.add_int32(2, in.code);
            if (in.trustee) w.add_bool(3, true);
            if (!in.reason.empty()) w.add_string(4, in.reason);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) { return false; }
    return !out->empty();
}

bool encode_request_snapshot_rsp(const RequestSnapshotRsp& in, std::vector<uint8_t>* out) {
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
    return !out->empty();
}

bool encode_debug_set_hero_rsp(const DebugSetHeroRsp& in, std::vector<uint8_t>* out) {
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
    return !out->empty();
}

bool encode_debug_set_seed_rsp(const DebugSetSeedRsp& in, std::vector<uint8_t>* out) {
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
    return !out->empty();
}

// ===================== 入站 =====================

bool decode_answer_req(const uint8_t* d, size_t n, AnswerReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->ask_seq = r.get_uint64();
            else if (r.tag() == 2) out->chosen_indices.push_back(r.get_uint32());
            else if (r.tag() == 3) {
                protozero::pbf_reader c = r.get_message();
                CardInfo ci;
                while (c.next()) {
                    if (c.tag() == 1) ci.id = c.get_fixed32();
                    else if (c.tag() == 2) ci.suit = c.get_uint32();
                    else if (c.tag() == 3) ci.rank = c.get_uint32();
                    else if (c.tag() == 4) ci.type = c.get_uint32();
                    else if (c.tag() == 5) ci.name = c.get_uint32();
                    else c.skip();
                }
                out->chosen_cards.push_back(ci);
            } else if (r.tag() == 4) out->chosen_targets.push_back(r.get_int32());
            else if (r.tag() == 5) out->chosen_skill = r.get_string();
            else r.skip();
        }
    } catch (...) { return false; }
    if (out->chosen_cards.size() > kMaxHandCount) return false;
    if (out->chosen_skill.size() > 32) return false;     // 技能 id 长度上限
    return true;
}

bool decode_set_trustee_req(const uint8_t* d, size_t n, SetTrusteeReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else if (r.tag() == 2) out->enter = r.get_bool();
            else r.skip();
        }
    } catch (...) { return false; }
    return out->req_id >= 1;
}

bool decode_request_snapshot_req(const uint8_t* d, size_t n, RequestSnapshotReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else r.skip();
        }
    } catch (...) { return false; }
    return out->req_id >= 1;
}

bool decode_debug_set_hero_req(const uint8_t* d, size_t n, DebugSetHeroReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else if (r.tag() == 2) out->hero_id = r.get_string();
            else if (r.tag() == 3) out->force_seat = r.get_int32();
            else r.skip();
        }
    } catch (...) { return false; }
    return out->req_id >= 1;
}

bool decode_debug_set_seed_req(const uint8_t* d, size_t n, DebugSetSeedReq* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->req_id = r.get_uint32();
            else if (r.tag() == 2) out->seed = r.get_uint64();
            else r.skip();
        }
    } catch (...) { return false; }
    return out->req_id >= 1;
}

bool decode_event_push(const uint8_t* d, size_t n, EventPush* out) {
    if (d == nullptr || n == 0 || out == nullptr) return false;
    try {
        protozero::pbf_reader r(reinterpret_cast<const char*>(d), n);
        while (r.next()) {
            if (r.tag() == 1) out->event_seq = r.get_uint64();
            else if (r.tag() == 2) out->evt_code = r.get_uint32();
            else if (r.tag() == 3) {
                const auto v = r.get_bytes();
                out->payload.assign(v.begin(), v.end());
            } else r.skip();
        }
    } catch (...) { return false; }
    return out->evt_code >= 1 && out->payload.size() <= kMaxEventPayloadBytes;
}

}  // namespace codec
}  // namespace sgs_plugin
