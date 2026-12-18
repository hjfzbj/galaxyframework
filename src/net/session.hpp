// net/session.hpp
//
// Per-connection session state machine (sections 4.5, 4.7 of server_design.md).
//
// A Session is created when a connection is accepted and destroyed when the
// connection is closed. It enforces the two-phase handshake whitelist
// (section 4.5 / spec "Unauthenticated connection message handling"):
//   * Phase 1 (pre version-check): only 0x0001 (Heartbeat) and 0x0002
//     (VersionCheck) are accepted; any other message disconnects the
//     connection. If the handshake is not completed within
//     handshake_timeout_sec the connection is closed.
//   * Phase 2 (post version-check): 0x0001 (Heartbeat) and the account range
//     0x0010-0x0015 are accepted. After a player is bound (login/reconnect in
//     step 5) the session enters the Bound phase, which additionally accepts
//     0x0004 (Logout) and the full business range 0x0010-0xFFFF.
//
// Heartbeat and active-time tracking (section 4.5):
//   * last_active_time is updated ONLY when a complete legal message is
//     received and successfully parsed (section 4.5: "complete receipt +
//     successful parse of a legal message"). Heartbeat refreshes activity
//     after its protobuf is validated; version-check refreshes after its
//     protobuf is validated; business messages refresh after phase validation
//     passes. Disallowed or malformed messages do NOT refresh activity,
//     preventing a malicious client from keeping its connection alive by
//     sending garbage.
//   * The SessionManager's global scan timer checks each session against
//     handshake_timeout_sec (Phase 1 only) and heartbeat_timeout_sec.
//
// Version check (section 4.7):
//   * The first business message must be VersionCheck (0x0002). The framework
//     decodes VersionCheckRequest, calls the onVersionCheck hook (on the global
//     strand), and sends back a VersionCheckResponse. A failed/missing hook
//     rejects the connection.
//
// Thread model (sections 3.1, 4.1):
//   * on_frame() and on_disconnect() run on the connection's IO strand
//     (per-connection state is accessed there; shared fields are atomic).
//   * The version-check hook, business-message handler, and disconnect handler
//     run on the global strand (section 3.1: global hooks run on the global
//     strand). on_frame posts work to the global strand; it never runs
//     business logic on the IO thread (section 4.1).
//   * The Session holds only a weak_ptr to the ConnectionBase so that the
//     connection is released on its own IO strand once its async ops drain
//     (section 4.1: connection memory is released on the owning IO thread).
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <boost/asio.hpp>

#include "concurrency/global_strand_monitor.hpp"
#include "connection_base.hpp"
#include "frame.hpp"
#include "galaxy_export.h"
#include "galaxy/types.h"

namespace galaxy::core::net {

// Forward declaration (section 4.3: MessageFactory performs format validation
// on received protobuf messages). The full definition is in message_factory.hpp;
// Session stores a non-owning pointer set at construction time.
class MessageFactory;

// The global strand executor type (section 3.1: the global strand is bound to
// the first main-io thread, io_context(0)).
using GlobalStrand = boost::asio::strand<boost::asio::io_context::executor_type>;

// Per-connection session (sections 4.5, 4.7).
//
// Lifetime: owned by the SessionManager (shared_ptr in the session table) and
// by the connection's callbacks (which capture a shared_ptr so the Session
// outlives any in-flight frame/disconnect callback). The Session holds only a
// weak_ptr to the connection, breaking the reference cycle and allowing the
// connection to be released on its IO strand.
class GALAXY_API Session : public std::enable_shared_from_this<Session> {
public:
    // Handshake / binding state machine (sections 4.5, 4.7).
    enum class Phase : int {
        kPhase1PreVersionCheck = 0,  // only Heartbeat + VersionCheck allowed
        kPhase2PostVersionCheck = 1, // Heartbeat + account range allowed
        kBound = 2,                  // player bound; full business range allowed
        kClosed = 3,                 // connection gone; ignore further frames
    };

    // Why the connection is being torn down. Used by step 5/6 to map to the
    // onPlayerDisconnected `intentional` flag (section: "intentional: true=
    // active logout(0x0004) or single-end replacement, false=network drop /
    // heartbeat timeout / shutdown").
    enum class DisconnectReason : int {
        kUnknown = 0,
        kNetworkError,       // TCP/WS transport error or remote close
        kLogout,             // client sent 0x0004 (active logout)
        kHandshakeTimeout,   // handshake_timeout_sec exceeded in Phase 1
        kHeartbeatTimeout,   // heartbeat_timeout_sec exceeded (idle)
        kProtocolViolation,  // disallowed message / protobuf parse failure
        kVersionRejected,    // onVersionCheck hook returned false
        kKicked,             // revokeSession / single-end login (step 5)
    };

    // Hook signatures. All are invoked on the global strand.
    //   * VersionCheckHandler: receives the RuntimeContext built from the
    //     handshake connection (section 6.5: playerId=0, sessionId=0,
    //     clientIp/port are the connection peer) and the client version string.
    //     Returns true to pass the handshake (section 4.7).
    //   * BusinessMessageHandler: receives the session and a copy of the frame
    //     for account-range (0x0010-0x0FFF) and game-logic (0x1000-0xFFFF)
    //     messages. Step 5/6 routes these further. Returns true when the
    //     message was legal and successfully validated (problem 6: activity /
    //     token sliding-window refresh only happens for valid messages).
    //   * DisconnectHandler: post-disconnect business logic (token teardown,
    //     onPlayerDisconnected). Step 5/6 wires this.
    using VersionCheckHandler =
        std::function<bool(const RuntimeContext&, const std::string&)>;
    using BusinessMessageHandler =
        std::function<bool(std::shared_ptr<Session>, const Frame&)>;
    using DisconnectHandler = std::function<void(std::shared_ptr<Session>)>;

    // Construct a session. `connection` is the freshly-accepted connection
    // (not yet started). `client_ip`/`client_port` are snapshots taken from
    // the connection at accept time (section 6.5 RuntimeContext). The
    // handshake/heartbeat timeouts come from the server config (section 8).
    // `global_strand` is the global strand (section 3.1) used to post
    // hook/business work off the IO thread. `message_factory` performs
    // protobuf format validation on received messages (section 4.3 / deferred
    // item 8: all received protobuf messages must be validated through the
    // factory, not parsed inline).
    Session(std::uint64_t session_id,
            std::shared_ptr<ConnectionBase> connection,
            std::string client_ip,
            std::uint16_t client_port,
            int handshake_timeout_sec,
            int heartbeat_timeout_sec,
            GlobalStrand global_strand,
            MessageFactory* message_factory,
            concurrency::GlobalStrandMonitor* monitor = nullptr);

    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    // Wire up the host-provided hooks and bind the connection's frame /
    // disconnect callbacks. Must be called once, on the global strand, before
    // the connection is started. Captures shared_from_this() in the connection
    // callbacks so the Session outlives in-flight IO-strand callbacks.
    void start(VersionCheckHandler vc_handler,
               BusinessMessageHandler bm_handler,
               DisconnectHandler dc_handler);

    // ---- IO-strand entry points (invoked by the connection callbacks) ----

    // Called when a complete, validated frame has been parsed. Enforces the
    // phase whitelist (section 4.5) and dispatches heartbeat / version-check /
    // logout / business messages. Never runs business logic inline; it posts
    // global-strand work for hooks and handlers.
    void on_frame(const Frame& frame);

    // Called when the connection has been closed (remote, error, or explicit).
    // Transitions to kClosed and posts the disconnect handler to the global
    // strand exactly once.
    void on_disconnect();

    // ---- Global-strand operations (step 5 login/reconnect path) ----

    // Bind a player to this session after a successful login/reconnect
    // (step 5). Transitions to kBound and records the SHA-256 hash of the
    // access token bound to this session, so revokeSession can target the
    // precise connection rather than kicking every live session for the
    // player (deferred item 41). Global strand only.
    void bind_player(int player_id, std::string token_hash);

    // Update the bound token hash in place after a successful token rotation
    // (problem 2: RefreshToken rotates the pair and binds the new access token
    // hash to the same session id). Keeps the phase and player binding
    // unchanged. Global strand only.
    void update_token_hash(std::string token_hash) {
        token_hash_ = std::move(token_hash);
    }

    // Mark this session's disconnect reason (e.g. kKicked for single-end
    // login / revokeSession). First-writer-wins: if a reason has already been
    // set (not kUnknown), subsequent calls are ignored. This ensures the
    // original cause of disconnect is preserved when multiple close paths
    // race (e.g. heartbeat-timeout fires while single-end login is kicking
    // the old connection). Global strand only.
    void set_disconnect_reason(DisconnectReason reason);

    // ---- Transport helpers (thread-safe: lock weak_ptr, post to IO) ----

    // Send a complete galaxy frame (4-byte length prefix included) to the
    // client. No-op if the connection is gone.
    void send(std::shared_ptr<std::vector<uint8_t>> data);

    // Close the underlying connection. Sets the disconnect reason first.
    void close(DisconnectReason reason = DisconnectReason::kNetworkError);

    // ---- Accessors (atomic / const, safe from any thread) ----

    std::uint64_t session_id() const noexcept { return session_id_; }
    int player_id() const noexcept {
        return player_id_.load(std::memory_order_acquire);
    }
    // SHA-256 hash of the access token bound to this session (empty until
    // bind_player is called). Global-strand-only access: set in bind_player
    // (global strand) and read by revoke_session (global strand). Used to
    // kick the precise session for a token (deferred item 41).
    const std::string& token_hash() const noexcept { return token_hash_; }
    Phase phase() const noexcept {
        return static_cast<Phase>(phase_.load(std::memory_order_acquire));
    }
    DisconnectReason disconnect_reason() const noexcept {
        return static_cast<DisconnectReason>(
            disconnect_reason_.load(std::memory_order_acquire));
    }
    const std::string& client_ip() const noexcept { return client_ip_; }
    // Transport type snapshot (section 2.6: per-protocol session counts).
    // Snapshotted at construction from the connection's is_websocket().
    bool is_websocket() const noexcept { return is_websocket_; }
    std::uint16_t client_port() const noexcept { return client_port_; }
    std::int64_t establish_time_ms() const noexcept {
        return establish_time_ms_;
    }
    std::int64_t last_active_time_ms() const noexcept {
        return last_active_time_ms_.load(std::memory_order_acquire);
    }

    // Timeout checks for the global scan timer (section 4.5). `now_ms` is a
    // steady_clock millisecond timestamp (same clock as establish/active time).
    bool is_handshake_expired(std::int64_t now_ms) const noexcept;
    bool is_heartbeat_expired(std::int64_t now_ms) const noexcept;

    // Refresh last_active_time (section 4.5). Called by the business handler
    // (dispatch_business_message) on the global strand AFTER protobuf
    // validation succeeds for framework messages, or on dispatch for
    // game-logic messages (raw bytes — framework cannot validate).
    void touch_activity() noexcept { touch(); }

private:
    // Update last_active_time (called for every valid frame, including
    // heartbeat, per section 4.5 keepalive semantics).
    void touch() noexcept;

    // Phase-1 handlers (IO strand). Each posts global-strand work as needed.
    void handle_version_check(const Frame& frame);

    // Phase-2/Bound handler: copy the frame and forward to the business
    // handler on the global strand.
    void forward_business(const Frame& frame);

    // Build and send a VersionCheckResponse (section 4.7). Runs on the global
    // strand (called after the hook returns).
    void send_version_check_response(bool success, int error_code,
                                     const std::string& message);

    const std::uint64_t session_id_;
    std::weak_ptr<ConnectionBase> connection_;

    const int handshake_timeout_sec_;
    const int heartbeat_timeout_sec_;
    GlobalStrand global_strand_;

    // Non-owning pointer to the MessageFactory (section 4.3). Set at
    // construction; the factory outlives all sessions (created at bootstrap,
    // destroyed at shutdown). Used by handle_version_check to validate the
    // VersionCheckRequest through the factory (deferred item 8).
    MessageFactory* message_factory_;

    // Non-owning pointer to the global strand backlog monitor (section 3.1).
    // May be nullptr; when set, global-strand posts are routed through
    // post_to_strand so the monitor counts them.
    concurrency::GlobalStrandMonitor* monitor_ = nullptr;

    // Transport snapshot (const after construction) for RuntimeContext
    // (section 6.5).
    const std::string client_ip_;
    const std::uint16_t client_port_;
    const bool is_websocket_;  // section 2.6: per-protocol session counts

    // steady_clock milliseconds since epoch (section 3.1: monotonic clock for
    // timer logic). establish_time is fixed at construction; last_active_time
    // is updated atomically on every valid frame.
    const std::int64_t establish_time_ms_;
    std::atomic<std::int64_t> last_active_time_ms_{0};

    std::atomic<int> player_id_{0};
    // SHA-256 of the bound access token. Global-strand-only (set in
    // bind_player, read in revoke_session); a plain std::string suffices.
    std::string token_hash_;
    std::atomic<int> phase_{static_cast<int>(Phase::kPhase1PreVersionCheck)};
    std::atomic<int> disconnect_reason_{
        static_cast<int>(DisconnectReason::kUnknown)};

    // Guard ensuring on_disconnect() posts the handler exactly once (the
    // connection may signal close multiple times).
    std::atomic<bool> disconnect_notified_{false};

    // Host-provided hooks. Accessed only on the global strand (set in start(),
    // invoked from posted global-strand lambdas), so no extra synchronization.
    VersionCheckHandler version_check_handler_;
    BusinessMessageHandler business_handler_;
    DisconnectHandler disconnect_handler_;
};

}  // namespace galaxy::core::net
