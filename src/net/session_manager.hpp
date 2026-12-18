// net/session_manager.hpp
//
// Global session table and heartbeat scan timer (sections 3.1, 4.5 of
// server_design.md).
//
// The SessionManager owns the global strand (section 3.1: "the global strand
// is bound to the first main-io thread, thread 0") and the session table
// (section 3.1: "global state ... session-management table ... is protected by
// the global strand"). All session-table mutations happen on the global strand.
//
// Responsibilities:
//   * on_connect(): create a Session for a freshly-accepted connection, wire
//     its callbacks, register it in the table, and start the connection.
//   * Heartbeat scan timer: a single steady_timer on the global strand fires
//     every heartbeat_interval_sec and closes sessions whose handshake or
//     heartbeat deadline has passed (section 4.5).
//   * Forward host-provided hooks (version-check / business / disconnect) to
//     each Session. Step 5 (account system) and step 6 (game-logic host) wire
//     these.
//
// Lifetime: the SessionManager must outlive all connections. The bootstrap
// layer (step 7) must stop listeners and close all connections before
// destroying the SessionManager. The SessionManager holds shared_ptr<Session>
// entries; connections hold shared_ptr<Session> via their callbacks, and
// Sessions hold only weak_ptr<ConnectionBase> (so connections are released on
// their own IO strands, section 4.1).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>

#include <boost/asio.hpp>

#include "concurrency/global_strand_monitor.hpp"
#include "connection_base.hpp"
#include "galaxy_export.h"
#include "session.hpp"

namespace galaxy::core::net {

// Global session table + heartbeat scan timer (sections 3.1, 4.5).
class GALAXY_API SessionManager
    : public std::enable_shared_from_this<SessionManager> {
public:
    // Hook types forwarded to each Session (see Session::start).
    using VersionCheckHandler = Session::VersionCheckHandler;
    using BusinessMessageHandler = Session::BusinessMessageHandler;
    using DisconnectHandler = Session::DisconnectHandler;
    // Disconnect reason forwarded from Session (section 2.6 shutdown uses
    // kNetworkError when closing all live connections).
    using DisconnectReason = Session::DisconnectReason;
    // Activity hook: invoked on the global strand after every valid business
    // message from a bound session (player_id != 0). Step 5 wires this to
    // AccountEngine::touch_session so the access-token sliding expiry tracks
    // real connection activity (section 2.1).
    using ActivityHandler = std::function<void(std::shared_ptr<Session>)>;

    // IP blacklist check (section 2.1 B3): invoked on the global strand inside
    // on_connect BEFORE the Session is created and started. Returns true if
    // the IP is blacklisted; the connection is then closed without entering
    // the message parsing pipeline. Optional: if unset, no accept-time check
    // is performed (the login path still checks per-account locks).
    using IpBlacklistChecker = std::function<bool(const std::string& ip)>;

    // Construct the manager. `global_io` is io_context(0) (the thread that
    // hosts the global strand, section 3.1). The timeout/interval values come
    // from the server config (section 8): heartbeat_interval_sec drives the
    // scan cadence; handshake_timeout_sec and heartbeat_timeout_sec are the
    // per-session deadlines (section 4.5).
    // `monitor` is the global strand backlog monitor (section 3.1). May be
    // nullptr during early bootstrap before the monitor is constructed; when
    // non-null, posts to the global strand increment/decrement its pending
    // counter so the 10s sample reflects true backlog.
    SessionManager(boost::asio::io_context& global_io,
                   int handshake_timeout_sec,
                   int heartbeat_interval_sec,
                   int heartbeat_timeout_sec,
                   concurrency::GlobalStrandMonitor* monitor = nullptr);
    ~SessionManager();

    SessionManager(const SessionManager&) = delete;
    SessionManager& operator=(const SessionManager&) = delete;
    SessionManager(SessionManager&&) = delete;
    SessionManager& operator=(SessionManager&&) = delete;

    // Set the host-provided hooks. Must be called once before start().
    void set_handlers(VersionCheckHandler vc_handler,
                      BusinessMessageHandler bm_handler,
                      DisconnectHandler dc_handler);

    // Set the activity hook (section 2.1 token sliding window). Invoked on
    // the global strand after every valid business message from a bound
    // session. Optional: if unset, the access token uses a fixed expiry.
    void set_activity_handler(ActivityHandler handler);

    // Set the IP blacklist checker (section 2.1 B3). Invoked on the global
    // strand in on_connect before the Session is created. Must be called
    // before start().
    void set_ip_blacklist_checker(IpBlacklistChecker checker);

    // Set the MessageFactory used by each Session for protobuf format
    // validation (section 4.3 / deferred item 8). Must be called before
    // start() so that every Session created in on_connect receives the
    // factory pointer. The factory must outlive the SessionManager.
    void set_message_factory(MessageFactory* mf);

    // Arm the heartbeat scan timer. Must be called once after set_handlers().
    void start();

    // Stop the scan timer. Does not close connections (the bootstrap layer is
    // responsible for stopping listeners / closing connections first). Safe to
    // call multiple times.
    void stop();

    // Close every live session with the given reason (section 2.6 shutdown:
    // "close all existing TCP/WebSocket connections"). Must be called on the global strand.
    // The actual connection close is async (posted to each connection's IO
    // strand); the disconnect handlers will fire on the global strand shortly
    // after. Returns the number of sessions that were signalled to close.
    std::size_t close_all_sessions(DisconnectReason reason);

    // Register a freshly-accepted connection. Thread-safe: posts the actual
    // work to the global strand. Creates a Session, assigns a session id,
    // wires the connection callbacks, stores the session, and starts the
    // connection (which posts to its own IO strand).
    void on_connect(std::shared_ptr<ConnectionBase> connection);

    // Current number of live sessions (atomic read, any thread).
    std::size_t session_count() const noexcept {
        return session_count_.load(std::memory_order_acquire);
    }

    // Per-protocol session counts (section 2.6: "各协议在线数"). Atomic reads,
    // any thread. Used by the `stats` console command.
    std::size_t tcp_session_count() const noexcept {
        return tcp_session_count_.load(std::memory_order_acquire);
    }
    std::size_t ws_session_count() const noexcept {
        return ws_session_count_.load(std::memory_order_acquire);
    }

    // The global strand. Step 5 (account system) uses this to post
    // session-table queries (getActiveSessions / revokeSession) that must run
    // on the global strand (section 3.1).
    GlobalStrand& global_strand() noexcept { return global_strand_; }

    // The global strand backlog monitor (section 3.1). May be nullptr when
    // the manager was constructed before the monitor exists. Callers that post
    // to the global strand SHOULD route through post_to_global_strand() so
    // the monitor's pending counter reflects true backlog.
    concurrency::GlobalStrandMonitor* strand_monitor() const noexcept {
        return monitor_;
    }

    // Post `handler` onto the global strand, incrementing the monitor's
    // pending counter at post time and decrementing on completion (section
    // 3.1). When no monitor is wired this degrades to a plain
    // boost::asio::post. This is the canonical entry point for all global
    // strand posts from the net layer and from callers that have a
    // SessionManager reference.
    template <typename Handler>
    void post_to_global_strand(Handler handler) {
        concurrency::post_to_strand(monitor_, global_strand_,
                                    std::move(handler));
    }

    // ---- Session-table queries (global strand only, section 2.1) ----

    // Find all live sessions bound to the given player. Returns an empty
    // vector if the player has no active sessions. Must be called on the
    // global strand (section 2.1: session management API runs on the global
    // strand). The account engine uses this to implement getActiveSessions
    // and revokeSession. Uses the player -> session reverse index (problem
    // 11), so lookup is O(sessions of that player), not O(all sessions).
    std::vector<std::shared_ptr<Session>> find_sessions_by_player(
        int player_id) const;

    // Register a bound session in the player -> session reverse index
    // (problem 11). Must be called on the global strand by AccountEngine
    // right after Session::bind_player() succeeds (login / reconnect).
    void on_player_bound(const std::shared_ptr<Session>& session);

private:
    // Scan timer callback (runs on the global strand). Closes sessions whose
    // handshake or heartbeat deadline has passed, then re-arms the timer.
    void on_scan(const boost::system::error_code& ec);
    void arm_scan_timer();

    // Remove a session from the table (global strand only). Called from the
    // disconnect handler wrapper.
    void remove_session(std::uint64_t session_id);

    GlobalStrand global_strand_;
    boost::asio::steady_timer scan_timer_;

    const int handshake_timeout_sec_;
    const int heartbeat_interval_sec_;
    const int heartbeat_timeout_sec_;

    // Session table. Accessed only on the global strand.
    std::unordered_map<std::uint64_t, std::shared_ptr<Session>> sessions_;
    // Player -> bound sessions reverse index (problem 11). Global strand
    // only. Populated by on_player_bound(), cleaned in remove_session().
    std::unordered_map<int, std::vector<std::weak_ptr<Session>>>
        player_sessions_;
    std::atomic<std::uint64_t> next_session_id_{1};
    std::atomic<std::size_t> session_count_{0};
    // Per-protocol breakdown (section 2.6: "各协议在线数"). Incremented in
    // on_connect, decremented in remove_session. Both on the global strand,
    // but atomic for safe reads from the console `stats` command.
    std::atomic<std::size_t> tcp_session_count_{0};
    std::atomic<std::size_t> ws_session_count_{0};
    std::atomic<bool> stopped_{true};

    VersionCheckHandler version_check_handler_;
    BusinessMessageHandler business_handler_;
    DisconnectHandler disconnect_handler_;
    ActivityHandler activity_handler_;
    IpBlacklistChecker ip_blacklist_checker_;

    // Non-owning pointer to the MessageFactory (section 4.3). Forwarded to
    // each Session at construction time. Set via set_message_factory before
    // start().
    MessageFactory* message_factory_ = nullptr;

    // Non-owning pointer to the global strand backlog monitor (section 3.1).
    // May be nullptr; post_to_global_strand() handles nullptr by degrading to
    // a plain post.
    concurrency::GlobalStrandMonitor* monitor_ = nullptr;
};

}  // namespace galaxy::core::net
