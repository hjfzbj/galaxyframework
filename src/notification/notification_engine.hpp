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
// senderId (-1 = system; otherwise the calling player's id captured from the
// caller-scope context, problem 18), createdAt (system clock ms for
// display/storage; a batch shares one createdAt across all recipients).
//
// Send paths (problem 14): one NotificationPush frame is serialized and
// compressed once per send/batch and the shared buffer is handed to every
// online recipient's sessions; persistence inserts rows in fixed-size chunks
// through one reused prepared statement per NotificationWrite task.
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
    // sender_id: -1 (kSystemSender) = system notification; any other value is
    // the player id of the caller that invoked sendNotification in its own
    // context (problem 18: GalaxyServiceImpl maps "no caller" to -1).
    void send_notification(int player_id, int code,
                           const std::string& content, bool persistent,
                           int sender_id = -1);
    // Batch send. Same semantics as send_notification per player, but the
    // whole batch shares ONE created_at timestamp and ONE serialized/compressed
    // NotificationPush frame buffer (problem 14: shared zero-copy buffer to
    // every online recipient; persistent rows are inserted in fixed-size
    // chunks posted as separate NotificationWrite tasks so a queue-full drop
    // reports the affected chunk's players + code).
    void send_notification_batch(const std::vector<int>& player_ids, int code,
                                 const std::string& content, bool persistent,
                                 int sender_id = -1);

    // ---- Pull (section 2.7) ------------------------------------------------
    // Cursor-paginated query (newest-first). cursor = 0 for the first page;
    // otherwise the id of the last entry of the previous page. Sync db read.
    std::vector<galaxy::Notification> get_notifications(int player_id,
                                                        int64_t cursor,
                                                        int limit);

    // ---- Mark read / delete (section 2.7) ----------------------------------
    void mark_notifications_read(int player_id,
                                 const std::vector<int64_t>& notification_ids);
    // Delete notifications whose id is < before_time (exclusive id cursor;
    // before_time <= 0 deletes all of the player's notifications). Problem 21.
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
    // Build the shared NotificationPush (0x0086) frame buffer once (serialize +
    // optional compression). Returns nullptr after a WARN log if serialization
    // fails. Shared by single and batch send paths (problem 14).
    std::shared_ptr<std::vector<uint8_t>> build_push_frame(
        int code, const std::string& content, int sender_id,
        int64_t created_at, bool persistent);
    // Push an already-built frame buffer to every online session of each
    // recipient (problem 14: accepts the shared buffer + recipient list; a
    // single send passes a one-element list). Uses the SessionManager player
    // index (problem 11) so no full scan happens.
    void push_online(const std::shared_ptr<std::vector<uint8_t>>& frame_buf,
                     const std::vector<int>& player_ids, int code,
                     int sender_id, int64_t created_at, bool persistent);
    // Persist one notification to db_io (async, drop-on-full).
    void persist_notification(int player_id, int code,
                              const std::string& content, int sender_id,
                              int64_t created_at);
    // Persist a batch chunk [begin, end) of player_ids with a single prepared
    // INSERT statement reused via reset_bindings() inside one NotificationWrite
    // task (problem 14). A dropped task logs ERROR with the chunk's players
    // and the code.
    void persist_notification_chunk(const std::vector<int>& player_ids,
                                    std::size_t begin, std::size_t end,
                                    int code, const std::string& content,
                                    int sender_id, int64_t created_at);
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
