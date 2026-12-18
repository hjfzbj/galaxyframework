// chat/chat_engine.cpp
//
// Implementation of the chat system engine (section 2.4 of server_design.md).
//
// Threading invariant (section 2.4 / 3.1 / 5.2):
//   * Every public method runs on the global strand.
//   * Message INSERTs are posted to db_io as DbTaskType::NotificationWrite
//     (drop-on-full): when the write queue is full the insert is dropped +
//     ERROR logged. The realtime broadcast is unaffected.
//   * get_channel_history uses the sync-blocking post_read (the sanctioned
//     global-strand block under WAL, section 5.2).
//   * cleanup_expired_messages is posted as NotificationWrite so it never
//     blocks the strand; a dropped cleanup defers to the next cycle.
//
// galaxy/types.h is included BEFORE the engine header: chat_engine.hpp
// references galaxy::ChatMessage but does not itself include types.h (it only
// pulls in session.hpp + galaxy_export.h, neither of which transitively
// exposes galaxy::ChatMessage). The header is fixed; the dependency is
// satisfied here at the .cpp level, mirroring the notification engine.
#include "galaxy/types.h"

#include "chat_engine.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <memory>  // shared_ptr for broadcast frame buffer

#include "config/config_loader.hpp"
#include "db_io_thread.hpp"
#include "galaxy/IGameLogicHost.h"
#include "galaxy_version.h"
#include "log/logger.hpp"
#include "utils/hook_timer.hpp"
#include "utils/platform/platform.hpp"  // system_now_ms
#include "protocol_constants.hpp"
#include "room_engine.hpp"
#include "session.hpp"
#include "session_manager.hpp"
#include "sqlite_database.hpp"

// Realtime online push (section 2.4): build a ChatMessagePush protobuf frame
// and send it to each online subscriber's live session. The proto sources are
// generated into build/generated/ and compiled into galaxy_net; galaxy_net
// PUBLIC-includes the generated directory, so the header is reachable here.
#include "framework/chat.pb.h"
#include "compression.hpp"          // build_frame_auto_compress
#include "frame.hpp"                // SerializationType
#include "message_factory.hpp"      // MessageFactory::serialize

namespace galaxy::chat {

namespace err_code = galaxy::core::net::err_code;
using galaxy::core::config::ChatConfig;
using galaxy::core::db::Database;
using galaxy::core::db::DbIoThread;
using galaxy::core::db::DbResult;
using galaxy::core::db::DbTaskType;
using galaxy::core::db::PostResult;
using galaxy::core::db::Statement;
using galaxy::core::net::Session;
using galaxy::core::net::SessionManager;
using galaxy::core::platform::steady_now_ms;
using galaxy::core::platform::system_now_ms;
using galaxy::room::RoomEngine;

namespace {

// The world-channel id (section 2.4).
constexpr const char* kWorldChannelId = "__world__";
// Prefix for room-bound channels (section 2.4).
constexpr const char* kRoomChannelPrefix = "room:";
// Prefix for DM channels (section 2.4).
constexpr const char* kDmChannelPrefix = "dm:";
// Default history page size when the caller passes a non-positive count.
constexpr int kDefaultHistoryCount = 50;
// Cap on a single history page to avoid unbounded reads.
constexpr int kMaxHistoryCount = 200;

}  // namespace

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

ChatEngine::ChatEngine(DbIoThread& db_io, SessionManager& session_manager,
                       galaxy::core::net::GlobalStrand& global_strand,
                       const ChatConfig& config, RoomEngine* room_engine,
                       galaxy::IGameLogicHost* host)
    : db_io_(db_io),
      session_manager_(session_manager),
      global_strand_(global_strand),
      config_(config),
      room_engine_(room_engine),
      host_(host),
      cleanup_timer_(global_strand.get_inner_executor().context()) {
    // The world channel is created at startup (section 2.4).
    ensure_world_channel();
}

ChatEngine::~ChatEngine() = default;

void ChatEngine::set_host(galaxy::IGameLogicHost* host) {
    host_ = host;
}

void ChatEngine::set_chat_config(
    const galaxy::core::config::ChatConfig& cfg) {
    config_ = cfg;
    LOG_INFO("chat") << "chat config hot-reloaded: global_cooldown="
                     << cfg.global_cooldown_sec
                     << "s max_message_length=" << cfg.max_message_length;
}

// ---------------------------------------------------------------------------
// Channel lifecycle (section 2.4)
// ---------------------------------------------------------------------------

void ChatEngine::ensure_world_channel() {
    if (channels_.find(kWorldChannelId) != channels_.end()) {
        return;
    }
    Channel ch;
    ch.id = kWorldChannelId;
    ch.managed = true;
    channels_[kWorldChannelId] = std::move(ch);
}

void ChatEngine::on_player_online(int player_id) {
    // Auto-join the world channel on login (section 2.4).
    ensure_world_channel();
    channels_[kWorldChannelId].members.insert(player_id);
    // Track the managed-channel membership in the reverse index (problem 19).
    player_managed_channels_[player_id].insert(kWorldChannelId);
}

void ChatEngine::on_player_offline(int player_id) {
    // Auto-leave managed channels (world / room) on disconnect (section 2.4:
    // "玩家登录自动加入，离线自动离开"). Room channels are also left implicitly
    // when the room engine removes the player; we still drop the membership
    // here so broadcasts stop immediately.
    //
    // Problem 19: use the reverse index so disconnect only touches the managed
    // channels this player actually belongs to (no full channel-table scan).
    //
    // DM channels: membership PERSISTS across disconnect. The channel is
    // between two specific players and is retained for history; both parties
    // may be offline at once and the channel must remain usable when one
    // comes back online. Erasing DM members on offline would empty the member
    // set, causing future sends to be rejected with ChannelNotFound (the
    // channel exists but the sender is no longer a "member"). DM channels are
    // not managed and therefore never appear in the managed-channel index.
    auto idx_it = player_managed_channels_.find(player_id);
    if (idx_it != player_managed_channels_.end()) {
        for (const std::string& channel_id : idx_it->second) {
            auto ch_it = channels_.find(channel_id);
            if (ch_it != channels_.end()) {
                ch_it->second.members.erase(player_id);
            }
        }
        player_managed_channels_.erase(idx_it);
    }
    // DM channel index (player_dm_channels_) is NOT cleared: the DM channels
    // themselves persist across disconnect, so the per-player cap counter must
    // also persist to prevent cap bypass via reconnect. The world cooldown is
    // per-session and is safely reset.
    world_cooldown_.erase(player_id);
}

void ChatEngine::on_room_created(int room_id) {
    std::string id = kRoomChannelPrefix + std::to_string(room_id);
    if (channels_.find(id) != channels_.end()) {
        return;
    }
    Channel ch;
    ch.id = id;
    ch.managed = true;
    channels_[id] = std::move(ch);
}

void ChatEngine::on_room_destroyed(int room_id) {
    std::string id = kRoomChannelPrefix + std::to_string(room_id);
    auto it = channels_.find(id);
    if (it != channels_.end()) {
        // Drop the destroyed channel from every member's reverse index so no
        // stale entry lingers (problem 19).
        for (int member : it->second.members) {
            auto pidx = player_managed_channels_.find(member);
            if (pidx != player_managed_channels_.end()) {
                pidx->second.erase(id);
                if (pidx->second.empty()) {
                    player_managed_channels_.erase(pidx);
                }
            }
        }
        channels_.erase(it);
    }
}

// ---------------------------------------------------------------------------
// Explicit join / leave (section 2.4)
// ---------------------------------------------------------------------------

int ChatEngine::join_channel(int player_id, const std::string& channel_id) {
    // For managed channels (world/room) membership is automatic; for DM
    // channels it is automatic on first send. Explicit join is a no-op that
    // returns Success (section 2.4: "world and room channels are managed by
    // the framework, no manual operation needed").
    Channel* ch = find_channel(channel_id);
    if (!ch) {
        // Unknown channel: not an error for managed channels (they are created
        // lazily), but for DM we require a send to create. Return Success as a
        // benign no-op per the void-API convention (section 6.1).
        LOG_DEBUG("chat") << "join_channel unknown channel, no-op: player="
                          << player_id << " channel=" << channel_id;
        return err_code::Success;
    }
    // DM channels: membership is the two parties only (section 2.4: "第三方无法
    // 加入"). Explicit join is a benign no-op — the member set is managed
    // automatically on first send. Returning Success without inserting so a
    // third party cannot inject itself into a private conversation.
    if (!ch->managed) {
        LOG_DEBUG("chat") << "join_channel no-op (DM): player=" << player_id
                          << " channel=" << channel_id;
        return err_code::Success;
    }
    ch->members.insert(player_id);
    player_managed_channels_[player_id].insert(ch->id);
    return err_code::Success;
}

int ChatEngine::leave_channel(int player_id, const std::string& channel_id) {
    Channel* ch = find_channel(channel_id);
    if (!ch) {
        return err_code::Success;
    }
    // DM channels: membership is automatic (the two parties only). Explicit
    // leave is a no-op, mirroring join_channel (section 2.4: DM is managed
    // automatically on first send; there is no manual leave).
    if (!ch->managed) {
        return err_code::Success;
    }
    ch->members.erase(player_id);
    auto pidx = player_managed_channels_.find(player_id);
    if (pidx != player_managed_channels_.end()) {
        pidx->second.erase(ch->id);
        if (pidx->second.empty()) {
            player_managed_channels_.erase(pidx);
        }
    }
    return err_code::Success;
}

// ---------------------------------------------------------------------------
// Send (section 2.4)
// ---------------------------------------------------------------------------

int ChatEngine::send_channel_message(int player_id,
                                     const std::string& channel_id,
                                     const std::string& message) {
    // Message length constraint (section 2.4: max 4096 bytes UTF-8).
    if (message.size() > static_cast<size_t>(config_.max_message_length)) {
        LOG_WARN("chat") << "message too long: player=" << player_id
                         << " channel=" << channel_id
                         << " len=" << message.size();
        return err_code::MessageTooLong;
    }

    // Canonicalize DM channel id (section 2.4: "playerId1 < playerId2 保证频道
    // ID 唯一"). A non-canonical "dm:5:3" is remapped to "dm:3:5" so both
    // parties share a single channel regardless of who initiates. Non-DM
    // channels use the id as-is.
    std::string eff_channel_id = channel_id;
    int dm_p1 = 0, dm_p2 = 0;
    bool is_dm = false;
    if (channel_id.rfind(kDmChannelPrefix, 0) == 0) {
        is_dm = true;
        std::string rest = channel_id.substr(std::strlen(kDmChannelPrefix));
        auto sep = rest.find(':');
        if (sep == std::string::npos) {
            return err_code::ChannelNotFound;
        }
        try {
            size_t pos1 = 0, pos2 = 0;
            dm_p1 = std::stoi(rest, &pos1);
            if (pos1 != sep) {
                return err_code::ChannelNotFound;
            }
            std::string second = rest.substr(sep + 1);
            dm_p2 = std::stoi(second, &pos2);
            if (pos2 != second.size()) {
                return err_code::ChannelNotFound;
            }
        } catch (...) {
            return err_code::ChannelNotFound;
        }
        // The sender must be one of the two named parties.
        if (player_id != dm_p1 && player_id != dm_p2) {
            return err_code::ChannelNotFound;
        }
        eff_channel_id = dm_channel_id(dm_p1, dm_p2);
    }

    Channel* ch = find_channel(eff_channel_id);
    if (!ch) {
        if (is_dm) {
            // DM channels are auto-created on first send (section 2.4).
            // Per-player active DM channel cap (section 2.4).
            int other = (player_id == dm_p1) ? dm_p2 : dm_p1;
            if (static_cast<int>(player_dm_channels_[player_id].size()) >=
                config_.max_dm_channels_per_player) {
                LOG_WARN("chat") << "DM channel cap reached: player="
                                 << player_id;
                return err_code::DmLimitExceeded;
            }
            if (static_cast<int>(player_dm_channels_[other].size()) >=
                config_.max_dm_channels_per_player) {
                LOG_WARN("chat") << "DM channel cap reached: player=" << other;
                return err_code::DmLimitExceeded;
            }
            // Create the channel with the canonical id.
            Channel newch;
            newch.id = eff_channel_id;
            newch.managed = false;
            newch.members.insert(dm_p1);
            newch.members.insert(dm_p2);
            channels_[eff_channel_id] = std::move(newch);
            player_dm_channels_[dm_p1].insert(eff_channel_id);
            player_dm_channels_[dm_p2].insert(eff_channel_id);
            ch = &channels_[eff_channel_id];
        } else {
            return err_code::ChannelNotFound;
        }
    }

    // Membership check (section 2.4): only channel members may send.
    //   * World channel: the online-player set (auto-joined on login).
    //   * Room channel: the seated players (queried via the room engine).
    //   * DM channel: the two parties (third parties cannot join).
    // A non-member sender gets ChannelNotFound: the framework defines no
    // dedicated access-denied error code, and hiding the channel's existence
    // from an unauthorized caller is the safer default.
    auto members = resolve_members(*ch);
    if (members.find(player_id) == members.end()) {
        LOG_WARN("chat") << "send denied (non-member): player=" << player_id
                         << " channel=" << eff_channel_id;
        return err_code::ChannelNotFound;
    }

    // World-channel cooldown (section 2.4: per-player, not per-IP).
    // Problem 4: cooldown deltas use the monotonic steady clock, never
    // system_clock wall time.
    if (ch->id == kWorldChannelId) {
        const int64_t now = steady_now_ms();
        if (!check_world_cooldown(player_id, now)) {
            return err_code::Cooldown;
        }
    }

    // onChatMessage filter hook (section 6.2). Returns empty string to drop.
    std::string filtered = message;
    if (host_ == nullptr) {
        LOG_DEBUG("chat") << "onChatMessage (no host): player=" << player_id
                          << " channel=" << eff_channel_id
                          << " len=" << message.size();
    } else {
        RuntimeContext ctx;
        ctx.playerId = player_id;
        ctx.executionMode = "chat";
        ctx.roomId = 0;
        ctx.serverTime = system_now_ms();
        ctx.serverVersion = galaxy::versionString();
        // Section 6.5: populate session fields from the player's active
        // session. Chat is connection-scoped; if no live session exists
        // (edge case during shutdown), sessionId/clientIp/clientPort keep
        // their struct defaults (0 / empty / 0).
        auto sessions = session_manager_.find_sessions_by_player(player_id);
        for (auto& s : sessions) {
            if (s && s->phase() != Session::Phase::kClosed) {
                ctx.sessionId = static_cast<int>(s->session_id());
                ctx.clientIp = s->client_ip();
                ctx.clientPort = s->client_port();
                break;
            }
        }
        core::utils::HookTimer timer("chat", "onChatMessage", player_id);
        filtered = host_->onChatMessage(ctx, player_id, eff_channel_id, message);
    }
    if (filtered.empty()) {
        // Hook intercepted the message: drop, do not broadcast or persist.
        LOG_DEBUG("chat") << "chat message dropped by hook: player="
                          << player_id << " channel=" << eff_channel_id;
        return err_code::Success;
    }

    const int64_t timestamp = system_now_ms();
    // Broadcast to online subscribers first (realtime), then persist. Both use
    // the canonical channel id so history and push are consistent regardless
    // of which party initiated the send. The already-resolved member set is
    // passed down (problem 11) so room/world lookups are not repeated.
    broadcast(eff_channel_id, player_id, filtered, timestamp, members);
    persist_message(eff_channel_id, player_id, filtered, timestamp);
    return err_code::Success;
}

// ---------------------------------------------------------------------------
// History (section 2.4)
// ---------------------------------------------------------------------------

std::vector<galaxy::ChatMessage> ChatEngine::get_channel_history(
    const std::string& channel_id, int64_t before_time, int count) {
    if (count <= 0) {
        count = kDefaultHistoryCount;
    } else if (count > kMaxHistoryCount) {
        count = kMaxHistoryCount;
    }
    const int64_t effective_before =
        (before_time > 0) ? before_time : INT64_MAX;

    std::vector<galaxy::ChatMessage> rows;
    bool ok = db_io_.post_read<std::vector<galaxy::ChatMessage>>(
        [channel_id, effective_before, count](Database& db)
            -> std::vector<galaxy::ChatMessage> {
            std::vector<galaxy::ChatMessage> out;
            Statement stmt = db.prepare(
                "SELECT id, channel_id, sender_id, message, timestamp"
                " FROM chat_messages"
                " WHERE channel_id = ? AND id < ?"
                " ORDER BY id DESC"
                " LIMIT ?;");
            if (!stmt.valid()) return out;
            stmt.bind(1, channel_id);
            stmt.bind(2, effective_before);
            stmt.bind(3, count);
            while (stmt.step() == DbResult::Ok) {
                galaxy::ChatMessage m;
                m.id = stmt.column_int64(0);
                m.channelId = stmt.column_text(1);
                m.senderId = stmt.column_int(2);
                m.message = stmt.column_text(3);
                m.timestamp = stmt.column_int64(4);
                out.push_back(std::move(m));
            }
            return out;
        },
        rows);
    if (!ok) {
        LOG_ERROR("chat") << "get_channel_history read failed: channel="
                          << channel_id;
        return {};
    }
    // The query returns newest-first (DESC); the spec returns oldest-first.
    std::reverse(rows.begin(), rows.end());
    return rows;
}

// ---------------------------------------------------------------------------
// Maintenance (section 2.4)
// ---------------------------------------------------------------------------

void ChatEngine::cleanup_expired_messages() {
    const int64_t now = system_now_ms();
    const int64_t retention_ms =
        static_cast<int64_t>(config_.message_retention_days) * 86400 * 1000;
    const int64_t cutoff = now - retention_ms;
    PostResult pr = db_io_.post(DbTaskType::NotificationWrite,
        [cutoff](Database& db) {
            Statement stmt = db.prepare(
                "DELETE FROM chat_messages WHERE timestamp < ?;");
            if (!stmt.valid()) {
                LOG_ERROR("chat") << "cleanup prepare failed";
                return;
            }
            stmt.bind(1, cutoff);
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("chat") << "cleanup delete failed";
                return;
            }
            LOG_DEBUG("chat") << "cleanup deleted rows cutoff=" << cutoff;
        });
    if (pr == PostResult::Dropped) {
        // Queue full: defer to the next cycle (section 5.2 drop policy).
        LOG_WARN("chat") << "cleanup dropped (queue full), will retry next cycle";
    }
}

// ---------------------------------------------------------------------------
// Cleanup timer (section 2.4 retention)
// ---------------------------------------------------------------------------

namespace {

// Fallback cleanup cadence when chat.cleanup_interval_sec is unset/invalid.
// The spec (section 2.4) mandates periodic cleanup; the exact cadence is
// configurable via chat.cleanup_interval_sec (default 3600s).
constexpr int kCleanupDefaultIntervalSec = 3600;  // 1 hour

}  // namespace

void ChatEngine::start_cleanup_timer() {
    if (cleanup_timer_running_) {
        return;
    }
    cleanup_timer_running_ = true;
    int interval_sec = config_.cleanup_interval_sec > 0
                           ? config_.cleanup_interval_sec
                           : kCleanupDefaultIntervalSec;
    cleanup_timer_.expires_after(std::chrono::seconds(interval_sec));
    cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& ec) {
            on_cleanup_timer(ec);
        }));
    LOG_INFO("chat") << "cleanup timer armed: interval=" << interval_sec << "s";
}

void ChatEngine::stop_cleanup_timer() {
    cleanup_timer_running_ = false;
    try {
        cleanup_timer_.cancel();
    } catch (...) {
        // Ignore: timers are being torn down.
    }
}

void ChatEngine::on_cleanup_timer(const boost::system::error_code& ec) {
    if (ec) {
        // Cancelled (stop_cleanup_timer / shutdown).
        return;
    }
    if (!cleanup_timer_running_) return;
    cleanup_expired_messages();
    // Re-arm with the same cadence.
    int interval_sec = config_.cleanup_interval_sec > 0
                           ? config_.cleanup_interval_sec
                           : kCleanupDefaultIntervalSec;
    cleanup_timer_.expires_after(std::chrono::seconds(interval_sec));
    cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& e) {
            on_cleanup_timer(e);
        }));
}

// ---------------------------------------------------------------------------
// DM channel id (section 2.4)
// ---------------------------------------------------------------------------

std::string ChatEngine::dm_channel_id(int a, int b) {
    int lo = (a < b) ? a : b;
    int hi = (a < b) ? b : a;
    return std::string(kDmChannelPrefix) + std::to_string(lo) + ":" +
           std::to_string(hi);
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

Channel* ChatEngine::find_channel(const std::string& channel_id) {
    auto it = channels_.find(channel_id);
    if (it == channels_.end()) {
        return nullptr;
    }
    return &it->second;
}

void ChatEngine::broadcast(const std::string& channel_id, int sender_id,
                           const std::string& message, int64_t timestamp,
                           const std::unordered_set<int>& members) {
    if (members.empty()) {
        return;
    }

    // Build the ChatMessagePush frame ONCE and share it across all online
    // subscribers (zero-copy broadcast: the same compressed buffer is sent to
    // every recipient, matching NotificationEngine::push_online and the
    // compression.hpp "same compressed buffer is shared" contract). The sender
    // also receives its own message echo (typical chat UX; section 2.4 does not
    // forbid this — the host can suppress echo in the onChatMessage hook).
    galaxy::framework::ChatMessagePush push;
    push.set_channel_id(channel_id);
    push.set_sender_id(sender_id);
    push.set_message(message);
    push.set_timestamp(timestamp);

    std::vector<uint8_t> payload =
        galaxy::core::net::MessageFactory::serialize(push);
    if (payload.empty()) {
        // serialize() only fails on an internal protobuf error (extremely
        // unlikely for a lite message with no required fields); drop the push
        // with a WARN rather than sending an empty frame to subscribers.
        LOG_WARN("chat") << "broadcast serialize failed channel=" << channel_id
                         << " sender=" << sender_id;
        return;
    }

    auto frame_bytes = galaxy::core::net::build_frame_auto_compress(
        galaxy::core::net::msg_id::ChatMessagePush,
        static_cast<uint8_t>(galaxy::core::net::SerializationType::Protobuf),
        payload.data(), payload.size());

    auto buf = std::make_shared<std::vector<uint8_t>>(std::move(frame_bytes));
    for (int member : members) {
        auto sessions = session_manager_.find_sessions_by_player(member);
        for (auto& s : sessions) {
            if (!s) continue;
            if (s->phase() == Session::Phase::kClosed) continue;
            s->send(buf);
            LOG_DEBUG("chat") << "broadcast player=" << member
                              << " session=" << s->session_id()
                              << " channel=" << channel_id
                              << " sender=" << sender_id
                              << " ts=" << timestamp
                              << " len=" << message.size();
        }
    }
}

void ChatEngine::persist_message(const std::string& channel_id,
                                 int sender_id, const std::string& message,
                                 int64_t timestamp) {
    // Snapshot by value: the task runs on db_io and may execute after the
    // caller's strings have gone out of scope.
    PostResult pr = db_io_.post(DbTaskType::NotificationWrite,
        [channel_id, sender_id, message, timestamp](Database& db) {
            Statement stmt = db.prepare(
                "INSERT INTO chat_messages"
                " (channel_id, sender_id, message, timestamp)"
                " VALUES (?, ?, ?, ?);");
            if (!stmt.valid()) {
                LOG_ERROR("chat") << "message insert prepare failed"
                                  << " channel=" << channel_id
                                  << " sender=" << sender_id;
                return;
            }
            stmt.bind(1, channel_id);
            stmt.bind(2, sender_id);
            stmt.bind(3, message);
            stmt.bind(4, timestamp);
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("chat") << "message insert failed"
                                  << " channel=" << channel_id
                                  << " sender=" << sender_id;
            }
        });
    if (pr == PostResult::Dropped) {
        // Queue full: the message was already broadcast (realtime push
        // unaffected); only the persistent copy is lost (section 5.2).
        LOG_ERROR("chat") << "message persist dropped (queue full)"
                          << " channel=" << channel_id
                          << " sender=" << sender_id;
    }
}

bool ChatEngine::check_world_cooldown(int player_id, int64_t now_ms) {
    auto it = world_cooldown_.find(player_id);
    if (it != world_cooldown_.end()) {
        const int64_t cooldown_ms =
            static_cast<int64_t>(config_.global_cooldown_sec) * 1000;
        if (now_ms - it->second < cooldown_ms) {
            return false;
        }
    }
    world_cooldown_[player_id] = now_ms;
    return true;
}

std::unordered_set<int> ChatEngine::resolve_members(const Channel& ch) const {
    // For DM channels the member set is stored directly.
    if (!ch.managed) {
        return ch.members;
    }
    // For the world channel, return the stored member set (kept in sync via
    // on_player_online / on_player_offline).
    if (ch.id == kWorldChannelId) {
        return ch.members;
    }
    // For room channels, query the room engine for the current seated players
    // (section 2.4: only room members may send/receive). The chat engine's own
    // member set is a fallback when the room engine is unavailable (Step 5
    // tests).
    if (room_engine_ != nullptr && ch.id.rfind(kRoomChannelPrefix, 0) == 0) {
        std::string rest = ch.id.substr(std::strlen(kRoomChannelPrefix));
        int room_id = 0;
        try {
            room_id = std::stoi(rest);
        } catch (...) {
            return ch.members;
        }
        std::vector<int> players = room_engine_->get_room_players(room_id);
        return std::unordered_set<int>(players.begin(), players.end());
    }
    return ch.members;
}

}  // namespace galaxy::chat
