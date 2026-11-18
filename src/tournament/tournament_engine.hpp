// tournament/tournament_engine.hpp
//
// Tournament system engine (section 2.8 of server_design.md). Owns the
// tournament table, the per-tournament leaderboard association, the
// state-transition timer and the join/submit lifecycle. All public methods
// are invoked on the global strand.
//
// Tournament <-> leaderboard (section 2.8): each tournament auto-creates a
// dedicated leaderboard named "tournament:<tournamentId>" with the same
// sortOrder/maxSize. The leaderboard is created with resetSchedule="" (the
// tournament's own resetSchedule controls resets; on reset the tournament
// clears its associated leaderboard). The leaderboard persists after the
// tournament ends (for historical queries).
//
// Tournament states (section 2.8): 0=SCHEDULED, 1=ACTIVE, 2=ENDED, 3=CANCELED.
// State transitions:
//   SCHEDULED -> ACTIVE  : when startTime arrives (timer-driven)
//   ACTIVE    -> ENDED   : when startTime+duration arrives (timer-driven);
//                          fires onTournamentEnded
//   *         -> CANCELED: via cancelTournament (no onTournamentEnded)
//
// Player interaction (section 2.8): joinTournament (if joinRequired && not
// full), submitTournamentScore (state==ACTIVE, attempts < maxAttempts when
// maxAttempts>0). The framework validates; the host is responsible for
// eligibility checks (e.g. rank requirements).
//
// The engine references the leaderboard engine (for associated leaderboard
// lifecycle) and the IGameLogicHost (for onTournamentEnded). Host may be
// nullptr for Step 5 (hook becomes no-op). UUID generation uses the canonical
// galaxy::core::utils::generate_uuid (section 6.1 generateUuid).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <boost/asio.hpp>

#include "galaxy_export.h"
#include "session.hpp"  // GlobalStrand

namespace galaxy::core::config { struct LeaderboardConfig; }
namespace galaxy::leaderboard { class LeaderboardEngine; }

namespace galaxy {
class IGameLogicHost;
}  // namespace galaxy

namespace galaxy::tournament {

// In-memory tournament state (global strand only).
struct Tournament {
    std::string id;                  // UUID v4
    std::string name;
    int status = 0;                  // 0=SCHEDULED,1=ACTIVE,2=ENDED,3=CANCELED
    std::string sort_order;          // "asc" / "desc"
    int64_t start_time = 0;          // Unix seconds
    int duration = 0;                // seconds
    int max_attempts = 0;            // 0 = unlimited
    bool join_required = false;
    int max_players = 0;             // 0 = unlimited
    std::string reset_schedule;      // cron, empty = no reset
    // Per-player attempt counters (only meaningful when max_attempts > 0).
    std::unordered_map<int, int> attempts;
    // Joined player set (only meaningful when join_required).
    std::unordered_set<int> joined;
    // State-transition timers.
    std::unique_ptr<boost::asio::steady_timer> start_timer;
    std::unique_ptr<boost::asio::steady_timer> end_timer;
    // Cron-driven leaderboard reset timer (section 2.8: resetSchedule). Only
    // armed when reset_schedule is non-empty. On fire, clears the associated
    // leaderboard and re-arms for the next cron hit.
    std::unique_ptr<boost::asio::steady_timer> reset_timer;
};

class GALAXY_API TournamentEngine {
public:
    TournamentEngine(galaxy::core::net::GlobalStrand& global_strand,
                     boost::asio::io_context& io,
                     galaxy::leaderboard::LeaderboardEngine& leaderboard_engine,
                     galaxy::IGameLogicHost* host);
    ~TournamentEngine();

    TournamentEngine(const TournamentEngine&) = delete;
    TournamentEngine& operator=(const TournamentEngine&) = delete;

    void set_host(galaxy::IGameLogicHost* host);

    // ---- Create / cancel (section 2.8) -------------------------------------
    // Create a tournament. Auto-creates the associated leaderboard
    // ("tournament:<id>", resetSchedule=""). Returns the tournament id (UUID).
    std::string create_tournament(const galaxy::TournamentConfig& config);
    // Cancel a tournament. State -> CANCELED. Does NOT fire onTournamentEnded.
    // Already-submitted scores are retained on the leaderboard.
    void cancel_tournament(const std::string& tournament_id);

    // ---- Player interaction (section 2.8) ----------------------------------
    // Join a tournament. Validates joinRequired and maxPlayers. Returns 0 on
    // success, an error code otherwise.
    int join_tournament(const std::string& tournament_id, int player_id);
    // Submit a score. Validates state==ACTIVE and attempts < maxAttempts.
    // Writes to the associated leaderboard. Returns 0 on success.
    int submit_tournament_score(const std::string& tournament_id,
                                int player_id, int64_t score,
                                const std::vector<uint8_t>& metadata);

    // ---- Queries (section 2.8) ---------------------------------------------
    // Returns TournamentInfo with empty tournamentId if not found.
    galaxy::TournamentInfo get_tournament_info(const std::string& tournament_id) const;
    // status: 0-3 filter, -1 = all.
    std::vector<galaxy::TournamentInfo> get_tournament_list(int status) const;

    // ---- Maintenance (section 2.8) -----------------------------------------
    // Drive pending state transitions (SCHEDULED->ACTIVE, ACTIVE->ENDED).
    // Called by the host periodic timer. Defensive fallback alongside the
    // per-tournament timers.
    void tick();

    // ---- Hook dispatch (section 6.2) ---------------------------------------
    void dispatch_on_tournament_ended(const std::string& tournament_id);

private:
    // Associated leaderboard name for a tournament id.
    static std::string leaderboard_name(const std::string& tournament_id);
    // Look up a tournament by id. Returns nullptr if not found.
    Tournament* find_tournament(const std::string& tournament_id);
    // Arm the start/end transition timers for a tournament.
    void arm_state_timers(Tournament& t);
    // Arm the cron-driven leaderboard reset timer (section 2.8 resetSchedule).
    // No-op when reset_schedule is empty. Computes the next cron fire time
    // via get_next_cron_time and arms a one-shot steady_timer; on fire calls
    // on_reset_fire which clears the leaderboard and re-arms.
    void arm_reset_timer(Tournament& t);
    // Cron reset timer callback: clears the associated leaderboard and
    // re-arms the reset timer for the next cron hit.
    void on_reset_fire(const std::string& tournament_id);
    // Transition a tournament to ACTIVE.
    void transition_to_active(const std::string& tournament_id);
    // Transition a tournament to ENDED and fire onTournamentEnded.
    void transition_to_ended(const std::string& tournament_id);

    // ---- References (not owned) --------------------------------------------
    galaxy::core::net::GlobalStrand& global_strand_;
    boost::asio::io_context& io_;
    galaxy::leaderboard::LeaderboardEngine& leaderboard_engine_;
    galaxy::IGameLogicHost* host_;

    // ---- Global state (global strand only) ---------------------------------
    std::unordered_map<std::string, std::unique_ptr<Tournament>> tournaments_;
};

}  // namespace galaxy::tournament
