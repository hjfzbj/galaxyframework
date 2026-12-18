// room/room.hpp
//
// Per-room state and state machine (section 2.2 of server_design.md).
//
// A Room owns all mutable per-game state: the player seat table, the
// PREPARING/PLAYING phase machine, the encrypted-room password, the label and
// metadata blobs, the room lock, and the two room-bound timers (prepare
// timeout and all-disconnect timeout). Every piece of mutable state is touched
// only on the room's own boost::asio::strand (section 2.2 / 3.2: "single room
// all state changes serialised on its strand").
//
// Lifetime (section 3.2): a Room is held by the global room table via
// shared_ptr. All async callbacks (strand-posted tasks, timer callbacks)
// capture a weak_ptr and lock() before touching state, so a room destroyed
// mid-flight simply drops the pending work. Destruction cancels the timers and
// posts the global-table removal back to the global strand; the shared_ptr ref
// count then reaches 0 once the strand drains.
//
// Threading (section 3.1): the room strand is bound to the io_context of the
// thread that created the room. In the single-threaded default the global
// strand and every room strand share one thread, so synchronous const queries
// from the global strand are safe (section 2.2 design notes); mutations still
// go through post() onto the room strand to honour the strand contract.
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/steady_timer.hpp>

#include "galaxy/types.h"  // RoomSummary
#include "galaxy_export.h"

namespace galaxy::core::config { struct RoomConfig; }

namespace galaxy {

// Forward-declared game-logic host (section 6.2). Step 5 only holds a pointer;
// the full interface is defined in step 6. See RoomEngine::dispatch_on_*.
class IGameLogicHost;

}  // namespace galaxy

namespace galaxy::room {

// Forward declaration (Room holds a non-owning pointer to its engine for hook
// dispatch and global-strand post-backs).
class RoomEngine;

// Room phase (section 2.2: RoomSummary.state). 0=PREPARING, 1=PLAYING.
enum class RoomState : int {
    Preparing = 0,
    Playing = 1,
};

// Compile-time limits (section 2.2).
constexpr std::size_t kMaxRoomMetadataSize = 4096;  // bytes
constexpr std::size_t kMaxRoomLabelSize = 256;      // bytes
constexpr std::size_t kMaxRoomPasswordSize = 32;    // bytes

// Reserved world-chat room id and category (section 2.2).
constexpr int kWorldRoomId = 0;
constexpr const char* kWorldCategory = "__world__";

// A single occupied seat in a room (section 2.2).
struct PlayerSeat {
    int player_id = 0;
    bool is_ready = false;
    bool is_online = true;   // false while disconnected but seat preserved
    int join_order = 0;      // monotonic; used for owner transfer
};

// One game room. All mutating methods run on the room strand; the engine posts
// work onto strand() and reads state through the const accessors.
class GALAXY_API Room : public std::enable_shared_from_this<Room> {
public:
    using Strand = boost::asio::strand<boost::asio::io_context::executor_type>;

    Room(int room_id, std::string category, int max_players, bool encrypted,
         std::string password, std::vector<uint8_t> metadata,
         std::string label, int owner_player_id, bool is_world,
         bool auto_start, Strand strand,
         const galaxy::core::config::RoomConfig& config, RoomEngine* engine);
    ~Room();

    Room(const Room&) = delete;
    Room& operator=(const Room&) = delete;
    Room(Room&&) = delete;
    Room& operator=(Room&&) = delete;

    // The room strand. All state mutations are posted onto it.
    Strand& strand() noexcept { return strand_; }

    // ---- Const accessors (safe to read from the global strand under the
    // single-threaded model; section 2.2 design notes) ----
    // Deferred item 43: the hot scalar fields (state_ / locked_ /
    // owner_player_id_ / player_count_) are std::atomic so that the
    // global-strand const reads in quick_join / get_room_list /
    // cleanup_expired_rooms are well-defined under the C++ memory model even
    // when worker_threads > 1. Container fields (label_ / metadata_ /
    // fled_players_ / players_) are still plain containers: their global-strand
    // readers rely on the spec's single-threaded default (section 3.1:
    // worker_threads defaults to 1; section 3.2: LuaJIT forces worker_threads=1)
    // together with the runtime warning emitted by run_server() when
    // worker_threads > 1. Making those container reads lock-free would require
    // either copy-on-write atomic shared_ptr (heavy for the frequently-mutated
    // seat map) or an asynchronous API change (the synchronous IGalaxyService
    // query contract forbids post-and-wait on the same thread).
    int room_id() const noexcept { return room_id_; }
    const std::string& category() const noexcept { return category_; }
    int max_players() const noexcept { return max_players_; }
    RoomState state() const noexcept {
        return static_cast<RoomState>(state_.load(std::memory_order_acquire));
    }
    bool encrypted() const noexcept { return encrypted_; }
    bool locked() const noexcept {
        return locked_.load(std::memory_order_acquire);
    }
    bool is_world() const noexcept { return is_world_; }
    int owner_player_id() const noexcept {
        return owner_player_id_.load(std::memory_order_acquire);
    }
    const std::string& label() const noexcept { return label_; }
    const std::vector<uint8_t>& metadata() const noexcept { return metadata_; }
    int create_time_ms() const noexcept { return create_time_ms_; }
    // Returns the steady-clock ms at which the room most recently entered the
    // PREPARING phase (construction time, or end_game re-entry). Used by
    // cleanup_expired_rooms as a defense-in-depth backstop for the per-room
    // prepare timer (section 2.2: prepare_timeout measured from PREPARING
    // entry, not from room creation, since a room may cycle
    // PREPARING->PLAYING->PREPARING via end_game).
    int preparing_since_ms() const noexcept {
        return preparing_since_ms_.load(std::memory_order_acquire);
    }
    // True once dissolve() has run. Room-strand tasks check this after
    // weak.lock() to avoid firing hooks on a room that has already fired
    // onRoomDestroyed (section 2.2: dissolve sets the flag, then posts the
    // global-table cleanup; in the window before the table drops the room,
    // new requests may still find it and post tasks).
    bool is_dissolved() const noexcept {
        return dissolved_.load(std::memory_order_acquire);
    }
    int player_count() const noexcept {
        return player_count_.load(std::memory_order_acquire);
    }
    bool is_full() const noexcept { return player_count() >= max_players_; }
    bool has_player_seat(int player_id) const noexcept {
        return players_.find(player_id) != players_.end();
    }
    bool has_fled(int player_id) const noexcept {
        return fled_players_.find(player_id) != fled_players_.end();
    }
    // True if the seated player is currently online (not in the preserved
    // disconnected-seat state, section 2.2).
    bool is_player_online(int player_id) const noexcept {
        auto it = players_.find(player_id);
        return it != players_.end() && it->second.is_online;
    }
    // Plaintext password compare (section 2.2: plaintext in memory).
    bool check_password(const std::string& password) const;

    // ---- Room-internal operations (MUST be invoked on the room strand) ----

    // Add a player seat. Returns false if the seat already exists.
    bool add_player(int player_id);

    // Remove a player seat. Sets `was_owner` if the removed player was the
    // owner and `now_empty` if the room has no players left. Returns false if
    // the player had no seat.
    bool remove_player(int player_id, bool& was_owner, bool& now_empty);

    // Mark a player as fled (active leave). Fled players cannot re-enter the
    // room (section 2.2). Room strand only.
    void mark_fled(int player_id);

    // Transfer ownership to the remaining player with the smallest join_order.
    // Returns the new owner id, or 0 if the room is empty.
    int transfer_ownership();

    // Mark a player ready / unready. Returns false if not seated.
    bool set_ready(int player_id, bool ready);

    // Snapshot the ordered list of seated player ids (by join order).
    std::vector<int> seated_player_ids() const;

    // Seated player ids without the join_order sort (problem 11: broadcast
    // enumeration does not need seating order). Same access pattern as
    // seated_player_ids() (const read on the global-strand default).
    std::vector<int> player_ids_unsorted() const;

    // True when every seated player is ready. An empty room is not "all ready".
    bool all_ready() const;

    // ---- Phase machine (section 2.2) ----
    // start_game: PREPARING -> PLAYING. The onBeforeGameStart hook gates the
    // transition; returns false if the hook rejected or state is wrong.
    bool start_game();
    // end_game: PLAYING -> PREPARING. Resets ready flags, keeps players. No-op
    // (returns false) if not PLAYING.
    bool end_game(const std::vector<uint8_t>& result_data);

    // ---- Lock / metadata / label (room strand) ----
    void lock();
    void unlock();
    bool set_metadata(std::vector<uint8_t> metadata);
    bool set_label(std::string label);

    // ---- Disconnect / reconnect (section 2.2) ----
    // Mark a seated player offline. Sets `all_offline` if no seated player is
    // online. Returns false if the player had no seat.
    bool mark_player_offline(int player_id, bool& all_offline);
    // Restore an offline seat. Succeeds in both PREPARING and PLAYING states
    // (section 2.2: reconnect valid in both phases). Returns false if the
    // player has no seat. Cancels the appropriate disconnect timer
    // (PREPARING grace timer or PLAYING all-offline timer) and fires
    // onPlayerReconnected.
    bool reconnect_seat(int player_id);

    // ---- Timers (room strand) ----
    // Arm the prepare-phase timeout (PREPARING too long -> dissolve).
    void arm_prepare_timer();
    // Arm / reset the all-offline timeout (all players offline -> endGame).
    void arm_all_disconnect_timer();
    void cancel_all_disconnect_timer();
    // Arm the PREPARING-phase per-player grace timer (section 2.2: network
    // disconnect during PREPARING preserves the seat for a configurable grace
    // period; expiry removes the seat and fires onPlayerLeaveRoom).
    void arm_prepare_grace_timer(int player_id);
    // Cancel a specific player's grace timer (e.g. on reconnect or seat
    // removal). No-op if no timer is armed for the player.
    void cancel_prepare_grace_timer(int player_id);
    // Cancel all grace timers (dissolve / state transition to PLAYING).
    void cancel_all_prepare_grace_timers();

    // Dissolve the room: cancel timers, fire onRoomDestroyed, post the global
    // table/mapping cleanup to the global strand.
    void dissolve();

    // Deliver a room signal (room strand). Fires onRoomSignal.
    void deliver_signal(const std::string& signal_data);

    // Build a RoomSummary snapshot (section 2.2: getRoomList entry).
    galaxy::RoomSummary summary() const;

private:
    // Hook dispatch shortcuts (forward to RoomEngine, which guards the null
    // host_ for Step 5). Run on the room strand.
    // Note: create/enter/leave/disconnected hooks are dispatched directly by
    // RoomEngine (it already holds the room id and validates world-room
    // exclusion at the call site), so no fire_on_* wrapper exists for them.
    void fire_on_room_destroyed();
    void fire_on_player_leave(int player_id, bool kicked);
    void fire_on_owner_changed(int new_owner_id);
    void fire_on_ready_changed(int player_id, bool ready);
    bool fire_on_before_game_start(const std::vector<int>& player_ids);
    void fire_on_game_start(const std::vector<int>& player_ids);
    void fire_on_game_end(const std::vector<uint8_t>& result_data);
    void fire_on_player_reconnected(int player_id);
    void fire_on_room_signal(const std::string& signal_data);

    // Timer callbacks (room strand).
    void on_prepare_timer(const boost::system::error_code& ec);
    void on_all_disconnect_timer(const boost::system::error_code& ec);
    void on_prepare_grace_timer(int player_id,
                                const boost::system::error_code& ec);

    // Post the global-strand cleanup for this room (table + mapping removal).
    void post_global_cleanup();

    // ---- Identity / config ----
    const int room_id_;
    const std::string category_;
    const int max_players_;
    const bool encrypted_;
    const std::string password_;        // plaintext, in-memory only
    const bool is_world_;               // world chat: no hooks, never dissolves
    const bool auto_start_;             // matchmade room: skip prepare, auto-start when full (section 2.5)
    const int create_time_ms_;          // steady_clock ms (section 3.1) - audit only
    Strand strand_;
    const galaxy::core::config::RoomConfig& config_;
    RoomEngine* engine_;                // non-owning; engine outlives all rooms

    // ---- Mutable room state (room strand only for container fields;
    // atomic for the hot scalar fields read from the global strand) ----
    // Item 43: state_ / locked_ / owner_player_id_ / player_count_ are atomic
    // so global-strand const reads (quick_join / get_room_list /
    // cleanup_expired_rooms) are data-race-free. The room strand is the sole
    // writer (release stores); global-strand readers use acquire loads.
    std::atomic<int> state_;            // RoomState as int
    std::atomic<bool> locked_;
    std::atomic<int> owner_player_id_;
    std::atomic<int> player_count_;     // mirror of players_.size()
    // Steady-clock ms at the most recent PREPARING entry (construction or
    // end_game re-entry). Atomic so cleanup_expired_rooms can read it on the
    // global strand while the room strand updates it on end_game (section 2.2:
    // prepare_timeout is measured from PREPARING entry, not creation).
    std::atomic<int> preparing_since_ms_;
    std::string label_;
    std::vector<uint8_t> metadata_;
    int next_join_order_ = 0;
    std::map<int, PlayerSeat> players_;      // ordered by player_id
    std::unordered_set<int> fled_players_;   // active-leave players (no re-enter)

    // ---- Timers (bound to the room strand) ----
    boost::asio::steady_timer prepare_timer_;
    boost::asio::steady_timer all_disconnect_timer_;
    // Per-player grace timers for PREPARING-phase disconnects (section 2.2).
    // Keyed by player_id; each timer is independent so one player's grace
    // expiry does not affect other seated players.
    std::map<int, std::unique_ptr<boost::asio::steady_timer>>
        prepare_grace_timers_;
    bool all_disconnect_timer_armed_ = false;
    // Idempotency guard: dissolve() may be invoked from multiple paths
    // (grace timer expiry, prepare timer, dismiss_room, cleanup_expired_rooms).
    // Once true, subsequent dissolve() calls are no-ops so onRoomDestroyed
    // and save_player callbacks fire exactly once (section 6.2). Atomic so
    // room-strand tasks can check it via is_dissolved() to short-circuit
    // work posted before the global table dropped the room.
    std::atomic<bool> dissolved_{false};
};

}  // namespace galaxy::room
