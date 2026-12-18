// match/match_engine.hpp
//
// Matchmaking scheduler engine (section 2.5 of server_design.md). Owns the
// match pool, the per-player match entry, the criteria-expansion state and
// the periodic match-request timer. All public methods are invoked on the
// global strand.
//
// Flow (section 2.5):
//   1. enqueue: client requests match with required_players + match_criteria
//      (key=val;... max 256B) + user_match_data (binary <= 1KB). On success
//      fire onMatchEnqueued (host sends the "matching started" ack).
//   2. periodic timer fires onMatchRequest with the current pool snapshot;
//      host returns a matched player-id list. Framework validates: every id
//      must be in the pool, no duplicates, count >= requiredPlayers and
//      <= room.max_players_limit. Invalid -> discard, wait for next round.
//   3. on success: remove matched players, fire onMatchSuccess, create a
//      room via the room engine (auto-start mode: skip prepare phase). If
//      room creation fails -> dissolve room, fire onMatchCanceled(reason=4)
//      for each player.
//   4. cancel / disconnect / timeout -> fire onMatchCanceled (reason 1/2/3).
//
// Criteria expansion (section 2.5): every criteria_expand_interval_sec, the
// engine calls onMatchCriteriaExpand for each pooled player (up to
// criteria_expand_max_rounds), relaxing their matchCriteria.
//
// The engine references the room engine (for room creation) and the
// IGameLogicHost (for hooks). Host may be nullptr for Step 5 (hook dispatch
// becomes no-op; onMatchRequest returns empty -> no matches ever formed).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <boost/asio.hpp>

#include "galaxy/types.h"  // MatchEntrySummary (section 6.2)
#include "galaxy_export.h"
#include "config/config_loader.hpp"  // MatchmakerConfig (held by value for hot-reload)
#include "session.hpp"  // GlobalStrand

namespace galaxy::core::config {
struct RoomConfig;
}  // namespace galaxy::core::config
namespace galaxy::room { class RoomEngine; }

namespace galaxy {
class IGameLogicHost;
}  // namespace galaxy

// MatchEntrySummary is defined in galaxy/types.h (section 6.2 auxiliary struct).

namespace galaxy::match {

// In-memory match entry (global strand only).
struct MatchEntry {
    int player_id = 0;
    int required_players = 0;
    int64_t enter_time_ms = 0;
    std::vector<uint8_t> user_match_data;
    std::string match_criteria;
    // Criteria expansion state (section 2.5).
    int expand_round = 0;
    int64_t last_expand_ms = 0;
    // Monotonic enqueue generation (problem 7). Distinguishes a cancel +
    // re-enqueue done inside a hook from the entry a tick snapshotted, even
    // when both happen within the same steady millisecond.
    std::uint64_t enqueue_seq = 0;
};

class GALAXY_API MatchEngine {
public:
    MatchEngine(galaxy::core::net::GlobalStrand& global_strand,
                boost::asio::io_context& io,
                const galaxy::core::config::MatchmakerConfig& config,
                const galaxy::core::config::RoomConfig& room_config,
                galaxy::room::RoomEngine* room_engine,
                galaxy::IGameLogicHost* host);
    ~MatchEngine();

    MatchEngine(const MatchEngine&) = delete;
    MatchEngine& operator=(const MatchEngine&) = delete;

    void set_host(galaxy::IGameLogicHost* host);

    // Hot-reload match params (section 2.6 line 320: match params are
    // hot-reloadable). Must be called on the global strand. Takes effect on
    // the next timer arm (running tick uses the old interval; paused engine
    // picks up new values on resume).
    void set_match_config(const galaxy::core::config::MatchmakerConfig& cfg);

    // ---- Pool management (section 2.5) -------------------------------------
    // Enqueue a player. Validates match_criteria (<=256B) and user_match_data
    // (<=1KB). Fires onMatchEnqueued on success. Returns 0 on success, an
    // error code otherwise (CriteriaTooLong / MatchDataTooLarge /
    // AlreadyInQueue).
    int enqueue(int player_id, int required_players,
                const std::string& match_criteria,
                const std::vector<uint8_t>& user_match_data);

    // Cancel a player's match (client-initiated). Fires onMatchCanceled
    // (reason=1). No-op if not in the pool.
    void cancel(int player_id);

    // Called by the host on player disconnect. Removes from pool, fires
    // onMatchCanceled (reason=2).
    void on_player_disconnect(int player_id);

    // ---- Queries (section 2.5) ---------------------------------------------
    int get_match_queue_size() const;

    // ---- Lifecycle ---------------------------------------------------------
    // Start the periodic match-request + criteria-expansion timers. Idempotent.
    void start();
    // Stop the timers and clear the pool (shutdown). Does NOT fire
    // onMatchCanceled (shutdown disconnect path handles that).
    void stop();
    // Pause / resume match scheduling (console command). Pause keeps the pool
    // but stops the timers; resume restarts them.
    void pause();
    void resume();

    // ---- Hook dispatch (section 6.2) ---------------------------------------
    void dispatch_on_match_enqueued(int player_id, int required_players,
                                    const std::vector<uint8_t>& user_match_data,
                                    const std::string& match_criteria);
    std::vector<int> dispatch_on_match_request(
        const std::vector<galaxy::MatchEntrySummary>& entries,
        int required_players);
    std::string dispatch_on_match_criteria_expand(
        int player_id, const std::string& current_criteria, int round);
    void dispatch_on_match_canceled(int player_id, int reason);
    void dispatch_on_match_success(const std::vector<int>& player_ids);

private:
    // Periodic match-request tick. Calls onMatchRequest, validates, forms room.
    void on_match_tick();
    // Periodic criteria-expansion tick. Relaxes each entry's criteria.
    void on_expand_tick();
    // Arm the next match tick.
    void arm_match_timer();
    // Arm the next expand tick.
    void arm_expand_timer();
    // Validate a host-returned match list (section 2.5).
    bool validate_match(const std::vector<int>& matched, int required_players) const;
    // Form a room for matched players (auto-start). Returns false on failure.
    bool form_room(const std::vector<int>& player_ids, int required_players);
    // Build a RuntimeContext for a match hook (section 6.5). Match ticks are
    // server-internal (no connection), so sessionId=0 / clientIp="" / roomId=0
    // per section 6.5 ("0 for server-internal calls", "0 = non-connection
    // context"). `player_id` is 0 for system-wide hooks (onMatchRequest,
    // onMatchSuccess) and the specific player for per-player hooks.
    galaxy::RuntimeContext make_match_context(int player_id,
                                              const char* mode) const;

    // ---- References (not owned) --------------------------------------------
    galaxy::core::net::GlobalStrand& global_strand_;
    boost::asio::io_context& io_;
    // config_ is a copy (not a ref) so it can be hot-reloaded via
    // set_match_config (section 2.6 line 320). room_config_ stays a const ref
    // because room params are not hot-reloadable (require restart).
    galaxy::core::config::MatchmakerConfig config_;
    const galaxy::core::config::RoomConfig& room_config_;
    galaxy::room::RoomEngine* room_engine_;
    galaxy::IGameLogicHost* host_;

    // ---- Global state (global strand only) ---------------------------------
    std::unordered_map<int, MatchEntry> pool_;
    std::uint64_t next_enqueue_seq_ = 0;  // problem 7: per-enqueue generation
    bool running_ = false;
    bool paused_ = false;
    boost::asio::steady_timer match_timer_;
    boost::asio::steady_timer expand_timer_;
};

}  // namespace galaxy::match
