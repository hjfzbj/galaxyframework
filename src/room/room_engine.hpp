// room/room_engine.hpp
//
// Room engine manager (section 2.2 of server_design.md). Owns the global room
// table, the player->room mapping, the monotonic room-id allocator and the
// fixed world-chat room (id=0). All public methods are invoked on the global
// strand (section 3.2); room-internal state mutations are posted onto each
// room's own strand.
//
// Hook dispatch (section 6.2): the engine holds a forward-declared
// IGameLogicHost pointer. For Step 5 the host is nullptr and every hook
// dispatch is a no-op (before-hooks return true == allow); step 6 wires the
// concrete host and the dispatch_on_* bodies invoke the virtual hooks.
//
// Concurrency (section 2.2 / 3.2):
//   * Room table lookup happens on the global strand.
//   * After lookup, state-changing work is posted to the room strand.
//   * Room strand hooks MUST NOT synchronously call global-strand APIs; the
//     engine exposes post-on-global helpers for the room strand to use.
//   * In the single-threaded default (io_context(0)) the global strand and all
//     room strands share one thread, so const room-state queries used for
//     validation are safe to read inline; mutations still go through post().
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <functional>
#include <utility>
#include <vector>

#include <boost/asio.hpp>

#include "concurrency/global_strand_monitor.hpp"
#include "galaxy/types.h"  // RoomSummary
#include "galaxy_export.h"
#include "room.hpp"
#include "session.hpp"  // GlobalStrand

namespace galaxy::core::config { struct RoomConfig; }

namespace galaxy {

// Forward-declared game-logic host (section 6.2). Step 5 holds only a pointer.
class IGameLogicHost;

}  // namespace galaxy

namespace galaxy::room {

// Async reconnect result callback. Invoked on the global strand with
// err_code::Success or err_code::ReconnectFailed.
using ReconnectCallback = std::function<void(int err_code)>;

class GALAXY_API RoomEngine {
public:
    // Construct the engine. `global_strand` protects the room table and the
    // player->room mapping. `io` is used to create per-room strands and timers
    // (section 3.1: room strand bound to the creating thread's io_context).
    // `host` may be nullptr for Step 5 (all hook dispatch becomes no-op).
    // `monitor` is the global strand backlog monitor (section 3.1); may be
    // nullptr, in which case global-strand posts degrade to plain posts.
    RoomEngine(galaxy::core::net::GlobalStrand& global_strand,
               boost::asio::io_context& io,
               const galaxy::core::config::RoomConfig& config,
               galaxy::IGameLogicHost* host,
               galaxy::core::concurrency::GlobalStrandMonitor* monitor = nullptr);
    ~RoomEngine();

    RoomEngine(const RoomEngine&) = delete;
    RoomEngine& operator=(const RoomEngine&) = delete;
    RoomEngine(RoomEngine&&) = delete;
    RoomEngine& operator=(RoomEngine&&) = delete;

    // Set the game-logic host (section 6.2). The constructor accepts nullptr
    // (Step 5); the bootstrap calls set_host once the host is loaded so the
    // dispatch_on_* methods invoke the virtual hooks. Non-owning; the host
    // outlives the engine. Must be called on the global strand.
    void set_host(galaxy::IGameLogicHost* host) noexcept { host_ = host; }

    // ---- Create / join / leave / kick (section 2.2) -------------------------
    // Create a room. The creator becomes the owner and first seated player.
    // On success returns err_code::Success (0) and fills out_room_id; on
    // failure returns MetadataTooLarge(2012) / LabelTooLong(2013) or a hook
    // rejection. The onBeforeRoomCreate hook runs on the GLOBAL strand
    // (section 2.2); onRoomCreated is posted to the room strand.
    int create_room(int owner_player_id, const std::string& category,
                    int max_players, bool encrypted, const std::string& password,
                    const std::vector<uint8_t>& metadata,
                    const std::string& label, bool auto_start,
                    int& out_room_id);

    // Join by room id. Encrypted rooms require the plaintext password.
    // Validates on the global strand (RoomNotFound / AlreadyInRoom /
    // PlayerKicked-fled / PasswordTooLong / WrongPassword / RoomFull /
    // RoomLocked); the onBeforePlayerEnter hook and seat mutation run on the
    // room strand.
    //
    // Problem 8: when `on_complete` is provided, a successful synchronous
    // precondition returns Success and the final second-check result is
    // delivered asynchronously on the GLOBAL strand via on_complete
    // (Success / RoomFull / RoomLocked / RoomNotFound); on failure the
    // optimistic player->room mapping is cleared BEFORE the callback runs.
    // Synchronous precondition failures still return the error code
    // immediately (on_complete not invoked). When on_complete is empty the
    // legacy int result is returned.
    using JoinRoomCallback = std::function<void(int err_code)>;
    using QuickJoinCallback = std::function<void(int err_code, int room_id)>;
    int join_room(int room_id, int player_id, const std::string& password,
                  JoinRoomCallback on_complete = {});

    // Quick join: pick the most recent (highest id) non-full, non-encrypted,
    // unlocked PREPARING room of `category` (problem 20: reverse iteration of
    // the ordered room table stops at the first match) and join it. Fills
    // out_room_id on success. `on_complete(err_code, room_id)` receives the
    // asynchronous seat result by value on the global strand (problem 8).
    int quick_join(const std::string& category, int player_id,
                   int& out_room_id, QuickJoinCallback on_complete = {});

    // Active leave (flee): the player cannot re-enter the same room (section
    // 2.2). The onBeforePlayerLeaveRoom(kicked=false) hook gates the leave;
    // ownership is transferred by join order; an empty room is dissolved.
    int leave_room(int player_id);
    // Force-remove a player's seat without consulting any business hook.
    // Used when the account itself is being deleted (GM purge / GDPR delete):
    // the player is going away regardless of game state, so the
    // onBeforePlayerLeaveRoom gate must NOT be allowed to block the removal
    // (a "cannot leave during a match" rule would strand the seat). No
    // business hook fires at all — the account's data is already gone, so a
    // hook that touches player state would be unsafe. Ownership transfer,
    // empty-room dissolution and the player->room mapping cleanup still run.
    // Global strand only; the seat removal itself runs on the room strand.
    void force_remove_player(int player_id);

    // Owner-only kick, PREPARING state only. The onBeforePlayerLeaveRoom
    // (kicked=true) hook gates the kick; on success onPlayerLeaveRoom(kicked=
    // true) -> onPlayerKicked fires.
    int kick(int owner_player_id, int target_player_id, int reason);

    // ---- Ready / phase (section 2.2) ----------------------------------------
    // Set ready / unready. Fires onPlayerReadyChanged immediately (room strand).
    int set_ready(int player_id, bool ready);

    // Owner-started game start: PREPARING -> PLAYING. The onBeforeGameStart
    // hook gates the transition.
    int start_game(int owner_player_id);

    // End the current game: PLAYING -> PREPARING, reset ready flags, keep
    // players. Fires onGameEnd. No-op if not PLAYING.
    int end_game(int room_id, const std::vector<uint8_t>& result_data);

    // ---- Lock / metadata / label / signal (section 2.2) --------------------
    int lock_room(int room_id);
    int unlock_room(int room_id);
    int set_room_metadata(int room_id, const std::vector<uint8_t>& metadata);
    int set_room_label(int room_id, const std::string& label);

    // Post a signal to the room strand; triggers onRoomSignal. Returns false
    // if the room was not found (no task posted). signal_data is ASCII, capped
    // by RoomConfig.signal_max_length.
    bool send_room_signal(int room_id, const std::string& signal_data);

    // ---- Dissolve (section 2.2) ---------------------------------------------
    // Force-dissolve a room (admin / shutdown). Cancels timers, fires
    // onRoomDestroyed, removes from the global table.
    int dismiss_room(int room_id);

    // ---- Reconnect / disconnect (section 2.2) -------------------------------
    // Reconnect a previously-disconnected player to their preserved seat.
    // Succeeds in both PREPARING and PLAYING states (section 2.2). The
    // validation runs on the room strand to serialise with state changes; the
    // result is delivered asynchronously via `cb` on the global strand
    // (section 2.2: "if the room has been dissolved or its state changed
    // during validation, return reconnect-failure directly without triggering
    // any hooks"). A synchronous pre-check on the global strand rejects
    // obviously-invalid requests immediately (cb invoked inline on the global
    // strand).
    void reconnect_player(int player_id, int room_id, ReconnectCallback cb);

    // Network disconnect: preserve the seat, mark the player offline, and arm
    // the all-disconnect timer if every seated player is now offline. Called
    // by the session disconnect path. `intentional` mirrors the session
    // disconnect reason (section 2.2).
    void handle_player_disconnect(int player_id, bool intentional);

    // ---- Queries (global strand; section 2.2) -------------------------------
    // Filter active (non-world) rooms by label key=val pairs and player-count
    // range. minSize/maxSize <= 0 mean "no bound". limit <= 0 -> a sane default.
    std::vector<galaxy::RoomSummary> get_room_list(const std::string& label,
                                                    int min_size, int max_size,
                                                    int limit) const;
    std::vector<int> get_room_players(int room_id) const;
    int get_room_owner(int room_id) const;
    int get_room_player_count(int room_id) const;
    std::vector<uint8_t> get_room_metadata(int room_id) const;
    std::string get_room_label(int room_id) const;
    bool is_player_connected_in_room(int room_id, int player_id) const;
    // Returns the room id the player is currently in, or 0 if none / world.
    int get_player_room_id(int player_id) const;
    // Synchronous precondition check for 0x0012 reconnect (section 2.2).
    // Returns true if the player is mapped to a non-dissolved room and still
    // has a seat (i.e. did not voluntarily leave / flee). Returns false if the
    // room dissolved, the player fled, or the mapping is gone. Global-strand
    // only (reads player_to_room_ and find_room).
    bool can_reconnect_to_room(int player_id) const;
    // True if the player is currently seated in a non-world room whose state
    // is Playing (i.e. an active match). Used by §5.2 掉线保留 to decide
    // whether a passive disconnect / single-end-login replacement retains the
    // in-memory player object. Global-strand only (reads player_to_room_ and
    // the atomic room state_).
    bool is_player_in_match(int player_id) const;

    // ---- World chat (section 2.2) -------------------------------------------
    // The fixed world-chat room (id=0). Players join / leave freely; no hooks.
    int join_world(int player_id);
    int leave_world(int player_id);
    bool is_world_room(int room_id) const;
    // Returns the seated player IDs of the world room (id=0). Unlike
    // get_room_players — which deliberately returns empty for the world room
    // (is_world() guard) — this method exposes the world room's player set so
    // that broadcastGlobal can enumerate all online players (section 6.1:
    // "every online player is in the world room"). Global strand only; relies
    // on the single-threaded default (section 3.1: worker_threads=1).
    std::vector<int> get_world_room_players() const;

    // ---- Internal: called from a room strand via post-on-global -------------
    // Post a task onto a room's strand (section 6.2: room-bound timer callbacks
    // fire on the room strand). Returns false if the room was not found (the
    // task is not posted). The task captures a weak_ptr<Room> internally so it
    // is safely dropped if the room dissolves before execution.
    bool post_to_room_strand(int room_id, std::function<void()> task);
    // Remove a player from the global player->room mapping. Room-strand side
    // posts this after a leave/kick so the mapping stays consistent.
    void global_remove_player_mapping(int player_id);
    // Remove a room from the global table and drop every player mapping that
    // still points at it (dissolve cleanup).
    void global_remove_room(int room_id);
    // Periodic maintenance (global strand): dissolve PREPARING rooms whose
    // prepare timeout has elapsed. Defensive fallback alongside the per-room
    // prepare timer.
    void cleanup_expired_rooms();

    // ---- Hook dispatch (section 6.2) ----------------------------------------
    // before-hooks return bool (true = allow). For Step 5 (host_ == nullptr)
    // they return true and log at DEBUG; the actual host_->onXxx call is wired
    // in step 6 once IGameLogicHost is fully defined.
    bool dispatch_on_before_room_create(int creator_id, const std::string& category,
                                        int max_players, bool encrypted,
                                        const std::vector<uint8_t>& metadata,
                                        const std::string& label);
    void dispatch_on_room_created(int room_id, const std::string& category,
                                  int max_players,
                                  const std::vector<uint8_t>& metadata,
                                  const std::string& label);
    void dispatch_on_room_destroyed(int room_id);
    bool dispatch_on_before_player_enter(int room_id, int player_id,
                                          bool on_room_strand = true);
    void dispatch_on_player_enter(int room_id, int player_id);
    bool dispatch_on_before_player_leave(int room_id, int player_id, bool kicked);
    void dispatch_on_player_leave(int room_id, int player_id, bool kicked);
    void dispatch_on_player_kicked(int room_id, int player_id, int kicker_id,
                                   int reason);
    void dispatch_on_room_owner_changed(int room_id, int new_owner_id);
    void dispatch_on_player_ready_changed(int room_id, int player_id, bool ready);
    bool dispatch_on_before_game_start(int room_id,
                                       const std::vector<int>& player_ids);
    void dispatch_on_game_start(int room_id, const std::vector<int>& player_ids);
    void dispatch_on_game_end(int room_id, const std::vector<uint8_t>& result_data);
    void dispatch_on_player_reconnected(int player_id, int room_id);
    void dispatch_on_player_disconnected(int player_id, int room_id,
                                         bool intentional);
    void dispatch_on_room_signal(int room_id, const std::string& signal_data);

    // Accessors used by Room (room strand) to post global-strand work.
    galaxy::core::net::GlobalStrand& global_strand() noexcept {
        return global_strand_;
    }
    boost::asio::io_context& io_context() noexcept { return io_; }

    // Set the save-player callback (section 2.2 LF5). Called by Room::dissolve
    // for each seated player BEFORE onRoomDestroyed fires. The callback is
    // posted to the global strand (e.g. AccountEngine::save_player_data_async).
    void set_save_player_callback(std::function<void(int)> cb) {
        save_player_callback_ = std::move(cb);
    }
    std::function<void(int)>& save_player_callback() noexcept {
        return save_player_callback_;
    }

    // Set the room-lifecycle callback for the chat engine (section 2.4:
    // room channel created/destroyed with the room). Called on the global
    // strand from dispatch_on_room_created / dispatch_on_room_destroyed.
    void set_room_chat_lifecycle_callback(
        std::function<void(int room_id, bool created)> cb) {
        room_chat_lifecycle_cb_ = std::move(cb);
    }

private:
    // Lookup a live room by id (global strand). Returns nullptr if not found.
    std::shared_ptr<Room> find_room(int room_id) const;
    // Resolve the room a player is currently in. Returns nullptr if none.
    std::shared_ptr<Room> find_player_room(int player_id) const;
    // Allocate the next monotonic room id (>= 1; 0 reserved for world chat).
    int allocate_room_id();
    // Build a fresh room strand bound to the engine's io_context.
    Room::Strand make_room_strand();
    // Internal shared create path used by create_room (and world init).
    std::shared_ptr<Room> build_room(int room_id, const std::string& category,
                                     int max_players, bool encrypted,
                                     const std::string& password,
                                     const std::vector<uint8_t>& metadata,
                                     const std::string& label,
                                     int owner_player_id, bool is_world,
                                     bool auto_start);

    // ---- References (not owned) ---------------------------------------------
    galaxy::core::net::GlobalStrand& global_strand_;
    boost::asio::io_context& io_;
    const galaxy::core::config::RoomConfig& config_;
    galaxy::IGameLogicHost* host_;  // may be nullptr for Step 5
    // Global strand backlog monitor (section 3.1); nullptr when not wired.
    galaxy::core::concurrency::GlobalStrandMonitor* monitor_ = nullptr;
    // Save-player callback (section 2.2 LF5: dissolve saves player data before
    // onRoomDestroyed). Posted to the global strand by Room::dissolve().
    std::function<void(int player_id)> save_player_callback_;
    // Room-lifecycle callback for the chat engine (section 2.4: room channel
    // created/destroyed with the room). Invoked on the global strand.
    std::function<void(int room_id, bool created)> room_chat_lifecycle_cb_;

    // ---- Global state (global strand only) ----------------------------------
    // Ordered by room id (problem 13/20): get_room_list and quick_join walk
    // it in descending id order and stop early.
    std::map<int, std::shared_ptr<Room>> rooms_;
    // Room label parse cache (problem 13): room_id -> (raw label, parsed kv).
    // Global strand only; mutable for lazy population from const
    // get_room_list(). Validated by comparing the raw label string, so a
    // set_room_label on the room strand is picked up on the next read.
    mutable std::unordered_map<
        int, std::pair<std::string, std::map<std::string, std::string>>>
        label_cache_;
    std::unordered_map<int, int> player_to_room_;  // player_id -> room_id
    int next_room_id_ = 1;                          // 0 reserved for world chat
    std::shared_ptr<Room> world_room_;              // fixed id=0, never dissolved

    // Returns true if the player currently has a LIVE seat in a non-dissolved
    // room (i.e. is actively playing). A stale player_to_room_ mapping pointing
    // at a dissolved room, or a mapping left after a voluntary leave (fled),
    // returns false. Used by create_room/join_room/quick_join to implement the
    // AlreadyInRoom check without blocking players whose previous room is gone.
    // Global-strand only. Lazily cleans up stale mappings.
    bool is_player_actively_in_room(int player_id);

    // Build a RuntimeContext for a room hook (section 6.5). playerId is the
    // relevant player (creator, entering/leaving player, kicker, etc.); for
    // server-internal events (room create/destroy with no player context) use
    // 0. roomId is the room the hook pertains to. executionMode is "room"
    // (section 6.5: one value per engine, like "match" for match hooks).
    galaxy::RuntimeContext make_room_context(int player_id, int room_id) const;
};

}  // namespace galaxy::room
