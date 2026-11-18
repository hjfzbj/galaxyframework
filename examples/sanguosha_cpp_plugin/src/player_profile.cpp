// src/player_profile.cpp
// 玩家档案 blob 的序列化（protozero，插件内部 schema，不对外暴露字段号）。

#include "player_profile.hpp"

#include <cstddef>
#include <new>

#include "protozero/pbf_reader.hpp"
#include "protozero/pbf_writer.hpp"

namespace sgs_plugin {

namespace {
// 内部 blob schema（与 0x1000/0x1002 的 wire 消息无关，仅用于玩家档案）：
//   1 nickname (string)
//   2 history  (repeated string)
//   3 cooldown_end (int64)
//   4 stats (nested: 1..11 同 codec::PlayerStats)
}  // namespace

PlayerProfile* ProfileStore::get(int64_t pid) {
    auto it = map_.find(pid);
    if (it == map_.end()) {
        PlayerProfile p{};
        it = map_.emplace(pid, p).first;
    }
    return &it->second;
}

const PlayerProfile* ProfileStore::find(int64_t pid) const {
    auto it = map_.find(pid);
    return it == map_.end() ? nullptr : &it->second;
}

PlayerProfile* ProfileStore::find_rw(int64_t pid) {
    auto it = map_.find(pid);
    return it == map_.end() ? nullptr : &it->second;
}

void ProfileStore::on_loaded(int64_t pid, const uint8_t* data, int32_t len) {
    // ★覆盖式重建：先构造一个新对象，解析成功后再整体替换，
    //   保证"重入多次 = 最后一次的结果"，绝不累加。
    PlayerProfile p{};

    if (data != nullptr && len > 0) {
        try {
            protozero::pbf_reader r(reinterpret_cast<const char*>(data),
                                    static_cast<std::size_t>(len));
            while (r.next()) {
                switch (r.tag()) {
                    case 1:
                        p.nickname = r.get_string();
                        break;
                    case 2:
                        p.history.push_back(r.get_string());
                        break;
                    case 3:
                        p.cooldown_end = r.get_int64();
                        break;
                    case 4: {
                        protozero::pbf_reader sub = r.get_message();
                        while (sub.next()) {
                            switch (sub.tag()) {
                                case 1:  p.stats.total_games = sub.get_int32(); break;
                                case 2:  p.stats.wins = sub.get_int32(); break;
                                case 3:  p.stats.lord_games = sub.get_int32(); break;
                                case 4:  p.stats.lord_wins = sub.get_int32(); break;
                                case 5:  p.stats.loyalist_games = sub.get_int32(); break;
                                case 6:  p.stats.loyalist_wins = sub.get_int32(); break;
                                case 7:  p.stats.rebel_games = sub.get_int32(); break;
                                case 8:  p.stats.rebel_wins = sub.get_int32(); break;
                                case 9:  p.stats.spy_games = sub.get_int32(); break;
                                case 10: p.stats.spy_wins = sub.get_int32(); break;
                                case 11: p.stats.flee_count = sub.get_int32(); break;
                                default: sub.skip(); break;
                            }
                        }
                        break;
                    }
                    case 5:
                        p.score_snapshot = r.get_int64();
                        break;
                    case 6:
                        p.score_snapshot_valid = r.get_bool();
                        break;
                    default:
                        r.skip();  // 未知字段跳过（向后兼容：旧版本 blob）
                        break;
                }
            }
        } catch (...) {
            // blob 损坏：重置为空档案（宁可丢昵称也不能带着垃圾状态跑）。
            p = PlayerProfile{};
        }
    }

    // 历史条数收敛（防止历史 blob 过长导致超过 4KB 约束）
    if (p.history.size() > kNicknameHistoryMax) {
        p.history.erase(p.history.begin(),
                        p.history.begin() + static_cast<std::ptrdiff_t>(
                                                p.history.size() - kNicknameHistoryMax));
    }

    map_[pid] = p;  // 整体替换（幂等）
}

std::vector<uint8_t> ProfileStore::on_save(int64_t pid) const {
    std::vector<uint8_t> out;
    auto it = map_.find(pid);
    if (it == map_.end()) return out;  // 无档案 → 无数据

    const PlayerProfile& p = it->second;
    try {
        std::string buf;
        protozero::pbf_writer w(buf);
        if (!p.nickname.empty()) w.add_string(1, p.nickname);
        for (const auto& h : p.history) {
            if (!h.empty()) w.add_string(2, h);
        }
        if (p.cooldown_end != 0) w.add_int64(3, p.cooldown_end);

        {
            protozero::pbf_writer sub(w, 4);
            const codec::PlayerStats& s = p.stats;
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

        if (p.score_snapshot_valid) {
            w.add_int64(5, p.score_snapshot);
            w.add_bool(6, true);
        }

        out.assign(buf.begin(), buf.end());
    } catch (...) {
        out.clear();
    }
    return out;
}

}  // namespace sgs_plugin
