// notification/notification_engine.cpp
//
// Implementation of the notification system engine (section 2.7 of
// server_design.md). Owns the notification store dispatch and the
// online-player realtime push. All public methods run on the global strand.
//
// Threading invariant (section 2.7 / 3.1 / 5.2):
//   * Every public method runs on the global strand.
//   * Persistent-notification INSERTs are posted to db_io as
//     DbTaskType::NotificationWrite (drop-on-full): when the write queue is
//     full the write is dropped + ERROR logged (target player id + code). The
//     realtime push is unaffected — only the offline cache is lost.
//   * get_notifications uses the sync-blocking post_read (the sanctioned
//     global-strand block under WAL, section 5.2).
//   * mark_notifications_read / delete_notifications are user-initiated
//     mutations posted as ImmediateSave (block-with-timeout, never dropped).
//   * cleanup_expired_notifications is posted as NotificationWrite so it never
//     blocks the strand; a dropped cleanup simply defers to the next cycle.
//
// The notification engine has no host pointer (no hooks), so there are no
// dispatch methods. The global_strand reference is retained for parity with
// the other engines and for future wired-in dispatch.
// galaxy/types.h is included BEFORE the engine header: notification_engine.hpp
// references galaxy::Notification but does not itself include types.h (it only
// pulls in session.hpp + galaxy_export.h, neither of which transitively
// exposes galaxy::Notification). The header is fixed; the dependency is
// satisfied here at the .cpp level, mirroring how account_engine.hpp obtains
// galaxy:: types transitively via token_manager.hpp.
#include "galaxy/types.h"

#include "notification_engine.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "config/config_loader.hpp"
#include "db_io_thread.hpp"
#include "log/logger.hpp"
#include "utils/platform/platform.hpp"  // system_now_ms
#include "session.hpp"
#include "session_manager.hpp"
#include "sqlite_database.hpp"

// Realtime online push (section 2.7): build a NotificationPush protobuf frame
// and send it to each of the player's live sessions. The proto sources are
// generated into build/generated/ and compiled into galaxy_net; galaxy_net
// PUBLIC-includes the generated directory, so the header is reachable here.
#include "framework/notification.pb.h"
#include "compression.hpp"          // build_frame_auto_compress
#include "frame.hpp"                // SerializationType
#include "message_factory.hpp"      // MessageFactory::serialize
#include "protocol_constants.hpp"   // msg_id::NotificationPush

namespace galaxy::notification {

using galaxy::core::config::NotificationConfig;
using galaxy::core::db::Database;
using galaxy::core::db::DbIoThread;
using galaxy::core::db::DbResult;
using galaxy::core::db::DbTaskType;
using galaxy::core::db::PostResult;
using galaxy::core::db::Statement;
using galaxy::core::net::GlobalStrand;
using galaxy::core::net::Session;
using galaxy::core::net::SessionManager;
using galaxy::core::platform::system_now_ms;

namespace {

// Section 2.7: notification content is a JSON string capped at 4096 bytes.
constexpr std::size_t kNotificationContentMaxBytes = 4096;

// Section 2.7: senderId -1 means the notification is sent by the system.
// Callers that run inside a player context (problem 18) pass the caller's
// player id via sender_id instead; "no caller" still maps to -1.
constexpr int kSystemSender = -1;

// Problem 14: persistent batch writes are grouped into fixed-size chunks, each
// posted as one NotificationWrite task that reuses a single prepared INSERT
// via reset_bindings(). Smaller tasks keep a queue-full drop limited to one
// chunk and report that chunk's player list + code in the ERROR log.
constexpr std::size_t kPersistBatchSize = 100;

// Render a chunk of recipient player ids for an ERROR log line (problem 14:
// drop logs must name the affected players and the code).
std::string format_player_ids(const std::vector<int>& player_ids,
                              std::size_t begin, std::size_t end) {
    std::string out;
    for (std::size_t i = begin; i < end && i < player_ids.size(); ++i) {
        if (i > begin) out += ",";
        out += std::to_string(player_ids[i]);
    }
    return out;
}

// Section 2.7: periodic cleanup interval is configurable via
// NotificationConfig::cleanup_interval_sec (default 86400 = daily). The
// retention is typically days (default 30), so a daily check is sufficient —
// a dropped cleanup defers to the next cycle with minimal excess retention.

}  // namespace

// ---------------------------------------------------------------------------
// Construction / lifecycle
// ---------------------------------------------------------------------------
NotificationEngine::NotificationEngine(DbIoThread& db_io,
                                       SessionManager& session_manager,
                                       GlobalStrand& global_strand,
                                       const NotificationConfig& config)
    : db_io_(db_io),
      session_manager_(session_manager),
      global_strand_(global_strand),
      config_(config),
      cleanup_timer_(global_strand.get_inner_executor().context()) {}

NotificationEngine::~NotificationEngine() {
    stop_cleanup_timer();
}

// ---------------------------------------------------------------------------
// Send (section 2.7)
// ---------------------------------------------------------------------------
void NotificationEngine::send_notification(int player_id, int code,
                                           const std::string& content,
                                           bool persistent,
                                           int sender_id) {
    // Content length validation (section 2.7: JSON <= 4096B). The framework
    // does not define a dedicated error code for an over-sized payload, so the
    // notification is dropped with a WARN log rather than truncated mid-JSON
    // (truncation would corrupt the stored content).
    if (content.size() > kNotificationContentMaxBytes) {
        LOG_WARN("notification")
            << "send_notification content too large, dropping player="
            << player_id << " code=" << code
            << " size=" << content.size();
        return;
    }

    // createdAt uses the system clock (section 3.1: storage/display
    // timestamps are wall-clock ms). steady_clock is never persisted.
    const int64_t created_at = system_now_ms();

    // Code 0 is system-reserved (section 2.7). The framework does not enforce
    // the code range, only notes the reservation at DEBUG so a misconfigured
    // caller is visible in traces without rejecting the send.
    if (code == 0) {
        LOG_DEBUG("notification")
            << "send_notification code=0 (system-reserved) player="
            << player_id;
    }

    // Persistent: write to the notifications table (async, drop-on-full). The
    // offline cache is best-effort; a dropped write only loses the offline
    // copy — the realtime push below still runs.
    if (persistent) {
        persist_notification(player_id, code, content, sender_id,
                             created_at);
    }

    // Always push real-time to online sessions, regardless of persistence
    // (section 2.7: realtime push is independent of the offline cache). The
    // frame is built once and shared; the persistent flag is forwarded so the
    // client can tell whether the notification is also cached for offline
    // pull.
    auto frame_buf = build_push_frame(code, content, sender_id, created_at,
                                      persistent);
    if (frame_buf) {
        push_online(frame_buf, std::vector<int>{player_id}, code, sender_id,
                    created_at, persistent);
    }
}

void NotificationEngine::send_notification_batch(
    const std::vector<int>& player_ids, int code,
    const std::string& content, bool persistent, int sender_id) {
    if (player_ids.empty()) {
        return;
    }

    // Content validation applies to the whole batch (all recipients share the
    // same payload): drop once with a WARN naming the code and batch size.
    if (content.size() > kNotificationContentMaxBytes) {
        LOG_WARN("notification")
            << "send_notification_batch content too large, dropping batch"
            << " players=" << player_ids.size() << " code=" << code
            << " size=" << content.size();
        return;
    }

    // Problem 14: one created_at for the whole batch (all records of the same
    // batch share the same timestamp so a single frame/sender/content applies
    // to every recipient). Wall-clock ms, never steady_clock.
    const int64_t created_at = system_now_ms();

    if (code == 0) {
        LOG_DEBUG("notification")
            << "send_notification_batch code=0 (system-reserved) players="
            << player_ids.size();
    }

    // Persistent: insert in fixed-size chunks, each posted as its own
    // NotificationWrite task. A dropped chunk loses only that chunk's offline
    // cache copies (the realtime push below still runs for every recipient).
    if (persistent) {
        for (std::size_t begin = 0; begin < player_ids.size();
             begin += kPersistBatchSize) {
            const std::size_t end =
                std::min(begin + kPersistBatchSize, player_ids.size());
            persist_notification_chunk(player_ids, begin, end, code, content,
                                       sender_id, created_at);
        }
    }

    // Realtime push: ONE frame buffer shared by every online recipient's
    // sessions (zero-copy), built once regardless of recipient count.
    auto frame_buf = build_push_frame(code, content, sender_id, created_at,
                                      persistent);
    if (frame_buf) {
        push_online(frame_buf, player_ids, code, sender_id, created_at,
                    persistent);
    }
}

// ---------------------------------------------------------------------------
// Pull (section 2.7)
// ---------------------------------------------------------------------------
std::vector<galaxy::Notification> NotificationEngine::get_notifications(
    int player_id, int64_t cursor, int limit) {
    if (limit <= 0) {
        return {};
    }
    // Cursor pagination (section 2.7): cursor=0 means the first page, encoded
    // as id < INT64_MAX so every id matches. Subsequent pages pass the last id
    // of the previous page; DESC ordering yields newest-first.
    const int64_t effective_cursor = (cursor > 0) ? cursor : INT64_MAX;

    std::vector<galaxy::Notification> result;
    bool ok = db_io_.post_read<std::vector<galaxy::Notification>>(
        [player_id, limit, effective_cursor](
            Database& db) -> std::vector<galaxy::Notification> {
            std::vector<galaxy::Notification> rows;
            Statement stmt = db.prepare(
                "SELECT id, code, content, sender_id, created_at, read"
                " FROM notifications"
                " WHERE player_id = ? AND id < ?"
                " ORDER BY id DESC"
                " LIMIT ?;");
            if (!stmt.valid()) {
                return rows;
            }
            stmt.bind(1, player_id);
            stmt.bind(2, effective_cursor);
            stmt.bind(3, limit);
            while (stmt.step() == DbResult::Ok) {
                galaxy::Notification n;
                n.id = stmt.column_int64(0);
                n.code = stmt.column_int(1);
                n.content = stmt.column_text(2);
                n.senderId = stmt.column_int(3);
                n.createdAt = stmt.column_int64(4);
                n.read = (stmt.column_int(5) != 0);
                rows.push_back(std::move(n));
            }
            return rows;
        },
        result);
    if (!ok) {
        return {};
    }
    return result;
}

// ---------------------------------------------------------------------------
// Mark read / delete (section 2.7)
// ---------------------------------------------------------------------------
void NotificationEngine::mark_notifications_read(
    int player_id, const std::vector<int64_t>& notification_ids) {
    if (notification_ids.empty()) {
        return;
    }
    // Build the IN clause with parameter placeholders (safe against injection:
    // ids are never stringified into the SQL text). player_id is bound first,
    // then each id in order. The statement is reprepared per call because the
    // placeholder count varies; under WAL this is micro-ms.
    std::string sql =
        "UPDATE notifications SET read = 1"
        " WHERE player_id = ? AND id IN (";
    for (std::size_t i = 0; i < notification_ids.size(); ++i) {
        if (i > 0) {
            sql += ", ";
        }
        sql += "?";
    }
    sql += ");";

    // Snapshot the ids by value: the task runs on db_io and may outlive the
    // caller's vector.
    std::vector<int64_t> ids = notification_ids;
    PostResult pr = db_io_.post(DbTaskType::ImmediateSave,
        [player_id, ids = std::move(ids), sql = std::move(sql)](
            Database& db) {
            Statement stmt = db.prepare(sql);
            if (!stmt.valid()) {
                LOG_ERROR("notification")
                    << "mark_notifications_read prepare failed player="
                    << player_id;
                return;
            }
            stmt.bind(1, player_id);
            for (std::size_t i = 0; i < ids.size(); ++i) {
                stmt.bind(static_cast<int>(i + 2), ids[i]);
            }
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("notification")
                    << "mark_notifications_read update failed player="
                    << player_id;
            }
        });
    if (pr == PostResult::Timeout) {
        LOG_ERROR("notification")
            << "mark_notifications_read timed out (queue full) player="
            << player_id;
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("notification")
            << "mark_notifications_read skipped (db_io shutdown) player="
            << player_id;
    }
}

void NotificationEngine::delete_notifications(int player_id,
                                              int64_t before_time) {
    // Problem 21: before_time is an exclusive id cursor (not a wall-clock
    // timestamp): delete rows with id < before_time. before_time <= 0 means
    // "delete all of this player's notifications" and is encoded as
    // id < INT64_MAX so every row matches (mirrors get_notifications).
    const int64_t effective_before =
        (before_time > 0) ? before_time : INT64_MAX;
    PostResult pr = db_io_.post(DbTaskType::ImmediateSave,
        [player_id, effective_before](Database& db) {
            Statement stmt = db.prepare(
                "DELETE FROM notifications"
                " WHERE player_id = ? AND id < ?;");
            if (!stmt.valid()) {
                LOG_ERROR("notification")
                    << "delete_notifications prepare failed player="
                    << player_id;
                return;
            }
            stmt.bind(1, player_id);
            stmt.bind(2, effective_before);
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("notification")
                    << "delete_notifications delete failed player="
                    << player_id;
            }
        });
    if (pr == PostResult::Timeout) {
        LOG_ERROR("notification")
            << "delete_notifications timed out (queue full) player="
            << player_id;
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("notification")
            << "delete_notifications skipped (db_io shutdown) player="
            << player_id;
    }
}

// ---------------------------------------------------------------------------
// Maintenance (section 2.7)
// ---------------------------------------------------------------------------
void NotificationEngine::cleanup_expired_notifications() {
    // Retention cutoff (section 2.7): notifications older than
    // max_retention_days are purged. created_at is a system-clock ms
    // timestamp, so the cutoff is computed against system_now_ms(). The
    // multiplication is done in int64_t to avoid int overflow (30 * 86400 *
    // 1000 exceeds INT_MAX).
    const int64_t now = system_now_ms();
    const int64_t retention_ms =
        static_cast<int64_t>(config_.max_retention_days) * 86400 * 1000;
    const int64_t cutoff = now - retention_ms;

    // Posted as NotificationWrite (drop-on-full, section 5.2): a dropped
    // cleanup simply defers the purge to the next cycle; no live data is
    // lost. The global strand is never blocked.
    PostResult pr = db_io_.post(DbTaskType::NotificationWrite,
        [cutoff](Database& db) {
            Statement stmt = db.prepare(
                "DELETE FROM notifications WHERE created_at < ?;");
            if (!stmt.valid()) {
                LOG_ERROR("notification")
                    << "cleanup_expired_notifications prepare failed";
                return;
            }
            stmt.bind(1, cutoff);
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("notification")
                    << "cleanup_expired_notifications delete failed";
            }
        });
    if (pr == PostResult::Dropped) {
        LOG_ERROR("notification")
            << "cleanup_expired_notifications dropped (queue full)";
    }
}

// ---------------------------------------------------------------------------
// Periodic cleanup timer (section 2.7: "定期清理超期通知")
// ---------------------------------------------------------------------------
void NotificationEngine::start_cleanup_timer() {
    if (cleanup_timer_running_) return;
    cleanup_timer_running_ = true;
    cleanup_timer_.expires_after(std::chrono::seconds(config_.cleanup_interval_sec));
    cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& ec) {
            on_cleanup_timer(ec);
        }));
}

void NotificationEngine::stop_cleanup_timer() {
    cleanup_timer_running_ = false;
    try {
        cleanup_timer_.cancel();
    } catch (...) {
        // Ignore: best-effort during shutdown.
    }
}

void NotificationEngine::on_cleanup_timer(const boost::system::error_code& ec) {
    if (ec) {
        // Cancelled (stop_cleanup_timer / shutdown).
        return;
    }
    if (!cleanup_timer_running_) return;
    // Section 2.7: purge expired notifications. Posted as NotificationWrite
    // (drop-on-full); a dropped cleanup defers to the next cycle.
    cleanup_expired_notifications();
    // Re-arm the periodic timer.
    cleanup_timer_.expires_after(std::chrono::seconds(config_.cleanup_interval_sec));
    cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& e) {
            on_cleanup_timer(e);
        }));
}

// ---------------------------------------------------------------------------
// Realtime push to online sessions (section 2.7)
// ---------------------------------------------------------------------------
std::shared_ptr<std::vector<uint8_t>> NotificationEngine::build_push_frame(
    int code, const std::string& content, int sender_id, int64_t created_at,
    bool persistent) {
    // Serialize the NotificationPush payload once, then optionally compress
    // and wrap it into one frame buffer shared by every recipient (problem 14:
    // batch send is zero-copy across recipients, not one frame per player).
    galaxy::framework::NotificationPush push;
    push.set_code(code);
    push.set_content(content);
    push.set_sender_id(sender_id);
    push.set_created_at(created_at);
    push.set_persistent(persistent);

    std::vector<uint8_t> payload =
        galaxy::core::net::MessageFactory::serialize(push);
    if (payload.empty()) {
        // serialize() only fails on an internal protobuf error (extremely
        // unlikely for a lite message with no required fields); drop the push
        // with a WARN rather than sending an empty frame to the client.
        LOG_WARN("notification")
            << "build_push_frame serialize failed code=" << code
            << " sender=" << sender_id;
        return nullptr;
    }

    auto frame_bytes = galaxy::core::net::build_frame_auto_compress(
        galaxy::core::net::msg_id::NotificationPush,
        static_cast<uint8_t>(galaxy::core::net::SerializationType::Protobuf),
        payload.data(), payload.size());
    return std::make_shared<std::vector<uint8_t>>(std::move(frame_bytes));
}

void NotificationEngine::push_online(
    const std::shared_ptr<std::vector<uint8_t>>& frame_buf,
    const std::vector<int>& player_ids, int code, int sender_id,
    int64_t created_at, bool persistent) {
    if (!frame_buf || frame_buf->empty()) {
        return;
    }
    // Locate every live session bound to each recipient (a player may
    // momentarily have multiple sessions during single-end-login replacement)
    // and push the shared frame to each. Offline players are skipped: their
    // persistent copy (if any) is pulled via get_notifications on next login.
    for (int player_id : player_ids) {
        auto sessions = session_manager_.find_sessions_by_player(player_id);
        for (auto& s : sessions) {
            if (!s) continue;
            if (s->phase() == Session::Phase::kClosed) continue;
            s->send(frame_buf);
            LOG_DEBUG("notification")
                << "push_online player=" << player_id
                << " session=" << s->session_id()
                << " code=" << code << " sender=" << sender_id
                << " created_at=" << created_at
                << " persistent=" << persistent;
        }
    }
}

// ---------------------------------------------------------------------------
// Persist to db_io (section 2.7)
// ---------------------------------------------------------------------------
void NotificationEngine::persist_notification(int player_id, int code,
                                              const std::string& content,
                                              int sender_id,
                                              int64_t created_at) {
    // Snapshot by value: the task runs on db_io and may execute after the
    // caller's strings have gone out of scope.
    PostResult pr = db_io_.post(DbTaskType::NotificationWrite,
        [player_id, code, content, sender_id, created_at](Database& db) {
            Statement stmt = db.prepare(
                "INSERT INTO notifications"
                " (player_id, code, content, sender_id, created_at, read)"
                " VALUES (?, ?, ?, ?, ?, 0);");
            if (!stmt.valid()) {
                LOG_ERROR("notification")
                    << "persist_notification prepare failed player="
                    << player_id << " code=" << code;
                return;
            }
            stmt.bind(1, player_id);
            stmt.bind(2, code);
            stmt.bind(3, content);
            stmt.bind(4, sender_id);
            stmt.bind(5, created_at);
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("notification")
                    << "persist_notification insert failed player="
                    << player_id << " code=" << code;
            }
        });
    // Section 2.7 queue-full degradation: a dropped write loses only the
    // offline cache (the realtime push already ran in send_notification).
    // ERROR log with the target player id and code, exactly as the spec
    // mandates.
    if (pr == PostResult::Dropped) {
        LOG_ERROR("notification")
            << "persist_notification dropped (queue full) player="
            << player_id << " code=" << code;
    } else if (pr == PostResult::Timeout) {
        LOG_ERROR("notification")
            << "persist_notification timed out player="
            << player_id << " code=" << code;
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("notification")
            << "persist_notification skipped (db_io shutdown) player="
            << player_id << " code=" << code;
    }
}

void NotificationEngine::persist_notification_chunk(
    const std::vector<int>& player_ids, std::size_t begin, std::size_t end,
    int code, const std::string& content, int sender_id,
    int64_t created_at) {
    // Copy the chunk's recipients + content by value: the db_io task may run
    // after the caller's vectors/strings are gone.
    std::vector<int> chunk(player_ids.begin() + static_cast<std::ptrdiff_t>(begin),
                           player_ids.begin() + static_cast<std::ptrdiff_t>(end));
    PostResult pr = db_io_.post(DbTaskType::NotificationWrite,
        [chunk = std::move(chunk), code, content, sender_id,
         created_at](Database& db) {
            Statement stmt = db.prepare(
                "INSERT INTO notifications"
                " (player_id, code, content, sender_id, created_at, read)"
                " VALUES (?, ?, ?, ?, ?, 0);");
            if (!stmt.valid()) {
                LOG_ERROR("notification")
                    << "persist_notification_chunk prepare failed players=["
                    << format_player_ids(chunk, 0, chunk.size())
                    << "] code=" << code;
                return;
            }
            for (std::size_t i = 0; i < chunk.size(); ++i) {
                if (i > 0) {
                    stmt.reset_bindings();
                }
                stmt.bind(1, chunk[i]);
                stmt.bind(2, code);
                stmt.bind(3, content);
                stmt.bind(4, sender_id);
                stmt.bind(5, created_at);
                DbResult r = stmt.step();
                if (r != DbResult::Done) {
                    LOG_ERROR("notification")
                        << "persist_notification_chunk insert failed player="
                        << chunk[i] << " index=" << i
                        << " batch_size=" << chunk.size()
                        << " code=" << code;
                    return;
                }
            }
        });
    // Problem 14 / section 2.7: when the NotificationWrite queue is full the
    // whole chunk is dropped. Log the affected players and the code per batch
    // so the drop is traceable back to every lost offline copy.
    if (pr == PostResult::Dropped) {
        LOG_ERROR("notification")
            << "persist_notification_chunk dropped (queue full) players=["
            << format_player_ids(player_ids, begin, end)
            << "] count=" << (end - begin) << " code=" << code;
    } else if (pr == PostResult::Timeout) {
        LOG_ERROR("notification")
            << "persist_notification_chunk timed out players=["
            << format_player_ids(player_ids, begin, end)
            << "] count=" << (end - begin) << " code=" << code;
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("notification")
            << "persist_notification_chunk skipped (db_io shutdown players=["
            << format_player_ids(player_ids, begin, end)
            << "] count=" << (end - begin) << " code=" << code << ")";
    }
}

}  // namespace galaxy::notification
