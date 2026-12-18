// service/galaxy_service.cpp
//
// GalaxyServiceImpl implementation (section 6.1 of server_design.md).
//
// Delegates to the business engines. Strand contract: every engine method is
// called inline (the caller is responsible for being on the correct strand,
// matching the engine headers' convention). See galaxy_service.hpp for the
// full threading / RuntimeContext bridge / GDPR aggregation notes.
#include "galaxy_service.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#  include <io.h>      // _commit, _fileno
#else
#  include <unistd.h>  // fsync, fileno
#endif

#include <nlohmann/json.hpp>
#include <google/protobuf/message_lite.h>

#include "galaxy_export.h"
#include "galaxy_version.h"
#include "galaxy/IGameLogicHost.h"

// Generated protobuf headers (section 9: build/generated/). account.pb.h
// provides LoginRequest/Response, RegisterRequest/Response, etc. for
// framework business message routing (section 2.1 / 6.3).
#include "framework/account.pb.h"
#include "framework/chat.pb.h"
#include "framework/match.pb.h"
#include "framework/room.pb.h"

#include "account_engine.hpp"
#include "caller_context.hpp"  // thread_local caller-strand bridge (section 6.1)
#include "chat_engine.hpp"
#include "compression.hpp"
#include "concurrency/timer_scheduler.hpp"
#include "db_io_thread.hpp"
#include "frame.hpp"
#include "message_factory.hpp"
#include "protocol_constants.hpp"
#include "session.hpp"
#include "session_manager.hpp"
#include "utils/cron_parser.hpp"
#include "utils/crypto_utils.hpp"
#include "utils/hook_timer.hpp"
#include "utils/platform/platform.hpp"  // steady_now_ms (problem 4)
#include "http_client.hpp"
#include "leaderboard_engine.hpp"
#include "match_engine.hpp"
#include "notification_engine.hpp"
#include "room_engine.hpp"
#include "storage_engine.hpp"
#include "tournament_engine.hpp"

#include "log/logger.hpp"

namespace galaxy {

namespace {
// Logger tag for the service layer.
constexpr const char* kLogTag = "service";

// Maximum RPC response size (section 6.3: "RPC response max 1MB").
constexpr size_t kMaxRpcResponseSize = 1024 * 1024;

// Maximum rpcId length (section 6.3: ASCII string, max 64 bytes).
constexpr size_t kMaxRpcIdLength = 64;

// Before-hook performance thresholds in microseconds (section 6.3: >5ms
// WARNING, >10ms ERROR). These are the STRICTER thresholds specific to the
// onBeforeMessage hook, which runs synchronously on the global strand before
// the message handler and must never block (section 6.3: ">1ms is forbidden").
constexpr int64_t kBeforeHookWarnUs = 5000;
constexpr int64_t kBeforeHookErrorUs = 10000;

// Current system clock time in milliseconds (section 6.5: serverTime uses
// the system clock, consistent with getServerTime).
int64_t currentServerTimeMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Problem 4 (same rule as TournamentEngine): a wall-clock cron target is
// converted into a monotonic steady deadline once; the timer wait is measured
// on steady_clock instead of using a system_clock difference directly.
int64_t steady_deadline_from_wall_ms(int64_t target_wall_ms,
                                     int64_t wall_now_ms) noexcept {
    return galaxy::core::platform::steady_now_ms() +
           (target_wall_ms - wall_now_ms);
}

// Convert StorageEngine's internal StorageObject (galaxy::core::storage::
// StorageObject) to the framework-public StorageObject (galaxy::StorageObject
// from types.h). The two structs have identical fields but live in different
// namespaces by design (the engine is an internal subsystem; types.h is the
// framework-public contract). This field-wise copy is the adapter boundary.
StorageObject toPublicStorageObject(const core::storage::StorageObject& s) {
    StorageObject out;
    out.id = s.id;
    out.collection = s.collection;
    out.key = s.key;
    out.ownerId = s.ownerId;
    out.value = s.value;
    out.permission = s.permission;
    out.version = s.version;
    out.createdAt = s.createdAt;
    out.updatedAt = s.updatedAt;
    return out;
}
}  // namespace

GalaxyServiceImpl::GalaxyServiceImpl(Dependencies deps)
    : deps_(std::move(deps)),
      snapshot_timer_(deps_.session_manager.global_strand()
                          .get_inner_executor().context()) {
    current_context_.serverVersion = versionString();
}

GalaxyServiceImpl::~GalaxyServiceImpl() {
    stop_snapshot_timer();
}

void GalaxyServiceImpl::setCurrentContext(const RuntimeContext& ctx) {
    // Global strand only. serverVersion is always overwritten with the
    // framework's compiled-in version (the caller may not set it).
    current_context_ = ctx;
    current_context_.serverVersion = versionString();
    // Section 6.1: update the thread-local caller-strand bridge so that
    // IGalaxyService methods invoked from a global-strand hook (e.g.
    // business message handlers) know the caller is on the global strand.
    // Room-strand hooks set this via CallerStrandScope in RoomEngine.
    // Problem 15: identity (player_id/session_id) is NOT written here — it
    // is installed by the RAII CallerStrandScope at dispatch entry and
    // restored on exit, so no stale identity can survive a dispatch.
    auto& csi = core::detail::caller_strand_info();
    csi.room_id = ctx.roomId;
    csi.on_room_strand = false;
}

int GalaxyServiceImpl::currentCallerPlayerId() const {
    // Problem 15: read the thread-local caller identity (RAII-scoped around
    // message dispatch), never a strand-global residual.
    return core::detail::caller_strand_info().player_id;
}

void GalaxyServiceImpl::deliverToPlayer(int playerId,
                                        const std::vector<uint8_t>& data) {
    // Share one buffer copy across all sessions of this player.
    deliverBufferToPlayer(
        playerId, std::make_shared<std::vector<uint8_t>>(data));
}

void GalaxyServiceImpl::deliverBufferToPlayer(
    int playerId, const std::shared_ptr<std::vector<uint8_t>>& buf) {
    // Global strand only. find_sessions_by_player returns all live sessions
    // for the player (O(1) index lookup, typically one under single-end-
    // login). Each Session::send is thread-safe (locks weak_ptr, posts to IO
    // strand). No per-recipient buffer copy (problem 11).
    auto sessions = deps_.session_manager.find_sessions_by_player(playerId);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == core::net::Session::Phase::kClosed) continue;
        s->send(buf);
    }
}

// ---- Basic communication ----

void GalaxyServiceImpl::sendMessage(int playerId,
                                    const std::vector<uint8_t>& data) {
    deliverToPlayer(playerId, data);
}

void GalaxyServiceImpl::broadcastRoom(int roomId,
                                      const std::vector<uint8_t>& data) {
    auto players = deps_.room.get_room_players(roomId);
    if (players.empty()) {
        LOG_WARN(kLogTag) << "broadcastRoom: room " << roomId
                          << " absent or empty; no-op";
        return;
    }
    auto buf = std::make_shared<std::vector<uint8_t>>(data);
    for (int pid : players) {
        deliverBufferToPlayer(pid, buf);
    }
}

void GalaxyServiceImpl::broadcastRoom(int roomId, int excludePlayerId,
                                      const std::vector<uint8_t>& data) {
    auto players = deps_.room.get_room_players(roomId);
    if (players.empty()) {
        LOG_WARN(kLogTag) << "broadcastRoom(exclude): room " << roomId
                          << " absent or empty; no-op";
        return;
    }
    auto buf = std::make_shared<std::vector<uint8_t>>(data);
    for (int pid : players) {
        if (pid == excludePlayerId) continue;
        deliverBufferToPlayer(pid, buf);
    }
}

void GalaxyServiceImpl::broadcastRoom(int roomId,
                                      const std::vector<int>& playerIds,
                                      const std::vector<uint8_t>& data) {
    // roomId is informational here (the explicit playerIds list is the delivery
    // target); reserved for future room-strand routing optimization.
    (void)roomId;
    auto buf = std::make_shared<std::vector<uint8_t>>(data);
    for (int pid : playerIds) {
        deliverBufferToPlayer(pid, buf);
    }
}

void GalaxyServiceImpl::broadcastGlobal(const std::vector<uint8_t>& data) {
    // Every online player is seated in the world room (id=0) via
    // RoomEngine::join_world at login (wired in server_bootstrap's
    // onPlayerLoaded hook). get_room_players deliberately returns empty for
    // the world room (is_world() guard), so we use the dedicated
    // get_world_room_players accessor to enumerate all online players.
    // If the world room does not exist or has no players, this is a no-op.
    auto players = deps_.room.get_world_room_players();
    if (players.empty()) {
        return;
    }
    auto buf = std::make_shared<std::vector<uint8_t>>(data);
    for (int pid : players) {
        deliverBufferToPlayer(pid, buf);
    }
}

// ---- Timers ----

uint64_t GalaxyServiceImpl::startTimer(int roomId, int ms, bool repeat) {
    // IGalaxyService does not expose a timer callback; timers always fire the
    // IGameLogicHost::onTimer hook (section 6.2). The timer callback runs on
    // io_context[0]; we route the hook invocation to the correct strand:
    //   * roomId > 0: room strand (section 6.2 line 471: "when room-bound,
    //     on the room strand"). If the room has been dissolved, the callback is silently
    //     dropped (the timer should have been cancelled by cancelRoomTimers).
    //   * roomId <= 0: global strand (section 6.2: global timers on global
    //     strand).
    // Section 6.2: ctx.playerId is the player who created the timer; for
    // server-internal timers (roomId=0 caller) playerId=0.

    // Section 6.1: validate roomId for room-bound timers. Spec L694:
    // "0 表示创建失败（定时器总数超限或 roomId 无效）". An invalid roomId
    // (room does not exist) returns 0 immediately. Global timers (roomId<=0)
    // skip this check.
    if (roomId > 0) {
        if (deps_.room.get_room_owner(roomId) < 0) {
            LOG_WARN(kLogTag) << "startTimer: room " << roomId
                              << " does not exist (invalid roomId)";
            return 0;
        }
    }

    int creator = currentCallerPlayerId();
    auto weakToken = std::weak_ptr<void>(http_lifetime_token_);
    return deps_.timer_scheduler.startTimer(
        roomId, ms, repeat,
        [this, weakToken, creator, roomId](std::uint64_t timerId) {
            auto buildAndFire = [weakToken, creator, roomId, timerId, this]() {
                auto lock = weakToken.lock();
                if (!lock) {
                    return;  // service destroyed; drop silently
                }
                // Problem 15: timer callbacks do not pass through
                // dispatch_business_message; install the scope here so the
                // caller identity is the system context (0/0). Room-bound
                // timers keep room_id + on_room_strand=true for httpRequest
                // strand affinity, only the identity fields are cleared.
                core::detail::CallerStrandScope scope(
                    roomId > 0 ? roomId : 0, roomId > 0, 0, 0);
                if (host_ == nullptr) {
                    LOG_DEBUG(kLogTag) << "onTimer (no host): timer="
                                       << timerId << " creator=" << creator
                                       << " room=" << roomId;
                    return;
                }
                RuntimeContext ctx;
                ctx.playerId = creator;
                ctx.sessionId = 0;
                ctx.clientIp = std::string{};
                ctx.clientPort = 0;
                ctx.executionMode = "timer";
                ctx.roomId = roomId;
                ctx.serverTime = currentServerTimeMs();
                ctx.serverVersion = galaxy::versionString();
                core::utils::HookTimer timer(kLogTag, "onTimer", creator);
                host_->onTimer(ctx, timerId);
            };
            if (roomId > 0) {
                // Room-bound timer: fire on the room strand (section 6.2).
                // If the room is gone, post_to_room_strand returns false and
                // the callback is dropped.
                deps_.room.post_to_room_strand(roomId, std::move(buildAndFire));
            } else {
                // Global timer: fire on the global strand.
                deps_.session_manager.post_to_global_strand(std::move(buildAndFire));
            }
        });
}

void GalaxyServiceImpl::cancelTimer(uint64_t timerId) {
    deps_.timer_scheduler.cancelTimer(timerId);
}

uint64_t GalaxyServiceImpl::scheduleCronJob(const std::string& cronExpr) {
    // TimerScheduler has no native cron primitive (deferred item, section 6.1
    // note). A cron job is composed as: compute next fire time via
    // cron_parser::get_next_cron_time, schedule a one-shot startTimer, and
    // re-arm on expiry.
    int64_t nowMs = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    int64_t nextMs = core::utils::get_next_cron_time(cronExpr, nowMs);
    if (nextMs <= 0) {
        LOG_WARN(kLogTag) << "scheduleCronJob: invalid cron expression '"
                          << cronExpr << "'";
        return 0;
    }
    // Problem 3/4: 64-bit delay (legal annual cron delays must not be
    // truncated to 32-bit), measured from a monotonic steady deadline derived
    // from the wall-clock cron target. A negative delay is defensive-only
    // (get_next_cron_time returns a time strictly after now); log WARNING and
    // abort the chain instead of clamping to 0 (which caused an immediate-
    // fire storm).
    const int64_t deadlineMs =
        steady_deadline_from_wall_ms(nextMs, nowMs);
    const int64_t delayMs =
        deadlineMs - galaxy::core::platform::steady_now_ms();
    if (delayMs < 0) {
        LOG_WARN(kLogTag) << "scheduleCronJob: negative delay " << delayMs
                          << "ms for cron '" << cronExpr
                          << "', aborting";
        return 0;
    }

    // Cron state: tracks the cancelled flag and the current arm's timer id so
    // that cancelCronJob can cancel the *live* arm (not the expired first
    // arm). The state is shared between the re-arm lambda and cancelCronJob.
    auto state = std::make_shared<CronState>();
    auto weakToken = std::weak_ptr<void>(http_lifetime_token_);
    auto exprHolder = std::make_shared<std::string>(cronExpr);
    auto arm = std::make_shared<std::function<void(std::uint64_t)>>();
    *arm = [this, weakToken, exprHolder, arm, state,
            timer_scheduler = &deps_.timer_scheduler](
              std::uint64_t /*prevId*/) {
        // Check if the cron was cancelled before firing.
        if (state->cancelled.load(std::memory_order_acquire)) {
            return;
        }
        // Fire onCronJob on the global strand (section 6.2: the hook runs
        // strand-safe; the timer callback runs on io_context[0]).
        // ★回传**对外稳定**的 jobId（首次 arm id），不是当前 arm id：
        //   重挂时 current_arm_id 会换成新 timer id，若回传它，插件按
        //   scheduleCronJob 返回值比对就会从第二次触发起全部失配。
        std::uint64_t jobId = state->job_id.load(
            std::memory_order_relaxed);
        deps_.session_manager.post_to_global_strand(
            [weakToken, jobId, this]() {
                auto lock = weakToken.lock();
                if (!lock) {
                    return;  // service destroyed; drop silently
                }
                // Problem 15: cron runs in the system context (identity 0/0)
                // on the global strand.
                core::detail::CallerStrandScope scope(0, false, 0, 0);
                if (host_ == nullptr) {
                    LOG_DEBUG(kLogTag) << "onCronJob (no host): job=" << jobId;
                    return;
                }
                RuntimeContext ctx;
                ctx.playerId = 0;  // server-internal cron
                ctx.sessionId = 0;
                ctx.clientIp = std::string{};
                ctx.clientPort = 0;
                ctx.executionMode = "cron";
                ctx.roomId = 0;
                ctx.serverTime = currentServerTimeMs();
                ctx.serverVersion = galaxy::versionString();
                core::utils::HookTimer timer(kLogTag, "onCronJob");
                host_->onCronJob(ctx, jobId);
            });
        // Check cancelled again before re-arming (cancel may have happened
        // between the fire and here).
        if (state->cancelled.load(std::memory_order_acquire)) {
            return;
        }
        // Re-arm for the next fire time.
        int64_t now = static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        int64_t next = core::utils::get_next_cron_time(*exprHolder, now);
        if (next <= 0) {
            // Expression stopped matching (e.g. impossible date); stop the chain.
            LOG_WARN(kLogTag) << "cron job ended: no next fire time for '"
                              << *exprHolder << "'";
            return;
        }
        // Problem 3/4: 64-bit delay measured from a steady deadline derived
        // from the wall-clock cron target; negative delay logs WARNING and
        // stops the chain rather than clamping to 0.
        const int64_t deadline =
            steady_deadline_from_wall_ms(next, now);
        const int64_t delay =
            deadline - galaxy::core::platform::steady_now_ms();
        if (delay < 0) {
            LOG_WARN(kLogTag) << "cron job stopped: negative delay " << delay
                              << "ms for '" << *exprHolder << "'";
            return;
        }
        std::uint64_t newArmId = timer_scheduler->startTimer(
            -1, delay, false, *arm);
        state->current_arm_id.store(newArmId, std::memory_order_release);
        // Double-check: cancel may have arrived between the check above and
        // the startTimer call. If so, cancel the just-created arm.
        if (state->cancelled.load(std::memory_order_acquire)) {
            timer_scheduler->cancelTimer(newArmId);
        }
    };

    // First arm: one-shot timer for the first fire time.
    uint64_t jobId = deps_.timer_scheduler.startTimer(-1, delayMs, false, *arm);
    if (jobId == 0) {
        LOG_WARN(kLogTag) << "scheduleCronJob: timer limit exceeded";
        return 0;
    }
    state->current_arm_id.store(jobId, std::memory_order_release);
    state->job_id.store(jobId, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(cron_mutex_);
        cron_jobs_[jobId] = state;
    }
    return jobId;
}

void GalaxyServiceImpl::cancelCronJob(uint64_t jobId) {
    // Set the cancelled flag and cancel the current live arm. The flag stops
    // the self-rescheduling chain; canceling the arm prevents the next fire.
    std::shared_ptr<CronState> state;
    {
        std::lock_guard<std::mutex> lock(cron_mutex_);
        auto it = cron_jobs_.find(jobId);
        if (it == cron_jobs_.end()) {
            return;  // unknown jobId: silently ignored
        }
        state = it->second;
        cron_jobs_.erase(it);
    }
    state->cancelled.store(true, std::memory_order_release);
    std::uint64_t armId = state->current_arm_id.load(
        std::memory_order_acquire);
    if (armId != 0) {
        deps_.timer_scheduler.cancelTimer(armId);
    }
}

// ---- Room control ----

void GalaxyServiceImpl::endGame(int roomId, const std::vector<uint8_t>& resultData) {
    deps_.room.end_game(roomId, resultData);
}

int GalaxyServiceImpl::startGame(int playerId) {
    // Section 2.2: owner-initiated game start. RoomEngine::start_game resolves
    // the caller's room via the player->room mapping and enforces owner-only +
    // PREPARING-phase + full-and-all-ready preconditions, then posts the actual
    // state transition onto the room strand (where onBeforeGameStart / onGameStart
    // fire). The err_code is returned to the caller so plugins can distinguish
    // NotOwner / NotInRoom / NotReadyToStart / GameInProgress.
    return deps_.room.start_game(playerId);
}

void GalaxyServiceImpl::kickPlayerFromRoom(int roomId, int playerId, int reason) {
    // kickerId comes from the current caller identity (section 6.2: "kickerId
    // is taken from RuntimeContext.playerId"). RoomEngine::kick requires the
    // owner; if the caller is not the owner, RoomEngine returns an error code
    // which we log as a void-API no-op (section 6.1).
    int kicker = currentCallerPlayerId();
    // Problem 15: no longer discard the caller-supplied roomId — validate it
    // against the target's actual room. A mismatch is rejected with a
    // WARNING instead of kicking a player in a different room.
    const int actual_room = deps_.room.get_player_room_id(playerId);
    if (roomId != actual_room) {
        LOG_WARN(kLogTag) << "kickPlayerFromRoom: room=" << roomId
                          << " does not match player=" << playerId
                          << " current room=" << actual_room << " (rejected)";
        return;
    }
    int rc = deps_.room.kick(kicker, playerId, reason);
    if (rc != 0) {
        LOG_WARN(kLogTag) << "kickPlayerFromRoom: room=" << roomId
                          << " player=" << playerId << " kicker=" << kicker
                          << " reason=" << reason << " rc=" << rc << " (no-op)";
    }
}

void GalaxyServiceImpl::dismissRoom(int roomId, int reason) {
    // Section 6.1: dismissRoom(roomId, reason). RoomEngine::dismiss_room does
    // not take a reason (onRoomDestroyed hook receives only roomId per
    // IGameLogicHost.h), so we log the reason here for audit trail purposes.
    LOG_INFO(kLogTag) << "dismissRoom: room=" << roomId
                      << " reason=" << reason;
    deps_.room.dismiss_room(roomId);
}

void GalaxyServiceImpl::lockRoom(int roomId) {
    deps_.room.lock_room(roomId);
}

void GalaxyServiceImpl::unlockRoom(int roomId) {
    deps_.room.unlock_room(roomId);
}

void GalaxyServiceImpl::setRoomMetadata(int roomId, const std::vector<uint8_t>& metadata) {
    deps_.room.set_room_metadata(roomId, metadata);
}

void GalaxyServiceImpl::setRoomLabel(int roomId, const std::string& label) {
    deps_.room.set_room_label(roomId, label);
}

bool GalaxyServiceImpl::isPlayerConnectedInRoom(int roomId, int playerId) {
    return deps_.room.is_player_connected_in_room(roomId, playerId);
}

void GalaxyServiceImpl::disconnectPlayer(int playerId) {
    // Global strand only. Close every live session for the player with kKicked.
    // Session::close sets the disconnect reason (first-writer-wins, so the
    // kKicked reason is preserved against later heartbeat-timeout scans) and
    // closes the underlying connection.
    auto sessions = deps_.session_manager.find_sessions_by_player(playerId);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == core::net::Session::Phase::kClosed) continue;
        s->close(core::net::Session::DisconnectReason::kKicked);
    }
}

// ---- Match control ----

void GalaxyServiceImpl::cancelMatch(int playerId) {
    deps_.match.cancel(playerId);
}

int GalaxyServiceImpl::getMatchQueueSize() {
    return deps_.match.get_match_queue_size();
}

// ---- Leaderboard ----

void GalaxyServiceImpl::createLeaderboard(const std::string& name, int maxSize,
                                          const std::string& sortOrder,
                                          const std::string& resetSchedule) {
    deps_.leaderboard.createLeaderboard(name, maxSize, sortOrder, resetSchedule);
}

void GalaxyServiceImpl::deleteLeaderboard(const std::string& name) {
    deps_.leaderboard.deleteLeaderboard(name);
}

void GalaxyServiceImpl::incrementScore(const std::string& name, int playerId,
                                       int64_t delta,
                                       const std::vector<uint8_t>& metadata) {
    deps_.leaderboard.incrementScore(name, playerId, delta, metadata);
}

void GalaxyServiceImpl::updateScore(const std::string& name, int playerId,
                                    int64_t score,
                                    const std::vector<uint8_t>& metadata) {
    deps_.leaderboard.updateScore(name, playerId, score, metadata);
}

bool GalaxyServiceImpl::getScore(const std::string& name, int playerId,
                                 int64_t& outScore) {
    return deps_.leaderboard.getScore(name, playerId, outScore);
}

int GalaxyServiceImpl::getRank(const std::string& name, int playerId) {
    return deps_.leaderboard.getRank(name, playerId);
}

std::vector<std::pair<int, int64_t>>
GalaxyServiceImpl::getTopPlayers(const std::string& name, int count) {
    return deps_.leaderboard.getTopPlayers(name, count);
}

std::vector<std::pair<int, int64_t>>
GalaxyServiceImpl::getSurroundingPlayers(const std::string& name, int playerId,
                                         int count) {
    return deps_.leaderboard.getSurroundingPlayers(name, playerId, count);
}

std::vector<std::pair<int, int64_t>>
GalaxyServiceImpl::getLeaderboardPage(const std::string& name, int offset,
                                      int count) {
    return deps_.leaderboard.getLeaderboardPage(name, offset, count);
}

std::vector<int64_t>
GalaxyServiceImpl::getScoresBatch(const std::string& name,
                                  const std::vector<int>& playerIds) {
    return deps_.leaderboard.getScoresBatch(name, playerIds);
}

std::vector<int>
GalaxyServiceImpl::getRanksBatch(const std::string& name,
                                 const std::vector<int>& playerIds) {
    return deps_.leaderboard.getRanksBatch(name, playerIds);
}

int GalaxyServiceImpl::getLeaderboardSize(const std::string& name) {
    return deps_.leaderboard.getLeaderboardSize(name);
}

std::vector<std::string> GalaxyServiceImpl::listLeaderboards() {
    return deps_.leaderboard.listLeaderboards();
}

void GalaxyServiceImpl::removePlayerFromLeaderboard(const std::string& name,
                                                    int playerId) {
    deps_.leaderboard.removePlayerFromLeaderboard(name, playerId);
}

void GalaxyServiceImpl::clearLeaderboard(const std::string& name) {
    deps_.leaderboard.clearLeaderboard(name);
}

void GalaxyServiceImpl::saveLeaderboardSnapshot() {
    // Section 2.3: serialize on the global strand, then post the buffer to
    // db_io for disk write (temp-file + fsync + atomic rename). The snapshot
    // path comes from the leaderboard config.
    auto snapshot = deps_.leaderboard.serializeSnapshot();
    if (snapshot.empty()) {
        LOG_WARN(kLogTag) << "saveLeaderboardSnapshot: empty snapshot";
        return;
    }
    std::string path = deps_.leaderboard_snapshot_path;
    if (path.empty()) {
        LOG_WARN(kLogTag) << "saveLeaderboardSnapshot: snapshot_path is empty";
        return;
    }
    // Capture by value: the task runs on db_io and may outlive the caller's
    // stack. The snapshot vector is moved into the lambda.
    auto result = deps_.db_io.post(galaxy::core::db::DbTaskType::ImmediateSave,
        [path = std::move(path), data = std::move(snapshot)](
            galaxy::core::db::Database&) {
            namespace fs = std::filesystem;
            fs::path tmp = fs::path(path).concat(".tmp");
            std::FILE* fp = std::fopen(tmp.string().c_str(), "wb");
            if (!fp) {
                LOG_ERROR("leaderboard")
                    << "saveLeaderboardSnapshot write failed: " << tmp.string();
                return;
            }
            size_t written = std::fwrite(data.data(), 1, data.size(), fp);
            std::fflush(fp);
#if defined(_WIN32)
            ::_commit(_fileno(fp));
#else
            ::fsync(::fileno(fp));
#endif
            std::fclose(fp);
            if (written != data.size()) {
                // Partial write (e.g. disk full): do NOT rename — the temp
                // file is incomplete and renaming would corrupt the snapshot.
                LOG_ERROR("leaderboard")
                    << "saveLeaderboardSnapshot partial write: "
                    << written << "/" << data.size() << " bytes";
                std::error_code rm_ec;
                fs::remove(tmp, rm_ec);
                return;
            }
            std::error_code ec;
            fs::rename(tmp, path, ec);
            if (ec) {
                LOG_ERROR("leaderboard")
                    << "saveLeaderboardSnapshot rename failed: " << ec.message();
            } else {
                LOG_INFO("leaderboard")
                    << "leaderboard snapshot saved (" << data.size()
                    << " bytes)";
            }
        });
    if (result != galaxy::core::db::PostResult::Accepted) {
        LOG_ERROR(kLogTag) << "saveLeaderboardSnapshot: db_io post failed ("
                           << static_cast<int>(result)
                           << "); snapshot not persisted";
    }
}

// ---- Periodic snapshot timer (section 2.3: "periodic async snapshot as a crash backstop") ----

void GalaxyServiceImpl::start_snapshot_timer() {
    if (snapshot_timer_running_) return;
    if (deps_.snapshot_interval_sec <= 0) return;
    snapshot_timer_running_ = true;
    auto& gs = deps_.session_manager.global_strand();
    snapshot_timer_.expires_after(
        std::chrono::seconds(deps_.snapshot_interval_sec));
    snapshot_timer_.async_wait(
        boost::asio::bind_executor(gs,
        [this](const boost::system::error_code& ec) {
            on_snapshot_timer(ec);
        }));
}

void GalaxyServiceImpl::stop_snapshot_timer() {
    snapshot_timer_running_ = false;
    try {
        snapshot_timer_.cancel();
    } catch (...) {
        // Ignore: best-effort during shutdown.
    }
}

void GalaxyServiceImpl::on_snapshot_timer(const boost::system::error_code& ec) {
    if (ec) {
        // Cancelled (stop_snapshot_timer / shutdown).
        return;
    }
    if (!snapshot_timer_running_) return;
    saveLeaderboardSnapshot();
    auto& gs = deps_.session_manager.global_strand();
    snapshot_timer_.expires_after(
        std::chrono::seconds(deps_.snapshot_interval_sec));
    snapshot_timer_.async_wait(
        boost::asio::bind_executor(gs,
        [this](const boost::system::error_code& e) {
            on_snapshot_timer(e);
        }));
}

// ---- Room info queries ----

std::vector<int> GalaxyServiceImpl::getRoomPlayers(int roomId) {
    return deps_.room.get_room_players(roomId);
}

int GalaxyServiceImpl::getRoomOwner(int roomId) {
    return deps_.room.get_room_owner(roomId);
}

int GalaxyServiceImpl::getRoomPlayerCount(int roomId) {
    return deps_.room.get_room_player_count(roomId);
}

std::vector<uint8_t> GalaxyServiceImpl::getRoomMetadata(int roomId) {
    return deps_.room.get_room_metadata(roomId);
}

std::string GalaxyServiceImpl::getRoomLabel(int roomId) {
    return deps_.room.get_room_label(roomId);
}

std::vector<RoomSummary>
GalaxyServiceImpl::getRoomList(const std::string& label, int minSize,
                               int maxSize, int limit) {
    return deps_.room.get_room_list(label, minSize, maxSize, limit);
}

// ---- Player info queries ----

int GalaxyServiceImpl::getPlayerRoomId(int playerId) {
    return deps_.room.get_player_room_id(playerId);
}

std::string GalaxyServiceImpl::getPlayerIp(int playerId) {
    auto sessions = deps_.session_manager.find_sessions_by_player(playerId);
    for (auto& s : sessions) {
        if (s && s->phase() != core::net::Session::Phase::kClosed) {
            return s->client_ip();
        }
    }
    return {};
}

bool GalaxyServiceImpl::isPlayerOnline(int playerId) {
    auto sessions = deps_.session_manager.find_sessions_by_player(playerId);
    for (auto& s : sessions) {
        if (s && s->phase() != core::net::Session::Phase::kClosed) {
            return true;
        }
    }
    return false;
}

int64_t GalaxyServiceImpl::getServerTime() {
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

// ---- Serialization ----

std::shared_ptr<google::protobuf::MessageLite>
GalaxyServiceImpl::decodeMessage(int msgId, const std::string& /*protoName*/,
                                 const std::vector<uint8_t>& data) {
    // MessageFactory::parse looks up by msgId (section 4.3). protoName is
    // currently unused — the factory's registry maps msgId -> creator. Batch 3
    // (message registration mechanism) may add a protoName-based lookup; until
    // then we delegate to the msgId-based parse.
    if (data.empty()) {
        return nullptr;
    }
    return deps_.message_factory.parse(
        static_cast<uint16_t>(msgId), data.data(), data.size());
}

std::vector<uint8_t>
GalaxyServiceImpl::encodeMessage(const std::string& /*protoName*/,
                                 const google::protobuf::MessageLite& msg) {
    // protoName is unused: serialization does not need the name (the caller
    // already has the message object). Batch 3 may use protoName for a type
    // registry if needed.
    return core::net::MessageFactory::serialize(msg);
}

// ---- Player data management ----
//
// Section 5.1 / 6.1: markDirty / savePlayerData / batchSavePlayers are
// documented as "global strand or room strand" (IGalaxyService.h). The
// AccountEngine's dirty queue and online_players_ map are global-strand-
// protected (section 5.1: "dirty queue add/remove/iterate must all execute
// serially on the main thread strand"). When called from a room strand we
// post onto the global strand to avoid a data race; when already on the
// global strand we execute inline (no extra post overhead).

void GalaxyServiceImpl::markDirty(int playerId) {
    auto& gs = deps_.session_manager.global_strand();
    if (gs.running_in_this_thread()) {
        deps_.account.mark_dirty(playerId);
    } else {
        deps_.session_manager.post_to_global_strand(
            [this, playerId]() { deps_.account.mark_dirty(playerId); });
    }
}

void GalaxyServiceImpl::savePlayerData(int playerId) {
    auto& gs = deps_.session_manager.global_strand();
    if (gs.running_in_this_thread()) {
        deps_.account.save_player_data_async(playerId);
    } else {
        deps_.session_manager.post_to_global_strand(
            [this, playerId]() { deps_.account.save_player_data_async(playerId); });
    }
}

void GalaxyServiceImpl::batchSavePlayers(const std::vector<int>& playerIds) {
    auto& gs = deps_.session_manager.global_strand();
    if (gs.running_in_this_thread()) {
        for (int pid : playerIds) {
            deps_.account.mark_dirty(pid);
        }
        deps_.account.flush_dirty_players();
    } else {
        auto ids = std::make_shared<std::vector<int>>(playerIds);
        deps_.session_manager.post_to_global_strand(
            [this, ids]() {
                for (int pid : *ids) {
                    deps_.account.mark_dirty(pid);
                }
                deps_.account.flush_dirty_players();
            });
    }
}

// ---- Player profile ----

void GalaxyServiceImpl::updateProfile(int playerId, const std::string& displayName,
                                      const std::string& avatarUrl,
                                      const std::string& language,
                                      const std::string& metadata) {
    deps_.account.update_profile(playerId, displayName, avatarUrl, language,
                                 metadata);
}

PlayerProfile GalaxyServiceImpl::getPlayerProfile(int playerId) {
    return deps_.account.get_player_profile(playerId);
}

// ---- Currency wallet ----

std::string GalaxyServiceImpl::getWallet(int playerId) {
    return deps_.account.get_wallet(playerId);
}

bool GalaxyServiceImpl::updateWallet(int playerId, const std::string& currency,
                                     int64_t amount, const std::string& op) {
    // AccountEngine returns 0 on success, non-zero error code otherwise.
    int rc = deps_.account.update_wallet(playerId, currency, amount, op);
    return rc == 0;
}

bool GalaxyServiceImpl::batchUpdateWallet(const std::vector<int>& playerIds,
                                          const std::string& currency,
                                          int64_t amount, const std::string& op) {
    int rc = deps_.account.batch_update_wallet(playerIds, currency, amount, op);
    return rc == 0;
}

int GalaxyServiceImpl::purchaseItem(int playerId, const std::string& itemId,
                                    int64_t price, const std::string& currency,
                                    int64_t expectedVersion) {
    return deps_.account.purchase_item(playerId, itemId, price, currency,
                                       expectedVersion);
}

// ---- Session management ----

std::vector<SessionInfo>
GalaxyServiceImpl::getActiveSessions(int playerId) {
    return deps_.account.get_active_sessions(playerId);
}

bool GalaxyServiceImpl::revokeSession(int playerId,
                                      const std::string& tokenHash) {
    // Item 41: precise revocation. AccountEngine::revoke_session now returns
    // false when no live session is bound to this exact token hash (e.g. the
    // token was already revoked, or the session is gone). Propagate the result
    // so the host can distinguish "accepted + kicked" from "no-op" (section
    // 6.2: revokeSession returns false if the session is absent).
    return deps_.account.revoke_session(playerId, tokenHash);
}

// ---- Notification system ----

void GalaxyServiceImpl::sendNotification(int playerId, int code,
                                         const std::string& content,
                                         bool persistent) {
    // Problem 18: in a player context (business handler / RPC) the sender is
    // the caller playerId; system/cron/timer/room-strand contexts (0) map to
    // the system sender -1.
    const int caller = currentCallerPlayerId();
    const int sender_id = (caller == 0) ? -1 : caller;
    deps_.notification.send_notification(playerId, code, content, persistent,
                                         sender_id);
}

void GalaxyServiceImpl::sendNotificationBatch(const std::vector<int>& playerIds,
                                              int code,
                                              const std::string& content,
                                              bool persistent) {
    const int caller = currentCallerPlayerId();
    const int sender_id = (caller == 0) ? -1 : caller;
    deps_.notification.send_notification_batch(playerIds, code, content,
                                               persistent, sender_id);
}

std::vector<Notification>
GalaxyServiceImpl::getNotifications(int playerId, int64_t cursor, int limit) {
    return deps_.notification.get_notifications(playerId, cursor, limit);
}

void GalaxyServiceImpl::markNotificationsRead(
    int playerId, const std::vector<int64_t>& notificationIds) {
    deps_.notification.mark_notifications_read(playerId, notificationIds);
}

void GalaxyServiceImpl::deleteNotifications(int playerId, int64_t beforeTime) {
    deps_.notification.delete_notifications(playerId, beforeTime);
}

// ---- Chat channels ----

void GalaxyServiceImpl::joinChannel(const std::string& channelId) {
    int pid = currentCallerPlayerId();
    if (pid == 0) {
        LOG_WARN(kLogTag) << "joinChannel: no caller context (playerId=0); no-op";
        return;
    }
    deps_.chat.join_channel(pid, channelId);
}

void GalaxyServiceImpl::leaveChannel(const std::string& channelId) {
    int pid = currentCallerPlayerId();
    if (pid == 0) {
        LOG_WARN(kLogTag) << "leaveChannel: no caller context (playerId=0); no-op";
        return;
    }
    deps_.chat.leave_channel(pid, channelId);
}

void GalaxyServiceImpl::sendChannelMessage(const std::string& channelId,
                                           const std::string& message) {
    int pid = currentCallerPlayerId();
    if (pid == 0) {
        LOG_WARN(kLogTag)
            << "sendChannelMessage: no caller context (playerId=0); no-op";
        return;
    }
    deps_.chat.send_channel_message(pid, channelId, message);
}

std::vector<ChatMessage>
GalaxyServiceImpl::getChannelHistory(const std::string& channelId,
                                     int64_t beforeTime, int count) {
    return deps_.chat.get_channel_history(channelId, beforeTime, count);
}

// ---- Tournament ----

std::string
GalaxyServiceImpl::createTournament(const TournamentConfig& config) {
    return deps_.tournament.create_tournament(config);
}

void GalaxyServiceImpl::cancelTournament(const std::string& tournamentId) {
    deps_.tournament.cancel_tournament(tournamentId);
}

void GalaxyServiceImpl::joinTournament(const std::string& tournamentId) {
    int pid = currentCallerPlayerId();
    if (pid == 0) {
        LOG_WARN(kLogTag)
            << "joinTournament: no caller context (playerId=0); no-op";
        return;
    }
    // The SDK API is void, but the engine returns a 6100-range error code
    // (6101 NotFound / 6103 Full). Log non-zero codes so blackbox tests can
    // verify rejection behaviour via the server log.
    int err = deps_.tournament.join_tournament(tournamentId, pid);
    if (err != 0) {
        LOG_WARN(kLogTag) << "joinTournament err=" << err
                          << " tournament=" << tournamentId
                          << " player=" << pid;
    }
}

void GalaxyServiceImpl::submitTournamentScore(const std::string& tournamentId,
                                              int playerId, int64_t score,
                                              const std::vector<uint8_t>& metadata) {
    // The SDK API is void, but the engine returns a 6100-range error code
    // (6101 NotFound / 6102 NotActive / 6104 AttemptLimit / 6105 NotJoined).
    // Log non-zero codes so blackbox tests can verify rejection behaviour.
    int err = deps_.tournament.submit_tournament_score(tournamentId, playerId,
                                                       score, metadata);
    if (err != 0) {
        LOG_WARN(kLogTag) << "submitTournamentScore err=" << err
                          << " tournament=" << tournamentId
                          << " player=" << playerId;
    }
}

TournamentInfo
GalaxyServiceImpl::getTournamentInfo(const std::string& tournamentId) {
    return deps_.tournament.get_tournament_info(tournamentId);
}

std::vector<TournamentInfo>
GalaxyServiceImpl::getTournamentList(int status) {
    return deps_.tournament.get_tournament_list(status);
}

// ---- Storage engine ----
// Deferred item 25: caller playerId extracted from RuntimeContext and passed
// to StorageEngine's caller_player_id (used for permission checks).

bool GalaxyServiceImpl::writeStorageObject(const std::string& collection,
                                           const std::string& key,
                                           const std::vector<uint8_t>& value,
                                           int permission,
                                           int64_t expectedVersion) {
    int caller = currentCallerPlayerId();
    if (caller == 0) {
        LOG_WARN(kLogTag)
            << "writeStorageObject: no caller context (playerId=0); rejected";
        return false;
    }
    return deps_.storage.writeStorageObject(caller, collection, key, value,
                                            permission, expectedVersion);
}

bool GalaxyServiceImpl::readStorageObject(const std::string& collection,
                                          int ownerId, const std::string& key,
                                          std::vector<uint8_t>& outValue) {
    // Section 6.5: readStorageObject is callable without a player context
    // (server-internal reads for stats / archival). When no context is set
    // (caller==0) we pass 0 to the engine; its permission check allows only
    // PUBLIC_READ (permission >= 2) objects, so private objects remain
    // protected. With a context the caller's playerId is used and the full
    // permission model applies (owner or PUBLIC_READ).
    int caller = currentCallerPlayerId();
    return deps_.storage.readStorageObject(caller, collection, ownerId, key,
                                           outValue);
}

std::vector<StorageObject>
GalaxyServiceImpl::readStorageObjects(const std::string& collection, int ownerId,
                                      const std::vector<std::string>& keys) {
    // Section 6.5: readStorageObjects is callable without a player context,
    // same as readStorageObject. caller==0 passes 0 to the engine; only
    // PUBLIC_READ objects are returned.
    int caller = currentCallerPlayerId();
    auto internal = deps_.storage.readStorageObjects(caller, collection, ownerId, keys);
    std::vector<StorageObject> out;
    out.reserve(internal.size());
    for (const auto& s : internal) {
        out.push_back(toPublicStorageObject(s));
    }
    return out;
}

std::vector<StorageObject>
GalaxyServiceImpl::listStorageObjects(const std::string& collection, int ownerId,
                                      int limit, int64_t cursor) {
    // Section 6.5: listStorageObjects is callable without a player context
    // (server-internal listings for stats / archival). When no context is set
    // (caller==0) only PUBLIC_READ objects are visible; with a context the
    // caller sees their own private objects plus others' public objects.
    int caller = currentCallerPlayerId();
    auto internal = deps_.storage.listStorageObjects(caller, collection, ownerId, limit, cursor);
    std::vector<StorageObject> out;
    out.reserve(internal.size());
    for (const auto& s : internal) {
        out.push_back(toPublicStorageObject(s));
    }
    return out;
}

void GalaxyServiceImpl::deleteStorageObject(const std::string& collection,
                                            const std::string& key) {
    int caller = currentCallerPlayerId();
    if (caller == 0) {
        LOG_WARN(kLogTag)
            << "deleteStorageObject: no caller context (playerId=0); no-op";
        return;
    }
    deps_.storage.deleteStorageObject(caller, collection, key);
}

void GalaxyServiceImpl::deleteStorageObjects(const std::string& collection,
                                             const std::vector<std::string>& keys) {
    int caller = currentCallerPlayerId();
    if (caller == 0) {
        LOG_WARN(kLogTag)
            << "deleteStorageObjects: no caller context (playerId=0); no-op";
        return;
    }
    deps_.storage.deleteStorageObjects(caller, collection, keys);
}

// ---- Logging ----

void GalaxyServiceImpl::log(int level, const std::string& message) {
    // Delegate to the framework logger. Level mapping per section 7:
    // 0=DEBUG, 1=INFO, 2=WARN, 3=ERROR, 4=FATAL. Out-of-range levels fall
    // back to INFO. Thread-safe (any thread).
    switch (level) {
        case 0: LOG_DEBUG(kLogTag) << message; break;
        case 1: LOG_INFO(kLogTag)  << message; break;
        case 2: LOG_WARN(kLogTag)  << message; break;
        case 3: LOG_ERROR(kLogTag) << message; break;
        case 4: LOG_FATAL(kLogTag) << message; break;
        default: LOG_INFO(kLogTag) << message; break;
    }
}

bool GalaxyServiceImpl::wouldLog(int level) {
    // Section 7: pre-check to avoid expensive message construction when the
    // record would be filtered. Out-of-range levels never log.
    if (level < 0 || level > 4) return false;
    return core::log::would_log(static_cast<core::log::Level>(level));
}

bool GalaxyServiceImpl::parseLevel(const std::string& name, int& outLevel) {
    // Section 7: parse "DEBUG".."FATAL" into the numeric level.
    core::log::Level lvl{};
    if (!core::log::parse_level(name, lvl)) return false;
    outLevel = static_cast<int>(lvl);
    return true;
}

// ---- HTTP request ----

void GalaxyServiceImpl::httpRequest(
    const HttpRequest& req,
    std::function<void(const HttpResponse&)> callback) {
    // Section 6.1: "回调投递回调用方 strand". The callback must fire on the
    // caller's strand, which may be the global strand or a room strand.
    // Capture the caller's strand affinity at call time via the thread-local
    // caller-context bridge (set by setCurrentContext for global-strand
    // callers, by CallerStrandScope in RoomEngine::dispatch_on_* for
    // room-strand callers).
    const auto csi = core::detail::caller_strand_info();
    const bool caller_on_room = csi.on_room_strand && csi.room_id > 0;
    const int caller_room_id = csi.room_id;

    // Deliver `cb(resp)` to the caller's strand. For room-strand callers,
    // post via RoomEngine::post_to_room_strand; if the room has dissolved
    // while the request was in flight, fall back to the global strand so
    // the response is not lost (unlike timer callbacks which are silently
    // dropped, HTTP responses carry data the caller may need to process).
    auto deliver = [this, caller_on_room, caller_room_id](
                       std::function<void(const HttpResponse&)> cb,
                       const HttpResponse& resp) {
        if (caller_on_room) {
            std::function<void()> task = [cb, resp]() { cb(resp); };
            if (deps_.room.post_to_room_strand(caller_room_id,
                                                  std::move(task))) {
                return;
            }
        }
        boost::asio::post(deps_.session_manager.global_strand(),
            [cb, resp]() { cb(resp); });
    };

    // HTTP client disabled path (section 3.1: server.http_enabled=false). When
    // the HTTP client is not constructed, httpRequest is still callable from
    // game logic / plugins — it returns a failure response asynchronously on
    // the caller's strand, so the callback contract (fires on the caller's
    // strand, never on the calling thread directly) is preserved.
    // The error string "http_disabled" lets plugin code distinguish "feature
    // turned off" from transient network errors and respond accordingly.
    if (deps_.http == nullptr) {
        HttpResponse resp{};
        resp.error = "http_disabled";
        deliver(std::move(callback), resp);
        return;
    }

    // Wrap the caller's callback with a service-lifetime weak_ptr check
    // (section 3.1 / deferred item 26). When the service is destroyed the
    // lifetime token is released; pending HTTP callbacks observe an expired
    // weak_ptr and drop silently ("the weak_ptr check in the callback fails
    // and the callback is safely dropped"). HttpClient delivers the wrapped
    // callback to the global strand; `deliver` then re-dispatches to the
    // caller's strand (room strand if applicable).
    // Caller-level lifetime safety (e.g. a room destroyed while a request is
    // in flight) remains the game logic's responsibility — it must capture its
    // own weak_ptr inside the callback body (deferred item 14).
    std::weak_ptr<void> weak = http_lifetime_token_;
    auto wrapped = [weak = std::move(weak), cb = std::move(callback),
                    deliver = std::move(deliver)](const HttpResponse& resp) {
        if (weak.lock()) {
            deliver(std::move(cb), resp);
        }
    };
    deps_.http->request(req, std::move(wrapped),
                        deps_.session_manager.global_strand());
}

// ---- Account management ----

void GalaxyServiceImpl::deleteAccount(int playerId) {
    // Deferred item 37: aggregate leaderboard deletion. AccountEngine deletes
    // the DB-resident entities (account, wallet, storage, chat, notifications,
    // sessions). Leaderboard scores live in memory and are removed here.
    deleteLeaderboardRecords(playerId);
    deps_.account.delete_account(playerId);
}

std::string GalaxyServiceImpl::exportAccount(int playerId) {
    // Deferred item 37: aggregate leaderboard records into the export JSON.
    // AccountEngine::export_account returns a JSON string with the DB-resident
    // entities. We parse it, inject the leaderboard records, and re-serialize.
    std::string base = deps_.account.export_account(playerId);
    if (base.empty()) {
        return {};
    }
    std::string lbRecords = exportLeaderboardRecords(playerId);
    try {
        nlohmann::json doc = nlohmann::json::parse(base);
        nlohmann::json lb = nlohmann::json::parse(lbRecords);
        doc["leaderboardRecords"] = std::move(lb);
        return doc.dump();
    } catch (const nlohmann::json::exception& e) {
        LOG_ERROR(kLogTag) << "exportAccount: JSON merge failed: " << e.what();
        return base;  // fall back to the account-only export
    }
}

int GalaxyServiceImpl::changePassword(int playerId, const std::string& oldPassword,
                                      const std::string& newPassword) {
    // Delegates to the synchronous AccountEngine variant. The async
    // change_password cannot be used here because GalaxyAPI requires a
    // synchronous return and the global strand cannot block on a future
    // while the async completion is posted back to the same strand (deadlock).
    return deps_.account.change_password_sync(playerId, oldPassword, newPassword);
}

// ---- Wallet ledger ----

std::vector<LedgerEntry>
GalaxyServiceImpl::getWalletLedger(int playerId, int limit, int64_t cursor) {
    return deps_.account.get_wallet_ledger(playerId, limit, cursor);
}

// ---- Room signal ----

bool GalaxyServiceImpl::sendRoomSignal(int roomId, const std::string& signalData) {
    return deps_.room.send_room_signal(roomId, signalData);
}

// ---- Utility functions ----

std::string GalaxyServiceImpl::generateUuid() {
    return core::utils::generate_uuid();
}

int64_t GalaxyServiceImpl::getNextCronTime(const std::string& cronExpr,
                                           int64_t fromTimestamp) {
    return core::utils::get_next_cron_time(cronExpr, fromTimestamp);
}

std::string GalaxyServiceImpl::base64Encode(const std::vector<uint8_t>& data) {
    return core::utils::base64_encode(data);
}

std::vector<uint8_t> GalaxyServiceImpl::base64Decode(const std::string& str) {
    return core::utils::base64_decode(str);
}

std::string GalaxyServiceImpl::sha256Hash(const std::string& input) {
    return core::utils::sha256_hash(input);
}

// ---- GDPR leaderboard aggregation (deferred item 37) ----

std::string GalaxyServiceImpl::exportLeaderboardRecords(int playerId) {
    // Iterate every board, collect the player's score + rank if present.
    // Returns a JSON array string: [{"board":..,"score":..,"rank":..}, ...]
    nlohmann::json arr = nlohmann::json::array();
    auto names = deps_.leaderboard.listLeaderboards();
    for (const auto& name : names) {
        int64_t score = 0;
        if (deps_.leaderboard.getScore(name, playerId, score)) {
            int rank = deps_.leaderboard.getRank(name, playerId);
            nlohmann::json e;
            e["board"] = name;
            e["score"] = score;
            e["rank"] = rank;
            arr.push_back(std::move(e));
        }
    }
    return arr.dump();
}

void GalaxyServiceImpl::deleteLeaderboardRecords(int playerId) {
    // Remove the player from every board. No-op for boards where the player
    // is not present (LeaderboardEngine::removePlayerFromLeaderboard is a
    // no-op in that case).
    auto names = deps_.leaderboard.listLeaderboards();
    for (const auto& name : names) {
        deps_.leaderboard.removePlayerFromLeaderboard(name, playerId);
    }
}

// ---- IGameLogicHost binding (section 6.2) ----

void GalaxyServiceImpl::set_host(IGameLogicHost* host) {
    host_ = host;
    // Propagate to engines whose dispatch_on_* methods invoke host hooks
    // (section 6.2). Match was wired in batch 5; room, leaderboard, chat and
    // tournament are wired in batch 9.1.
    deps_.match.set_host(host);
    deps_.room.set_host(host);
    deps_.leaderboard.set_host(host);
    deps_.chat.set_host(host);
    deps_.tournament.set_host(host);
}

// ---- Message registration (section 6.3) ----

void GalaxyServiceImpl::register_handler(uint16_t msg_id,
                                          BusinessHandler handler) {
    // Range validation (section 6.3 / deferred item 22): only 0x1000-0xFFFF
    // allowed for business registration. Framework-range registration is a
    // fatal error that terminates startup (section 6.3: "registering
    // framework-reserved/public-range IDs directly errors and terminates startup").
    if (!core::net::msg_id::is_game_logic_msg(msg_id)) {
        LOG_FATAL(kLogTag) << "business handler registration rejected: msg_id=0x"
                           << std::hex << static_cast<int>(msg_id)
                           << " is outside the game-logic range 0x1000-0xFFFF";
        std::terminate();
    }
    auto it = business_handlers_.find(msg_id);
    if (it != business_handlers_.end()) {
        LOG_WARN(kLogTag) << "duplicate business handler for msg_id=0x"
                          << std::hex << static_cast<int>(msg_id)
                          << ", overwriting previous handler";
    }
    business_handlers_[msg_id] = std::move(handler);
}

void GalaxyServiceImpl::register_rpc(const std::string& rpcId) {
    // Validate rpcId: non-empty ASCII string, max 64 bytes (section 6.3:
    // "RPC ID is an ASCII string (max 64 bytes)").
    if (rpcId.empty() || rpcId.size() > kMaxRpcIdLength) {
        LOG_FATAL(kLogTag) << "RPC registration rejected: rpcId length "
                           << rpcId.size() << " is outside 1-64 bytes";
        std::terminate();
    }
    for (char c : rpcId) {
        if (static_cast<unsigned char>(c) > 127) {
            LOG_FATAL(kLogTag) << "RPC registration rejected: rpcId '"
                               << rpcId << "' contains non-ASCII characters";
            std::terminate();
        }
    }
    if (rpc_ids_.find(rpcId) != rpc_ids_.end()) {
        LOG_WARN(kLogTag) << "duplicate RPC registration for rpcId '"
                          << rpcId << "', overwriting previous registration";
    }
    rpc_ids_.insert(rpcId);
}

// ---- Message dispatch (section 6.3) ----

bool GalaxyServiceImpl::dispatch_business_message(
    std::shared_ptr<core::net::Session> session,
    const core::net::Frame& frame) {
    // Runs on the global strand (Session::forward_business posts here).
    const uint16_t msg_id = frame.msg_id;

    // Build RuntimeContext from the session (section 6.5).
    RuntimeContext ctx = buildContextFromSession(*session);

    // Problem 15: install the caller identity for the duration of this
    // dispatch ONLY via RAII; restored to the previous (system) context on
    // return. setCurrentContext no longer writes identity fields.
    core::detail::CallerStrandScope identity_scope(0, false, ctx.playerId,
                                                   ctx.sessionId);

    // RPC routing (section 6.3: msgId 0x0F00).
    if (msg_id == core::net::msg_id::RpcRequest) {
        ctx.executionMode = "rpc";
        setCurrentContext(ctx);
        // Problem 6: activity refresh moved into dispatch_rpc after rpcId
        // format + registration validation passes.
        return dispatch_rpc(std::move(session), frame, ctx);
    }

    // Logout (0x0004): route to AccountEngine::logout for token teardown,
    // player data save, and onPlayerDisconnected hook before closing the
    // connection (section 2.1 / deferred item 19). No response is sent; the
    // client expects the connection to close.
    if (msg_id == core::net::msg_id::Logout) {
        // Section 4.3: validate the protobuf format before dispatching. An
        // invalid Logout is discarded with a warning log (section 4.3: parse
        // failure → discard, no business callback).
        auto msg = deps_.message_factory.parse(
            core::net::msg_id::Logout,
            frame.payload.data(), frame.payload.size());
        if (!msg) {
            LOG_WARN(kLogTag) << "Logout protobuf parse failed, discarding";
            return false;  // no touch_activity() — invalid message
        }
        session->touch_activity();  // section 4.5: validated, refresh activity
        deps_.account.logout(std::move(session));
        return true;
    }

    // Framework account messages (0x0010-0x0016): login / register /
    // reconnect / refresh-token / device-auth / custom-auth /
    // change-password (section 2.1 / 6.3 / deferred item 18). These are
    // routed internally by the framework, NOT by the game-logic handler
    // registry (which only covers 0x1000+).
    if (msg_id >= 0x0010 && msg_id <= 0x0016) {
        // Problem 6: touch_activity() is called inside after protobuf
        // validation succeeds; returns whether the message was valid.
        return dispatch_account_message(std::move(session), frame);
    }

    // Framework room messages (0x0020-0x002B): CreateRoom / JoinRoom /
    // QuickJoin / LeaveRoom / SetReady / RoomList (section 2.2 / 6.3).
    if (msg_id >= core::net::msg_id::CreateRoom &&
        msg_id <= core::net::msg_id::RoomListResp) {
        return dispatch_room_message(std::move(session), frame);
    }

    // Framework chat messages (0x0040-0x0046): JoinChannel / LeaveChannel /
    // SendChannelMessage / GetChannelHistory (section 2.4 / 6.3).
    if (msg_id >= core::net::msg_id::JoinChannel &&
        msg_id <= core::net::msg_id::GetChannelHistory) {
        return dispatch_chat_message(std::move(session), frame);
    }

    // Framework match messages (0x0060-0x0063): MatchEnqueue / MatchCancel
    // (section 2.4 / 6.3).
    if (msg_id >= core::net::msg_id::MatchEnqueue &&
        msg_id <= core::net::msg_id::MatchCancelResp) {
        return dispatch_match_message(std::move(session), frame);
    }

    // Other framework business messages (0x0016-0x0FFF): not yet implemented.
    // Discard + WARNING (section 6.3: unregistered messages are discarded).
    if (msg_id >= core::net::msg_id::FrameworkBusinessStart &&
        msg_id <= core::net::msg_id::FrameworkBusinessEnd) {
        LOG_WARN(kLogTag) << "framework business msg 0x" << std::hex
                          << static_cast<int>(msg_id)
                          << " not yet routed";
        return false;  // no touch_activity() — unregistered message
    }

    // Game-logic messages (0x1000-0xFFFF): dispatch to registered handler.
    if (core::net::msg_id::is_game_logic_msg(msg_id)) {
        ctx.executionMode = "before";
        setCurrentContext(ctx);
        session->touch_activity();  // raw bytes (§4.3): refresh on dispatch
        return dispatch_game_logic(std::move(session), frame, ctx);
    }

    // Should not reach here (Session's phase whitelist already filters).
    LOG_WARN(kLogTag) << "unexpected msg 0x" << std::hex
                      << static_cast<int>(msg_id)
                      << " in dispatch, discarding";
    return false;
}

RuntimeContext GalaxyServiceImpl::buildContextFromSession(
    const core::net::Session& session) const {
    // Section 6.5: populate RuntimeContext from the session's state.
    RuntimeContext ctx;
    ctx.playerId = session.player_id();
    ctx.sessionId = static_cast<int>(session.session_id());
    ctx.clientIp = session.client_ip();
    ctx.clientPort = session.client_port();
    ctx.serverTime = currentServerTimeMs();
    ctx.serverVersion = versionString();
    // Query the player's room if bound (0 for unbound / server-internal).
    ctx.roomId = (ctx.playerId > 0)
                     ? deps_.room.get_player_room_id(ctx.playerId)
                     : 0;
    // executionMode is set by the caller (dispatch_business_message).
    return ctx;
}

bool GalaxyServiceImpl::dispatch_game_logic(
    std::shared_ptr<core::net::Session> session,
    const core::net::Frame& frame,
    const RuntimeContext& ctx) {
    const uint16_t msg_id = frame.msg_id;
    const int player_id = ctx.playerId;
    const auto& request_data = frame.payload;

    // ---- Before hook (section 6.3) ----
    // Synchronous on the global strand, BEFORE the handler. Can modify data
    // or return empty to intercept (error code 3). Performance: >5ms WARNING,
    // >10ms ERROR. Routed through invoke_hook with custom thresholds per
    // section 3.1 (uniform hook timing, slow-hook counter at >50ms).
    std::vector<uint8_t> effective_data = request_data;
    if (host_) {
        auto modified = core::utils::invoke_hook(
            kLogTag, "onBeforeMessage", player_id,
            kBeforeHookWarnUs, kBeforeHookErrorUs, msg_id,
            [&] {
                return host_->onBeforeMessage(ctx, player_id, msg_id,
                                             request_data);
            });
        if (modified.empty()) {
            // Intercepted (section 6.3: return empty -> error code 3).
            sendInterceptResponse(session, msg_id);
            return true;
        }
        effective_data = std::move(modified);
    }

    // ---- Handler lookup (section 6.3) ----
    auto it = business_handlers_.find(msg_id);
    if (it == business_handlers_.end()) {
        // Unregistered message: discard + WARNING (section 6.3: "unregistered
        // messages will be discarded and a warning logged").
        LOG_WARN(kLogTag) << "no handler registered for msg 0x" << std::hex
                          << static_cast<int>(msg_id) << ", discarding";
        return true;
    }

    // ---- Handler call ----
    std::vector<uint8_t> response_data;
    try {
        response_data = it->second(ctx, player_id, effective_data);
    } catch (const std::exception& e) {
        LOG_ERROR(kLogTag) << "handler for msg 0x" << std::hex
                           << static_cast<int>(msg_id)
                           << " threw exception: " << e.what();
        return true;
    } catch (...) {
        LOG_ERROR(kLogTag) << "handler for msg 0x" << std::hex
                           << static_cast<int>(msg_id)
                           << " threw non-std exception";
        return true;
    }

    // ---- Send response (if non-empty) ----
    if (!response_data.empty()) {
        sendFrameToSession(session, msg_id, response_data);
    }

    // ---- After hook (section 6.3) ----
    // Asynchronous, AFTER the response has been queued for sending. Runs on
    // the global strand (posted, so it executes after this method returns).
    // Cannot modify the response.
    if (host_) {
        RuntimeContext ctx_after = ctx;
        ctx_after.executionMode = "after";
        // Capture copies: ctx, request data, response data. `this` is safe
        // because GalaxyServiceImpl outlives the io_context (destroyed at
        // shutdown after the global strand drains).
        auto req_copy = effective_data;
        auto resp_copy = response_data;
        boost::asio::post(deps_.session_manager.global_strand(),
                          [this, ctx_after, player_id, msg_id,
                           req_copy = std::move(req_copy),
                           resp_copy = std::move(resp_copy)]() {
                              // Section 3.1: time every hook at 10ms/50ms
                              // thresholds. onAfterMessage is async (response
                              // already sent) but still timed for observability.
                              core::utils::HookTimer timer(kLogTag, "onAfterMessage",
                                                     player_id, msg_id);
                              host_->onAfterMessage(ctx_after, player_id,
                                                    msg_id, req_copy,
                                                    resp_copy);
                          });
    }
    return true;
}

bool GalaxyServiceImpl::dispatch_rpc(
    std::shared_ptr<core::net::Session> session,
    const core::net::Frame& frame,
    const RuntimeContext& ctx) {
    // Parse RPC payload wire format:
    //   [1 byte rpcId length N][N bytes rpcId (ASCII)][rest = binary payload]
    if (frame.payload.size() < 1) {
        LOG_WARN(kLogTag) << "RPC request from session "
                          << session->session_id()
                          << " has empty payload, discarding";
        return false;
    }
    const uint8_t rpc_id_len = frame.payload[0];
    if (rpc_id_len == 0 || rpc_id_len > kMaxRpcIdLength) {
        LOG_WARN(kLogTag) << "RPC request from session "
                          << session->session_id()
                          << " has invalid rpcId length "
                          << static_cast<int>(rpc_id_len) << ", discarding";
        return false;
    }
    if (frame.payload.size() < static_cast<size_t>(1 + rpc_id_len)) {
        LOG_WARN(kLogTag) << "RPC request from session "
                          << session->session_id()
                          << " payload too short for rpcId, discarding";
        return false;
    }
    std::string rpc_id(frame.payload.begin() + 1,
                       frame.payload.begin() + 1 + rpc_id_len);
    std::vector<uint8_t> payload(frame.payload.begin() + 1 + rpc_id_len,
                                 frame.payload.end());

    // Validate rpcId is registered (section 6.3).
    if (rpc_ids_.find(rpc_id) == rpc_ids_.end()) {
        LOG_WARN(kLogTag) << "RPC request with unregistered rpcId '"
                          << rpc_id << "' from session "
                          << session->session_id() << ", discarding";
        return false;
    }

    // Problem 6: the RPC is legal and validated; refresh activity / token
    // sliding window here (not at the caller before validation).
    session->touch_activity();

    // Call onRpcRequest hook (section 6.2 / section 6.3).
    std::vector<uint8_t> response;
    if (host_) {
        try {
            // Section 3.1: time every hook at 10ms/50ms thresholds.
            core::utils::HookTimer timer(kLogTag, "onRpcRequest", ctx.playerId);
            response = host_->onRpcRequest(ctx, ctx.playerId, rpc_id, payload);
        } catch (const std::exception& e) {
            LOG_ERROR(kLogTag) << "onRpcRequest for rpcId '" << rpc_id
                               << "' threw exception: " << e.what();
            return true;
        } catch (...) {
            LOG_ERROR(kLogTag) << "onRpcRequest for rpcId '" << rpc_id
                               << "' threw non-std exception";
            return true;
        }
    } else {
        LOG_WARN(kLogTag) << "RPC request but no host set, discarding";
        return true;
    }

    // Response max 1MB (section 6.3: "RPC response max 1MB"). An oversized
    // response is a contract violation by the host; truncating would send
    // the client a corrupt, unparseable payload with no error indication.
    // Instead we drop the response and log ERROR so the client's request
    // times out and the operator can investigate.
    if (response.size() > kMaxRpcResponseSize) {
        LOG_ERROR(kLogTag) << "RPC response for rpcId '" << rpc_id
                           << "' exceeds 1MB (" << response.size()
                           << " bytes), discarding (no response sent)";
        return true;
    }

    // Empty response means "no response" (section 6.2: onRpcRequest returns
    // empty vector for "no response"). Mirrors dispatch_game_logic's handling
    // of empty handler returns.
    if (response.empty()) {
        return true;
    }

    // Build response payload: [1 byte rpcId length][rpcId][response data].
    // The rpcId is echoed back so the client can match request to response.
    std::vector<uint8_t> response_payload;
    response_payload.reserve(1 + rpc_id.size() + response.size());
    response_payload.push_back(static_cast<uint8_t>(rpc_id.size()));
    response_payload.insert(response_payload.end(),
                            rpc_id.begin(), rpc_id.end());
    response_payload.insert(response_payload.end(),
                            response.begin(), response.end());

    // Send response frame with msgId 0x0F00.
    sendFrameToSession(session, core::net::msg_id::RpcRequest, response_payload);
    return true;
}

bool GalaxyServiceImpl::dispatch_account_message(
    std::shared_ptr<core::net::Session> session,
    const core::net::Frame& frame) {
    // Runs on the global strand (Session::forward_business posts here).
    // Section 2.1 / 6.3 / deferred item 18: framework account messages are
    // routed internally by the framework, not by the game-logic handler
    // registry. Each message has a paired request/response protobuf; the
    // AccountEngine method may complete asynchronously (bcrypt on the
    // compute pool), so the response is built and sent in the callback.
    const uint16_t msg_id = frame.msg_id;
    const std::string client_ip = session->client_ip();

    switch (msg_id) {
        case core::net::msg_id::Login: {
            galaxy::framework::LoginRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "LoginRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            deps_.account.login_email(
                req.email(), req.password(), client_ip, session,
                [this, session](int err, int pid,
                             const core::account::TokenPair& tokens) {
                    galaxy::framework::LoginResponse resp;
                    resp.set_error_code(err);
                    if (err == core::net::err_code::Success) {
                        resp.set_access_token(tokens.accessToken);
                        resp.set_refresh_token(tokens.refreshToken);
                        resp.set_player_id(pid);
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::Login, data);
                });
            return true;
        }
        case core::net::msg_id::Register: {
            galaxy::framework::RegisterRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "RegisterRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            // register_account uses ResultCallback (err + player_id only, no
            // tokens). The client must perform a separate login to obtain
            // access/refresh tokens after registration (section 2.1).
            deps_.account.register_account(
                req.email(), req.password(), client_ip,
                [this, session](int err, int pid) {
                    galaxy::framework::RegisterResponse resp;
                    resp.set_error_code(err);
                    if (err == core::net::err_code::Success) {
                        resp.set_player_id(pid);
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::Register, data);
                });
            return true;
        }
        case core::net::msg_id::Reconnect: {
            galaxy::framework::ReconnectRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "ReconnectRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            // reconnect uses ResultCallback (err + player_id only, no tokens).
            deps_.account.reconnect(
                req.access_token(), session,
                [this, session](int err, int pid) {
                    galaxy::framework::ReconnectResponse resp;
                    resp.set_error_code(err);
                    if (err == core::net::err_code::Success) {
                        resp.set_player_id(pid);
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::Reconnect, data);
                });
            return true;
        }
        case core::net::msg_id::RefreshToken: {
            galaxy::framework::RefreshTokenRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "RefreshTokenRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            deps_.account.refresh_token(
                req.refresh_token(), client_ip,
                [this, session](int err, int pid,
                             const core::account::TokenPair& tokens) {
                    galaxy::framework::RefreshTokenResponse resp;
                    resp.set_error_code(err);
                    if (err == core::net::err_code::Success) {
                        resp.set_access_token(tokens.accessToken);
                        resp.set_refresh_token(tokens.refreshToken);
                        resp.set_player_id(pid);
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::RefreshToken, data);
                });
            return true;
        }
        case core::net::msg_id::DeviceAuth: {
            galaxy::framework::DeviceAuthRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "DeviceAuthRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            deps_.account.login_device(
                req.device_id(), client_ip, session,
                [this, session](int err, int pid,
                             const core::account::TokenPair& tokens) {
                    galaxy::framework::DeviceAuthResponse resp;
                    resp.set_error_code(err);
                    if (err == core::net::err_code::Success) {
                        resp.set_access_token(tokens.accessToken);
                        resp.set_refresh_token(tokens.refreshToken);
                        resp.set_player_id(pid);
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::DeviceAuth, data);
                });
            return true;
        }
        case core::net::msg_id::CustomAuth: {
            galaxy::framework::CustomAuthRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "CustomAuthRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            deps_.account.login_custom(
                req.custom_id(), client_ip, session,
                [this, session](int err, int pid,
                             const core::account::TokenPair& tokens) {
                    galaxy::framework::CustomAuthResponse resp;
                    resp.set_error_code(err);
                    if (err == core::net::err_code::Success) {
                        resp.set_access_token(tokens.accessToken);
                        resp.set_refresh_token(tokens.refreshToken);
                        resp.set_player_id(pid);
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::CustomAuth, data);
                });
            return true;
        }
        // Change password (0x0016, section 2.1). The session must already be
        // bound: the player is identified from the session, never from the
        // payload, so an unauthenticated connection cannot probe this path.
        case core::net::msg_id::ChangePassword: {
            galaxy::framework::ChangePasswordRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "ChangePasswordRequest parse failed, "
                                     "discarding";
                return false;
            }
            const int bound_pid = session->player_id();
            if (bound_pid <= 0) {
                // Unbound connection: reject. Do not touch_activity().
                LOG_WARN(kLogTag) << "ChangePassword from unbound session "
                                  << session->session_id() << ", closing";
                session->close(core::net::Session::DisconnectReason::
                                   kProtocolViolation);
                return false;  // illegal context: do not refresh activity (problem 6)
            }
            session->touch_activity();  // section 4.5: validated, refresh
            deps_.account.change_password_authenticated(
                bound_pid, req.old_password(), req.new_password(),
                [this, session](int err) {
                    galaxy::framework::ChangePasswordResponse resp;
                    resp.set_error_code(err);
                    if (err != core::net::err_code::Success) {
                        resp.set_message(err == core::net::err_code::
                                                    OldPasswordWrong
                                             ? "old password is incorrect"
                                             : "new password rejected");
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(
                        session, core::net::msg_id::ChangePassword, data);
                    // Section 2.1: on success every token is already revoked
                    // and every connection closed by the engine, so the
                    // client must re-login with the new password.
                });
            return true;
        }
        default:
            // Should not reach here (dispatch_business_message pre-filters
            // 0x0010-0x0016). Defensive: discard and report invalid so the
            // discarded message does not refresh activity (problem 6).
            LOG_WARN(kLogTag) << "unhandled account msg 0x" << std::hex
                              << static_cast<int>(msg_id);
            return false;
    }
}

bool GalaxyServiceImpl::dispatch_room_message(
    std::shared_ptr<core::net::Session> session,
    const core::net::Frame& frame) {
    // Runs on the global strand (Session::forward_business posts here).
    // Section 2.2 / 6.3: framework room messages are routed internally by the
    // framework, not by the game-logic handler registry. Most RoomEngine
    // methods are synchronous; JoinRoom / QuickJoin perform a second check on
    // the room strand and report the final result via a completion callback
    // (problem 8), so their responses are sent from that callback.
    const uint16_t msg_id = frame.msg_id;
    const int player_id = session->player_id();

    switch (msg_id) {
        // ---- CreateRoom (0x0020) ----
        case core::net::msg_id::CreateRoom: {
            galaxy::framework::CreateRoomRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "CreateRoomRequest parse failed, discarding";
                return false;  // no touch_activity() — invalid message
            }
            session->touch_activity();  // section 4.5: validated, refresh
            // protobuf bytes -> std::vector<uint8_t> (create_room signature).
            std::vector<uint8_t> metadata(req.metadata().begin(),
                                         req.metadata().end());
            int out_room_id = 0;
            int err = deps_.room.create_room(
                player_id, req.category(), req.max_players(), req.encrypted(),
                req.password(), metadata, req.label(),
                req.auto_start(),  // optional field 7 (default false)
                out_room_id);
            galaxy::framework::CreateRoomResponse resp;
            resp.set_error_code(err);
            if (err == core::net::err_code::Success) {
                resp.set_room_id(out_room_id);
            }
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::CreateRoomResp, data);
            return true;
        }
        // ---- JoinRoom (0x0022) ----
        case core::net::msg_id::JoinRoom: {
            galaxy::framework::JoinRoomRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "JoinRoomRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            // Problem 8: the response reflects the actual (room-strand) seat
            // result via the completion callback; synchronous precondition
            // failures (RoomNotFound / WrongPassword / hook intercept ...)
            // still return immediately and are answered inline.
            int err = deps_.room.join_room(req.room_id(), player_id,
                                           req.password(),
                [this, session](int final_err) {
                    galaxy::framework::JoinRoomResponse resp;
                    resp.set_error_code(final_err);
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::JoinRoomResp,
                                       data);
                });
            if (err != core::net::err_code::Success) {
                galaxy::framework::JoinRoomResponse resp;
                resp.set_error_code(err);
                auto data = core::net::MessageFactory::serialize(resp);
                sendFrameToSession(session, core::net::msg_id::JoinRoomResp,
                                   data);
            }
            return true;
        }
        // ---- QuickJoin (0x0024) ----
        case core::net::msg_id::QuickJoin: {
            galaxy::framework::QuickJoinRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "QuickJoinRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            int out_room_id = 0;
            // Problem 8: callback carries err_code and room_id BY VALUE (the
            // old local out_room_id reference must not be captured).
            int err = deps_.room.quick_join(req.category(), player_id,
                                            out_room_id,
                [this, session](int final_err, int room_id) {
                    galaxy::framework::QuickJoinResponse resp;
                    resp.set_error_code(final_err);
                    if (final_err == core::net::err_code::Success) {
                        resp.set_room_id(room_id);
                    }
                    auto data = core::net::MessageFactory::serialize(resp);
                    sendFrameToSession(session, core::net::msg_id::QuickJoinResp,
                                       data);
                });
            if (err != core::net::err_code::Success) {
                galaxy::framework::QuickJoinResponse resp;
                resp.set_error_code(err);
                auto data = core::net::MessageFactory::serialize(resp);
                sendFrameToSession(session, core::net::msg_id::QuickJoinResp,
                                   data);
            }
            return true;
        }
        // ---- LeaveRoom (0x0026) ----
        case core::net::msg_id::LeaveRoom: {
            galaxy::framework::LeaveRoomRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "LeaveRoomRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            int err = deps_.room.leave_room(player_id);
            galaxy::framework::LeaveRoomResponse resp;
            resp.set_error_code(err);
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::LeaveRoomResp, data);
            return true;
        }
        // ---- SetReady (0x0028) ----
        case core::net::msg_id::SetReady: {
            galaxy::framework::SetReadyRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "SetReadyRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            int err = deps_.room.set_ready(player_id, req.ready());
            galaxy::framework::SetReadyResponse resp;
            resp.set_error_code(err);
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::SetReadyResp, data);
            return true;
        }
        // ---- RoomList (0x002A) ----
        case core::net::msg_id::RoomList: {
            galaxy::framework::RoomListRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "RoomListRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            auto rooms = deps_.room.get_room_list(
                req.label(), req.min_size(), req.max_size(), req.limit());
            galaxy::framework::RoomListResponse resp;
            resp.set_error_code(core::net::err_code::Success);
            for (const auto& r : rooms) {
                resp.add_room_ids(r.roomId);
                resp.add_categories(r.category);
                resp.add_current_players(r.currentPlayers);
                resp.add_max_players(r.maxPlayers);
                resp.add_states(r.state);
                resp.add_encrypted(r.encrypted);
                resp.add_locked(r.locked);
                resp.add_labels(r.label);
            }
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::RoomListResp, data);
            return true;
        }
        default:
            // Should not reach here (dispatch_business_message pre-filters
            // 0x0020-0x002B). Defensive: discard.
            LOG_WARN(kLogTag) << "unhandled room msg 0x" << std::hex
                              << static_cast<int>(msg_id);
            return false;
    }
}

bool GalaxyServiceImpl::dispatch_match_message(
    std::shared_ptr<core::net::Session> session,
    const core::net::Frame& frame) {
    // Runs on the global strand (Session::forward_business posts here).
    // Section 2.5 / 6.3: framework match messages are routed internally by the
    // framework. MatchEngine::enqueue returns err_code synchronously;
    // MatchEngine::cancel is void (fires onMatchCanceled). Match success /
    // failure outcomes are delivered via server-pushed notifications
    // (section 2.5 / 2.7), not via these response messages.
    const uint16_t msg_id = frame.msg_id;
    const int player_id = session->player_id();

    switch (msg_id) {
        // ---- MatchEnqueue (0x0060) ----
        case core::net::msg_id::MatchEnqueue: {
            galaxy::framework::MatchEnqueueRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "MatchEnqueueRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            // protobuf bytes -> std::vector<uint8_t> (enqueue signature).
            std::vector<uint8_t> user_data(req.user_match_data().begin(),
                                           req.user_match_data().end());
            int err = deps_.match.enqueue(
                player_id, req.required_players(), req.match_criteria(),
                user_data);
            galaxy::framework::MatchEnqueueResponse resp;
            resp.set_error_code(err);
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::MatchEnqueueResp, data);
            return true;
        }
        // ---- MatchCancel (0x0062) ----
        case core::net::msg_id::MatchCancel: {
            galaxy::framework::MatchCancelRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "MatchCancelRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            deps_.match.cancel(player_id);  // void; triggers onMatchCanceled
            galaxy::framework::MatchCancelResponse resp;
            resp.set_error_code(core::net::err_code::Success);
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::MatchCancelResp, data);
            return true;
        }
        default:
            // Should not reach here (dispatch_business_message pre-filters
            // 0x0060-0x0063). Defensive: discard and report invalid so the
            // discarded message does not refresh activity (problem 6).
            LOG_WARN(kLogTag) << "unhandled match msg 0x" << std::hex
                              << static_cast<int>(msg_id);
            return false;
    }
}

bool GalaxyServiceImpl::dispatch_chat_message(
    std::shared_ptr<core::net::Session> session,
    const core::net::Frame& frame) {
    // Runs on the global strand (Session::forward_business posts here).
    // Section 2.4 / 6.3: framework chat messages are routed internally by the
    // framework. ChatEngine methods are synchronous (return err_code or a
    // vector of ChatMessage records); responses are built and sent inline.
    const uint16_t msg_id = frame.msg_id;
    const int player_id = session->player_id();

    switch (msg_id) {
        // ---- JoinChannel (0x0040) ----
        case core::net::msg_id::JoinChannel: {
            galaxy::framework::JoinChannelRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "JoinChannelRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            int err = deps_.chat.join_channel(player_id, req.channel_id());
            galaxy::framework::JoinChannelResponse resp;
            resp.set_error_code(err);
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::JoinChannelResp, data);
            return true;
        }
        // ---- LeaveChannel (0x0042) ----
        case core::net::msg_id::LeaveChannel: {
            galaxy::framework::LeaveChannelRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "LeaveChannelRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            int err = deps_.chat.leave_channel(player_id, req.channel_id());
            galaxy::framework::LeaveChannelResponse resp;
            resp.set_error_code(err);
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(session, core::net::msg_id::LeaveChannelResp, data);
            return true;
        }
        // ---- SendChannelMessage (0x0044) ----
        case core::net::msg_id::SendChannelMessage: {
            galaxy::framework::SendChannelMessageRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "SendChannelMessageRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            int err = deps_.chat.send_channel_message(
                player_id, req.channel_id(), req.message());
            galaxy::framework::SendChannelMessageResponse resp;
            resp.set_error_code(err);
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(
                session, core::net::msg_id::SendChannelMessageResp, data);
            return true;
        }
        // ---- GetChannelHistory (0x0046) ----
        case core::net::msg_id::GetChannelHistory: {
            galaxy::framework::GetChannelHistoryRequest req;
            if (!req.ParseFromArray(frame.payload.data(),
                                    static_cast<int>(frame.payload.size()))) {
                LOG_WARN(kLogTag) << "GetChannelHistoryRequest parse failed, discarding";
                return false;
            }
            session->touch_activity();  // section 4.5: validated, refresh
            auto messages = deps_.chat.get_channel_history(
                req.channel_id(), req.before_time(), req.count());
            galaxy::framework::GetChannelHistoryResponse resp;
            resp.set_error_code(core::net::err_code::Success);
            for (const auto& m : messages) {
                auto* entry = resp.add_messages();
                entry->set_id(m.id);
                entry->set_channel_id(m.channelId);
                entry->set_sender_id(m.senderId);
                entry->set_message(m.message);
                entry->set_timestamp(m.timestamp);
            }
            auto data = core::net::MessageFactory::serialize(resp);
            sendFrameToSession(
                session, core::net::msg_id::GetChannelHistoryResp, data);
            return true;
        }
        default:
            // Should not reach here (dispatch_business_message pre-filters
            // 0x0040-0x0046). Defensive: discard and report invalid so the
            // discarded message does not refresh activity (problem 6).
            LOG_WARN(kLogTag) << "unhandled chat msg 0x" << std::hex
                              << static_cast<int>(msg_id);
            return false;
    }
}

void GalaxyServiceImpl::sendFrameToSession(
    std::shared_ptr<core::net::Session> session,
    uint16_t msg_id,
    const std::vector<uint8_t>& payload) {
    // Build a complete galaxy frame with transparent compression (section 4.3:
    // build_frame_auto_compress gzip-compresses payloads at/above the
    // threshold and sets the gzip flag).
    auto frame_bytes = core::net::build_frame_auto_compress(
        msg_id,
        static_cast<uint8_t>(core::net::SerializationType::Protobuf),
        payload.data(), payload.size());
    session->send(std::make_shared<std::vector<uint8_t>>(std::move(frame_bytes)));
}

void GalaxyServiceImpl::sendInterceptResponse(
    std::shared_ptr<core::net::Session> session,
    uint16_t msg_id) {
    // Section 6.3: "after interception the handler does not execute; the
    // framework returns a response with the original request message ID,
    // error code 3". The response uses the original msg_id with a 4-byte
    // big-endian error code payload (err_code::MsgIntercepted = 3).
    std::vector<uint8_t> payload(4);
    core::net::write_be32(payload.data(),
                          static_cast<uint32_t>(core::net::err_code::MsgIntercepted));
    sendFrameToSession(session, msg_id, payload);
}

}  // namespace galaxy
