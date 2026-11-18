// src/codec/leaderboard.cpp
// 0x1060 / 0x1062 编解码实现。底层用 protozero；换库时只改本文件。

#include "codec/leaderboard.hpp"

#include <new>  // std::bad_alloc

#include "protozero/pbf_reader.hpp"
#include "protozero/pbf_writer.hpp"

namespace sgs_plugin {
namespace codec {

namespace {

// 上限：Top100 + surrounding 11 + self ≈ 112 条 ×（昵称 ≤ 64B + 定长字段）
//   ≈ 十几 KB；放宽到 256KB 足以容纳异常昵称，同时挡住恶意超大包。
constexpr std::size_t kMaxLeaderboardPayloadBytes = 256 * 1024;

bool check_payload(const uint8_t* data, std::size_t len) {
    return data != nullptr && len > 0 && len <= kMaxLeaderboardPayloadBytes;
}

// 统一骨架：把 protozero 的异常转成 bool（C ABI 红线：异常不得越界）。
template <typename Fn>
bool guard(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return false;
    }
}

// 嵌套 LeaderboardEntry 编码。★★字段号必须与 sgs_leaderboard.proto 一致：
//   1=rank(int32) 2=player_id(int64) 3=nickname(string) 4=score(int64)
//   （曾写成 1=player_id 2=nickname 3=score 4=rank，与 proto 完全错位：
//     客户端按 proto 解析会把 rank 读成 player_id、把 nickname 当分数，
//     属于"能编能解但语义全错"的静默故障。）
void write_entry(protozero::pbf_writer& w, uint32_t tag,
                 const LeaderboardEntry& e) {
    protozero::pbf_writer sub(w, tag);
    if (e.rank != 0)         sub.add_int32(1, e.rank);
    if (e.player_id != 0)    sub.add_int64(2, e.player_id);
    if (!e.nickname.empty()) sub.add_string(3, e.nickname);
    if (e.score != 0)        sub.add_int64(4, e.score);
}

}  // namespace

bool decode_leaderboard_query_req(const uint8_t* data, std::size_t len,
                                  LeaderboardQueryReq* out) {
    if (!check_payload(data, len) || out == nullptr) return false;
    return guard([&]() {
        out->req_id = 0;
        out->etag   = 0;
        // ★pbf_reader 取 const char*：直接传 uint8_t* 触发 -fpermissive 错误。
        protozero::pbf_reader r(reinterpret_cast<const char*>(data), len);
        while (r.next()) {
            switch (r.tag()) {
                case 1: out->req_id = r.get_uint32(); break;
                case 2: out->etag   = r.get_uint64(); break;
                default: r.skip(); break;
            }
        }
        return true;
    });
}

bool encode_leaderboard_query_rsp(const LeaderboardQueryRsp& in,
                                  std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    return guard([&]() {
        out->clear();
        // ★protozero 的 pbf_writer 默认 TBuffer = std::string，
        //   不接受 std::vector<uint8_t>（与 announce.cpp / game.cpp 同写法）。
        std::string buf;
        {
        protozero::pbf_writer w(buf);
        if (in.req_id != 0) w.add_uint32(1, in.req_id);
        if (in.code != 0)   w.add_int32(2, in.code);
        if (in.etag != 0)   w.add_uint64(3, in.etag);
        // ★etag 未变化时**不**下发 top/surrounding（方案书 10.2 节流口径）：
        //   客户端沿用本地缓存，省掉 Top100 的 ~100 次 getPlayerProfile。
        if (!in.unchanged) {
            for (const auto& e : in.top)         write_entry(w, 4, e);
            write_entry(w, 5, in.self);
            for (const auto& e : in.surrounding) write_entry(w, 6, e);
        } else {
            // self 恒填：分数可能已变（方案书 10.2 "self 项即使不在榜也返回"）。
            write_entry(w, 5, in.self);
        }
        }
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

bool encode_leaderboard_refreshed_push(const LeaderboardRefreshedPush& in,
                                       std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    return guard([&]() {
        out->clear();
        std::string buf;
        {
        protozero::pbf_writer w(buf);
        // ★字段 1 是 etag（uint64），与 proto 一致。曾把 board_name 写在字段 1
        //   （string），客户端按 uint64 解析会直接解包失败。
        if (in.etag != 0)           w.add_uint64(1, in.etag);
        if (!in.board_name.empty()) w.add_string(2, in.board_name);
        if (in.entry_count != 0)    w.add_int32(3, in.entry_count);
        if (in.refreshed_at != 0)   w.add_int64(4, in.refreshed_at);
        }
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

}  // namespace codec
}  // namespace sgs_plugin
