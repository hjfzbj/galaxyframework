// room/room.cpp
//
// Implementation of the Room state machine (section 2.2 of server_design.md).
//
// All mutating methods execute on the room's strand (the engine posts work
// onto strand()). Const accessors are safe to read inline under the
// single-threaded io_context model (section 2.2 design notes). Async callbacks
// (timer completions) capture a weak_ptr and lock() before touching state so a
// dissolved room simply drops pending work.
#include "room.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "config/config_loader.hpp"  // RoomConfig
#include "log/logger.hpp"
#include "utils/platform/platform.hpp"  // steady_now_ms

// RoomEngine is only forward-declared in room.hpp; include the full definition
// here so Room can reach the hook-dispatch helpers and the global strand.
#include "room_engine.hpp"
#include "protocol_constants.hpp"  // err_code constants

namespace galaxy::room {

using galaxy::core::config::RoomConfig;
using galaxy::core::platform::steady_now_ms;

// err_code is a namespace; alias it for concise call sites.
namespace err_code = galaxy::core::net::err_code;

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

Room::Room(int room_id, std::string category, int max_players, bool encrypted,
           std::string password, std::vector<uint8_t> metadata,
           std::string label, int owner_player_id, bool is_world,
           bool auto_start, Strand strand, const RoomConfig& config,
           RoomEngine* engine)
    : room_id_(room_id),
      category_(std::move(category)),
      max_players_(max_players),
      encrypted_(encrypted),
      password_(std::move(password)),
      is_world_(is_world),
      auto_start_(auto_start),
      create_time_ms_(steady_now_ms()),
      strand_(std::move(strand)),
      config_(config),
      engine_(engine),
      state_(static_cast<int>(RoomState::Preparing)),
      locked_(false),
      owner_player_id_(owner_player_id),
      player_count_(0),
      preparing_since_ms_(steady_now_ms()),
      label_(std::move(label)),
      metadata_(std::move(metadata)),
      prepare_timer_(strand_),
      all_disconnect_timer_(strand_) {}

Room::~Room() {
    // Timers are cancelled implicitly by steady_timer destruction; cancel them
    // explicitly for clarity and to drop any pending async_wait promptly.
    prepare_timer_.cancel();
    all_disconnect_timer_.cancel();
    cancel_all_prepare_grace_timers();
}

// ---------------------------------------------------------------------------
// Password
// ---------------------------------------------------------------------------

bool Room::check_password(const std::string& password) const {
    // Non-encrypted rooms accept any password (the join path normally passes
    // an empty string). Encrypted rooms compare plaintext (section 2.2).
    if (!encrypted_) {
        return true;
    }
    return password == password_;
}

// ---------------------------------------------------------------------------
// Seat management
// ---------------------------------------------------------------------------

bool Room::add_player(int player_id) {
    if (players_.find(player_id) != players_.end()) {
        return false;
    }
    PlayerSeat seat;
    seat.player_id = player_id;
    seat.is_ready = false;
    seat.is_online = true;
    seat.join_order = next_join_order_++;
    players_.emplace(player_id, seat);
    // Item 43: keep the atomic player_count_ mirror in sync so global-strand
    // readers (is_full / player_count) are data-race-free.
    player_count_.store(static_cast<int>(players_.size()),
                        std::memory_order_release);
    // Auto-start (section 2.5): a matchmade room advances directly to PLAYING
    // once every player has joined, skipping the prepare/ready phase. The
    // seating tasks for the owner + each join_room are posted to this strand in
    // FIFO order, so by the time the final add_player runs the room is
    // genuinely full. start_game() fires onBeforeGameStart (the spec's
    // "推进至 onBeforeGameStart 校验流程"); a hook rejection leaves the room in
    // PREPARING (the prepare timer will eventually dissolve it).
    if (auto_start_ && is_full() && state() == RoomState::Preparing) {
        start_game();
    }
    return true;
}

bool Room::remove_player(int player_id, bool& was_owner, bool& now_empty) {
    auto it = players_.find(player_id);
    if (it == players_.end()) {
        was_owner = false;
        now_empty = false;
        return false;
    }
    was_owner = (player_id == owner_player_id());
    players_.erase(it);
    player_count_.store(static_cast<int>(players_.size()),
                        std::memory_order_release);
    now_empty = players_.empty();
    return true;
}

void Room::mark_fled(int player_id) {
    fled_players_.insert(player_id);
}

int Room::transfer_ownership() {
    if (players_.empty()) {
        owner_player_id_.store(0, std::memory_order_release);
        return 0;
    }
    // Pick the remaining player with the smallest join_order (section 2.2).
    int new_owner = players_.begin()->second.player_id;
    int best_order = players_.begin()->second.join_order;
    for (const auto& kv : players_) {
        if (kv.second.join_order < best_order) {
            best_order = kv.second.join_order;
            new_owner = kv.second.player_id;
        }
    }
    owner_player_id_.store(new_owner, std::memory_order_release);
    fire_on_owner_changed(new_owner);
    return new_owner;
}

bool Room::set_ready(int player_id, bool ready) {
    auto it = players_.find(player_id);
    if (it == players_.end()) {
        return false;
    }
    if (it->second.is_ready == ready) {
        return true;
    }
    it->second.is_ready = ready;
    fire_on_ready_changed(player_id, ready);
    return true;
}

std::vector<int> Room::seated_player_ids() const {
    // Order by join_order (the order players joined the room).
    std::vector<std::pair<int, int>> ordered;  // (join_order, player_id)
    ordered.reserve(players_.size());
    for (const auto& kv : players_) {
        ordered.emplace_back(kv.second.join_order, kv.first);
    }
    std::sort(ordered.begin(), ordered.end());
    std::vector<int> ids;
    ids.reserve(ordered.size());
    for (const auto& p : ordered) {
        ids.push_back(p.second);
    }
    return ids;
}

std::vector<int> Room::player_ids_unsorted() const {
    // Problem 11: unordered enumeration for broadcast paths (no O(N log N)
    // sort per broadcast).
    std::vector<int> ids;
    ids.reserve(players_.size());
    for (const auto& kv : players_) {
        ids.push_back(kv.first);
    }
    return ids;
}

bool Room::all_ready() const {
    if (players_.empty()) {
        return false;
    }
    for (const auto& kv : players_) {
        if (!kv.second.is_ready) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Phase machine
// ---------------------------------------------------------------------------

bool Room::start_game() {
    if (is_world_) {
        return false;
    }
    if (state() != RoomState::Preparing) {
        return false;
    }
    // Re-validate the start conditions on the room strand (section 2.2 / 3.2).
    // The global-strand caller checked is_full()+all_ready(), but a state
    // change posted between the check and this strand execution (e.g. a player
    // set_ready(false) or leave_room enqueued earlier) could invalidate them.
    // Auto-start rooms (matchmade, section 2.5) skip the ready requirement:
    // they start when full without a prepare phase.
    if (auto_start_) {
        if (!is_full()) {
            return false;
        }
    } else if (!is_full() || !all_ready()) {
        return false;
    }
    const std::vector<int> player_ids = seated_player_ids();
    if (!fire_on_before_game_start(player_ids)) {
        // Hook rejected the start; stay in PREPARING.
        return false;
    }
    state_.store(static_cast<int>(RoomState::Playing),
                 std::memory_order_release);
    // No longer in the prepare phase; cancel the prepare timeout and any
    // pending per-player grace timers (section 2.2: grace timers are
    // PREPARING-only; PLAYING uses the all-offline timer instead).
    prepare_timer_.cancel();
    cancel_all_prepare_grace_timers();
    fire_on_game_start(player_ids);
    LOG_INFO("room") << "room " << room_id_ << " entered PLAYING with "
                     << player_ids.size() << " players";
    return true;
}

bool Room::end_game(const std::vector<uint8_t>& result_data) {
    if (is_world_) {
        return false;
    }
    if (state() != RoomState::Playing) {
        return false;
    }
    state_.store(static_cast<int>(RoomState::Preparing),
                 std::memory_order_release);
    // Section 2.2: prepare_timeout is measured from PREPARING entry. Refresh
    // preparing_since_ms_ so cleanup_expired_rooms (the defense-in-depth
    // backstop for the per-room prepare timer) does not misfire using the
    // original creation time after a PREPARING->PLAYING->PREPARING cycle.
    preparing_since_ms_.store(steady_now_ms(), std::memory_order_release);
    // Reset ready states; keep the players (section 2.2).
    for (auto& kv : players_) {
        kv.second.is_ready = false;
    }
    // The all-disconnect timer belongs to the PLAYING phase; cancel it.
    all_disconnect_timer_.cancel();
    all_disconnect_timer_armed_ = false;
    // Back in PREPARING: re-arm the prepare timeout.
    arm_prepare_timer();
    // Section 2.2: re-arm per-player grace timers for players who
    // disconnected during PLAYING and are still seated but offline. The
    // PLAYING all-offline timer no longer covers them now that we are back
    // in PREPARING; without a grace timer they would linger until the
    // prepare_timeout (5 min) dissolves the room. Mirrors the PREPARING
    // disconnect path for consistency with the 60s industry-standard grace.
    for (auto& kv : players_) {
        if (!kv.second.is_online) {
            arm_prepare_grace_timer(kv.first);
        }
    }
    fire_on_game_end(result_data);
    LOG_INFO("room") << "room " << room_id_ << " returned to PREPARING";
    return true;
}

// ---------------------------------------------------------------------------
// Lock / metadata / label
// ---------------------------------------------------------------------------

void Room::lock() {
    if (locked()) {
        return;
    }
    locked_.store(true, std::memory_order_release);
    LOG_DEBUG("room") << "room " << room_id_ << " locked";
}

void Room::unlock() {
    if (!locked()) {
        return;
    }
    locked_.store(false, std::memory_order_release);
    LOG_DEBUG("room") << "room " << room_id_ << " unlocked";
}

bool Room::set_metadata(std::vector<uint8_t> metadata) {
    if (metadata.size() > kMaxRoomMetadataSize) {
        return false;
    }
    metadata_ = std::move(metadata);
    return true;
}

bool Room::set_label(std::string label) {
    if (label.size() > kMaxRoomLabelSize) {
        return false;
    }
    label_ = std::move(label);
    return true;
}

// ---------------------------------------------------------------------------
// Disconnect / reconnect
// ---------------------------------------------------------------------------

bool Room::mark_player_offline(int player_id, bool& all_offline) {
    auto it = players_.find(player_id);
    if (it == players_.end()) {
        all_offline = false;
        return false;
    }
    it->second.is_online = false;
    all_offline = true;
    for (const auto& kv : players_) {
        if (kv.second.is_online) {
            all_offline = false;
            break;
        }
    }
    return true;
}

bool Room::reconnect_seat(int player_id) {
    // Section 2.2: reconnect is valid in both PREPARING and PLAYING states.
    auto it = players_.find(player_id);
    if (it == players_.end()) {
        return false;
    }
    if (it->second.is_online) {
        // Section 2.2: onPlayerReconnected means "restore a disconnected
        // seat". An already-online player has nothing to restore, so the
        // hook is not fired. A duplicate 0x0012 from an online player is a
        // client-side no-op; the reconnect still "succeeds" (returns true)
        // so the account layer rebinds the token to the new session. The
        // disconnect timers are already cancelled (they were cancelled when
        // the player first reconnected), so there is nothing to do here.
        return true;
    }
    it->second.is_online = true;
    fire_on_player_reconnected(player_id);
    // Cancel the appropriate disconnect timer based on the current phase
    // (section 2.2: PREPARING cancels grace timer, PLAYING cancels all-offline).
    if (state() == RoomState::Playing) {
        cancel_all_disconnect_timer();
    } else {
        cancel_prepare_grace_timer(player_id);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Timers
// ---------------------------------------------------------------------------

void Room::arm_prepare_timer() {
    if (is_world_) {
        return;
    }
    if (config_.prepare_timeout_minutes <= 0) {
        return;
    }
    prepare_timer_.expires_after(
        std::chrono::minutes(config_.prepare_timeout_minutes));
    auto self = weak_from_this();
    prepare_timer_.async_wait(
        [self](const boost::system::error_code& ec) {
            if (auto p = self.lock()) {
                p->on_prepare_timer(ec);
            }
        });
}

void Room::arm_all_disconnect_timer() {
    if (is_world_) {
        return;
    }
    if (config_.all_disconnect_timeout_sec <= 0) {
        return;
    }
    // Re-arming cancels any pending wait first.
    all_disconnect_timer_.expires_after(
        std::chrono::seconds(config_.all_disconnect_timeout_sec));
    all_disconnect_timer_armed_ = true;
    auto self = weak_from_this();
    all_disconnect_timer_.async_wait(
        [self](const boost::system::error_code& ec) {
            if (auto p = self.lock()) {
                p->on_all_disconnect_timer(ec);
            }
        });
}

void Room::cancel_all_disconnect_timer() {
    if (!all_disconnect_timer_armed_) {
        return;
    }
    all_disconnect_timer_.cancel();
    all_disconnect_timer_armed_ = false;
}

void Room::arm_prepare_grace_timer(int player_id) {
    if (is_world_) {
        return;
    }
    if (config_.prepare_disconnect_grace_sec <= 0) {
        return;
    }
    // Replace any existing timer for this player (re-arm).
    auto& slot = prepare_grace_timers_[player_id];
    if (!slot) {
        slot = std::make_unique<boost::asio::steady_timer>(strand_);
    }
    slot->expires_after(
        std::chrono::seconds(config_.prepare_disconnect_grace_sec));
    auto self = weak_from_this();
    slot->async_wait(
        [self, player_id](const boost::system::error_code& ec) {
            if (auto p = self.lock()) {
                p->on_prepare_grace_timer(player_id, ec);
            }
        });
}

void Room::cancel_prepare_grace_timer(int player_id) {
    auto it = prepare_grace_timers_.find(player_id);
    if (it == prepare_grace_timers_.end()) {
        return;
    }
    it->second->cancel();
    prepare_grace_timers_.erase(it);
}

void Room::cancel_all_prepare_grace_timers() {
    for (auto& [pid, timer] : prepare_grace_timers_) {
        if (timer) {
            timer->cancel();
        }
    }
    prepare_grace_timers_.clear();
}

void Room::on_prepare_grace_timer(int player_id,
                                  const boost::system::error_code& ec) {
    // Erase the timer slot first: the timer has fired (or been cancelled),
    // and if we proceed to remove the seat the slot must not linger.
    prepare_grace_timers_.erase(player_id);
    if (ec) {
        // Cancelled (operation_aborted) or room shutting down.
        return;
    }
    if (state() != RoomState::Preparing) {
        // Room transitioned to PLAYING (start_game) — grace timer is stale.
        return;
    }
    auto it = players_.find(player_id);
    if (it == players_.end()) {
        // Seat already removed (e.g. fled / kicked). Nothing to do.
        return;
    }
    if (it->second.is_online) {
        // Player reconnected but cancel raced with the fire; the seat is live.
        return;
    }
    LOG_INFO("room") << "room " << room_id_ << " player " << player_id
                     << " prepare-grace timeout, removing seat";
    // Remove the seat and fire onPlayerLeaveRoom(kicked=false). Ownership
    // transfers by join order; an empty room dissolves (section 2.2).
    bool was_owner = false;
    bool now_empty = false;
    remove_player(player_id, was_owner, now_empty);
    fire_on_player_leave(player_id, false);
    if (was_owner && !now_empty) {
        // transfer_ownership() fires onRoomOwnerChanged internally.
        transfer_ownership();
    }
    // Post the player->room mapping removal to the global strand.
    auto* engine = engine_;
    boost::asio::post(engine_->global_strand(),
                      [engine, player_id]() {
                          engine->global_remove_player_mapping(player_id);
                      });
    if (now_empty) {
        dissolve();
    }
}

void Room::on_prepare_timer(const boost::system::error_code& ec) {
    if (ec) {
        // Cancelled (operation_aborted) or room shutting down.
        return;
    }
    if (state() != RoomState::Preparing) {
        return;
    }
    LOG_INFO("room") << "room " << room_id_
                     << " prepare timeout, dissolving";
    dissolve();
}

void Room::on_all_disconnect_timer(const boost::system::error_code& ec) {
    all_disconnect_timer_armed_ = false;
    if (ec) {
        return;
    }
    // Section 2.2: all-offline timeout runs the standard endGame flow. If the
    // room is still PLAYING, endGame transitions it back to PREPARING (firing
    // onGameEnd). The prepare timeout then handles a lingering dead room.
    if (state() == RoomState::Playing) {
        LOG_INFO("room") << "room " << room_id_
                         << " all-offline timeout, ending game";
        end_game(std::vector<uint8_t>{});
    }
}

// ---------------------------------------------------------------------------
// Dissolve / signal / summary
// ---------------------------------------------------------------------------

void Room::dissolve() {
    if (is_world_) {
        // World chat is never dissolved (section 2.2).
        return;
    }
    if (dissolved_.load(std::memory_order_acquire)) {
        // Idempotency: onRoomDestroyed and save_player callbacks must fire
        // exactly once (section 6.2). Multiple paths (grace timer, prepare
        // timer, dismiss_room, cleanup_expired_rooms) may race to dissolve.
        return;
    }
    dissolved_.store(true, std::memory_order_release);
    prepare_timer_.cancel();
    all_disconnect_timer_.cancel();
    all_disconnect_timer_armed_ = false;
    cancel_all_prepare_grace_timers();
    // Section 2.2 LF5: save player data BEFORE onRoomDestroyed fires. The
    // callback (e.g. AccountEngine::save_player_data_async) accesses global-
    // strand state, so it MUST be posted to the global strand rather than
    // called inline — dissolve() runs on the room strand and the room strand
    // must not touch global-strand-protected state directly (section 3.2).
    // The callback is a no-op if unset (Step 5).
    auto& save_cb = engine_->save_player_callback();
    if (save_cb) {
        auto& gs = engine_->global_strand();
        for (const auto& [pid, seat] : players_) {
            (void)seat;
            boost::asio::post(gs, [cb = save_cb, pid]() { cb(pid); });
        }
    }
    fire_on_room_destroyed();
    LOG_INFO("room") << "room " << room_id_ << " dissolved";
    // Remove from the global table + drop player mappings. The shared_ptr ref
    // held by the table is released here (via post); once the strand drains,
    // the Room is destroyed.
    post_global_cleanup();
}

void Room::deliver_signal(const std::string& signal_data) {
    fire_on_room_signal(signal_data);
}

galaxy::RoomSummary Room::summary() const {
    galaxy::RoomSummary s;
    s.roomId = room_id_;
    s.category = category_;
    s.currentPlayers = player_count();
    s.maxPlayers = max_players_;
    s.state = static_cast<int>(state());
    s.encrypted = encrypted_;
    s.locked = locked();
    s.label = label_;
    return s;
}

void Room::post_global_cleanup() {
    auto* engine = engine_;
    const int rid = room_id_;
    boost::asio::post(engine_->global_strand(),
                      [engine, rid]() { engine->global_remove_room(rid); });
}

// ---------------------------------------------------------------------------
// Hook dispatch shortcuts (forward to the engine; no-op for Step 5)
// ---------------------------------------------------------------------------

void Room::fire_on_room_destroyed() {
    if (is_world_) return;
    engine_->dispatch_on_room_destroyed(room_id_);
}

void Room::fire_on_player_leave(int player_id, bool kicked) {
    if (is_world_) return;
    engine_->dispatch_on_player_leave(room_id_, player_id, kicked);
}

void Room::fire_on_owner_changed(int new_owner_id) {
    if (is_world_) return;
    engine_->dispatch_on_room_owner_changed(room_id_, new_owner_id);
}

void Room::fire_on_ready_changed(int player_id, bool ready) {
    if (is_world_) return;
    engine_->dispatch_on_player_ready_changed(room_id_, player_id, ready);
}

bool Room::fire_on_before_game_start(const std::vector<int>& player_ids) {
    if (is_world_) return false;
    return engine_->dispatch_on_before_game_start(room_id_, player_ids);
}

void Room::fire_on_game_start(const std::vector<int>& player_ids) {
    if (is_world_) return;
    engine_->dispatch_on_game_start(room_id_, player_ids);
}

void Room::fire_on_game_end(const std::vector<uint8_t>& result_data) {
    if (is_world_) return;
    engine_->dispatch_on_game_end(room_id_, result_data);
}

void Room::fire_on_player_reconnected(int player_id) {
    if (is_world_) return;
    engine_->dispatch_on_player_reconnected(player_id, room_id_);
}

void Room::fire_on_room_signal(const std::string& signal_data) {
    if (is_world_) return;
    engine_->dispatch_on_room_signal(room_id_, signal_data);
}

}  // namespace galaxy::room
