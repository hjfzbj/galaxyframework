// tournament/tournament_engine.cpp
//
// Implementation of the tournament engine (section 2.8 of server_design.md).
//
// Owns the tournament table (id -> unique_ptr<Tournament>), the per-tournament
// associated-leaderboard lifecycle, the state-transition timers and the
// join/submit lifecycle. All public methods are invoked on the global strand
// (section 3.2: global state protection).
//
// Tournament <-> leaderboard (section 2.8): each tournament auto-creates a
// dedicated leaderboard named "tournament:<id>" with the same sortOrder /
// maxPlayers. The leaderboard is created with resetSchedule="" (the
// tournament's own resetSchedule controls resets). The leaderboard persists
// after the tournament ends (historical queries) and after a cancel
// (already-submitted scores are retained).
//
// State transitions (section 2.8):
//   SCHEDULED(0) -> ACTIVE(1)   : when startTime arrives (start_timer) or via
//                                 tick(); arms the end_timer.
//   ACTIVE(1)    -> ENDED(2)    : when startTime+duration arrives (end_timer)
//                                 or via tick(); fires onTournamentEnded.
//   *            -> CANCELED(3) : via cancel_tournament; timers cancelled, no
//                                 onTournamentEnded.
//
// Host (section 6.2): for Step 5 the game-logic host is nullptr and the hook
// dispatch is a no-op. Step 6 wires the concrete host and the
// dispatch_on_tournament_ended body invokes host_->onTournamentEnded.
//
// Thread model: the engine runs on the global strand. State-transition timers
// are bound to the engine's io_context; in the single-threaded default
// (io_context(0)) the timer completion handlers run on the same thread as the
// global strand, so direct mutation of the tournament table from a timer
// callback is safe (section 3.1 / 3.2). Each handler guards on the error_code
// so a cancelled (aborted) wait never touches the table.

#include "galaxy/types.h"  // TournamentConfig, TournamentInfo (referenced by the header)

#include "tournament_engine.hpp"

#include <chrono>
#include <cstdio>
#include <utility>

#include "leaderboard_engine.hpp"
#include "log/logger.hpp"
#include "protocol_constants.hpp"  // err_code constants
#include "utils/cron_parser.hpp"   // get_next_cron_time (section 2.8 reset)
#include "utils/crypto_utils.hpp"  // generate_uuid (section 6.1, canonical impl)
#include "utils/hook_timer.hpp"    // invoke_hook (section 3.1 hook monitoring)
#include "utils/platform/platform.hpp"  // steady_now_ms (problem 4)
#include "galaxy_version.h"        // versionString() for RuntimeContext
#include "galaxy/IGameLogicHost.h"  // full host definition for hook dispatch

namespace galaxy::tournament {

using galaxy::core::net::GlobalStrand;
using galaxy::leaderboard::LeaderboardEngine;

// err_code is a namespace (galaxy::core::net::err_code); alias it so call
// sites read cleanly (a using-declaration on a namespace is illegal).
namespace err_code = galaxy::core::net::err_code;

namespace {

// Wall-clock seconds since the Unix epoch. Tournament start_time and the
// start_time+duration deadline are Unix seconds (section 2.8), so all
// scheduling comparisons use this helper (system_clock, section 3.1).
int64_t now_system_sec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Wall-clock milliseconds since the Unix epoch. Used by the cron reset timer
// (get_next_cron_time takes / returns ms timestamps, section 3.1: cron is
// calendar-based and uses local-time wall-clock, standard crontab semantics).
int64_t now_system_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Problem 4: timer waits must not depend on system_clock deltas (wall-clock
// can jump). Convert a wall-clock target timestamp into a monotonic steady
// deadline once: steady_now + (target_wall - wall_now). The timer is then
// armed against steady_now_ms(), and tick() still keeps the wall-clock
// comparison as a defensive fallback.
int64_t steady_deadline_from_wall_ms(int64_t target_wall_ms) {
    const int64_t steady_now = galaxy::core::platform::steady_now_ms();
    const int64_t wall_now = now_system_ms();
    return steady_now + (target_wall_ms - wall_now);
}

// Map a Tournament struct to its public TournamentInfo view (section 2.8).
// currentPlayers is the joined-set size only when join_required; otherwise 0
// (join is optional, so the joined set is not tracked).
galaxy::TournamentInfo to_info(const Tournament& t) {
    galaxy::TournamentInfo info;
    info.tournamentId = t.id;
    info.name = t.name;
    info.status = t.status;
    info.sortOrder = t.sort_order;
    info.startTime = t.start_time;
    info.duration = t.duration;
    info.maxAttempts = t.max_attempts;
    info.joinRequired = t.join_required;
    info.maxPlayers = t.max_players;
    info.currentPlayers =
        t.join_required ? static_cast<int>(t.joined.size()) : 0;
    return info;
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

TournamentEngine::TournamentEngine(GlobalStrand& global_strand,
                                   boost::asio::io_context& io,
                                   LeaderboardEngine& leaderboard_engine,
                                   galaxy::IGameLogicHost* host)
    : global_strand_(global_strand),
      io_(io),
      leaderboard_engine_(leaderboard_engine),
      host_(host) {}

TournamentEngine::~TournamentEngine() {
    // Clearing the table destroys each Tournament, whose steady_timer
    // destructor cancels any pending async_wait (the aborted handlers check
    // ec and return without touching the engine).
    tournaments_.clear();
}

void TournamentEngine::set_host(galaxy::IGameLogicHost* host) {
    host_ = host;
}

// ---------------------------------------------------------------------------
// Internal helpers (global strand)
// ---------------------------------------------------------------------------

std::string TournamentEngine::leaderboard_name(
    const std::string& tournament_id) {
    return "tournament:" + tournament_id;
}

Tournament* TournamentEngine::find_tournament(
    const std::string& tournament_id) {
    auto it = tournaments_.find(tournament_id);
    if (it == tournaments_.end()) {
        return nullptr;
    }
    return it->second.get();
}

// ---------------------------------------------------------------------------
// Create / cancel (section 2.8)
// ---------------------------------------------------------------------------

std::string TournamentEngine::create_tournament(
    const galaxy::TournamentConfig& config) {
    // Section 6.1: UUID v4 via the canonical galaxy::core::utils::generate_uuid
    // (OpenSSL RAND_bytes). Returns an empty string on RAND_bytes failure;
    // surface that as a hard failure so the caller does not get a tournament
    // with a blank id (which would collide with every other failed generation
    // and break the tournament-id → leaderboard-name mapping).
    const std::string id = galaxy::core::utils::generate_uuid();
    if (id.empty()) {
        LOG_ERROR("tournament") << "create_tournament: UUID generation failed";
        return std::string();
    }

    auto t = std::make_unique<Tournament>();
    t->id = id;
    t->name = config.name;
    t->sort_order = config.sortOrder;
    t->start_time = config.startTime;
    t->duration = config.duration;
    t->max_attempts = config.maxAttempts;
    t->join_required = config.joinRequired;
    t->max_players = config.maxPlayers;
    t->reset_schedule = config.resetSchedule;

    // Section 2.8: startTime==0 means "start now". Record the actual start
    // time so end_time = start_time + duration resolves correctly (a literal
    // 0 would make end_time = duration, i.e. 1970, triggering an immediate
    // ENDED transition in arm_state_timers).
    const int64_t now = now_system_sec();
    if (t->start_time == 0) {
        t->start_time = now;
    }
    if (t->start_time <= now) {
        t->status = 1;  // ACTIVE
    } else {
        t->status = 0;  // SCHEDULED
    }

    // Create the associated leaderboard. resetSchedule is forced empty per
    // section 2.8 (the tournament's own schedule controls resets).
    leaderboard_engine_.createLeaderboard(leaderboard_name(id),
                                          config.maxPlayers, config.sortOrder,
                                          std::string());

    // Insert before arming timers so the transition callbacks can find it.
    Tournament* raw = t.get();
    tournaments_[id] = std::move(t);

    // Arm the start/end transition timers (may fire immediately).
    arm_state_timers(*raw);
    // Arm the cron-driven leaderboard reset timer (section 2.8 resetSchedule).
    arm_reset_timer(*raw);

    LOG_INFO("tournament") << "tournament " << id << " created name=\""
                           << config.name << "\" status=" << raw->status
                           << " start=" << raw->start_time
                           << " dur=" << raw->duration;
    return id;
}

void TournamentEngine::cancel_tournament(const std::string& tournament_id) {
    Tournament* t = find_tournament(tournament_id);
    if (t == nullptr) {
        LOG_WARN("tournament") << "cancel_tournament: not found id="
                               << tournament_id;
        return;
    }
    t->status = 3;  // CANCELED
    // Cancel any pending state-transition timer (no-arg cancel()).
    if (t->start_timer) {
        t->start_timer->cancel();
    }
    if (t->end_timer) {
        t->end_timer->cancel();
    }
    if (t->reset_timer) {
        t->reset_timer->cancel();
    }
    // Section 2.8: do NOT fire onTournamentEnded. Already-submitted scores
    // are retained on the associated leaderboard (which persists).
    LOG_INFO("tournament") << "tournament " << tournament_id << " canceled";
}

// ---------------------------------------------------------------------------
// Player interaction (section 2.8)
// ---------------------------------------------------------------------------

int TournamentEngine::join_tournament(const std::string& tournament_id,
                                      int player_id) {
    Tournament* t = find_tournament(tournament_id);
    if (t == nullptr) {
        return err_code::TournamentNotFound;
    }
    if (!t->join_required) {
        // Section 2.8: join is optional when joinRequired is false.
        return err_code::Success;
    }
    if (t->max_players > 0 &&
        static_cast<int>(t->joined.size()) >= t->max_players) {
        return err_code::TournamentFull;
    }
    t->joined.insert(player_id);
    return err_code::Success;
}

int TournamentEngine::submit_tournament_score(
    const std::string& tournament_id, int player_id, int64_t score,
    const std::vector<uint8_t>& metadata) {
    Tournament* t = find_tournament(tournament_id);
    if (t == nullptr) {
        return err_code::TournamentNotFound;
    }
    if (t->status != 1) {
        return err_code::TournamentNotActive;
    }
    // Section 2.8: joinRequired means "是否要求玩家先加入才能提交分数". When
    // true, a player who has not called joinTournament may not submit. The
    // framework enforces this structural rule; the host is responsible for
    // eligibility (e.g. rank requirements, section 2.8 last bullet).
    if (t->join_required &&
        t->joined.find(player_id) == t->joined.end()) {
        LOG_WARN("tournament") << "submit denied (not joined): tournament="
                               << tournament_id << " player=" << player_id;
        return err_code::TournamentNotJoined;
    }
    if (t->max_attempts > 0) {
        auto it = t->attempts.find(player_id);
        if (it == t->attempts.end()) {
            t->attempts[player_id] = 1;  // first attempt
        } else {
            if (it->second >= t->max_attempts) {
                return err_code::AttemptLimitReached;
            }
            ++(it->second);
        }
    }
    leaderboard_engine_.updateScore(leaderboard_name(tournament_id), player_id,
                                    score, metadata);
    return err_code::Success;
}

// ---------------------------------------------------------------------------
// Queries (section 2.8)
// ---------------------------------------------------------------------------

galaxy::TournamentInfo TournamentEngine::get_tournament_info(
    const std::string& tournament_id) const {
    galaxy::TournamentInfo info;  // empty tournamentId signals not-found
    auto it = tournaments_.find(tournament_id);
    if (it == tournaments_.end() || it->second == nullptr) {
        return info;
    }
    return to_info(*it->second);
}

std::vector<galaxy::TournamentInfo> TournamentEngine::get_tournament_list(
    int status) const {
    std::vector<galaxy::TournamentInfo> out;
    out.reserve(tournaments_.size());
    for (const auto& kv : tournaments_) {
        const Tournament& t = *kv.second;
        if (status != -1 && t.status != status) {
            continue;
        }
        out.push_back(to_info(t));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Maintenance (section 2.8)
// ---------------------------------------------------------------------------

void TournamentEngine::tick() {
    // Defensive fallback alongside the per-tournament timers: flip any
    // SCHEDULED tournament whose start has elapsed to ACTIVE, and any ACTIVE
    // tournament whose end has elapsed to ENDED. Comparisons use Unix
    // seconds (system_clock, section 3.1).
    const int64_t now = now_system_sec();
    for (auto& kv : tournaments_) {
        Tournament& t = *kv.second;
        if (t.status == 0 && t.start_time <= now) {
            transition_to_active(t.id);
        } else if (t.status == 1 && (t.start_time + t.duration) <= now) {
            transition_to_ended(t.id);
        }
    }
}

// ---------------------------------------------------------------------------
// State-transition timers
// ---------------------------------------------------------------------------

void TournamentEngine::arm_state_timers(Tournament& t) {
    if (t.status == 0) {
        // SCHEDULED: arm the start timer (start_time>0). A start_time of 0
        // means the tournament was created ACTIVE and never reaches here.
        if (t.start_time > 0) {
            // Problem 4: wall-clock target converted to a monotonic steady
            // deadline; the remaining delay is measured on steady_clock.
            const int64_t deadline_ms =
                steady_deadline_from_wall_ms(t.start_time * 1000);
            const int64_t delay_ms =
                deadline_ms - galaxy::core::platform::steady_now_ms();
            if (delay_ms > 0) {
                if (!t.start_timer) {
                    t.start_timer =
                        std::make_unique<boost::asio::steady_timer>(io_);
                }
                // expires_after cancels any prior pending wait first.
                t.start_timer->expires_after(
                    std::chrono::milliseconds(delay_ms));
                const std::string id = t.id;
                // Bind to the global strand: transition_to_active mutates the
                // tournament table (global-strand state, section 3.1/3.2).
                t.start_timer->async_wait(
                    boost::asio::bind_executor(global_strand_,
                    [this, id](const boost::system::error_code& ec) {
                        if (ec) {
                            return;  // cancelled or shutting down
                        }
                        transition_to_active(id);
                    }));
            } else {
                // Start time already elapsed: flip immediately.
                transition_to_active(t.id);
            }
        }
    } else if (t.status == 1) {
        // ACTIVE: arm the end timer (startTime + duration).
        // Problem 4: steady-clock deadline derived from the wall target.
        const int64_t end_time = t.start_time + t.duration;
        const int64_t deadline_ms =
            steady_deadline_from_wall_ms(end_time * 1000);
        const int64_t delay_ms =
            deadline_ms - galaxy::core::platform::steady_now_ms();
        if (delay_ms > 0) {
            if (!t.end_timer) {
                t.end_timer =
                    std::make_unique<boost::asio::steady_timer>(io_);
            }
            t.end_timer->expires_after(
                std::chrono::milliseconds(delay_ms));
            const std::string id = t.id;
            // Bind to the global strand: transition_to_ended mutates the
            // tournament table (global-strand state, section 3.1/3.2).
            t.end_timer->async_wait(
                boost::asio::bind_executor(global_strand_,
                [this, id](const boost::system::error_code& ec) {
                    if (ec) {
                        return;  // cancelled or shutting down
                    }
                    transition_to_ended(id);
                }));
        } else {
            // End time already elapsed: end immediately.
            transition_to_ended(t.id);
        }
    }
}

void TournamentEngine::arm_reset_timer(Tournament& t) {
    // Section 2.8: reset_schedule is a cron expression; empty = no reset.
    if (t.reset_schedule.empty()) return;

    const int64_t now_ms = now_system_ms();
    const int64_t next_ms = galaxy::core::utils::get_next_cron_time(
        t.reset_schedule, now_ms);
    if (next_ms <= 0) {
        LOG_WARN("tournament") << "tournament " << t.id
                               << " invalid reset cron: " << t.reset_schedule;
        return;
    }

    // Problem 4: cron computes the next wall-clock hit; the wait is measured
    // against a steady-clock deadline instead of a system_clock delta.
    const int64_t deadline_ms = steady_deadline_from_wall_ms(next_ms);
    int64_t delay_ms =
        deadline_ms - galaxy::core::platform::steady_now_ms();
    if (delay_ms < 0) {
        delay_ms = 0;
    }
    if (!t.reset_timer) {
        t.reset_timer = std::make_unique<boost::asio::steady_timer>(io_);
    }
    t.reset_timer->expires_after(std::chrono::milliseconds(delay_ms));
    const std::string id = t.id;
    // Bind to the global strand: on_reset_fire clears the leaderboard and
    // re-arms the timer (mutates tournament state, section 3.1/3.2).
    t.reset_timer->async_wait(
        boost::asio::bind_executor(global_strand_,
        [this, id](const boost::system::error_code& ec) {
            if (ec) return;  // cancelled or shutting down
            on_reset_fire(id);
        }));

    LOG_INFO("tournament") << "tournament " << t.id
                           << " leaderboard reset armed in " << delay_ms
                           << "ms (cron=" << t.reset_schedule << ")";
}

void TournamentEngine::on_reset_fire(const std::string& tournament_id) {
    Tournament* t = find_tournament(tournament_id);
    if (t == nullptr) return;

    // Clear the associated leaderboard (section 2.8: on reset, the tournament
    // clears its associated leaderboard; submitted scores are wiped).
    leaderboard_engine_.clearLeaderboard(leaderboard_name(tournament_id));
    LOG_INFO("tournament") << "tournament " << tournament_id
                           << " leaderboard reset fired";

    // Re-arm for the next cron hit (self-rescheduling chain).
    arm_reset_timer(*t);
}

void TournamentEngine::transition_to_active(
    const std::string& tournament_id) {
    Tournament* t = find_tournament(tournament_id);
    if (t == nullptr) {
        return;
    }
    if (t->status != 0) {
        // Already transitioned (e.g. tick() raced the start_timer): no-op.
        return;
    }
    t->status = 1;  // ACTIVE
    LOG_INFO("tournament") << "tournament " << tournament_id << " -> ACTIVE";
    // Arm the end timer for the now-active tournament.
    arm_state_timers(*t);
}

void TournamentEngine::transition_to_ended(
    const std::string& tournament_id) {
    Tournament* t = find_tournament(tournament_id);
    if (t == nullptr) {
        return;
    }
    if (t->status != 1) {
        // Not ACTIVE (already ended or canceled): never fire onTournamentEnded
        // for a non-active tournament (section 2.8 cancel semantics).
        return;
    }
    t->status = 2;  // ENDED
    // Cancel the cron reset timer so the historical leaderboard is preserved
    // after the tournament ends (section 2.8: "锦标赛结束后排行榜保留，可供
    // 查询历史成绩"). Without this cancel the reset timer would keep firing
    // and wiping already-submitted scores.
    if (t->reset_timer) {
        t->reset_timer->cancel();
    }
    LOG_INFO("tournament") << "tournament " << tournament_id << " -> ENDED";
    dispatch_on_tournament_ended(tournament_id);
}

// ---------------------------------------------------------------------------
// Hook dispatch (section 6.2)
// ---------------------------------------------------------------------------

void TournamentEngine::dispatch_on_tournament_ended(
    const std::string& tournament_id) {
    if (host_ == nullptr) {
        LOG_DEBUG("tournament") << "onTournamentEnded (no host): id="
                                << tournament_id;
        return;
    }
    // Section 6.5: server-internal call (timer-driven). playerId=0, sessionId=
    // 0, no clientIp/roomId. serverTime is the system clock; executionMode
    // "tournament" (section 6.5: tournament lifecycle hooks).
    galaxy::RuntimeContext ctx;
    ctx.playerId = 0;
    ctx.sessionId = 0;
    ctx.clientIp = std::string{};
    ctx.clientPort = 0;
    ctx.executionMode = "tournament";
    ctx.roomId = 0;
    ctx.serverTime = now_system_ms();
    ctx.serverVersion = galaxy::versionString();
    // Section 3.1: route every host hook through invoke_hook so duration
    // monitoring is automatic and cannot be forgotten (onTournamentEnded was
    // previously missing HookTimer — fixed via the invoke_hook migration).
    core::utils::invoke_hook("tournament", "onTournamentEnded", /*player_id=*/0,
        [&] {
            host_->onTournamentEnded(ctx, tournament_id);
        });
}

}  // namespace galaxy::tournament
