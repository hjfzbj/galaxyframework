// leaderboard/leaderboard.cpp
//
// Implementation of the single leaderboard sort engine (section 2.3).
#include "leaderboard.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "log/logger.hpp"

namespace galaxy::leaderboard {

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

Leaderboard::Leaderboard(SortOrder order, int max_size,
                         std::string reset_schedule)
    : order_(order),
      max_size_(max_size),
      reset_schedule_(std::move(reset_schedule)) {}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

bool Leaderboard::isBetter(int64_t new_score, int64_t old_score) const {
    // Section 2.3: asc = smaller is better, desc = larger is better.
    if (order_ == SortOrder::Asc) {
        return new_score < old_score;
    }
    return new_score > old_score;
}

void Leaderboard::putScore(int32_t player_id, int64_t score,
                           std::vector<uint8_t> metadata) {
    // If the player already has a score, remove the old index entry first.
    auto it = player_to_score_.find(player_id);
    if (it != player_to_score_.end()) {
        int64_t old_score = it->second;
        auto map_it = score_to_players_.find(old_score);
        if (map_it != score_to_players_.end()) {
            map_it->second.erase(player_id);
            if (map_it->second.empty()) {
                score_to_players_.erase(map_it);
            }
        }
    }

    // Insert the new score index entry.
    score_to_players_[score].insert(player_id);
    player_to_score_[player_id] = score;

    // Store metadata (truncate to max if exceeded; section 2.3: max 256 bytes).
    if (metadata.size() > kMaxMetadataSize) {
        metadata.resize(kMaxMetadataSize);
    }
    player_to_meta_[player_id] = std::move(metadata);
}

void Leaderboard::evictTailIfNeeded() {
    if (max_size_ <= 0) {
        return;
    }
    // The tail is the worst score: for Desc (larger is better) the tail is
    // the lowest score (map begin); for Asc (smaller is better) the tail is
    // the highest score (map rbegin).
    while (static_cast<int>(player_to_score_.size()) > max_size_) {
        int32_t tail_player = 0;
        int64_t tail_score = 0;
        if (order_ == SortOrder::Desc) {
            // Worst = lowest score = map begin.
            auto& tail_set = score_to_players_.begin()->second;
            // The worst player in the tail set is the one with the largest
            // playerId (ranked last under ordinal ranking).
            tail_player = *tail_set.rbegin();
            tail_score = score_to_players_.begin()->first;
        } else {
            // Worst = highest score = map rbegin.
            auto& tail_set = score_to_players_.rbegin()->second;
            tail_player = *tail_set.rbegin();
            tail_score = score_to_players_.rbegin()->first;
        }
        // Remove the tail player.
        auto map_it = score_to_players_.find(tail_score);
        map_it->second.erase(tail_player);
        if (map_it->second.empty()) {
            score_to_players_.erase(map_it);
        }
        player_to_score_.erase(tail_player);
        player_to_meta_.erase(tail_player);
    }
}

std::vector<std::pair<int32_t, int64_t>> Leaderboard::collectRanked(
    int skip, int count) const {
    std::vector<std::pair<int32_t, int64_t>> result;
    if (count <= 0) {
        return result;
    }
    result.reserve(static_cast<size_t>(std::min(count, size())));

    int collected = 0;
    int skipped = 0;

    // Desc: iterate reverse (high to low). Asc: iterate forward (low to high).
    if (order_ == SortOrder::Desc) {
        for (auto map_it = score_to_players_.rbegin();
             map_it != score_to_players_.rend() && collected < count;
             ++map_it) {
            int64_t score = map_it->first;
            // std::set<int32_t> is ascending, which is the correct playerId
            // tie-break order for ordinal ranking (section 2.3).
            for (auto pid : map_it->second) {
                if (skipped < skip) {
                    ++skipped;
                    continue;
                }
                result.emplace_back(pid, score);
                ++collected;
                if (collected >= count) {
                    break;
                }
            }
        }
    } else {
        for (const auto& [score, players] : score_to_players_) {
            for (auto pid : players) {
                if (skipped < skip) {
                    ++skipped;
                    continue;
                }
                result.emplace_back(pid, score);
                ++collected;
                if (collected >= count) {
                    break;
                }
            }
            if (collected >= count) {
                break;
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Score operations
// ---------------------------------------------------------------------------

bool Leaderboard::updateScore(int32_t player_id, int64_t score,
                              std::vector<uint8_t> metadata) {
    auto it = player_to_score_.find(player_id);
    if (it != player_to_score_.end()) {
        // Player already on the board: apply "best" policy (section 2.3).
        if (!isBetter(score, it->second)) {
            // New score is not better. Still update metadata if provided.
            if (!metadata.empty()) {
                if (metadata.size() > kMaxMetadataSize) {
                    metadata.resize(kMaxMetadataSize);
                }
                player_to_meta_[player_id] = std::move(metadata);
            }
            return false;
        }
        // Better score: replace.
        putScore(player_id, score, std::move(metadata));
        return true;
    }

    // New player. Check capacity (section 2.3: must beat the tail to enter).
    if (max_size_ > 0 && static_cast<int>(player_to_score_.size()) >= max_size_) {
        // Determine the tail score.
        int64_t tail_score = 0;
        if (order_ == SortOrder::Desc) {
            tail_score = score_to_players_.begin()->first;
        } else {
            tail_score = score_to_players_.rbegin()->first;
        }
        // The new score must be strictly better than the tail.
        if (!isBetter(score, tail_score)) {
            return false;
        }
    }

    putScore(player_id, score, std::move(metadata));
    evictTailIfNeeded();
    return true;
}

void Leaderboard::incrementScore(int32_t player_id, int64_t delta,
                                 std::vector<uint8_t> metadata) {
    int64_t current = 0;
    auto it = player_to_score_.find(player_id);
    if (it != player_to_score_.end()) {
        current = it->second;
    }

    // Saturating addition (section 2.3: overflow -> INT64_MAX/MIN, log WARNING).
    // Uses compiler intrinsics to detect overflow without signed-overflow UB
    // (item 9: previously a pre-check pattern that was technically UB-free but
    // fragile; __builtin_add_overflow is the idiomatic gcc/clang form).
    int64_t new_score = current;
    bool overflowed = false;
#if defined(__GNUC__) || defined(__clang__)
    overflowed = __builtin_add_overflow(current, delta, &new_score);
#else
    // Portable fallback (MSVC / others): perform the addition in the unsigned
    // domain where wraparound is well-defined, then check for signed overflow.
    // Overflow occurs iff both operands have a different sign from the result,
    // detected by checking if the sign bit differs between both operands and
    // the result: (uc ^ us) & (ud ^ us) & sign_bit. This avoids the
    // signed-overflow UB that a naive "current + delta" would incur.
    const uint64_t uc = static_cast<uint64_t>(current);
    const uint64_t ud = static_cast<uint64_t>(delta);
    const uint64_t us = uc + ud;
    const uint64_t kSignBit = static_cast<uint64_t>(1) << 63;
    if (((uc ^ us) & (ud ^ us) & kSignBit) == 0) {
        new_score = static_cast<int64_t>(us);
    } else {
        overflowed = true;
    }
#endif
    if (overflowed) {
        if (delta > 0) {
            new_score = std::numeric_limits<int64_t>::max();
            LOG_WARN("leaderboard")
                << "score overflow for player " << player_id
                << " board='" << name_ << "'"
                << " current=" << current << " delta=" << delta
                << ", saturated to INT64_MAX";
        } else {
            new_score = std::numeric_limits<int64_t>::min();
            LOG_WARN("leaderboard")
                << "score underflow for player " << player_id
                << " board='" << name_ << "'"
                << " current=" << current << " delta=" << delta
                << ", saturated to INT64_MIN";
        }
    }
    // Problem 17: incrementScore is NOT gated by the "best" policy. Once the
    // saturated delta result is computed, a player already on the board is
    // written directly via putScore (scope/rules unchanged: old bucket erased,
    // new bucket inserted, metadata kept when the call passes none). The
    // capacity/best check only applies to a brand-new player via updateScore.
    if (it != player_to_score_.end()) {
        // Preserve existing metadata when the caller provides none (matches
        // the non-better branch of updateScore: never wipe metadata on a plain
        // score increment/decrement).
        if (metadata.empty()) {
            auto meta_it = player_to_meta_.find(player_id);
            if (meta_it != player_to_meta_.end()) {
                metadata = meta_it->second;
            }
        }
        putScore(player_id, new_score, std::move(metadata));
        return;
    }
    updateScore(player_id, new_score, std::move(metadata));
}

void Leaderboard::removePlayer(int32_t player_id) {
    auto it = player_to_score_.find(player_id);
    if (it == player_to_score_.end()) {
        return;
    }
    int64_t score = it->second;
    auto map_it = score_to_players_.find(score);
    if (map_it != score_to_players_.end()) {
        map_it->second.erase(player_id);
        if (map_it->second.empty()) {
            score_to_players_.erase(map_it);
        }
    }
    player_to_score_.erase(it);
    player_to_meta_.erase(player_id);
}

void Leaderboard::clear() {
    score_to_players_.clear();
    player_to_score_.clear();
    player_to_meta_.clear();
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------

std::optional<int64_t> Leaderboard::getScore(int32_t player_id) const {
    auto it = player_to_score_.find(player_id);
    if (it == player_to_score_.end()) {
        return std::nullopt;
    }
    return it->second;
}

int Leaderboard::getRank(int32_t player_id) const {
    auto it = player_to_score_.find(player_id);
    if (it == player_to_score_.end()) {
        return 0;
    }
    int64_t target_score = it->second;

    // Count all players ranked before this player (section 2.3: ordinal
    // ranking, ties broken by playerId ascending).
    int rank = 1;
    if (order_ == SortOrder::Desc) {
        // Desc: iterate from highest score down. Players with a higher score
        // are ranked before us.
        for (auto map_it = score_to_players_.rbegin();
             map_it != score_to_players_.rend(); ++map_it) {
            if (map_it->first == target_score) {
                // Same score bucket: count players with smaller playerId.
                for (auto pid : map_it->second) {
                    if (pid < player_id) {
                        ++rank;
                    }
                }
                break;
            }
            // Higher score bucket: all players here are ranked before us.
            rank += static_cast<int>(map_it->second.size());
        }
    } else {
        // Asc: iterate from lowest score up.
        for (const auto& [score, players] : score_to_players_) {
            if (score == target_score) {
                for (auto pid : players) {
                    if (pid < player_id) {
                        ++rank;
                    }
                }
                break;
            }
            rank += static_cast<int>(players.size());
        }
    }
    return rank;
}

std::vector<std::pair<int32_t, int64_t>> Leaderboard::getTopPlayers(
    int count) const {
    // Problem 5: clamp the request into [0, size()] before slicing.
    const int board_size = size();
    if (count <= 0) {
        return {};
    }
    if (count > board_size) {
        count = board_size;
    }
    return collectRanked(0, count);
}

std::vector<std::pair<int32_t, int64_t>> Leaderboard::getSurroundingPlayers(
    int32_t player_id, int count) const {
    // Problem 5: clamp count into [0, size()] up front; compute total in 64
    // bits so 2 * count + 1 cannot overflow int when size() is large.
    const int board_size = size();
    if (count < 0) {
        count = 0;
    }
    if (count > board_size) {
        count = board_size;
    }
    int rank = getRank(player_id);
    if (rank == 0) {
        return {};
    }
    // Section 2.3: `count` players before + the player + `count` players after.
    // rank is 1-based, so rank-1 is the 0-based offset of the player.
    int skip = std::max(0, rank - 1 - count);
    int64_t total64 = 2 * static_cast<int64_t>(count) + 1;
    if (total64 > board_size) {
        total64 = board_size;
    }
    return collectRanked(skip, static_cast<int>(total64));
}

std::vector<std::pair<int32_t, int64_t>> Leaderboard::getPage(
    int offset, int count) const {
    if (offset < 0 || count <= 0) {
        return {};
    }
    // Problem 5: clamp count (and offset) into the valid board range.
    const int board_size = size();
    if (count > board_size) {
        count = board_size;
    }
    if (offset > board_size) {
        offset = board_size;
    }
    return collectRanked(offset, count);
}

std::vector<int64_t> Leaderboard::getScoresBatch(
    const std::vector<int32_t>& player_ids) const {
    std::vector<int64_t> result;
    result.reserve(player_ids.size());
    for (auto pid : player_ids) {
        auto it = player_to_score_.find(pid);
        result.push_back(it != player_to_score_.end() ? it->second : 0);
    }
    return result;
}

std::vector<int> Leaderboard::getRanksBatch(
    const std::vector<int32_t>& player_ids) const {
    std::vector<int> result(player_ids.size(), 0);
    if (player_ids.empty()) {
        return result;
    }

    // Problem 12: one ordered traversal instead of one O(K) scan per player.
    // Only ranks of requested players are recorded; traversal stops as soon as
    // every distinct requested player has been seen. The final array is
    // assembled in the input order with 0 for players not on the board.
    std::unordered_set<int32_t> wanted(player_ids.begin(), player_ids.end());
    std::unordered_map<int32_t, int> found_rank;
    found_rank.reserve(wanted.size());

    int rank = 1;
    if (order_ == SortOrder::Desc) {
        for (auto map_it = score_to_players_.rbegin();
             map_it != score_to_players_.rend() &&
             found_rank.size() < wanted.size();
             ++map_it) {
            // std::set<int32_t> ascending matches the playerId tie-break for
            // ordinal ranking (section 2.3).
            for (int32_t pid : map_it->second) {
                if (wanted.find(pid) != wanted.end()) {
                    found_rank.emplace(pid, rank);
                }
                ++rank;
            }
        }
    } else {
        for (const auto& [score, players] : score_to_players_) {
            (void)score;
            for (int32_t pid : players) {
                if (wanted.find(pid) != wanted.end()) {
                    found_rank.emplace(pid, rank);
                }
                ++rank;
            }
            if (found_rank.size() >= wanted.size()) {
                break;
            }
        }
    }

    for (std::size_t i = 0; i < player_ids.size(); ++i) {
        auto it = found_rank.find(player_ids[i]);
        if (it != found_rank.end()) {
            result[i] = it->second;
        }
    }
    return result;
}

int Leaderboard::size() const {
    return static_cast<int>(player_to_score_.size());
}

// ---------------------------------------------------------------------------
// Serialization (for snapshot, section 2.3)
// ---------------------------------------------------------------------------
//
// On-disk per-board mutable state format (all integers little-endian for
// portability within the same architecture; the snapshot header carries the
// framework version for cross-version compatibility checks):
//   [4B player count]
//   For each player:
//     [4B playerId][8B score][4B metadata length][metadata bytes]

namespace {

// Append a little-endian uint32 to the buffer.
void appendU32(std::vector<uint8_t>& buf, uint32_t val) {
    buf.push_back(static_cast<uint8_t>(val & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 24) & 0xFF));
}

// Append a little-endian int64 to the buffer.
void appendI64(std::vector<uint8_t>& buf, int64_t val) {
    uint64_t u = static_cast<uint64_t>(val);
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<uint8_t>((u >> (i * 8)) & 0xFF));
    }
}

// Read a little-endian uint32 from the buffer at `offset`. Returns false if
// not enough bytes remain.
bool readU32(const uint8_t* data, size_t len, size_t& offset, uint32_t& out) {
    if (offset + 4 > len) {
        return false;
    }
    out = static_cast<uint32_t>(data[offset])
          | (static_cast<uint32_t>(data[offset + 1]) << 8)
          | (static_cast<uint32_t>(data[offset + 2]) << 16)
          | (static_cast<uint32_t>(data[offset + 3]) << 24);
    offset += 4;
    return true;
}

// Read a little-endian int64 from the buffer at `offset`.
bool readI64(const uint8_t* data, size_t len, size_t& offset, int64_t& out) {
    if (offset + 8 > len) {
        return false;
    }
    uint64_t u = 0;
    for (int i = 0; i < 8; ++i) {
        u |= static_cast<uint64_t>(data[offset + i]) << (i * 8);
    }
    out = static_cast<int64_t>(u);
    offset += 8;
    return true;
}

}  // namespace

std::vector<uint8_t> Leaderboard::serialize() const {
    std::vector<uint8_t> buf;
    appendU32(buf, static_cast<uint32_t>(player_to_score_.size()));
    for (const auto& [pid, score] : player_to_score_) {
        appendU32(buf, static_cast<uint32_t>(pid));
        appendI64(buf, score);
        // find() (not operator[]) because serialize() is const.
        auto meta_it = player_to_meta_.find(pid);
        if (meta_it != player_to_meta_.end()) {
            const auto& meta = meta_it->second;
            appendU32(buf, static_cast<uint32_t>(meta.size()));
            buf.insert(buf.end(), meta.begin(), meta.end());
        } else {
            appendU32(buf, 0);
        }
    }
    return buf;
}

size_t Leaderboard::deserialize(const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0) {
        return 0;
    }

    size_t offset = 0;
    uint32_t count = 0;
    if (!readU32(data, len, offset, count)) {
        return 0;
    }

    clear();
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t pid_raw = 0;
        int64_t score = 0;
        uint32_t meta_len = 0;
        if (!readU32(data, len, offset, pid_raw) ||
            !readI64(data, len, offset, score) ||
            !readU32(data, len, offset, meta_len)) {
            return 0;
        }
        if (offset + meta_len > len) {
            return 0;
        }
        std::vector<uint8_t> metadata(data + offset, data + offset + meta_len);
        offset += meta_len;

        int32_t pid = static_cast<int32_t>(pid_raw);
        // Direct insert (bypass "best" policy — we are restoring state).
        score_to_players_[score].insert(pid);
        player_to_score_[pid] = score;
        if (metadata.size() > kMaxMetadataSize) {
            metadata.resize(kMaxMetadataSize);
        }
        player_to_meta_[pid] = std::move(metadata);
    }
    return offset;
}

}  // namespace galaxy::leaderboard
