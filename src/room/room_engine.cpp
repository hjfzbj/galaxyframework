// room/room_engine.cpp
//
// Implementation of the room engine manager (section 2.2 of server_design.md).
//
// Owns the global room table (room_id -> shared_ptr<Room>), the player->room
// mapping, the monotonic room-id allocator (>= 1; 0 reserved for world chat)
// and the fixed world-chat room. Every public method is invoked on the global
// strand (section 3.2: global state protection). Room-internal state mutations
// are posted onto each room's own strand (section 2.2 strand exclusivity).
//
// Lifetime / concurrency (section 3.2):
//   * The room table and player->room mapping live on the global strand.
//   * Room objects are held by shared_ptr. Posted room-strand tasks capture a
//     weak_ptr<Room> and lock() before touching state, so a room dissolved
//     mid-flight simply drops the pending work.
//   * The engine outlives all rooms (Room holds a raw RoomEngine*); posted
//     tasks may capture the engine pointer safely.
//   * In the single-threaded default (io_context(0)) the global strand and all
//     room strands share one thread, so const room-state reads used for
//     synchronous validation are safe inline (section 2.2 design notes);
//     mutations still go through post() onto the room strand.
//
// Hook dispatch (section 6.2): for Step 5 the game-logic host is nullptr and
// every hook dispatch is a no-op (before-hooks return true == allow). Step 6
// wires the concrete host and the dispatch_on_* bodies invoke the virtual
// hooks. Room-strand hooks MUST NOT synchronously call global-strand APIs
// (deadlock prevention, section 2.2); use post-on-global instead.
#include "room_engine.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <utility>

#include "caller_context.hpp"  // CallerStrandScope (section 6.1 thread-local bridge)
#include "config/config_loader.hpp"  // RoomConfig
#include "galaxy/IGameLogicHost.h"  // full definition for host_->onXxx calls
#include "galaxy_version.h"  // versionString() for RuntimeContext.serverVersion
#include "log/logger.hpp"
#include "utils/hook_timer.hpp"  // HookTimer for §3.1 hook-duration monitoring
#include "utils/platform/platform.hpp"  // steady_now_ms
#include "protocol_constants.hpp"  // err_code constants

namespace galaxy::room {

using galaxy::core::config::RoomConfig;
using galaxy::core::net::GlobalStrand;
using galaxy::core::platform::steady_now_ms;

// err_code is a namespace (galaxy::core::net::err_code); alias it so call
// sites read cleanly without a using-declaration (which is illegal on a
// namespace).
namespace err_code = galaxy::core::net::err_code;

namespace {

// Current system clock time in milliseconds (section 6.5: serverTime uses
// the system clock, consistent with getServerTime).
int64_t now_system_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Parse a label string of the form "k1=v1;k2=v2" into an ordered map. Empty
// segments and malformed segments (no '=' or empty key) are skipped. Used by
// get_room_list for precise key=value match filtering (section 2.2).
std::map<std::string, std::string> parse_label(const std::string& label) {
    std::map<std::string, std::string> out;
    if (label.empty()) {
        return out;
    }
    std::size_t start = 0;
    while (start <= label.size()) {
        std::size_t sep = label.find(';', start);
        std::string token = (sep == std::string::npos)
            ? label.substr(start)
            : label.substr(start, sep - start);
        if (!token.empty()) {
            std::size_t eq = token.find('=');
            if (eq != std::string::npos && eq > 0) {
                out[token.substr(0, eq)] = token.substr(eq + 1);
            }
        }
        if (sep == std::string::npos) {
            break;
        }
        start = sep + 1;
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

RoomEngine::RoomEngine(GlobalStrand& global_strand, boost::asio::io_context& io,
                       const RoomConfig& config, galaxy::IGameLogicHost* host,
                       galaxy::core::concurrency::GlobalStrandMonitor* monitor)
    : global_strand_(global_strand), io_(io), config_(config), host_(host),
      monitor_(monitor) {
    // Create the world-chat room (fixed id=0). It never dissolves, fires no
    // hooks, is invisible to get_room_list and never consumes a normal id.
    world_room_ = build_room(kWorldRoomId, kWorldCategory,
                             config_.max_players_limit, /*encrypted=*/false,
                             /*password=*/std::string{}, /*metadata=*/{},
                             /*label=*/std::string{}, /*owner_player_id=*/0,
                             /*is_world=*/true, /*auto_start=*/false);
    rooms_[kWorldRoomId] = world_room_;
    LOG_INFO("room") << "world chat room created (id=0)";
}

RoomEngine::~RoomEngine() {
    // Release the global table references. Room destructors cancel their own
    // timers. Pending room-strand tasks hold weak_ptrs that will fail to lock.
    rooms_.clear();
    world_room_.reset();
}

// ---------------------------------------------------------------------------
// Internal helpers (global strand)
// ---------------------------------------------------------------------------

std::shared_ptr<Room> RoomEngine::find_room(int room_id) const {
    auto it = rooms_.find(room_id);
    if (it == rooms_.end()) {
        return nullptr;
    }
    // Section 2.2: a dissolved room has already fired onRoomDestroyed; treat
    // it as gone so new requests fail fast instead of posting room-strand
    // tasks that would fire hooks after destruction. The room is still in the
    // table only because dissolve() posts the table removal asynchronously.
    if (it->second->is_dissolved()) {
        return nullptr;
    }
    return it->second;
}

std::shared_ptr<Room> RoomEngine::find_player_room(int player_id) const {
    auto it = player_to_room_.find(player_id);
    if (it == player_to_room_.end()) {
        return nullptr;
    }
    // The mapping may lag behind a dissolve (the room strand posts the table
    // removal back to the global strand); tolerate a stale entry gracefully.
    return find_room(it->second);
}

int RoomEngine::allocate_room_id() {
    // 0 is reserved for the world-chat room; normal rooms start at 1.
    return next_room_id_++;
}

Room::Strand RoomEngine::make_room_strand() {
    // Each room strand is bound to the main io_context (the same one hosting
    // the global strand), section 3.1.
    return Room::Strand(io_.get_executor());
}

std::shared_ptr<Room> RoomEngine::build_room(
    int room_id, const std::string& category, int max_players, bool encrypted,
    const std::string& password, const std::vector<uint8_t>& metadata,
    const std::string& label, int owner_player_id, bool is_world,
    bool auto_start) {
    return std::make_shared<Room>(room_id, category, max_players, encrypted,
                                  password, metadata, label, owner_player_id,
                                  is_world, auto_start, make_room_strand(),
                                  std::cref(config_), this);
}

// ---------------------------------------------------------------------------
// Create / join / quick-join (section 2.2)
// ---------------------------------------------------------------------------

int RoomEngine::create_room(int owner_player_id, const std::string& category,
                            int max_players, bool encrypted,
                            const std::string& password,
                            const std::vector<uint8_t>& metadata,
                            const std::string& label, bool auto_start,
                            int& out_room_id) {
    // ---- Basic validation (global strand) ----
    if (metadata.size() > kMaxRoomMetadataSize) {
        return err_code::MetadataTooLarge;
    }
    if (label.size() > kMaxRoomLabelSize) {
        return err_code::LabelTooLong;
    }
    if (encrypted && password.size() > kMaxRoomPasswordSize) {
        // Section 2.2: encrypted-room password max 32 bytes. WrongPassword
        // is reserved for join-time mismatch; a length violation uses a
        // dedicated code so the client can distinguish the two conditions.
        return err_code::PasswordTooLong;
    }
    // A player already in a normal room cannot create another. Stale mappings
    // (dissolved room or fled) are cleaned up by is_player_actively_in_room.
    if (is_player_actively_in_room(owner_player_id)) {
        return err_code::AlreadyInRoom;
    }
    // Clamp max_players into the configured valid range.
    int eff_max = max_players;
    if (eff_max < 2) {
        eff_max = 2;
    }
    if (eff_max > config_.max_players_limit) {
        eff_max = config_.max_players_limit;
    }

    // onBeforeRoomCreate runs on the GLOBAL strand (synchronous, section 2.2);
    // its result is available now, so a rejection maps directly to a return
    // code.
    if (!dispatch_on_before_room_create(owner_player_id, category, eff_max,
                                        encrypted, metadata, label)) {
        LOG_INFO("room") << "onBeforeRoomCreate rejected creator="
                         << owner_player_id << " category=" << category;
        return err_code::MsgIntercepted;
    }

    const int room_id = allocate_room_id();
    auto room = build_room(room_id, category, eff_max, encrypted, password,
                           metadata, label, owner_player_id,
                           /*is_world=*/false, auto_start);
    rooms_[room_id] = room;
    player_to_room_[owner_player_id] = room_id;
    out_room_id = room_id;

    // Post room-strand work: seat the owner, arm the prepare timer, then fire
    // onRoomCreated. Strand FIFO guarantees this runs before any later post
    // for the same room (e.g. a set_ready from the client).
    auto weak = std::weak_ptr<Room>(room);
    const int rid = room_id;
    const int owner = owner_player_id;
    boost::asio::post(room->strand(), [weak, rid, owner, this]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        r->add_player(owner);
        r->arm_prepare_timer();
        dispatch_on_room_created(rid, r->category(), r->max_players(),
                                 r->metadata(), r->label());
    });

    LOG_INFO("room") << "room " << room_id << " created by player "
                     << owner_player_id << " category=" << category
                     << " max=" << eff_max << " encrypted=" << encrypted;
    return err_code::Success;
}

int RoomEngine::join_room(int room_id, int player_id, const std::string& password,
                          JoinRoomCallback on_complete) {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return err_code::RoomNotFound;
    }
    if (is_player_actively_in_room(player_id)) {
        return err_code::AlreadyInRoom;
    }
    // Fled players cannot re-enter (section 2.2: active leave = flee).
    if (room->has_fled(player_id)) {
        return err_code::PlayerKicked;
    }
    // Section 2.2: encrypted-room password max 32 bytes. Reject oversized
    // passwords with PasswordTooLong rather than WrongPassword so the client
    // can distinguish the two (matches create_room behaviour).
    if (room->encrypted() && password.size() > kMaxRoomPasswordSize) {
        return err_code::PasswordTooLong;
    }
    // Password compare (const read; plaintext in memory, section 2.2).
    if (!room->check_password(password)) {
        return err_code::WrongPassword;
    }
    // Const reads for full / locked; the room-strand task re-checks these
    // because they may change between the global-strand validation and the
    // room-strand execution.
    if (room->is_full()) {
        return err_code::RoomFull;
    }
    if (room->locked()) {
        return err_code::RoomLocked;
    }

    // onBeforePlayerEnterRoom runs on the GLOBAL strand (synchronous, section
    // 2.2); its result is available now, so a rejection maps directly to a
    // return code (matches onBeforeRoomCreate behaviour). The hook only needs
    // room_id and player_id (both available on the global strand); it must not
    // access room-internal mutable state.
    if (!dispatch_on_before_player_enter(room->room_id(), player_id,
                                         /*on_room_strand=*/false)) {
        LOG_INFO("room") << "onBeforePlayerEnterRoom rejected player="
                         << player_id << " room=" << room->room_id();
        return err_code::MsgIntercepted;
    }

    // Optimistically claim the player->room mapping (global state) so that a
    // concurrent join attempt for the same player is rejected as AlreadyInRoom
    // before the room-strand task runs. If the room dissolves or mutable
    // conditions change before the room-strand task runs, the task posts the
    // mapping removal back to the global strand and (problem 8) reports the
    // actual failure via on_complete instead of silently rolling back.
    player_to_room_[player_id] = room_id;

    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, player_id, on_complete, this]() {
        auto r = weak.lock();
        if (!r) {
            // Room dissolved before the task ran: drop the optimistic mapping
            // then report RoomNotFound (problem 8).
            core::concurrency::post_to_strand(monitor_, global_strand_,
                [this, player_id, on_complete]() {
                    player_to_room_.erase(player_id);
                    if (on_complete) on_complete(err_code::RoomNotFound);
                });
            return;
        }
        // Section 2.2: a dissolved room has already fired onRoomDestroyed;
        // do not fire any more hooks. Undo the optimistic mapping.
        if (r->is_dissolved()) {
            core::concurrency::post_to_strand(monitor_, global_strand_,
                [this, player_id, on_complete]() {
                    player_to_room_.erase(player_id);
                    if (on_complete) on_complete(err_code::RoomNotFound);
                });
            return;
        }
        // Re-validate mutable conditions on the room strand (serial).
        if (r->is_full() || r->locked()) {
            const int fail = r->is_full() ? err_code::RoomFull
                                          : err_code::RoomLocked;
            core::concurrency::post_to_strand(monitor_, global_strand_,
                [this, player_id, on_complete, fail]() {
                    player_to_room_.erase(player_id);
                    if (on_complete) on_complete(fail);
                });
            return;
        }
        r->add_player(player_id);
        const int rid = r->room_id();
        dispatch_on_player_enter(rid, player_id);
        LOG_DEBUG("room") << "player " << player_id << " joined room "
                          << rid;
        if (on_complete) {
            // Report the final seat result on the global strand.
            core::concurrency::post_to_strand(monitor_, global_strand_,
                [on_complete]() { on_complete(err_code::Success); });
        }
    });

    return err_code::Success;
}

int RoomEngine::quick_join(const std::string& category, int player_id,
                           int& out_room_id, QuickJoinCallback on_complete) {
    if (is_player_actively_in_room(player_id)) {
        return err_code::AlreadyInRoom;
    }
    // Pick the most recent (highest id) non-full, non-encrypted, unlocked,
    // PREPARING room of the requested category (section 2.2). Problem 20:
    // rooms_ is ordered by id; reverse iteration stops at the first match, so
    // no full-table scan is needed.
    std::shared_ptr<Room> picked;
    for (auto it = rooms_.rbegin(); it != rooms_.rend(); ++it) {
        const auto& r = it->second;
        if (r->is_world()) {
            continue;
        }
        if (r->category() != category) {
            continue;
        }
        if (r->encrypted()) {
            continue;
        }
        if (r->locked()) {
            continue;
        }
        if (r->state() != RoomState::Preparing) {
            continue;
        }
        if (r->is_full()) {
            continue;
        }
        if (r->has_fled(player_id)) {
            continue;
        }
        picked = r;
        break;  // highest-id usable room
    }
    if (!picked) {
        return err_code::RoomNotFound;
    }
    out_room_id = picked->room_id();
    // Reuse the by-id join path (no password; non-encrypted room). Problem 8:
    // the completion callback carries err_code + room_id BY VALUE.
    if (on_complete) {
        const int rid = picked->room_id();
        return join_room(rid, player_id, std::string{},
            [on_complete, rid](int ec) { on_complete(ec, rid); });
    }
    return join_room(picked->room_id(), player_id, std::string{});
}

// ---------------------------------------------------------------------------
// Leave / kick (section 2.2)
// ---------------------------------------------------------------------------

int RoomEngine::leave_room(int player_id) {
    auto room = find_player_room(player_id);
    if (!room) {
        return err_code::NotInRoom;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, player_id, this]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        if (r->is_dissolved()) {
            return;
        }
        if (!r->has_player_seat(player_id)) {
            return;
        }
        // onBeforePlayerLeaveRoom(kicked=false); the hook may intercept (e.g.
        // game in progress, section 2.2).
        if (!dispatch_on_before_player_leave(r->room_id(), player_id, false)) {
            return;
        }
        bool was_owner = false;
        bool now_empty = false;
        r->remove_player(player_id, was_owner, now_empty);
        // Active leave = flee: the player cannot re-enter this room.
        r->mark_fled(player_id);
        dispatch_on_player_leave(r->room_id(), player_id, false);
        if (was_owner && !now_empty) {
            r->transfer_ownership();
        }
        // Section 2.2: do NOT erase player_to_room_ here. The mapping is kept
        // (with the player's seat removed) so can_reconnect_to_room can detect
        // the fled state and reject the 0x0012 reconnect with ReconnectFailed.
        // is_player_actively_in_room returns false for fled players (no seat),
        // so the player can still create/join a different room.
        if (now_empty) {
            // Section 2.2: an empty room is dissolved.
            r->dissolve();
        }
        LOG_DEBUG("room") << "player " << player_id << " left room "
                          << r->room_id();
    });
    return err_code::Success;
}

void RoomEngine::force_remove_player(int player_id) {
    // See header: no Before-hook gate, no business hooks. Account deletion
    // (section 2.1 deleteAccount / §2.6 purge_inactive) path only.
    auto room = find_player_room(player_id);
    if (!room) {
        return;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, player_id, this]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        if (r->is_dissolved() || !r->has_player_seat(player_id)) {
            return;
        }
        bool was_owner = false;
        bool now_empty = false;
        r->remove_player(player_id, was_owner, now_empty);
        if (was_owner && !now_empty) {
            r->transfer_ownership();
        }
        // Unlike leave_room, the mapping is erased: the account no longer
        // exists, so there is nothing to reconnect to.
        core::concurrency::post_to_strand(monitor_, global_strand_,
            [this, player_id]() {
                player_to_room_.erase(player_id);
            });
        if (now_empty) {
            r->dissolve();
        }
        LOG_DEBUG("room") << "player " << player_id
                          << " force-removed from room " << r->room_id()
                          << " (account deleted)";
    });
}

int RoomEngine::kick(int owner_player_id, int target_player_id, int reason) {
    auto room = find_player_room(owner_player_id);
    if (!room) {
        return err_code::NotInRoom;
    }
    if (room->owner_player_id() != owner_player_id) {
        return err_code::NotOwner;
    }
    // Section 2.2: the owner cannot kick themselves; leaving the room must
    // use the leave_room path so onPlayerKicked semantics stay meaningful.
    if (target_player_id == owner_player_id) {
        return err_code::CannotKickSelf;
    }
    // Section 2.2: kick is allowed only in the PREPARING phase.
    if (room->state() != RoomState::Preparing) {
        return err_code::NotInPreparePhase;
    }
    if (!room->has_player_seat(target_player_id)) {
        return err_code::NotInRoom;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, owner_player_id, target_player_id,
                                       reason, this]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        if (r->is_dissolved()) {
            return;
        }
        if (r->state() != RoomState::Preparing) {
            return;
        }
        // Re-validate ownership on the room strand: the caller may have left
        // (transferring ownership) between the global-strand check and this
        // strand execution (section 2.2 / 3.2 race protection).
        if (r->owner_player_id() != owner_player_id) {
            return;
        }
        if (!r->has_player_seat(target_player_id)) {
            return;
        }
        // onBeforePlayerLeaveRoom(kicked=true); the hook may intercept (e.g.
        // preserve an observer, section 2.2).
        if (!dispatch_on_before_player_leave(r->room_id(), target_player_id,
                                             true)) {
            return;
        }
        bool was_owner = false;
        bool now_empty = false;
        r->remove_player(target_player_id, was_owner, now_empty);
        dispatch_on_player_leave(r->room_id(), target_player_id, true);
        // Section 2.2: onPlayerLeaveRoom(kicked=true) -> onPlayerKicked.
        dispatch_on_player_kicked(r->room_id(), target_player_id,
                                  owner_player_id, reason);
        if (was_owner && !now_empty) {
            r->transfer_ownership();
        }
        core::concurrency::post_to_strand(monitor_, global_strand_,
            [this, target_player_id]() {
                player_to_room_.erase(target_player_id);
            });
        if (now_empty) {
            r->dissolve();
        }
        LOG_DEBUG("room") << "player " << target_player_id
                          << " kicked from room " << r->room_id()
                          << " by " << owner_player_id;
    });
    return err_code::Success;
}

// ---------------------------------------------------------------------------
// Ready / phase (section 2.2)
// ---------------------------------------------------------------------------

int RoomEngine::set_ready(int player_id, bool ready) {
    auto room = find_player_room(player_id);
    if (!room) {
        return err_code::NotInRoom;
    }
    // Section 2.2: set_ready is a PREPARING-phase operation. PLAYING-phase
    // set_ready is meaningless (end_game resets all ready flags) and would
    // spuriously fire onPlayerReadyChanged. state_ is atomic (section 2.2
    // scalar hot field), safe to read on the global strand.
    if (room->state() != RoomState::Preparing) {
        return err_code::NotInPreparePhase;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, player_id, ready]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        if (r->is_dissolved()) {
            return;
        }
        // Re-validate the phase on the room strand (race protection).
        if (r->state() != RoomState::Preparing) {
            return;
        }
        // set_ready fires onPlayerReadyChanged immediately (room strand).
        r->set_ready(player_id, ready);
    });
    return err_code::Success;
}

int RoomEngine::start_game(int owner_player_id) {
    auto room = find_player_room(owner_player_id);
    if (!room) {
        return err_code::NotInRoom;
    }
    if (room->owner_player_id() != owner_player_id) {
        return err_code::NotOwner;
    }
    if (room->state() != RoomState::Preparing) {
        return err_code::GameInProgress;
    }
    // Section 2.2: the owner may start only when the room is full and every
    // seated player is ready. NotInPreparePhase is reserved for "wrong room
    // state"; a dedicated NotReadyToStart signals "room is in PREPARING but
    // not full / not all ready" so the client can distinguish the two.
    if (!room->is_full() || !room->all_ready()) {
        return err_code::NotReadyToStart;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        if (r->is_dissolved()) {
            return;
        }
        // start_game re-checks the phase and fires onBeforeGameStart (which
        // gates the transition) and onGameStart on success.
        r->start_game();
    });
    return err_code::Success;
}

int RoomEngine::end_game(int room_id, const std::vector<uint8_t>& result_data) {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return err_code::RoomNotFound;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, result_data]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        if (r->is_dissolved()) {
            return;
        }
        // end_game transitions PLAYING -> PREPARING, resets ready flags, keeps
        // players, fires onGameEnd. No-op (returns false) if not PLAYING.
        r->end_game(result_data);
    });
    return err_code::Success;
}

// ---------------------------------------------------------------------------
// Lock / metadata / label / signal (section 2.2)
// ---------------------------------------------------------------------------

int RoomEngine::lock_room(int room_id) {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return err_code::RoomNotFound;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak]() {
        auto r = weak.lock();
        if (!r || r->is_dissolved()) {
            return;
        }
        r->lock();
    });
    return err_code::Success;
}

int RoomEngine::unlock_room(int room_id) {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return err_code::RoomNotFound;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak]() {
        auto r = weak.lock();
        if (!r || r->is_dissolved()) {
            return;
        }
        r->unlock();
    });
    return err_code::Success;
}

int RoomEngine::set_room_metadata(int room_id,
                                  const std::vector<uint8_t>& metadata) {
    if (metadata.size() > kMaxRoomMetadataSize) {
        return err_code::MetadataTooLarge;
    }
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return err_code::RoomNotFound;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, metadata]() {
        auto r = weak.lock();
        if (!r || r->is_dissolved()) {
            return;
        }
        r->set_metadata(metadata);
    });
    return err_code::Success;
}

int RoomEngine::set_room_label(int room_id, const std::string& label) {
    if (label.size() > kMaxRoomLabelSize) {
        return err_code::LabelTooLong;
    }
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return err_code::RoomNotFound;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, label]() {
        auto r = weak.lock();
        if (!r || r->is_dissolved()) {
            return;
        }
        r->set_label(label);
    });
    return err_code::Success;
}

bool RoomEngine::send_room_signal(int room_id, const std::string& signal_data) {
    // Section 2.2: signal data is an ASCII string capped by
    // RoomConfig.signal_max_length; the framework does not parse its content.
    if (signal_data.size() >
        static_cast<std::size_t>(config_.signal_max_length)) {
        return false;
    }
    // Section 2.2: signal data MUST be ASCII (0x00-0x7F). Reject non-ASCII
    // bytes so downstream consumers (logs, GM tools, business hooks) can
    // treat the string as text without binary-safety concerns.
    for (unsigned char c : signal_data) {
        if (c > 0x7F) {
            return false;
        }
    }
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        // Room destroyed (or world): return false, no task posted.
        return false;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, signal_data, this]() {
        auto r = weak.lock();
        if (!r || r->is_dissolved()) {
            // Room destroyed before the hook ran: signal silently dropped.
            return;
        }
        // deliver_signal fires onRoomSignal on the room strand.
        r->deliver_signal(signal_data);
    });
    // The signal was delivered to the room-strand queue (not necessarily
    // executed yet).
    return true;
}

bool RoomEngine::post_to_room_strand(int room_id, std::function<void()> task) {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return false;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, task = std::move(task)]() {
        if (weak.lock()) {
            task();
        }
    });
    return true;
}

// ---------------------------------------------------------------------------
// Dissolve (section 2.2)
// ---------------------------------------------------------------------------

int RoomEngine::dismiss_room(int room_id) {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return err_code::RoomNotFound;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        // dissolve() is idempotent (dissolved_ guard); no separate
        // is_dissolved() pre-check needed here.
        r->dissolve();
    });
    return err_code::Success;
}

// ---------------------------------------------------------------------------
// Reconnect / disconnect (section 2.2)
// ---------------------------------------------------------------------------

void RoomEngine::reconnect_player(int player_id, int room_id,
                                  ReconnectCallback cb) {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        cb(err_code::ReconnectFailed);
        return;
    }
    // The player must be mapped to this room.
    auto it = player_to_room_.find(player_id);
    if (it == player_to_room_.end() || it->second != room_id) {
        cb(err_code::ReconnectFailed);
        return;
    }
    // Section 2.2: reconnect is valid in both PREPARING and PLAYING states.
    // Const reads for the synchronous pre-check; the room-strand task
    // re-validates serially (race protection, section 2.2) and delivers the
    // result back to the caller via `cb` on the global strand.
    if (!room->has_player_seat(player_id)) {
        cb(err_code::ReconnectFailed);
        return;
    }
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, player_id, this, cb]() {
        auto r = weak.lock();
        if (!r) {
            // Room dissolved during validation: reconnect fails, no hooks
            // (section 2.2). Post the failure back to the global strand.
            core::concurrency::post_to_strand(monitor_, global_strand_,
                [cb]() { cb(err_code::ReconnectFailed); });
            return;
        }
        // Section 2.2: a dissolved room has already fired onRoomDestroyed;
        // reconnect must fail without firing any hook.
        if (r->is_dissolved()) {
            core::concurrency::post_to_strand(monitor_, global_strand_,
                [cb]() { cb(err_code::ReconnectFailed); });
            return;
        }
        // Re-validate on the room strand (serial, section 2.2 race protection).
        // Both PREPARING and PLAYING are accepted (section 2.2).
        if (!r->has_player_seat(player_id)) {
            core::concurrency::post_to_strand(monitor_, global_strand_,
                [cb]() { cb(err_code::ReconnectFailed); });
            return;
        }
        // reconnect_seat restores the seat, fires onPlayerReconnected and
        // cancels the appropriate disconnect timer.
        r->reconnect_seat(player_id);
        LOG_DEBUG("room") << "player " << player_id << " reconnected to room "
                          << r->room_id();
        // Deliver success on the global strand so the caller's cb always runs
        // in the same context regardless of the validation path taken.
        core::concurrency::post_to_strand(monitor_, global_strand_,
            [cb]() { cb(err_code::Success); });
    });
}

void RoomEngine::handle_player_disconnect(int player_id, bool intentional) {
    auto room = find_player_room(player_id);
    if (!room) {
        // Player not in a normal room; the account engine fires
        // onPlayerDisconnected on the global strand for this case.
        return;
    }
    const int room_id = room->room_id();
    auto weak = std::weak_ptr<Room>(room);
    boost::asio::post(room->strand(), [weak, player_id, room_id, intentional, this]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        if (r->is_dissolved()) {
            return;
        }
        // Section 2.2: network drop preserves the seat; mark the player
        // offline (do NOT remove the seat).
        bool all_offline = false;
        const bool had_seat = r->mark_player_offline(player_id, all_offline);
        if (had_seat && r->state() == RoomState::Playing) {
            if (all_offline) {
                // All seated players offline during PLAYING: arm the
                // all-offline timeout (endGame flow on fire, section 2.2).
                r->arm_all_disconnect_timer();
            }
        } else if (had_seat && r->state() == RoomState::Preparing) {
            // PREPARING-phase disconnect: arm the per-player grace timer
            // (section 2.2: seat preserved for prepare_disconnect_grace_sec;
            // expiry removes the seat and fires onPlayerLeaveRoom).
            r->arm_prepare_grace_timer(player_id);
        }
        if (had_seat && !r->is_world()) {
            // onPlayerDisconnected fires on the room strand (section 3.2).
            // World room suppresses ordinary hooks (section 2.2 RW2).
            dispatch_on_player_disconnected(player_id, room_id, intentional);
        }
        LOG_DEBUG("room") << "player " << player_id << " disconnected from "
                          << "room " << room_id
                          << " intentional=" << intentional;
    });
}

// ---------------------------------------------------------------------------
// Queries (global strand; section 2.2)
// ---------------------------------------------------------------------------

std::vector<galaxy::RoomSummary> RoomEngine::get_room_list(
    const std::string& label, int min_size, int max_size, int limit) const {
    // Section 2.2: newest first (room ids are monotonic). Problem 13:
    // rooms_ is ordered by id, walked in descending order with early stop at
    // `limit`; parsed labels are cached (keyed by room id + validated against
    // the raw label string) instead of being re-parsed on every request.
    std::vector<galaxy::RoomSummary> out;
    const auto filter = parse_label(label);
    const std::size_t effective_limit = (limit <= 0) ? 100 : static_cast<std::size_t>(limit);
    if (effective_limit == 0) {
        return out;
    }
    for (auto it = rooms_.rbegin(); it != rooms_.rend(); ++it) {
        const auto& room = it->second;
        // Section 2.2: the world-chat room is invisible to get_room_list.
        if (room->is_world()) {
            continue;
        }
        const int count = room->player_count();
        if (min_size > 0 && count < min_size) {
            continue;
        }
        if (max_size > 0 && count > max_size) {
            continue;
        }
        if (!filter.empty()) {
            const std::string cur_label = room->label();
            const std::map<std::string, std::string>* kv = nullptr;
            std::map<std::string, std::string> parsed_tmp;
            auto cit = label_cache_.find(room->room_id());
            if (cit != label_cache_.end() && cit->second.first == cur_label) {
                kv = &cit->second.second;
            } else {
                parsed_tmp = parse_label(cur_label);
                label_cache_[room->room_id()] =
                    std::make_pair(cur_label, parsed_tmp);
                kv = &label_cache_[room->room_id()].second;
            }
            bool match = true;
            for (const auto& f : filter) {
                auto kit = kv->find(f.first);
                if (kit == kv->end() || kit->second != f.second) {
                    match = false;
                    break;
                }
            }
            if (!match) {
                continue;
            }
        }
        out.push_back(room->summary());
        if (out.size() >= effective_limit) {
            break;
        }
    }
    return out;
}

std::vector<int> RoomEngine::get_room_players(int room_id) const {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return {};
    }
    return room->seated_player_ids();
}

int RoomEngine::get_room_owner(int room_id) const {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return -1;  // section 6.1: -1 signals room-not-found
    }
    return room->owner_player_id();
}

int RoomEngine::get_room_player_count(int room_id) const {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return 0;
    }
    return room->player_count();
}

std::vector<uint8_t> RoomEngine::get_room_metadata(int room_id) const {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return {};
    }
    return room->metadata();
}

std::string RoomEngine::get_room_label(int room_id) const {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return {};
    }
    return room->label();
}

bool RoomEngine::is_player_connected_in_room(int room_id, int player_id) const {
    auto room = find_room(room_id);
    if (!room || room->is_world()) {
        return false;
    }
    return room->is_player_online(player_id);
}

int RoomEngine::get_player_room_id(int player_id) const {
    auto it = player_to_room_.find(player_id);
    if (it == player_to_room_.end()) {
        // 0 means "not in any (normal) room" (world membership is separate).
        return 0;
    }
    return it->second;
}

bool RoomEngine::is_player_actively_in_room(int player_id) {
    auto it = player_to_room_.find(player_id);
    if (it == player_to_room_.end()) {
        return false;
    }
    // Check if the room still exists and is not dissolved. find_room returns
    // nullptr for dissolved rooms, so a stale mapping (room dissolved or
    // player fled) is detected here.
    auto room = find_room(it->second);
    if (!room || room->is_world()) {
        // Stale mapping: clean it up so future create/join calls don't have
        // to re-check. The player is free to create/join a new room.
        player_to_room_.erase(it);
        return false;
    }
    // The room exists and is alive. Check if the player still has a seat
    // (voluntary leave removes the seat but keeps the mapping so the reconnect
    // check can detect the fled state).
    if (!room->has_player_seat(player_id)) {
        // Player fled (voluntary leave). Keep the mapping so can_reconnect_to_room
        // can detect the fled state and reject the reconnect. The player is NOT
        // "actively in room" for AlreadyInRoom purposes.
        return false;
    }
    return true;
}

bool RoomEngine::can_reconnect_to_room(int player_id) const {
    auto it = player_to_room_.find(player_id);
    if (it == player_to_room_.end()) {
        // No mapping at all: player was never in a room (or mapping was
        // cleaned up after a successful reconnect). Reconnect is allowed.
        return true;
    }
    // The player has a mapping (possibly stale). Check if the room is alive
    // and the player still has a seat.
    auto room = find_room(it->second);
    if (!room || room->is_world()) {
        // Room dissolved: reconnect must fail (section 2.2).
        return false;
    }
    // Room is alive. Check if the player still has a seat (not fled).
    if (!room->has_player_seat(player_id)) {
        // Player fled (voluntary leave): reconnect must fail (section 2.2).
        return false;
    }
    return true;
}

bool RoomEngine::is_player_in_match(int player_id) const {
    // §5.2 掉线保留: a player is "in match" only when seated in a non-world
    // room whose state is Playing (the match has started). find_player_room
    // tolerates a stale player_to_room_ entry pointing at a dissolved room
    // (returns nullptr), which correctly yields false.
    auto room = find_player_room(player_id);
    return room && !room->is_world() &&
           room->state() == RoomState::Playing;
}

// ---------------------------------------------------------------------------
// World chat (section 2.2)
// ---------------------------------------------------------------------------

int RoomEngine::join_world(int player_id) {
    if (!world_room_) {
        return err_code::RoomNotFound;
    }
    auto weak = std::weak_ptr<Room>(world_room_);
    boost::asio::post(world_room_->strand(), [weak, player_id]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        // add_player is idempotent for an already-seated player. No hooks fire
        // for the world room (section 2.2).
        r->add_player(player_id);
    });
    return err_code::Success;
}

int RoomEngine::leave_world(int player_id) {
    if (!world_room_) {
        return err_code::NotInRoom;
    }
    auto weak = std::weak_ptr<Room>(world_room_);
    boost::asio::post(world_room_->strand(), [weak, player_id]() {
        auto r = weak.lock();
        if (!r) {
            return;
        }
        bool was_owner = false;
        bool now_empty = false;
        r->remove_player(player_id, was_owner, now_empty);
        // The world room never dissolves (Room::dissolve is a no-op for
        // is_world_), so now_empty is intentionally ignored.
        (void)was_owner;
        (void)now_empty;
    });
    return err_code::Success;
}

bool RoomEngine::is_world_room(int room_id) const {
    return room_id == kWorldRoomId;
}

std::vector<int> RoomEngine::get_world_room_players() const {
    // The world room (id=0) stores every online player via join_world at login.
    // get_room_players deliberately returns empty for the world room (is_world()
    // guard), so broadcastGlobal needs this dedicated accessor to enumerate
    // all online players. Global strand only (section 3.1: worker_threads=1).
    if (!world_room_) {
        return {};
    }
    // Problem 11: broadcast enumeration does not need seating order; skip the
    // O(N log N) sort inside seated_player_ids().
    return world_room_->player_ids_unsorted();
}

// ---------------------------------------------------------------------------
// Internal: global-strand cleanup called from a room strand via post-on-global
// ---------------------------------------------------------------------------

void RoomEngine::global_remove_player_mapping(int player_id) {
    player_to_room_.erase(player_id);
}

void RoomEngine::global_remove_room(int room_id) {
    // The world-chat room is never removed from the table.
    if (room_id == kWorldRoomId) {
        return;
    }
    // Item 44 (section 3.2: "object destruction must complete cleanup within
    // its own strand"). Extract the shared_ptr from the table instead of
    // letting rooms_.erase() drop it inline on the global strand; the Room
    // destructor (which cancels the room-bound steady_timers) then runs on the
    // room strand when the posted lambda goes out of scope. The destructor's
    // only work -- steady_timer::cancel() -- is itself thread-safe, so this is
    // defensive (honouring the strand-ownership contract) rather than
    // load-bearing; it matters only once worker_threads > 1 is enabled.
    std::shared_ptr<Room> room;
    auto it = rooms_.find(room_id);
    if (it != rooms_.end()) {
        room = std::move(it->second);
        rooms_.erase(it);
    }
    // Problem 13: drop the cached parsed label of the removed room.
    label_cache_.erase(room_id);
    // Section 2.2: do NOT erase player_to_room_ mappings here. Stale mappings
    // (pointing at the now-removed room) are kept so can_reconnect_to_room can
    // detect "player was in a room that dissolved" and reject the 0x0012
    // reconnect with ReconnectFailed. The stale mappings are lazily cleaned up
    // by is_player_actively_in_room when the player next creates/joins a room.
    LOG_INFO("room") << "room " << room_id << " removed from global table";
    // Post the last reference to the room strand so the destructor runs there.
    // The strand reference is captured before the shared_ptr is moved into the
    // lambda; the Room object stays alive (held by the lambda) until the post
    // executes, so the reference remains valid.
    if (room) {
        auto& strand = room->strand();
        boost::asio::post(strand, [room = std::move(room)]() {
            // shared_ptr dropped here, on the room strand (section 3.2).
        });
    }
}

// ---------------------------------------------------------------------------
// Periodic maintenance
// ---------------------------------------------------------------------------

void RoomEngine::cleanup_expired_rooms() {
    // Defensive sweep: dissolve PREPARING rooms whose prepare timeout has
    // elapsed. The per-room prepare timer is the primary mechanism; this is a
    // fallback for any room that slipped through (e.g. a timer that was
    // cancelled and not re-armed). Runs on the global strand.
    const int64_t now = steady_now_ms();
    const int64_t timeout_ms =
        static_cast<int64_t>(config_.prepare_timeout_minutes) * 60 * 1000;
    if (timeout_ms <= 0) {
        return;
    }
    for (auto& kv : rooms_) {
        auto& room = kv.second;
        if (room->is_world()) {
            continue;
        }
        if (room->state() != RoomState::Preparing) {
            continue;
        }
        if ((now - room->preparing_since_ms()) < timeout_ms) {
            continue;
        }
        auto weak = std::weak_ptr<Room>(room);
        boost::asio::post(room->strand(), [weak]() {
            auto r = weak.lock();
            if (!r) {
                return;
            }
            r->dissolve();
        });
    }
}

// ---------------------------------------------------------------------------
// Hook dispatch (section 6.2)
//
// Step 6: the concrete IGameLogicHost is wired at bootstrap. Each dispatch
// builds a RuntimeContext (section 6.5) and invokes the virtual host hook,
// wrapped in a HookTimer for section 3.1 duration monitoring. When host_ is
// nullptr (Step 5 / unit tests) every hook is a no-op and every before-hook
// returns true (allow).
//
// CRITICAL (section 2.2 deadlock prevention): every dispatch_on_* below (except
// dispatch_on_before_room_create and dispatch_on_before_player_enter when called
// with on_room_strand=false) is invoked from within a room strand. The host
// implementation MUST NOT synchronously call global-strand APIs from these
// hooks; it must post-on-global or use a lock-free snapshot instead.
// dispatch_on_before_room_create and the global-strand path of
// dispatch_on_before_player_enter run on the global strand for synchronous
// validation; their hooks may safely call global-strand APIs directly.
// ---------------------------------------------------------------------------

galaxy::RuntimeContext RoomEngine::make_room_context(int player_id,
                                                     int room_id) const {
    // Section 6.5: room hooks are not connection-scoped, so sessionId=0 and
    // clientIp/clientPort are empty. executionMode is "room" (one value per
    // engine, following the "match" pattern in section 6.5 L1045). serverTime
    // is the system clock (consistent with getServerTime); serverVersion is
    // the framework version string.
    galaxy::RuntimeContext ctx;
    ctx.playerId = player_id;
    ctx.sessionId = 0;
    ctx.clientIp = std::string{};
    ctx.clientPort = 0;
    ctx.executionMode = "room";
    ctx.roomId = room_id;
    ctx.serverTime = now_system_ms();
    ctx.serverVersion = galaxy::versionString();
    return ctx;
}

bool RoomEngine::dispatch_on_before_room_create(
    int creator_id, const std::string& category, int max_players,
    bool encrypted, const std::vector<uint8_t>& metadata,
    const std::string& label) {
    // Runs on the GLOBAL strand (section 2.2); synchronous validation hook.
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onBeforeRoomCreate (no host): creator="
                          << creator_id << " category=" << category
                          << " max=" << max_players << " encrypted=" << encrypted
                          << " meta_len=" << metadata.size()
                          << " label_len=" << label.size();
        return true;
    }
    auto ctx = make_room_context(creator_id, /*room_id=*/0);
    core::utils::HookTimer timer("room", "onBeforeRoomCreate", creator_id);
    return host_->onBeforeRoomCreate(ctx, creator_id, category, max_players,
                                     encrypted, metadata, label);
}

void RoomEngine::dispatch_on_room_created(int room_id, const std::string& category,
                                          int max_players,
                                          const std::vector<uint8_t>& metadata,
                                          const std::string& label) {
    // Section 2.4: room channel is created when the room is created. This
    // dispatch may run on the room strand (via Room::fire_on_room_created) or
    // the global strand (create_room path). Post the chat callback to the
    // global strand so ChatEngine::on_room_created always runs on-strand.
    if (room_chat_lifecycle_cb_) {
        auto cb = room_chat_lifecycle_cb_;
        boost::asio::post(global_strand_,
            [cb, room_id]() { cb(room_id, /*created=*/true); });
    }
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onRoomCreated (no host): room=" << room_id
                          << " category=" << category << " max=" << max_players
                          << " meta_len=" << metadata.size()
                          << " label_len=" << label.size();
        return;
    }
    auto ctx = make_room_context(/*player_id=*/0, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onRoomCreated");
    host_->onRoomCreated(ctx, room_id, category, max_players, metadata, label);
}

void RoomEngine::dispatch_on_room_destroyed(int room_id) {
    // Section 2.4: room channel is destroyed when the room dissolves. Post to
    // the global strand (same strand-safety concern as dispatch_on_room_created).
    if (room_chat_lifecycle_cb_) {
        auto cb = room_chat_lifecycle_cb_;
        boost::asio::post(global_strand_,
            [cb, room_id]() { cb(room_id, /*created=*/false); });
    }
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onRoomDestroyed (no host): room=" << room_id;
        return;
    }
    auto ctx = make_room_context(/*player_id=*/0, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onRoomDestroyed");
    host_->onRoomDestroyed(ctx, room_id);
}

bool RoomEngine::dispatch_on_before_player_enter(int room_id, int player_id,
                                                   bool on_room_strand) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onBeforePlayerEnterRoom (no host): room="
                          << room_id << " player=" << player_id;
        return true;
    }
    auto ctx = make_room_context(player_id, room_id);
    core::detail::CallerStrandScope scope(room_id, on_room_strand);
    core::utils::HookTimer timer("room", "onBeforePlayerEnterRoom", player_id);
    return host_->onBeforePlayerEnterRoom(ctx, room_id, player_id);
}

void RoomEngine::dispatch_on_player_enter(int room_id, int player_id) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onPlayerEnterRoom (no host): room=" << room_id
                          << " player=" << player_id;
        return;
    }
    auto ctx = make_room_context(player_id, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onPlayerEnterRoom", player_id);
    host_->onPlayerEnterRoom(ctx, room_id, player_id);
}

bool RoomEngine::dispatch_on_before_player_leave(int room_id, int player_id,
                                                 bool kicked) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onBeforePlayerLeaveRoom (no host): room="
                          << room_id << " player=" << player_id
                          << " kicked=" << kicked;
        return true;
    }
    auto ctx = make_room_context(player_id, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onBeforePlayerLeaveRoom", player_id);
    return host_->onBeforePlayerLeaveRoom(ctx, room_id, player_id, kicked);
}

void RoomEngine::dispatch_on_player_leave(int room_id, int player_id, bool kicked) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onPlayerLeaveRoom (no host): room=" << room_id
                          << " player=" << player_id << " kicked=" << kicked;
        return;
    }
    auto ctx = make_room_context(player_id, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onPlayerLeaveRoom", player_id);
    host_->onPlayerLeaveRoom(ctx, room_id, player_id, kicked);
}

void RoomEngine::dispatch_on_player_kicked(int room_id, int player_id,
                                           int kicker_id, int reason) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onPlayerKicked (no host): room=" << room_id
                          << " player=" << player_id << " kicker=" << kicker_id
                          << " reason=" << reason;
        return;
    }
    // ctx.playerId is the kicker (section 6.2: "kickerId is taken from
    // RuntimeContext.playerId").
    auto ctx = make_room_context(kicker_id, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onPlayerKicked", player_id);
    host_->onPlayerKicked(ctx, room_id, player_id, kicker_id, reason);
}

void RoomEngine::dispatch_on_room_owner_changed(int room_id, int new_owner_id) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onRoomOwnerChanged (no host): room=" << room_id
                          << " new_owner=" << new_owner_id;
        return;
    }
    auto ctx = make_room_context(new_owner_id, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onRoomOwnerChanged", new_owner_id);
    host_->onRoomOwnerChanged(ctx, room_id, new_owner_id);
}

void RoomEngine::dispatch_on_player_ready_changed(int room_id, int player_id,
                                                  bool ready) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onPlayerReadyChanged (no host): room=" << room_id
                          << " player=" << player_id << " ready=" << ready;
        return;
    }
    auto ctx = make_room_context(player_id, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onPlayerReadyChanged", player_id);
    host_->onPlayerReadyChanged(ctx, room_id, player_id, ready);
}

bool RoomEngine::dispatch_on_before_game_start(int room_id,
                                               const std::vector<int>& player_ids) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onBeforeGameStart (no host): room=" << room_id
                          << " players=" << player_ids.size();
        return true;
    }
    auto ctx = make_room_context(/*player_id=*/0, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onBeforeGameStart");
    return host_->onBeforeGameStart(ctx, room_id, player_ids);
}

void RoomEngine::dispatch_on_game_start(int room_id,
                                        const std::vector<int>& player_ids) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onGameStart (no host): room=" << room_id
                          << " players=" << player_ids.size();
        return;
    }
    auto ctx = make_room_context(/*player_id=*/0, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onGameStart");
    host_->onGameStart(ctx, room_id, player_ids);
}

void RoomEngine::dispatch_on_game_end(int room_id,
                                      const std::vector<uint8_t>& result_data) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onGameEnd (no host): room=" << room_id
                          << " result_len=" << result_data.size();
        return;
    }
    auto ctx = make_room_context(/*player_id=*/0, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onGameEnd");
    host_->onGameEnd(ctx, room_id, result_data);
}

void RoomEngine::dispatch_on_player_reconnected(int player_id, int room_id) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onPlayerReconnected (no host): room=" << room_id
                          << " player=" << player_id;
        return;
    }
    auto ctx = make_room_context(player_id, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onPlayerReconnected", player_id);
    host_->onPlayerReconnected(ctx, player_id, room_id);
}

void RoomEngine::dispatch_on_player_disconnected(int player_id, int room_id,
                                                 bool intentional) {
    // Intentionally NOT forwarded to host_->onPlayerDisconnected here.
    // onPlayerDisconnected is fired by the AccountEngine disconnect hook
    // (wired in server_bootstrap.cpp) which has the full RuntimeContext
    // (playerId, sessionId, clientIp/port from the session). Forwarding it
    // again here would double-fire the hook (section 6.2: each lifecycle
    // event fires exactly once). This dispatch remains a no-op log.
    (void)room_id;
    (void)intentional;
    LOG_DEBUG("room") << "onPlayerDisconnected (room path, fired by account hook):"
                      << " room=" << room_id << " player=" << player_id
                      << " intentional=" << intentional;
}

void RoomEngine::dispatch_on_room_signal(int room_id,
                                         const std::string& signal_data) {
    if (host_ == nullptr) {
        LOG_DEBUG("room") << "onRoomSignal (no host): room=" << room_id
                          << " signal_len=" << signal_data.size();
        return;
    }
    auto ctx = make_room_context(/*player_id=*/0, room_id);
    core::detail::CallerStrandScope scope(room_id, /*on_room_strand=*/true);
    core::utils::HookTimer timer("room", "onRoomSignal");
    host_->onRoomSignal(ctx, room_id, signal_data);
}

}  // namespace galaxy::room
