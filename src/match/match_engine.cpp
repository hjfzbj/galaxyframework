// match/match_engine.cpp
//
// Implementation of the matchmaking scheduler engine (section 2.5 of
// server_design.md). Owns the match pool, the per-player match entry, the
// criteria-expansion state and the periodic match-request timer. All public
// methods are invoked on the global strand (section 3.2).
//
// Flow (section 2.5):
//   1. enqueue: validate criteria (<=256B) / data (<=1KB) size, reject
//      duplicates, insert into the pool, fire onMatchEnqueued.
//   2. on_match_tick: snapshot the pool, ask the host for a match list,
//      validate (ids in pool, no duplicates, count within bounds), remove the
//      matched players, fire onMatchSuccess, form a matchmade room. Invalid
//      host output is discarded and the next tick is armed.
//   3. on_expand_tick: relax each entry's matchCriteria every
//      criteria_expand_interval_sec up to criteria_expand_max_rounds.
//   4. cancel / disconnect -> onMatchCanceled (reason 1 / 2). Room creation
//      failure -> onMatchCanceled (reason 4) for every matched player.
//
// Hook dispatch (section 6.2): for Step 5 the game-logic host is nullptr and
// every hook dispatch is a no-op (onMatchRequest returns an empty list, so no
// matches are ever formed). Step 6 wires the concrete host and replaces the
// dispatch_on_* bodies with the virtual host_->onXxx calls.
#include "match_engine.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "config/config_loader.hpp"  // MatchmakerConfig, RoomConfig
#include "log/logger.hpp"
#include "utils/hook_timer.hpp"      // invoke_hook (section 3.1 hook monitoring)
#include "utils/platform/platform.hpp"  // steady_now_ms
#include "protocol_constants.hpp"       // err_code constants
#include "room_engine.hpp"              // RoomEngine::create_room / join_room / dismiss_room
#include "galaxy/IGameLogicHost.h"      // full host definition for hook dispatch
#include "galaxy_version.h"             // versionString() for RuntimeContext.serverVersion

namespace galaxy::match {

using galaxy::core::config::MatchmakerConfig;
using galaxy::core::config::RoomConfig;
using galaxy::core::net::GlobalStrand;
using galaxy::room::RoomEngine;

// err_code is a namespace (galaxy::core::net::err_code); alias it so call
// sites read cleanly without a using-declaration (which is illegal on a
// namespace).
namespace err_code = galaxy::core::net::err_code;

namespace {

// Section 2.5 size limits for match request payloads.
constexpr std::size_t kMaxMatchCriteriaSize = 256;
constexpr std::size_t kMaxUserMatchDataSize = 1024;

// Steady-clock milliseconds for elapsed-time / timer logic (section 3.1).
// Wraps the platform steady_now_ms() so call sites read cleanly.
int64_t now_steady_ms() {
    return galaxy::core::platform::steady_now_ms();
}

// System-clock milliseconds for RuntimeContext.serverTime (section 6.5: "系统
// 时钟，与 getServerTime 一致"). Distinct from the steady clock used for
// elapsed-time / timer logic.
int64_t now_system_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Compute the mode (majority) of the entries' required_players values. Returns
// `fallback` when the pool snapshot is empty. Ties break to the smallest value
// so the result is deterministic regardless of unordered_map iteration order.
int required_players_mode(
    const std::vector<galaxy::MatchEntrySummary>& entries, int fallback) {
    if (entries.empty()) {
        return fallback;
    }
    std::unordered_map<int, int> counts;
    for (const auto& e : entries) {
        ++counts[e.requiredPlayers];
    }
    int best = entries.front().requiredPlayers;
    int best_count = counts[best];
    for (const auto& kv : counts) {
        if (kv.second > best_count ||
            (kv.second == best_count && kv.first < best)) {
            best = kv.first;
            best_count = kv.second;
        }
    }
    return best;
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

MatchEngine::MatchEngine(GlobalStrand& global_strand,
                         boost::asio::io_context& io,
                         const MatchmakerConfig& config,
                         const RoomConfig& room_config,
                         RoomEngine* room_engine,
                         galaxy::IGameLogicHost* host)
    : global_strand_(global_strand),
      io_(io),
      config_(config),
      room_config_(room_config),
      room_engine_(room_engine),
      host_(host),
      match_timer_(io),
      expand_timer_(io) {}

MatchEngine::~MatchEngine() {
    // Cancel any pending async_wait promptly; steady_timer destruction would
    // cancel anyway, but doing it explicitly drops the handler right away.
    match_timer_.cancel();
    expand_timer_.cancel();
    pool_.clear();
}

void MatchEngine::set_host(galaxy::IGameLogicHost* host) {
    host_ = host;
}

void MatchEngine::set_match_config(
    const galaxy::core::config::MatchmakerConfig& cfg) {
    config_ = cfg;
    LOG_INFO("match") << "match config hot-reloaded: interval="
                      << cfg.interval_sec << "s timeout=" << cfg.timeout_sec
                      << "s expand_interval="
                      << cfg.criteria_expand_interval_sec
                      << "s expand_max_rounds="
                      << cfg.criteria_expand_max_rounds;
}

// ---------------------------------------------------------------------------
// Pool management (section 2.5)
// ---------------------------------------------------------------------------

int MatchEngine::enqueue(int player_id, int required_players,
                         const std::string& match_criteria,
                         const std::vector<uint8_t>& user_match_data) {
    if (match_criteria.size() > kMaxMatchCriteriaSize) {
        return err_code::CriteriaTooLong;
    }
    if (user_match_data.size() > kMaxUserMatchDataSize) {
        return err_code::MatchDataTooLarge;
    }
    if (pool_.find(player_id) != pool_.end()) {
        return err_code::AlreadyInQueue;
    }
    // required_players < 2 falls back to the configured default (section 2.5).
    // Clamp to [2, max_players_limit] so a nonsensical value cannot pin the
    // entry to an un-matchable requirement: validate_match would reject any
    // host match list outside these bounds, but storing an out-of-bounds
    // required_players wastes a pool slot and skews the mode computation
    // (section 2.5: match count must be >= requiredPlayers and <=
    // room.max_players_limit).
    int eff_required = (required_players < 2)
        ? config_.default_required_players
        : required_players;
    if (eff_required < 2) {
        eff_required = 2;
    }
    if (eff_required > room_config_.max_players_limit) {
        eff_required = room_config_.max_players_limit;
    }
    const int64_t now = now_steady_ms();
    MatchEntry entry;
    entry.player_id = player_id;
    entry.required_players = eff_required;
    entry.enter_time_ms = now;
    entry.user_match_data = user_match_data;
    entry.match_criteria = match_criteria;
    entry.expand_round = 0;
    entry.last_expand_ms = now;
    entry.enqueue_seq = ++next_enqueue_seq_;
    pool_[player_id] = entry;
    dispatch_on_match_enqueued(player_id, eff_required, user_match_data,
                               match_criteria);
    return err_code::Success;
}

void MatchEngine::cancel(int player_id) {
    auto it = pool_.find(player_id);
    if (it == pool_.end()) {
        // No-op if the player is not in the pool (section 2.5).
        return;
    }
    pool_.erase(it);
    dispatch_on_match_canceled(player_id, /*reason=*/1);
}

void MatchEngine::on_player_disconnect(int player_id) {
    auto it = pool_.find(player_id);
    if (it == pool_.end()) {
        return;
    }
    pool_.erase(it);
    dispatch_on_match_canceled(player_id, /*reason=*/2);
}

int MatchEngine::get_match_queue_size() const {
    return static_cast<int>(pool_.size());
}

// ---------------------------------------------------------------------------
// Lifecycle (section 2.5 / 2.6)
// ---------------------------------------------------------------------------

void MatchEngine::start() {
    // Idempotent: re-arming via cancel()+expires_after() is safe to repeat.
    running_ = true;
    paused_ = false;
    arm_match_timer();
    arm_expand_timer();
}

void MatchEngine::stop() {
    // Cancel timers, drop the pool. Does NOT fire onMatchCanceled: the shutdown
    // disconnect path handles player notification (section 2.5).
    match_timer_.cancel();
    expand_timer_.cancel();
    running_ = false;
    pool_.clear();
}

void MatchEngine::pause() {
    paused_ = true;
    match_timer_.cancel();
    expand_timer_.cancel();
}

void MatchEngine::resume() {
    if (!running_ || !paused_) {
        return;
    }
    paused_ = false;
    arm_match_timer();
    arm_expand_timer();
}

// ---------------------------------------------------------------------------
// Periodic ticks (section 2.5)
// ---------------------------------------------------------------------------

void MatchEngine::on_match_tick() {
    if (!running_ || paused_) {
        return;
    }
    const int64_t now = now_steady_ms();
    // Timeout sweep (section 2.5 / deferred item 45): entries whose wait has
    // exceeded matchmaker.timeout_sec are removed and fire onMatchCanceled
    // (reason=3). Done before the match-request so timed-out players are not
    // considered for matching this round.
    const int64_t timeout_ms =
        static_cast<int64_t>(config_.timeout_sec) * 1000;
    if (timeout_ms > 0) {
        // Problem 7: collect first, erase all, THEN dispatch. The hook may
        // synchronously call cancelMatch / enqueue, which mutates pool_
        // (erase / rehash); dispatching inside the erase loop would
        // invalidate the iterator.
        std::vector<int> timed_out;
        for (auto it = pool_.begin(); it != pool_.end();) {
            if ((now - it->second.enter_time_ms) > timeout_ms) {
                timed_out.push_back(it->first);
                it = pool_.erase(it);
            } else {
                ++it;
            }
        }
        for (int pid : timed_out) {
            dispatch_on_match_canceled(pid, /*reason=*/3);
        }
    }
    if (pool_.empty()) {
        arm_match_timer();
        return;
    }
    // Snapshot the pool into the host-facing summary struct (section 6.2).
    std::vector<galaxy::MatchEntrySummary> entries;
    entries.reserve(pool_.size());
    for (const auto& kv : pool_) {
        const MatchEntry& e = kv.second;
        galaxy::MatchEntrySummary s;
        s.playerId = e.player_id;
        s.requiredPlayers = e.required_players;
        s.enterTime = e.enter_time_ms;
        s.userMatchData = e.user_match_data;
        s.matchCriteria = e.match_criteria;
        entries.push_back(s);
    }
    // requiredPlayers = mode (majority) of the pool's required_players values
    // (section 2.5); empty pool falls back to the configured default.
    const int required_players = required_players_mode(
        entries, config_.default_required_players);

    std::vector<int> matched =
        dispatch_on_match_request(entries, required_players);
    if (matched.empty()) {
        arm_match_timer();
        return;
    }
    if (!validate_match(matched, required_players)) {
        LOG_WARN("match") << "onMatchRequest returned an invalid match list: "
                          << "size=" << matched.size()
                          << " required=" << required_players
                          << " pool=" << pool_.size();
        arm_match_timer();
        return;
    }
    // Remove the matched players, fire success, form the room (section 2.5).
    for (int id : matched) {
        pool_.erase(id);
    }
    dispatch_on_match_success(matched);
    form_room(matched, required_players);
    arm_match_timer();
}

void MatchEngine::on_expand_tick() {
    if (!running_ || paused_) {
        return;
    }
    // Re-arm even when the pool is empty so the expand timer stays alive for
    // newly-enqueued entries (section 2.5: criteria expansion is a periodic
    // timer). on_match_tick uses the same pattern (arm_match_timer on the
    // empty-pool path). Without this re-arm the timer would die permanently
    // the first time the pool drained between ticks.
    if (pool_.empty()) {
        arm_expand_timer();
        return;
    }
    const int64_t now = now_steady_ms();
    const int64_t expand_interval_ms =
        static_cast<int64_t>(config_.criteria_expand_interval_sec) * 1000;
    // Problem 7: snapshot the candidates before dispatching. Hooks run
    // synchronously (invoke_hook returns `relaxed`), so the pool must not be
    // iterated or hold live references across the dispatch — a hook may
    // call cancelMatch / enqueue, invalidating iterators/references. Results
    // are written back by re-looking up each player id.
    struct ExpandCandidate {
        int player_id = 0;
        std::string criteria;
        int round = 0;
        std::uint64_t enqueue_seq = 0;
    };
    std::vector<ExpandCandidate> candidates;
    for (const auto& kv : pool_) {
        const MatchEntry& e = kv.second;
        if (e.expand_round >= config_.criteria_expand_max_rounds) {
            continue;
        }
        if ((now - e.last_expand_ms) < expand_interval_ms) {
            continue;
        }
        candidates.push_back({e.player_id, e.match_criteria,
                              e.expand_round + 1, e.enqueue_seq});
    }
    for (const auto& c : candidates) {
        std::string relaxed = dispatch_on_match_criteria_expand(
            c.player_id, c.criteria, c.round);
        auto it = pool_.find(c.player_id);
        if (it == pool_.end()) {
            continue;  // cancelled inside the hook; skip write-back
        }
        // The hook may cancel and immediately re-enqueue the same player.
        // The monotonic enqueue generation distinguishes the new entry from
        // the snapshotted one even if both share the same steady millisecond,
        // so the new entry never inherits the old expansion round/relaxed
        // criteria.
        if (it->second.enqueue_seq != c.enqueue_seq) {
            continue;
        }
        if (!relaxed.empty()) {
            it->second.match_criteria = relaxed;
        }
        it->second.expand_round = c.round;
        it->second.last_expand_ms = now;
    }
    arm_expand_timer();
}

// ---------------------------------------------------------------------------
// Timer helpers
// ---------------------------------------------------------------------------

void MatchEngine::arm_match_timer() {
    // cancel() first drops any pending async_wait (Boost v360 no-arg cancel).
    match_timer_.cancel();
    match_timer_.expires_after(std::chrono::seconds(config_.interval_sec));
    // Bind to the global strand: on_match_tick mutates pool_ (global-strand
    // state) and must not run on an arbitrary io_context thread (section 3.1).
    match_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& ec) {
            if (ec) {
                // Cancelled (operation_aborted) or io_context stopping.
                return;
            }
            on_match_tick();
        }));
}

void MatchEngine::arm_expand_timer() {
    expand_timer_.cancel();
    expand_timer_.expires_after(
        std::chrono::seconds(config_.criteria_expand_interval_sec));
    // Bind to the global strand: on_expand_tick mutates pool_ entries (section 3.1).
    expand_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& ec) {
            if (ec) {
                return;
            }
            on_expand_tick();
        }));
}

// ---------------------------------------------------------------------------
// Validation / room formation (section 2.5)
// ---------------------------------------------------------------------------

bool MatchEngine::validate_match(const std::vector<int>& matched,
                                 int required_players) const {
    if (matched.size() < static_cast<std::size_t>(required_players)) {
        return false;
    }
    if (matched.size() >
        static_cast<std::size_t>(room_config_.max_players_limit)) {
        return false;
    }
    // Every id must be in the pool; no duplicates (section 2.5).
    std::unordered_set<int> seen;
    seen.reserve(matched.size());
    for (int id : matched) {
        if (pool_.find(id) == pool_.end()) {
            return false;
        }
        if (!seen.insert(id).second) {
            return false;
        }
    }
    return true;
}

bool MatchEngine::form_room(const std::vector<int>& player_ids,
                            int required_players) {
    (void)required_players;  // matched.size() already validated >= required
    if (room_engine_ == nullptr) {
        LOG_WARN("match") << "form_room: room engine not set, cannot create "
                          << "matchmade room for " << player_ids.size()
                          << " players";
        return false;
    }
    // Create the matchmade room in auto-start mode (section 2.5: "内部标记为
    // 自动开始模式，跳过准备阶段，全员加入后直接推进至 onBeforeGameStart").
    // The owner (player_ids[0]) is seated by create_room; the remaining players
    // are joined below. Seating is posted to the room strand in FIFO order, so
    // the auto-start fires inside the final add_player once the room is full.
    //
    // max_players = exactly the matched player count (section 2.5: "全员加入
    // 后直接推进"). Using max_players_limit here would leave the room never
    // full (e.g. matched=4, limit=10), so the auto-start condition
    // (is_full() in add_player) would never trigger. validate_match already
    // guarantees matched.size() in [required_players, max_players_limit] and
    // required_players >= 2, so create_room's clamp (min 2, max limit) will
    // not truncate this value.
    const int max_players = static_cast<int>(player_ids.size());
    int out_room_id = 0;
    int rc = room_engine_->create_room(
        player_ids[0], "matchmade", max_players,
        /*encrypted=*/false, /*password=*/std::string{},
        /*metadata=*/std::vector<uint8_t>{}, /*label=*/std::string{},
        /*auto_start=*/true, out_room_id);
    if (rc != err_code::Success) {
        LOG_WARN("match") << "form_room: create_room failed rc=" << rc
                          << " for " << player_ids.size() << " players";
        for (int pid : player_ids) {
            dispatch_on_match_canceled(pid, /*reason=*/4);
        }
        return false;
    }
    // Join the remaining players (section 2.5: "全员加入"). join_room validates
    // synchronously (returns the error code) while the seat mutation + enter
    // hook run on the room strand. Problem 8: the seat mutation is async, so
    // the join completion callbacks are awaited; a failure reported by either
    // the sync precheck or the async second check dissolves the room and
    // notifies all matched players (section 2.5: "直接解散该房间并通知所有匹配
    // 成功玩家匹配失败，避免产生无效空房间").
    const int rid = out_room_id;
    auto remaining = std::make_shared<std::size_t>(player_ids.size() - 1);
    auto failed = std::make_shared<bool>(false);
    auto players_copy = std::make_shared<std::vector<int>>(player_ids);
    auto fail_room = [this, rid, failed, players_copy](int rc) {
        if (*failed) {
            return;
        }
        *failed = true;
        LOG_WARN("match") << "form_room: join_room failed rc=" << rc
                          << " in room " << rid
                          << "; dissolving matchmade room";
        room_engine_->dismiss_room(rid);
        for (int pid : *players_copy) {
            dispatch_on_match_canceled(pid, /*reason=*/4);
        }
    };
    for (std::size_t i = 1; i < player_ids.size(); ++i) {
        int jrc = room_engine_->join_room(rid, player_ids[i],
            /*password=*/std::string{},
            [this, rid, remaining, failed, players_copy, fail_room](int jec) {
                if (*failed) {
                    return;
                }
                if (jec != err_code::Success) {
                    fail_room(jec);
                    return;
                }
                if (*remaining > 0) {
                    --(*remaining);
                }
                if (*remaining == 0) {
                    LOG_INFO("match")
                        << "form_room: matchmade room " << rid << " seated "
                        << players_copy->size()
                        << " players (auto-start)";
                }
            });
        if (jrc != err_code::Success) {
            fail_room(jrc);
            return false;
        }
    }
    // Problem 8: log "seat requests issued" instead of claiming the room was
    // already formed; the final seating result is logged from the callbacks.
    LOG_INFO("match") << "form_room: matchmade room " << rid
                      << " created for " << player_ids.size()
                      << " players (seat requests issued, auto-start)";
    return true;
}

// ---------------------------------------------------------------------------
// Hook dispatch (section 6.2)
//
// When the game-logic host is nullptr (e.g. before set_host is wired at
// bootstrap) every hook is a no-op and onMatchRequest returns an empty list,
// so no matches are ever formed. Once the host is set, each dispatch forwards
// to the matching IGameLogicHost virtual with a RuntimeContext built by
// make_match_context (section 6.5).
//
// executionMode mapping (section 6.5):
//   onMatchEnqueued / onMatchRequest / onMatchCriteriaExpand -> "matchmaker"
//   (the matchmaking process: enqueue, request, criteria relaxation)
//   onMatchSuccess / onMatchCanceled -> "match"
//   (a match was resolved: formed or canceled)
// ---------------------------------------------------------------------------

galaxy::RuntimeContext MatchEngine::make_match_context(int player_id,
                                                       const char* mode) const {
    // Section 6.5: server-internal calls use playerId=0; non-connection
    // contexts use sessionId=0. Match ticks are timer-driven (no session), so
    // clientIp/clientPort/roomId are empty/0. serverTime is the system clock
    // (consistent with getServerTime); serverVersion is the framework version.
    galaxy::RuntimeContext ctx;
    ctx.playerId = player_id;
    ctx.sessionId = 0;
    ctx.clientIp = std::string{};
    ctx.clientPort = 0;
    ctx.executionMode = mode;
    ctx.roomId = 0;
    ctx.serverTime = now_system_ms();
    ctx.serverVersion = galaxy::versionString();
    return ctx;
}

void MatchEngine::dispatch_on_match_enqueued(
    int player_id, int required_players,
    const std::vector<uint8_t>& user_match_data,
    const std::string& match_criteria) {
    if (host_ == nullptr) {
        LOG_DEBUG("match") << "onMatchEnqueued (no host): player=" << player_id
                           << " required=" << required_players
                           << " data_len=" << user_match_data.size()
                           << " criteria_len=" << match_criteria.size();
        return;
    }
    core::utils::invoke_hook("match", "onMatchEnqueued", player_id,
        [&] {
            host_->onMatchEnqueued(make_match_context(player_id, "matchmaker"),
                                   player_id, required_players, user_match_data,
                                   match_criteria);
        });
}

std::vector<int> MatchEngine::dispatch_on_match_request(
    const std::vector<galaxy::MatchEntrySummary>& entries,
    int required_players) {
    if (host_ == nullptr) {
        LOG_DEBUG("match") << "onMatchRequest (no host): entries="
                           << entries.size()
                           << " required=" << required_players;
        return {};
    }
    // System-wide tick: no single player (playerId=0 per section 6.5).
    return core::utils::invoke_hook("match", "onMatchRequest", /*player_id=*/0,
        [&] {
            return host_->onMatchRequest(make_match_context(0, "matchmaker"),
                                         entries, required_players);
        });
}

std::string MatchEngine::dispatch_on_match_criteria_expand(
    int player_id, const std::string& current_criteria, int round) {
    if (host_ == nullptr) {
        LOG_DEBUG("match") << "onMatchCriteriaExpand (no host): player="
                           << player_id << " round=" << round
                           << " criteria_len=" << current_criteria.size();
        return {};
    }
    // Per-player hook (section 2.5): the host relaxes THIS player's
    // matchCriteria. The RuntimeContext carries the player's id so the host
    // can identify whose criteria to relax (executionMode="matchmaker").
    return core::utils::invoke_hook("match", "onMatchCriteriaExpand", player_id,
        [&] {
            return host_->onMatchCriteriaExpand(
                make_match_context(player_id, "matchmaker"),
                current_criteria, round);
        });
}

void MatchEngine::dispatch_on_match_canceled(int player_id, int reason) {
    if (host_ == nullptr) {
        LOG_DEBUG("match") << "onMatchCanceled (no host): player=" << player_id
                           << " reason=" << reason;
        return;
    }
    core::utils::invoke_hook("match", "onMatchCanceled", player_id,
        [&] {
            host_->onMatchCanceled(make_match_context(player_id, "match"),
                                   player_id, reason);
        });
}

void MatchEngine::dispatch_on_match_success(const std::vector<int>& player_ids) {
    if (host_ == nullptr) {
        LOG_DEBUG("match") << "onMatchSuccess (no host): players="
                           << player_ids.size();
        return;
    }
    // A match was formed: system-wide context (no single player).
    core::utils::invoke_hook("match", "onMatchSuccess", /*player_id=*/0,
        [&] {
            host_->onMatchSuccess(make_match_context(0, "match"), player_ids);
        });
}

}  // namespace galaxy::match
