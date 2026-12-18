// chat/chat_engine.hpp
//
// Chat system engine (section 2.4 of server_design.md). Owns the channel
// table, message persistence dispatch, per-player DM-channel limits and the
// world-channel cooldown. All public methods are invoked on the global strand
// (section 3.2: global state protection); the engine performs no internal
// locking.
//
// Channel model (section 2.4):
//   * World channel  ("__world__"): auto-created at startup; players auto-join
//     on login and auto-leave on disconnect. No player cap; broadcasts reuse
//     the room engine's world-room subscriber set. Not persistent.
//   * Room channel   ("room:<roomId>"): created when the room is created,
//     destroyed when the room dissolves. Only seated players may send/receive.
//   * DM channel     ("dm:<p1>:<p2>", p1<p2): auto-created on first DM between
//     two players. Per-player active DM channel count is capped by
//     chat.max_dm_channels_per_player (default 100).
//
// Persistence (section 2.4): every message is written to the chat_messages
// table via db_io (async, DbTaskType::NotificationWrite drop-on-full policy
// per section 5.2). History queries use sync post_read. Retention cleanup is
// driven by the host periodic timer calling cleanup_expired_messages().
//
// Cooldown (section 2.4): world-channel cooldown is per-player (not per-IP /
// per-connection), configured by chat.global_cooldown_sec (default 5). Room
// and DM channels have no framework cooldown (host-implemented).
//
// Hooks (section 6.2): onChatMessage is invoked before broadcast; returning
// an empty string drops the message, otherwise the (possibly modified) string
// is broadcast and persisted.
//
// The engine holds references (not ownership) to db_io, the session manager
// (for online push) and the room engine (for world/room subscriber lookup).
// The IGameLogicHost pointer may be nullptr for Step 5 (hook becomes no-op,
// messages pass through unchanged).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <boost/asio.hpp>

#include "galaxy_export.h"
#include "config/config_loader.hpp"  // ChatConfig (held by value for hot-reload)
#include "session.hpp"  // GlobalStrand, Session

namespace galaxy::core::db { class DbIoThread; }
namespace galaxy::core::net { class SessionManager; }
namespace galaxy::room { class RoomEngine; }

namespace galaxy {
class IGameLogicHost;
}  // namespace galaxy

namespace galaxy::chat {

// In-memory channel state (global strand only).
struct Channel {
    std::string id;
    // Subscribed player ids. For the world channel this mirrors the room
    // engine's world-room set; we keep our own copy so the chat engine can
    // broadcast without a cross-engine call per message.
    std::unordered_set<int> members;
    // True for the world channel and room channels (lifecycle managed by the
    // room engine); false for DM channels (lifecycle managed here).
    bool managed = false;
};

class GALAXY_API ChatEngine {
public:
    ChatEngine(galaxy::core::db::DbIoThread& db_io,
               galaxy::core::net::SessionManager& session_manager,
               galaxy::core::net::GlobalStrand& global_strand,
               const galaxy::core::config::ChatConfig& config,
               galaxy::room::RoomEngine* room_engine,
               galaxy::IGameLogicHost* host);
    ~ChatEngine();

    ChatEngine(const ChatEngine&) = delete;
    ChatEngine& operator=(const ChatEngine&) = delete;

    // Wire the game-logic host. Optional for Step 5 (nullptr = hook no-op).
    void set_host(galaxy::IGameLogicHost* host);

    // Hot-reload chat params (section 2.6 line 320: chat cooldown is
    // hot-reloadable). Must be called on the global strand.
    void set_chat_config(const galaxy::core::config::ChatConfig& cfg);

    // ---- Channel lifecycle (section 2.4) -----------------------------------
    // Auto-join the world channel. Called by the host on player login. The
    // world channel is created lazily on first use / at startup.
    void on_player_online(int player_id);
    // Auto-leave all channels (world + DM) on disconnect. Room channels are
    // left implicitly when the room engine removes the player.
    void on_player_offline(int player_id);
    // Create / destroy the room channel bound to a room (called by the room
    // engine lifecycle hooks). Idempotent.
    void on_room_created(int room_id);
    void on_room_destroyed(int room_id);

    // ---- Explicit join / leave (section 2.4) -------------------------------
    // Player explicitly subscribes to a channel. For managed channels (world /
    // room) this is a no-op (membership is automatic); for DM channels it is
    // also automatic on first send, so explicit join is only meaningful for
    // future custom channels. Returns 0 on success.
    int join_channel(int player_id, const std::string& channel_id);
    int leave_channel(int player_id, const std::string& channel_id);

    // ---- Send (section 2.4) ------------------------------------------------
    // Send a message to a channel. Validates message length (<= 4096 UTF-8),
    // enforces the world-channel cooldown, invokes the onChatMessage hook,
    // persists to db_io, and broadcasts to online subscribers.
    // Returns 0 on success, an error code otherwise (MessageTooLong / Cooldown
    // / ChannelNotFound / DmLimitExceeded).
    int send_channel_message(int player_id, const std::string& channel_id,
                             const std::string& message);

    // ---- History (section 2.4) ---------------------------------------------
    // Sync db read (global strand blocking under WAL). Returns messages with
    // id < before_time (exclusive id cursor), oldest-first, up to `count`.
    // before_time = 0 means "most recent" (encoded as id < INT64_MAX; problem
    // 16 normalizes the cursor to ChatMessage.id, not a wall-clock timestamp).
    std::vector<galaxy::ChatMessage> get_channel_history(
        const std::string& channel_id, int64_t before_time, int count);

    // ---- Maintenance (section 2.4) -----------------------------------------
    // Delete messages older than retention_days. Posted to db_io. Returns the
    // number of deleted rows (best-effort; the delete runs async).
    void cleanup_expired_messages();
    // Arm the periodic cleanup timer (section 2.4: retention cleanup runs
    // periodically). Interval reuses message_retention_days when > 0, else a
    // sane default (1 hour). Idempotent; must be called on the global strand.
    void start_cleanup_timer();
    // Cancel the cleanup timer (shutdown). Must be called on the global strand.
    void stop_cleanup_timer();

    // ---- DM channel creation (section 2.4) ---------------------------------
    // Build the canonical DM channel id for two players (p1 < p2 enforced).
    static std::string dm_channel_id(int a, int b);

private:
    // Ensure the world channel exists.
    void ensure_world_channel();
    // Look up a channel by id. Returns nullptr if not found.
    Channel* find_channel(const std::string& channel_id);
    // Broadcast a message to the given resolved subscriber set (already
    // resolved by send_channel_message, avoiding a duplicate world/room
    // lookup — problem 11). Offline subscribers are skipped (they will pull
    // history on reconnect).
    void broadcast(const std::string& channel_id, int sender_id,
                   const std::string& message, int64_t timestamp,
                   const std::unordered_set<int>& members);
    // Persist a message to db_io (async, drop-on-full).
    void persist_message(const std::string& channel_id, int sender_id,
                         const std::string& message, int64_t timestamp);
    // Check / update the world-channel cooldown for a player. Returns true if
    // the player may send now, false if still cooling down.
    bool check_world_cooldown(int player_id, int64_t now_ms);
    // Resolve the member set for a channel (handles world/room/dm lookups).
    std::unordered_set<int> resolve_members(const Channel& ch) const;
    // Periodic cleanup timer callback (section 2.4 retention).
    void on_cleanup_timer(const boost::system::error_code& ec);

    // ---- References (not owned) --------------------------------------------
    galaxy::core::db::DbIoThread& db_io_;
    galaxy::core::net::SessionManager& session_manager_;
    galaxy::core::net::GlobalStrand& global_strand_;
    // config_ is a copy (not a ref) so it can be hot-reloaded via
    // set_chat_config (section 2.6 line 320).
    galaxy::core::config::ChatConfig config_;
    galaxy::room::RoomEngine* room_engine_;
    galaxy::IGameLogicHost* host_;

    // ---- Global state (global strand only) ---------------------------------
    std::unordered_map<std::string, Channel> channels_;
    // Per-player active DM channel ids (for the max_dm_channels cap).
    std::unordered_map<int, std::unordered_set<std::string>> player_dm_channels_;
    // Reverse index: player id -> managed channels (world/room) the player is
    // currently subscribed to. Maintained by on_player_online/join_channel/
    // leave_channel/on_player_offline/on_room_destroyed, so a disconnect only
    // touches the channels that player actually belongs to instead of scanning
    // the whole channel table (problem 19).
    std::unordered_map<int, std::unordered_set<std::string>>
        player_managed_channels_;
    // Per-player last world-channel send time (steady ms).
    std::unordered_map<int, int64_t> world_cooldown_;
    // Periodic message-retention cleanup timer (section 2.4). Global-strand-
    // bound; fires every cleanup_interval_sec (default 1h).
    boost::asio::steady_timer cleanup_timer_;
    bool cleanup_timer_running_ = false;
};

}  // namespace galaxy::chat
