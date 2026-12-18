// leaderboard/leaderboard.hpp
//
// Single leaderboard sort engine (section 2.3 of server_design.md).
//
// The framework treats a leaderboard as a high-performance score-sorting
// engine. It only knows `score` (int64_t). The user is responsible for
// score conversion; the framework handles sorting, rank computation and
// list slicing.
//
// Data structure (section 2.3):
//   score_to_players_ : std::map<int64_t, std::set<int32_t>>
//                       (score -> set of playerIds, ascending score order)
//   player_to_score_  : std::unordered_map<int32_t, int64_t>
//                       (playerId -> current score, O(1) lookup)
//   player_to_meta_   : std::unordered_map<int32_t, std::vector<uint8_t>>
//                       (playerId -> metadata blob, max 256 bytes)
//
// The map is always stored in ascending key order. The sort direction
// (asc/desc) only affects iteration direction and the "best" comparison,
// not the storage layout.
//
// Complexity (section 2.3):
//   getScore        : O(1)
//   getRank         : O(K)  (K = number of distinct score buckets)
//   getTopPlayers   : O(K + M)  (M = returned entries)
//   getSurrounding  : O(K + M)
//   getPage         : O(K + M)
//
// Ranking rule (section 2.3): ordinal ranking. Ties are broken by playerId
// ascending, each player occupying a distinct consecutive rank.
//
// Capacity & eviction (section 2.3): when maxSize is reached, a new player
// whose score beats the tail replaces and evicts the current last player.
// maxSize=0 means unlimited.
//
// Score overflow (section 2.3): incrementScore saturates to INT64_MAX /
// INT64_MIN on overflow, logs a WARNING, and does not throw.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "galaxy_export.h"

namespace galaxy::leaderboard {

// Sort direction (section 2.3). Fixed at creation, immutable thereafter.
//
// No GALAXY_API here on purpose: an enum is a pure type that emits no symbols,
// so there is nothing to export. GCC/MinGW only honours dllexport on
// functions, variables and classes — on an enum it emits
//     warning: 'dllexport' attribute ignored [-Wattributes]
// which -Werror turns into a build failure. (See the same note on
// StoragePermission in src/storage/storage_engine.hpp.)
enum class SortOrder : uint8_t {
    Asc,   // ascending: best = smallest score
    Desc,  // descending: best = largest score
};

// Maximum metadata blob size per leaderboard record (section 2.3).
constexpr size_t kMaxMetadataSize = 256;

// A single leaderboard sort engine.
class GALAXY_API Leaderboard {
public:
    Leaderboard() = default;
    Leaderboard(SortOrder order, int max_size, std::string reset_schedule);

    // Non-copyable (holds large maps); movable.
    Leaderboard(const Leaderboard&) = delete;
    Leaderboard& operator=(const Leaderboard&) = delete;
    Leaderboard(Leaderboard&&) = default;
    Leaderboard& operator=(Leaderboard&&) = default;

    // --- Score operations ---

    // Set the player's score (section 2.3: "set" operator). Applies the
    // "best" policy: if the player already has a score, the new score only
    // replaces it if it is better (asc: smaller, desc: larger). If the
    // player is new and maxSize is reached, the new score must beat the tail
    // to enter (evicting the tail). Returns true if the score was stored.
    bool updateScore(int32_t player_id, int64_t score,
                     std::vector<uint8_t> metadata = {});

    // Increment the player's score by delta (section 2.3: "incr" operator,
    // supports negative for decr). Saturates on int64_t overflow (logs
    // WARNING). The computed result is written directly when the player is
    // already on the board (problem 17: NOT gated by the "best" policy, so a
    // decrement/negative delta is not silently discarded; existing metadata is
    // preserved when metadata is empty). For a player not yet on the board,
    // delta becomes the initial score and the normal capacity/best entry check
    // of updateScore applies.
    void incrementScore(int32_t player_id, int64_t delta,
                        std::vector<uint8_t> metadata = {});

    // Remove a player from the board. No-op if not present.
    void removePlayer(int32_t player_id);

    // Clear all scores (section 2.3: reset).
    void clear();

    // --- Queries ---

    // Returns the player's score. nullopt if not on the board (section 2.3).
    std::optional<int64_t> getScore(int32_t player_id) const;

    // Returns the player's rank (1-based). 0 means not on the board
    // (section 2.3).
    int getRank(int32_t player_id) const;

    // Top `count` players by sort direction (section 2.3).
    std::vector<std::pair<int32_t, int64_t>> getTopPlayers(int count) const;

    // Players surrounding the given player: rank-1 has `count` players before,
    // the player, and `count` players after (section 2.3). If the player is
    // not on the board, returns empty.
    std::vector<std::pair<int32_t, int64_t>> getSurroundingPlayers(
        int32_t player_id, int count) const;

    // Page query: skip `offset` players, return `count` (section 2.3).
    // offset is 0-based; out-of-range returns empty.
    std::vector<std::pair<int32_t, int64_t>> getPage(
        int offset, int count) const;

    // Batch score query. Players not on the board yield 0 (section 2.3).
    std::vector<int64_t> getScoresBatch(
        const std::vector<int32_t>& player_ids) const;

    // Batch rank query. Players not on the board yield 0 (section 2.3).
    std::vector<int> getRanksBatch(
        const std::vector<int32_t>& player_ids) const;

    // Number of players currently on the board.
    int size() const;

    // Accessors for snapshot serialization.
    SortOrder sort_order() const { return order_; }
    int max_size() const { return max_size_; }
    const std::string& reset_schedule() const { return reset_schedule_; }

    // Set the board name for logging (section 2.3: overflow WARNING must
    // include the board name). Set by LeaderboardEngine after creation / restore.
    void set_name(const std::string& name) { name_ = name; }
    const std::string& name() const { return name_; }

    // Serialize the board's mutable state (scores + metadata) into a byte
    // vector for snapshotting. The sort order / max_size / reset_schedule are
    // serialized by LeaderboardEngine alongside the board name.
    std::vector<uint8_t> serialize() const;

    // Restore mutable state from a byte buffer. Returns the number of bytes
    // consumed, or 0 on failure. The board's sort_order / max_size /
    // reset_schedule must already be set before calling this.
    size_t deserialize(const uint8_t* data, size_t len);

private:
    // Determine whether `new_score` is "better" than `old_score` under the
    // current sort order (section 2.3: asc = smaller is better, desc = larger).
    bool isBetter(int64_t new_score, int64_t old_score) const;

    // Internal helper: insert or replace a player's score + metadata. Handles
    // index maintenance and eviction. Does NOT apply the "best" policy; the
    // caller decides whether to call this.
    void putScore(int32_t player_id, int64_t score,
                  std::vector<uint8_t> metadata);

    // Evict the tail player if maxSize is exceeded (section 2.3).
    void evictTailIfNeeded();

    // Iterate in sort direction: for Desc, iterate the map in reverse (high
    // to low); for Asc, iterate forward (low to high). This helper collects
    // (playerId, score) pairs in ranked order starting at `skip` for `count`.
    std::vector<std::pair<int32_t, int64_t>> collectRanked(
        int skip, int count) const;

    SortOrder order_ = SortOrder::Desc;
    int max_size_ = 0;  // 0 = unlimited
    std::string reset_schedule_;
    std::string name_;  // board name for logging (section 2.3 overflow WARNING)

    // score -> set of playerIds (ascending score order; ties broken by
    // playerId ascending since std::set<int32_t> is ordered).
    std::map<int64_t, std::set<int32_t>> score_to_players_;

    // playerId -> current score (O(1) lookup for getScore / best comparison).
    std::unordered_map<int32_t, int64_t> player_to_score_;

    // playerId -> metadata blob (max 256 bytes, section 2.3).
    std::unordered_map<int32_t, std::vector<uint8_t>> player_to_meta_;
};

}  // namespace galaxy::leaderboard
