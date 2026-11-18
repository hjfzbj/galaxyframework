// notification/notification_engine.hpp
//
// Notification system engine (section 2.7 of server_design.md). Owns the
// notification store dispatch and the online-player realtime push. All public
// methods are invoked on the global strand.
//
// Notification types (section 2.7):
//   * Persistent: written to the notifications table via db_io (async,
//     DbTaskType::NotificationWrite drop-on-full per section 5.2), pushed
//     real-time to online players, and pulled by offline players on login.
//   * Realtime: pushed to online players only, not persisted.
//
// db_io queue-full degradation (section 2.7): when the db_io write queue is
// full, persistent-notification writes are dropped + ERROR logged (target
// player id + code). Realtime push is unaffected — online players still
// receive the push; only the offline cache is lost.
//
// Notification structure (section 2.7): code (0 system-reserved, 1-999
// framework-reserved, 1000+ game-logic custom), content (JSON <= 4096B),
// senderId (-1 = system), createdAt (system clock ms for display/storage).
//
// The engine references db_io and the session manager (for online push). The
// IGameLogicHost is not used (notifications have no hooks); the host pointer
// is omitted.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/steady_timer.hpp>

#include "galaxy_export.h"
#include "session.hpp"  // GlobalStrand, Session

namespace galaxy::core::config { struct NotificationConfig; }
namespace galaxy::core::db { class DbIoThread; }
namespace galaxy::core::net { class SessionManager; }

namespace galaxy::notification {

class GALAXY_API NotificationEngine {
public:
    NotificationEngine(galaxy::core::db::DbIoThread& db_io,
                       galaxy::core::net::SessionManager& session_manager,
                       galaxy::core::net::GlobalStrand& global_strand,
                       const galaxy::core::config::NotificationConfig& config);
    ~NotificationEngine();

    NotificationEngine(const NotificationEngine&) = delete;
    NotificationEngine& operator=(const NotificationEngine&) = delete;

    // ---- Send (section 2.7) ------------------------------------------------
    // Send to a single player. persistent=true writes to db_io (drop-on-full)
    // and pushes to online players; persistent=false pushes online only.
    // Content is validated (<= 4096B). The notification code is reserved as
    // documented in section 2.7 (framework does not enforce the range, only
    // logs a DEBUG note for 0).
    void send_notification(int player_id, int code,
                           const std::string& content, bool persistent);
    // Batch send. Same semantics as send_notification per player.
    void send_notification_batch(const std::vector<int>& player_ids, int code,
                                 const std::string& content, bool persistent);

    // ---- Pull (section 2.7) ------------------------------------------------
    // Cursor-paginated query (newest-first). cursor = 0 for the first page;
    // otherwise the id of the last entry of the previous page. Sync db read.
    std::vector<galaxy::Notification> get_notifications(int player_id,
                                                        int64_t cursor,
                                                        int limit);

    // ---- Mark read / delete (section 2.7) ----------------------------------
    void mark_notifications_read(int player_id,
                                 const std::vector<int64_t>& notification_ids);
    void delete_notifications(int player_id, int64_t before_time);

    // ---- Maintenance (section 2.7) -----------------------------------------
    // Delete notifications older than max_retention_days. Posted to db_io.
    void cleanup_expired_notifications();
    // Arm the periodic cleanup timer (section 2.7: "定期清理超期通知").
    // Fires every kCleanupIntervalSec, posting a cleanup task to db_io.
    // Must be called once on the global strand after construction.
    void start_cleanup_timer();
    void stop_cleanup_timer();

private:
    // Push a notification to a player's online sessions (if any). Builds a
    // NotificationPush (0x0086) frame once and shares it across all of the
    // player's sessions (zero-copy). `persistent` is forwarded to the frame so
    // the client knows whether to also expect the notification in the offline
    // pull cache (section 2.7).
    void push_online(int player_id, int code, const std::string& content,
                     int sender_id, int64_t created_at, bool persistent);
    // Persist a notification to db_io (async, drop-on-full).
    void persist_notification(int player_id, int code,
                              const std::string& content, int sender_id,
                              int64_t created_at);
    // Periodic cleanup timer callback (section 2.7).
    void on_cleanup_timer(const boost::system::error_code& ec);

    // ---- References (not owned) --------------------------------------------
    galaxy::core::db::DbIoThread& db_io_;
    galaxy::core::net::SessionManager& session_manager_;
    galaxy::core::net::GlobalStrand& global_strand_;
    const galaxy::core::config::NotificationConfig& config_;

    // Periodic cleanup timer (section 2.7). Bound to the global strand so
    // the callback runs on the strand, posting a db_io cleanup task.
    boost::asio::steady_timer cleanup_timer_;
    bool cleanup_timer_running_ = false;
};

}  // namespace galaxy::notification
