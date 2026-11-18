// src/codec/account.cpp
// 0x1000/0x1002/0x1004 编解码实现。底层用 protozero；换库时只改本文件。

#include "codec/account.hpp"

#include <new>  // std::bad_alloc

#include "protozero/pbf_reader.hpp"
#include "protozero/pbf_writer.hpp"

namespace sgs_plugin {
namespace codec {

namespace {

// 所有解码入口的统一前置检查：
//   - data 为空 / len 为 0：不应发生（空 payload 已被 onBeforeMessage
//     拦回错误码 3），此处仅作防御；
//   - len 超过硬上限：拒绝，防恶意超大包打爆内存。
bool check_payload(const uint8_t* data, std::size_t len) {
    return data != nullptr && len > 0 && len <= kMaxPayloadBytes;
}

// PlayerStats 嵌套消息：编码（字段 1..11，见方案书 5.4）。
void write_stats(protozero::pbf_writer& w, uint32_t tag, const PlayerStats& s) {
    protozero::pbf_writer sub(w, tag);
    if (s.total_games != 0) sub.add_int32(1, s.total_games);
    if (s.wins != 0) sub.add_int32(2, s.wins);
    if (s.lord_games != 0) sub.add_int32(3, s.lord_games);
    if (s.lord_wins != 0) sub.add_int32(4, s.lord_wins);
    if (s.loyalist_games != 0) sub.add_int32(5, s.loyalist_games);
    if (s.loyalist_wins != 0) sub.add_int32(6, s.loyalist_wins);
    if (s.rebel_games != 0) sub.add_int32(7, s.rebel_games);
    if (s.rebel_wins != 0) sub.add_int32(8, s.rebel_wins);
    if (s.spy_games != 0) sub.add_int32(9, s.spy_games);
    if (s.spy_wins != 0) sub.add_int32(10, s.spy_wins);
    if (s.flee_count != 0) sub.add_int32(11, s.flee_count);
}

// 统一的编解码骨架：把 protozero 的异常转成 bool（C ABI 红线）。
template <typename Fn>
bool guard(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        // protozero 在 wire 损坏时抛异常；std::bad_alloc 亦在此被拦下。
        return false;
    }
}

}  // namespace

// ---- 0x1000 ----

bool decode_create_nickname_req(const uint8_t* data, std::size_t len,
                                CreateNicknameReq* out) {
    if (!check_payload(data, len) || out == nullptr) return false;
    return guard([&]() {
        out->req_id = 0;
        out->nickname.clear();
        protozero::pbf_reader r(reinterpret_cast<const char*>(data), len);
        while (r.next()) {
            switch (r.tag()) {
                case 1: out->req_id = r.get_uint32(); break;
                case 2: out->nickname = r.get_string(); break;
                default: r.skip(); break;
            }
        }
        return true;
    });
}

bool encode_create_nickname_rsp(const CreateNicknameRsp& in,
                                std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    return guard([&]() {
        std::string buf;
        protozero::pbf_writer w(buf);
        w.add_uint32(1, in.req_id);
        w.add_int32(2, in.code);
        if (!in.nickname.empty()) w.add_string(3, in.nickname);
        if (in.rule != 0) w.add_int32(4, in.rule);
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

// ---- 0x1002 ----

bool decode_query_profile_req(const uint8_t* data, std::size_t len,
                              QueryProfileReq* out) {
    if (!check_payload(data, len) || out == nullptr) return false;
    return guard([&]() {
        out->req_id = 0;
        out->target_player_id = 0;
        protozero::pbf_reader r(reinterpret_cast<const char*>(data), len);
        while (r.next()) {
            switch (r.tag()) {
                case 1: out->req_id = r.get_uint32(); break;
                case 2: out->target_player_id = r.get_int64(); break;
                default: r.skip(); break;
            }
        }
        return true;
    });
}

bool encode_query_profile_rsp(const QueryProfileRsp& in,
                              std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    return guard([&]() {
        std::string buf;
        protozero::pbf_writer w(buf);
        w.add_uint32(1, in.req_id);
        w.add_int32(2, in.code);
        if (in.player_id != 0) w.add_int64(3, in.player_id);
        if (!in.nickname.empty()) w.add_string(4, in.nickname);
        if (in.score != 0) w.add_int64(5, in.score);
        write_stats(w, 6, in.stats);  // 嵌套消息：始终写（即使全 0）
        if (in.nickname_change_cooldown_end != 0) {
            w.add_int64(7, in.nickname_change_cooldown_end);
        }
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

// ---- 0x1004 ----

bool decode_change_nickname_req(const uint8_t* data, std::size_t len,
                                ChangeNicknameReq* out) {
    if (!check_payload(data, len) || out == nullptr) return false;
    return guard([&]() {
        out->req_id = 0;
        out->nickname.clear();
        protozero::pbf_reader r(reinterpret_cast<const char*>(data), len);
        while (r.next()) {
            switch (r.tag()) {
                case 1: out->req_id = r.get_uint32(); break;
                case 2: out->nickname = r.get_string(); break;
                default: r.skip(); break;
            }
        }
        return true;
    });
}

bool encode_change_nickname_rsp(const ChangeNicknameRsp& in,
                                std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    return guard([&]() {
        std::string buf;
        protozero::pbf_writer w(buf);
        w.add_uint32(1, in.req_id);
        w.add_int32(2, in.code);
        if (!in.nickname.empty()) w.add_string(3, in.nickname);
        if (in.rule != 0) w.add_int32(4, in.rule);
        if (in.cooldown_end != 0) w.add_int64(5, in.cooldown_end);
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

}  // namespace codec
}  // namespace sgs_plugin
