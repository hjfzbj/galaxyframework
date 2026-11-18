// leaderboard/leaderboard_engine.hpp
//
// Leaderboard engine manager (section 2.3 of server_design.md).
//
// Manages the lifecycle of all Leaderboard instances and provides the
// unified snapshot serialize/restore interface. All operations MUST be
// invoked on the global strand (section 3.2: global state protection); the
// engine itself is not thread-safe.
//
// Snapshot format (section 2.3):
//   [4B framework version, big-endian: 2B major + 2B minor]
//   [4B board count, little-endian]
//   For each board:
//     [4B name length][name bytes]
//     [1B sortOrder] [4B maxSize] [4B resetSchedule length][resetSchedule bytes]
//     [4B board data length][board data bytes]
//   [4B CRC32 of everything above, little-endian]
//
// Snapshot I/O policy (section 2.3 / 3.1): serialization is performed on the
// global strand; the resulting byte buffer is then handed to the caller for
// file writing (which is dispatched to db_io by the upper layer). The engine
// does NOT touch the filesystem directly.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/steady_timer.hpp>

#include "galaxy_export.h"
#include "leaderboard.hpp"
#include "session.hpp"  // GlobalStrand (for the cron reset timer executor)

namespace galaxy {
class IGameLogicHost;  // forward-declared (section 6.2)
}

namespace galaxy::leaderboard {

// Configuration for snapshot version compatibility (section 2.3).
struct GALAXY_API SnapshotConfig {
    // When true (default), a minor-version mismatch aborts restoration.
    // When false, the engine attempts a best-effort restore.
    bool strict_version = true;
};

class GALAXY_API LeaderboardEngine {
public:
    // Construct with the global strand and io_context (section 2.3: cron-driven
    // periodic reset requires a timer). The engine arms a per-board
    // steady_timer for each board whose resetSchedule is non-empty; on fire it
    // clears the board (firing onLeaderboardReset) and re-arms for the next
    // cron hit. Must be constructed on the global strand.
    LeaderboardEngine(galaxy::core::net::GlobalStrand& global_strand,
                      boost::asio::io_context& io);
    ~LeaderboardEngine();

    // Non-copyable, non-movable (holds the global leaderboard table).
    LeaderboardEngine(const LeaderboardEngine&) = delete;
    LeaderboardEngine& operator=(const LeaderboardEngine&) = delete;

    // Set the game-logic host (section 6.2). When set, clearLeaderboard fires
    // the onLeaderboardReset hook. May be nullptr (Step 5 / unit tests: the
    // hook becomes a no-op). Must be called on the global strand before any
    // board operation. Non-owning; the host outlives the engine.
    void set_host(galaxy::IGameLogicHost* host) noexcept { host_ = host; }

    // Cancel all pending cron reset timers (section 2.6 shutdown: stop the
    // periodic reset before the final snapshot). Must be called on the global
    // strand before destruction. After stop(), no further cron resets fire;
    // the caller persists the final state via serializeSnapshot.
    void stop();

    // --- Board lifecycle ---

    // Create a leaderboard (section 2.3: idempotent — same name returns the
    // existing board). sortOrder is "asc" or "desc" (default "desc").
    // resetSchedule is a cron expression (empty = no auto reset).
    void createLeaderboard(const std::string& name, int max_size,
                           const std::string& sort_order = "desc",
                           const std::string& reset_schedule = "");

    // Delete a leaderboard. No-op if not found.
    void deleteLeaderboard(const std::string& name);

    // Remove a player from a specific board. No-op if board/player not found.
    void removePlayerFromLeaderboard(const std::string& name, int32_t player_id);

    // Clear all scores on a board. No-op if not found.
    void clearLeaderboard(const std::string& name);

    // --- Score operations ---

    void updateScore(const std::string& name, int32_t player_id, int64_t score,
                     const std::vector<uint8_t>& metadata = {});

    void incrementScore(const std::string& name, int32_t player_id,
                        int64_t delta,
                        const std::vector<uint8_t>& metadata = {});

    // --- Queries ---

    // Returns false (outScore untouched) if the player is not on the board or
    // the board does not exist (section 2.3).
    bool getScore(const std::string& name, int32_t player_id,
                  int64_t& out_score) const;

    // Returns 0 if the player is not on the board or the board does not exist.
    int getRank(const std::string& name, int32_t player_id) const;

    std::vector<std::pair<int32_t, int64_t>> getTopPlayers(
        const std::string& name, int count) const;

    std::vector<std::pair<int32_t, int64_t>> getSurroundingPlayers(
        const std::string& name, int32_t player_id, int count) const;

    std::vector<std::pair<int32_t, int64_t>> getLeaderboardPage(
        const std::string& name, int offset, int count) const;

    std::vector<int64_t> getScoresBatch(
        const std::string& name,
        const std::vector<int32_t>& player_ids) const;

    std::vector<int> getRanksBatch(
        const std::string& name,
        const std::vector<int32_t>& player_ids) const;

    // Returns -1 if the board does not exist (section 2.3).
    int getLeaderboardSize(const std::string& name) const;

    std::vector<std::string> listLeaderboards() const;

    // --- GDPR (section 2.1: export/delete must cover leaderboard records) ---

    // Export all leaderboard records for a player across every board.
    // Returns a list of (board_name, score) pairs. Boards where the player
    // has no entry are omitted. Must be called on the global strand.
    std::vector<std::pair<std::string, int64_t>> exportPlayerData(
        int32_t player_id) const;

    // Remove a player from every leaderboard. Used by GDPR delete_account
    // (section 2.1). Must be called on the global strand.
    void removePlayerFromAllLeaderboards(int32_t player_id);

    // --- Snapshot ---

    // Serialize all boards into a snapshot byte buffer (section 2.3).
    // The caller is responsible for writing the buffer to disk via the
    // temp-file + atomic-rename + fsync strategy on the db_io thread.
    std::vector<uint8_t> serializeSnapshot() const;

    // Restore all boards from a snapshot buffer. Returns true on success.
    // On version mismatch: if strict_version is true, aborts and returns
    // false; if false, attempts a best-effort restore (section 2.3).
    // On CRC mismatch: always aborts and returns false.
    // Existing in-memory boards are replaced on success.
    bool restoreSnapshot(const uint8_t* data, size_t len);

    // Set the snapshot version-compatibility policy.
    void set_snapshot_config(const SnapshotConfig& cfg) { snapshot_cfg_ = cfg; }

private:
    // Get a board by name. Returns nullptr if not found.
    Leaderboard* getBoard(const std::string& name);
    const Leaderboard* getBoard(const std::string& name) const;

    // Arm the cron-driven reset timer for a board (section 2.3 resetSchedule).
    // No-op when the board has no reset schedule or does not exist. Computes
    // the next cron fire time via get_next_cron_time and arms a one-shot
    // steady_timer bound to the global strand; on fire, on_reset_fire clears
    // the board (firing onLeaderboardReset) and re-arms. Idempotent: re-arming
    // an existing timer reschedules it via expires_after.
    void arm_reset_timer(const std::string& name);
    // Cron reset timer callback (section 2.3). Clears the board (firing
    // onLeaderboardReset) and re-arms the timer for the next cron hit. No-op
    // if the board was deleted between arming and firing.
    void on_reset_fire(const std::string& name);

    // All boards, keyed by name. The global strand serializes access.
    std::unordered_map<std::string, std::unique_ptr<Leaderboard>> boards_;

    SnapshotConfig snapshot_cfg_;

    // Game-logic host (section 6.2). Set via set_host before any board
    // operation. Non-owning; the host outlives the engine.
    galaxy::IGameLogicHost* host_ = nullptr;

    // ---- Cron-driven periodic reset (section 2.3) -------------------------
    // The global strand serializes all board operations; reset timer callbacks
    // are bound to the strand so they never race with create/delete/clear.
    galaxy::core::net::GlobalStrand& global_strand_;
    boost::asio::io_context& io_;
    // One steady_timer per board that has a non-empty resetSchedule. Erasing
    // an entry (deleteLeaderboard / stop) destroys the timer, cancelling its
    // pending async_wait with operation_aborted (handled in on_reset_fire).
    std::unordered_map<std::string,
                       std::unique_ptr<boost::asio::steady_timer>> reset_timers_;
};

}  // namespace galaxy::leaderboard
