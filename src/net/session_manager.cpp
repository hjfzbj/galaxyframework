// net/session_manager.cpp
//
// Implementation of the global session table and heartbeat scan timer
// (sections 3.1, 4.5 of server_design.md).
#include "session_manager.hpp"

#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>

#include "log/logger.hpp"
#include "utils/platform/platform.hpp"  // steady_now_ms (section 3.1 monotonic clock)

namespace galaxy::core::net {

using galaxy::core::platform::steady_now_ms;

SessionManager::SessionManager(boost::asio::io_context& global_io,
                               int handshake_timeout_sec,
                               int heartbeat_interval_sec,
                               int heartbeat_timeout_sec,
                               concurrency::GlobalStrandMonitor* monitor)
    : global_strand_(boost::asio::make_strand(global_io)),
      scan_timer_(global_io),
      handshake_timeout_sec_(handshake_timeout_sec),
      heartbeat_interval_sec_(heartbeat_interval_sec),
      heartbeat_timeout_sec_(heartbeat_timeout_sec),
      monitor_(monitor) {}

SessionManager::~SessionManager() {
    // Synchronous safety-net shutdown. The destructor MUST NOT call stop():
    // stop() captures shared_from_this(), which throws bad_weak_ptr during
    // destruction (the shared_ptr reference count is already 0 by the time the
    // destructor body runs).
    //
    // The lifetime contract (header comment) requires the bootstrap layer to
    // call stop() before destruction; this path only guards against abnormal
    // termination where stop() was never called.
    //
    // When the destructor runs, no pending async_wait can still hold a
    // shared_ptr to this (such a reference would keep the SessionManager
    // alive and block destruction). So touching stopped_ and the timer here
    // is race-free without the global strand: any in-flight on_scan holds a
    // shared_ptr (via the async_wait lambda) and therefore cannot be running.
    stopped_.store(true, std::memory_order_release);
    // cancel() without error_code: Boost >= 1.79 removed the ec overload of
    // basic_waitable_timer::cancel. With BOOST_ASIO_NO_EXCEPTIONS the no-arg
    // form cannot throw; errors are routed to the io_context and are harmless
    // during shutdown.
    scan_timer_.cancel();
}

void SessionManager::set_handlers(VersionCheckHandler vc_handler,
                                  BusinessMessageHandler bm_handler,
                                  DisconnectHandler dc_handler) {
    version_check_handler_ = std::move(vc_handler);
    business_handler_ = std::move(bm_handler);
    disconnect_handler_ = std::move(dc_handler);
}

void SessionManager::set_activity_handler(ActivityHandler handler) {
    activity_handler_ = std::move(handler);
}

void SessionManager::set_ip_blacklist_checker(IpBlacklistChecker checker) {
    ip_blacklist_checker_ = std::move(checker);
}

void SessionManager::set_message_factory(MessageFactory* mf) {
    message_factory_ = mf;
}

void SessionManager::start() {
    // Arm the scan timer on the global strand. The timer fires every
    // heartbeat_interval_sec and closes timed-out sessions (section 4.5).
    post_to_global_strand([self = shared_from_this()]() {
        if (!self->stopped_.exchange(false, std::memory_order_acq_rel)) {
            return;  // already running
        }
        self->arm_scan_timer();
    });
}

void SessionManager::stop() {
    // Cancel the scan timer so any pending async_wait fires with
    // operation_aborted and the re-arm path bails out. Posted to the global
    // strand to avoid racing with an in-flight on_scan.
    post_to_global_strand([self = shared_from_this()]() {
        self->stopped_.store(true, std::memory_order_release);
        // cancel() without error-code: Boost >= 1.79 removed the ec overload of
        // basic_waitable_timer::cancel. With BOOST_ASIO_NO_EXCEPTIONS the
        // no-arg form cannot throw; errors are routed to the io_context and
        // are harmless during shutdown.
        self->scan_timer_.cancel();
    });
}

std::size_t SessionManager::close_all_sessions(DisconnectReason reason) {
    // Must be called on the global strand (section 2.6 shutdown). Iterate the
    // session table and close each session; the actual connection close is
    // async (each Session::close posts to the connection's IO strand).
    std::size_t count = 0;
    for (auto& kv : sessions_) {
        if (auto s = kv.second) {
            s->close(reason);
            ++count;
        }
    }
    if (count > 0) {
        LOG_INFO("session") << "close_all_sessions: signalled " << count
                            << " session(s) to close (reason="
                            << static_cast<int>(reason) << ")";
    }
    return count;
}

void SessionManager::on_connect(std::shared_ptr<ConnectionBase> connection) {
    // Called from the listener's accept callback (thread 0). Post the session
    // creation to the global strand (section 3.1: the session table is global
    // state protected by the global strand).
    if (!connection) {
        return;
    }

    // Snapshot transport info for RuntimeContext (section 6.5). These are
    // const accessors safe from any thread.
    std::string ip = connection->remote_address();
    std::uint16_t port = connection->remote_port();

    post_to_global_strand(
                      [self = shared_from_this(), conn = std::move(connection),
                       ip = std::move(ip), port]() mutable {
                          // Section 2.1 B3: IP blacklist check at accept time,
                          // before the first byte is received. The connection
                          // is closed without creating a Session or entering
                          // the message parsing pipeline.
                          if (self->ip_blacklist_checker_ &&
                              self->ip_blacklist_checker_(ip)) {
                              LOG_WARN("session")
                                  << "connection rejected (IP blacklisted)";
                              // conn drops here, force-closing the socket.
                              return;
                          }

                          const std::uint64_t id =
                              self->next_session_id_.fetch_add(
                                  1, std::memory_order_relaxed);

                          auto session = std::make_shared<Session>(
                              id, conn, std::move(ip), port,
                              self->handshake_timeout_sec_,
                              self->heartbeat_timeout_sec_, self->global_strand_,
                              self->message_factory_, self->monitor_);

                          // Wrap the disconnect handler so the session is
                          // removed from the table after the host handler runs.
                          // The Session posts this wrapper to the global strand
                          // from on_disconnect().
                          auto self_ptr = self;
                          Session::DisconnectHandler dc_wrapper =
                              [self_ptr](std::shared_ptr<Session> s) {
                                  if (self_ptr->disconnect_handler_) {
                                      self_ptr->disconnect_handler_(s);
                                  }
                                  self_ptr->remove_session(s->session_id());
                              };

                          // Wrap the business handler so the activity hook
                          // fires after every valid business message from a
                          // bound session, refreshing the access-token sliding
                          // window (section 2.1). The hook runs on the global
                          // strand (forward_business posts there). Problem 6:
                          // the handler returns whether the message was legal
                          // + parsed, and activity only refreshes when true.
                          auto bm = self->business_handler_;
                          auto act = self->activity_handler_;
                          Session::BusinessMessageHandler bm_wrapper =
                              [bm, act](std::shared_ptr<Session> s,
                                        const Frame& f) -> bool {
                                  const bool valid = bm ? bm(s, f) : false;
                                  if (valid && act && s->player_id() != 0) {
                                      act(s);
                                  }
                                  return valid;
                              };

                          session->start(self->version_check_handler_,
                                         std::move(bm_wrapper),
                                         std::move(dc_wrapper));

                          self->sessions_[id] = session;
                          self->session_count_.store(
                              self->sessions_.size(),
                              std::memory_order_release);
                          // Per-protocol counter (section 2.6: "各协议在线数").
                          if (conn->is_websocket()) {
                              self->ws_session_count_.fetch_add(
                                  1, std::memory_order_relaxed);
                          } else {
                              self->tcp_session_count_.fetch_add(
                                  1, std::memory_order_relaxed);
                          }

                          // Start the connection's read loop. start() posts to
                          // the connection's own IO strand internally, so this
                          // call is safe from the global strand.
                          conn->start();

                          LOG_DEBUG("net") << "session " << id
                                           << " created from " << session->client_ip()
                                           << ":" << session->client_port();
                      });
}

void SessionManager::on_scan(const boost::system::error_code& ec) {
    if (ec == boost::asio::error::operation_aborted) {
        // Timer cancelled by stop(). Do not re-arm.
        return;
    }

    const std::int64_t now = steady_now_ms();

    // Iterate a snapshot of sessions to avoid mutating the map while scanning.
    // Closing a session only posts to its IO strand; the actual table removal
    // happens later via remove_session (on the global strand), so iterating
    // the live map is safe.
    std::vector<std::shared_ptr<Session>> handshake_expired;
    std::vector<std::shared_ptr<Session>> heartbeat_expired;

    for (const auto& [id, session] : sessions_) {
        if (!session) continue;
        if (session->is_handshake_expired(now)) {
            handshake_expired.push_back(session);
        } else if (session->is_heartbeat_expired(now)) {
            heartbeat_expired.push_back(session);
        }
    }

    for (auto& s : handshake_expired) {
        LOG_INFO("net") << "session " << s->session_id()
                        << " handshake timeout, closing";
        s->close(Session::DisconnectReason::kHandshakeTimeout);
    }
    for (auto& s : heartbeat_expired) {
        LOG_INFO("net") << "session " << s->session_id()
                        << " heartbeat timeout, closing";
        s->close(Session::DisconnectReason::kHeartbeatTimeout);
    }

    if (!stopped_.load(std::memory_order_acquire)) {
        arm_scan_timer();
    }
}

void SessionManager::arm_scan_timer() {
    scan_timer_.expires_after(
        std::chrono::seconds(heartbeat_interval_sec_));
    // Bind the completion handler to the global strand so on_scan (which
    // iterates sessions_) always runs on-strand. Safe today only because
    // io_context(0) is single-threaded (section 3.1); binding is
    // defense-in-depth against future thread-model changes (deferred item 1).
    scan_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
            [self = shared_from_this()](const boost::system::error_code& ec) {
                self->on_scan(ec);
            }));
}

void SessionManager::remove_session(std::uint64_t session_id) {
    // Global strand only. Erase the session from the table. The connection's
    // callbacks may still hold a shared_ptr<Session> (until the connection
    // drains on its IO strand); the Session itself holds only a weak_ptr to
    // the connection, so the connection is released on its own strand.
    auto it = sessions_.find(session_id);
    if (it != sessions_.end()) {
        // Per-protocol counter (section 2.6: "各协议在线数").
        if (it->second && it->second->is_websocket()) {
            ws_session_count_.fetch_sub(1, std::memory_order_relaxed);
        } else {
            tcp_session_count_.fetch_sub(1, std::memory_order_relaxed);
        }
        // Drop the session from the player -> session reverse index
        // (problem 11). Global strand only.
        if (it->second) {
            const int pid = it->second->player_id();
            if (pid != 0) {
                auto pit = player_sessions_.find(pid);
                if (pit != player_sessions_.end()) {
                    auto& vec = pit->second;
                    vec.erase(
                        std::remove_if(vec.begin(), vec.end(),
                                       [session_id](const std::weak_ptr<Session>& w) {
                                           auto sp = w.lock();
                                           return !sp ||
                                                  sp->session_id() == session_id;
                                       }),
                        vec.end());
                    if (vec.empty()) {
                        player_sessions_.erase(pit);
                    }
                }
            }
        }
        sessions_.erase(it);
        session_count_.store(sessions_.size(), std::memory_order_release);
        LOG_DEBUG("net") << "session " << session_id << " removed from table";
    }
}

void SessionManager::on_player_bound(
    const std::shared_ptr<Session>& session) {
    // Global strand only. Reverse index registration after Session::bind_player
    // (problem 11); dedupe by session id so repeated calls are harmless.
    if (!session || session->player_id() == 0) {
        return;
    }
    const int pid = session->player_id();
    auto& vec = player_sessions_[pid];
    for (const auto& w : vec) {
        auto sp = w.lock();
        if (sp && sp->session_id() == session->session_id()) {
            return;
        }
    }
    vec.push_back(session);
}

std::vector<std::shared_ptr<Session>>
SessionManager::find_sessions_by_player(int player_id) const {
    // Global strand only (section 2.1: session management API runs on the
    // global strand). O(sessions of that player) via the reverse index
    // (problem 11); skips expired weak entries (callers skip kClosed sessions
    // where an active connection is required).
    std::vector<std::shared_ptr<Session>> result;
    auto it = player_sessions_.find(player_id);
    if (it == player_sessions_.end()) {
        return result;
    }
    result.reserve(it->second.size());
    for (const auto& w : it->second) {
        if (auto sp = w.lock()) {
            if (sp->player_id() == player_id) {
                result.push_back(std::move(sp));
            }
        }
    }
    return result;
}

}  // namespace galaxy::core::net
