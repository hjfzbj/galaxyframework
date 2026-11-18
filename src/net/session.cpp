// net/session.cpp
//
// Implementation of the per-connection session state machine (sections 4.5,
// 4.7 of server_design.md).
#include "session.hpp"

#include <chrono>
#include <utility>
#include <vector>

#include "compression.hpp"
#include "galaxy_version.h"
#include "log/logger.hpp"
#include "message_factory.hpp"
#include "protocol_constants.hpp"
#include "utils/platform/platform.hpp"  // steady_now_ms (section 3.1 monotonic clock)

// Generated protobuf headers (section 9: build/generated/). protoc preserves
// the proto subdirectory relative to --proto_path, so framework/framework.proto
// produces framework/framework.pb.h under build/generated/.
#include "framework/framework.pb.h"

namespace galaxy::core::net {

using galaxy::core::platform::steady_now_ms;

Session::Session(std::uint64_t session_id,
                 std::shared_ptr<ConnectionBase> connection,
                 std::string client_ip,
                 std::uint16_t client_port,
                 int handshake_timeout_sec,
                 int heartbeat_timeout_sec,
                 GlobalStrand global_strand,
                 MessageFactory* message_factory,
                 concurrency::GlobalStrandMonitor* monitor)
    : session_id_(session_id),
      connection_(connection),  // copy (not move): keep `connection` valid
                                 // for is_websocket_ init below (section 2.6)
      handshake_timeout_sec_(handshake_timeout_sec),
      heartbeat_timeout_sec_(heartbeat_timeout_sec),
      global_strand_(std::move(global_strand)),
      message_factory_(message_factory),
      monitor_(monitor),
      client_ip_(std::move(client_ip)),
      client_port_(client_port),
      is_websocket_(connection ? connection->is_websocket() : false),
      establish_time_ms_(steady_now_ms()) {
    last_active_time_ms_.store(establish_time_ms_, std::memory_order_release);
}

Session::~Session() = default;

void Session::start(VersionCheckHandler vc_handler,
                    BusinessMessageHandler bm_handler,
                    DisconnectHandler dc_handler) {
    version_check_handler_ = std::move(vc_handler);
    business_handler_ = std::move(bm_handler);
    disconnect_handler_ = std::move(dc_handler);

    auto self = shared_from_this();
    auto conn = connection_.lock();
    if (!conn) {
        // Connection already gone before start; mark closed.
        phase_.store(static_cast<int>(Phase::kClosed), std::memory_order_release);
        return;
    }

    // Bind the connection callbacks. They capture a shared_ptr<Session> so the
    // Session outlives any IO-strand callback in flight. The connection itself
    // is released on its IO strand (the Session holds only a weak_ptr).
    conn->set_callbacks(
        [self](const Frame& frame) { self->on_frame(frame); },
        [self]() { self->on_disconnect(); });
}

void Session::on_frame(const Frame& frame) {
    // Runs on the connection's IO strand. Per-connection state is accessed
    // here; cross-thread fields are atomic. No business logic runs inline
    // (section 4.1: parsing/dispatch only on the IO thread).
    const std::uint16_t id = frame.msg_id;

    // Heartbeat (0x0001): keepalive only, no response (section 4.5). Validate
    // the protobuf payload through the MessageFactory before refreshing
    // last_active_time (section 4.3 / deferred item 7: every framework protobuf
    // message must be format-checked on receipt; section 4.5: activity is
    // "complete receipt + successful parse of a legal message", so an invalid
    // heartbeat is discarded without touching the activity timer).
    if (id == msg_id::Heartbeat) {
        if (message_factory_) {
            auto msg = message_factory_->parse(msg_id::Heartbeat,
                                               frame.payload.data(),
                                               frame.payload.size());
            if (!msg) {
                // MessageFactory::parse already logged the warning (section 4.3).
                return;
            }
        } else {
            // No factory wired (startup misconfiguration): do not refresh the
            // activity timer for an unvalidated heartbeat. Disconnect to match
            // handle_version_check's null-factory behavior (section 4.3).
            LOG_ERROR("net") << "session " << session_id_
                             << " heartbeat with null message_factory, disconnecting";
            close(DisconnectReason::kProtocolViolation);
            return;
        }
        touch();
        return;
    }

    // Section 4.5: last_active_time is updated ONLY when a complete legal
    // message is received and successfully parsed. touch() is called per-branch
    // after phase validation passes (and after protobuf validation for
    // framework messages). Disallowed or malformed messages do NOT refresh
    // the activity timer, preventing a malicious client from keeping its
    // connection alive by sending garbage.
    const Phase ph = phase();
    switch (ph) {
        case Phase::kPhase1PreVersionCheck:
            // Phase 1: only VersionCheck is allowed beyond heartbeat (section
            // 4.5 / spec "phase one"). Everything else disconnects.
            if (id == msg_id::VersionCheck) {
                handle_version_check(frame);  // touch() inside, after protobuf validation
            } else {
                LOG_DEBUG("net") << "session " << session_id_
                                 << " disallowed msg 0x" << std::hex
                                 << static_cast<int>(id)
                                 << " in phase 1, disconnecting";
                close(DisconnectReason::kProtocolViolation);
            }
            break;

        case Phase::kPhase2PostVersionCheck:
            // Phase 2: heartbeat + account range 0x0010-0x001F (section 2.1:
            // login/register/reconnect/refresh-token/device-auth/custom-auth
            // 0x0010-0x0015 today; 0x0016-0x001F reserved for future account
            // messages). Everything else disconnects.
            if (id >= 0x0010 && id <= 0x001F) {
                forward_business(frame);  // touch() inside, after validation
            } else {
                LOG_DEBUG("net") << "session " << session_id_
                                 << " disallowed msg 0x" << std::hex
                                 << static_cast<int>(id)
                                 << " in phase 2, disconnecting";
                close(DisconnectReason::kProtocolViolation);
            }
            break;

        case Phase::kBound:
            // Bound: logout + framework business (0x0010-0x0FFF) + game logic
            // (0x1000-0xFFFF) are all routed through forward_business so they
            // run on the global strand (section 4.6). In particular Logout
            // (0x0004) is routed here so AccountEngine::logout runs token
            // revoke + save + hook + close, instead of a bare close(kLogout)
            // that skips cleanup (deferred item 19).
            if (id == msg_id::Logout ||
                (id >= 0x0010 && id <= 0x0FFF) ||
                id >= 0x1000) {
                // The 2-byte msg_id (uint16_t) caps at 0xFFFF, so the
                // 0x1000+ branch needs no upper-bound check (and one would be
                // always-true, tripping -Wtype-limits under -Werror).
                forward_business(frame);  // touch() inside, after validation
            } else {
                LOG_DEBUG("net") << "session " << session_id_
                                 << " disallowed msg 0x" << std::hex
                                 << static_cast<int>(id)
                                 << " in bound phase, disconnecting";
                close(DisconnectReason::kProtocolViolation);
            }
            break;

        case Phase::kClosed:
            // Connection already torn down; ignore late frames.
            break;
    }
}

void Session::on_disconnect() {
    // Runs on the IO strand. Transition to closed and post the disconnect
    // handler to the global strand exactly once (section 4.1: post-disconnect
    // business logic runs on the business strand, not the IO thread).
    phase_.store(static_cast<int>(Phase::kClosed), std::memory_order_release);

    if (disconnect_notified_.exchange(true, std::memory_order_acq_rel)) {
        return;  // already notified
    }

    auto self = shared_from_this();
    concurrency::post_to_strand(monitor_, global_strand_, [self]() {
        if (self->disconnect_handler_) {
            self->disconnect_handler_(self);
        }
    });
}

void Session::bind_player(int player_id, std::string token_hash) {
    // Global strand only (step 5 login/reconnect path).
    player_id_.store(player_id, std::memory_order_release);
    token_hash_ = std::move(token_hash);
    phase_.store(static_cast<int>(Phase::kBound), std::memory_order_release);
}

void Session::set_disconnect_reason(DisconnectReason reason) {
    // First-writer-wins: only set the reason if it is still kUnknown. This
    // prevents a later close() (e.g. heartbeat-timeout scan) from overwriting
    // the real cause set by an earlier close() (e.g. kKicked from single-end
    // login). The compare_exchange is atomic and safe from any strand.
    int expected = static_cast<int>(DisconnectReason::kUnknown);
    disconnect_reason_.compare_exchange_strong(
        expected, static_cast<int>(reason),
        std::memory_order_acq_rel, std::memory_order_acquire);
}

void Session::send(std::shared_ptr<std::vector<uint8_t>> data) {
    // Thread-safe: lock the weak_ptr and forward to the connection (which
    // posts the actual write to its IO strand).
    auto conn = connection_.lock();
    if (conn) {
        conn->send(std::move(data));
    }
}

void Session::close(DisconnectReason reason) {
    set_disconnect_reason(reason);
    auto conn = connection_.lock();
    if (conn) {
        conn->close();
    }
}

bool Session::is_handshake_expired(std::int64_t now_ms) const noexcept {
    if (phase() != Phase::kPhase1PreVersionCheck) {
        return false;  // handshake already done or closed
    }
    return (now_ms - establish_time_ms_) >
           static_cast<std::int64_t>(handshake_timeout_sec_) * 1000;
}

bool Session::is_heartbeat_expired(std::int64_t now_ms) const noexcept {
    const Phase ph = phase();
    if (ph == Phase::kClosed || ph == Phase::kPhase1PreVersionCheck) {
        // Already gone, or still in the handshake phase: the handshake timer
        // (is_handshake_expired) governs Phase 1 teardown, not the heartbeat
        // idle timer (section 4.5).
        return false;
    }
    return (now_ms - last_active_time_ms_.load(std::memory_order_acquire)) >
           static_cast<std::int64_t>(heartbeat_timeout_sec_) * 1000;
}

void Session::touch() noexcept {
    last_active_time_ms_.store(steady_now_ms(), std::memory_order_release);
}

void Session::handle_version_check(const Frame& frame) {
    // IO strand. Validate the VersionCheckRequest through the MessageFactory
    // (section 4.3 / deferred item 8: all received protobuf messages must be
    // format-validated through the factory, not parsed inline). On parse
    // failure, disconnect (section 4.3: invalid protobuf -> discard +
    // disconnect).
    if (!message_factory_) {
        // Wiring bug: Step 7 bootstrap must call SessionManager::
        // set_message_factory before accepting connections.
        LOG_ERROR("net") << "session " << session_id_
                         << " MessageFactory not set, disconnecting";
        close(DisconnectReason::kProtocolViolation);
        return;
    }

    auto msg = message_factory_->parse(msg_id::VersionCheck,
                                       frame.payload.data(),
                                       frame.payload.size());
    if (!msg) {
        // MessageFactory::parse already logged the parse failure.
        close(DisconnectReason::kProtocolViolation);
        return;
    }

    // Protobuf parsed successfully: refresh the activity timer (section 4.5:
    // activity updates only on complete receipt + successful parse of a legal
    // message). VersionCheck is legal in Phase 1.
    touch();

    // Safe downcast: the factory registered VersionCheckRequest for msg_id
    // 0x0002 (register_framework_messages), so the returned MessageLite is
    // guaranteed to be a VersionCheckRequest.
    auto* req = static_cast<galaxy::framework::VersionCheckRequest*>(msg.get());
    std::string client_version = req->client_version();
    auto self = shared_from_this();

    // Post the hook invocation to the global strand (section 3.1:
    // onVersionCheck runs on the global strand). Routed through post_to_strand
    // so the backlog monitor counts the post (section 3.1). The hook result
    // decides whether the handshake passes (section 4.7).
    concurrency::post_to_strand(monitor_, global_strand_,
                      [self, client_version = std::move(client_version)]() mutable {
                          // Build the RuntimeContext from the handshake
                          // connection (section 6.5: playerId=0, sessionId=0,
                          // clientIp/port are the connection peer; serverTime
                          // and serverVersion are filled from the framework).
                          RuntimeContext ctx;
                          ctx.playerId = 0;
                          ctx.sessionId = 0;
                          ctx.clientIp = self->client_ip_;
                          ctx.clientPort = self->client_port_;
                          ctx.executionMode = "version_check";
                          ctx.roomId = 0;
                          using namespace std::chrono;
                          ctx.serverTime = duration_cast<milliseconds>(
                              system_clock::now().time_since_epoch()).count();
                          ctx.serverVersion = versionString();

                          bool ok = false;
                          if (self->version_check_handler_) {
                              ok = self->version_check_handler_(ctx, client_version);
                          } else {
                              // Hook not implemented -> reject all connections
                              // (section 4.7).
                              LOG_WARN("net")
                                  << "session " << self->session_id_
                                  << " version check hook not set, rejecting";
                          }

                          if (ok) {
                              self->phase_.store(
                                  static_cast<int>(Phase::kPhase2PostVersionCheck),
                                  std::memory_order_release);
                              self->send_version_check_response(true, 0, "ok");
                              LOG_DEBUG("net")
                                  << "session " << self->session_id_
                                  << " version check passed: " << client_version;
                          } else {
                              self->send_version_check_response(
                                  false, err_code::VersionRejected,
                                  "version rejected");
                              self->close(DisconnectReason::kVersionRejected);
                              LOG_INFO("net")
                                  << "session " << self->session_id_
                                  << " version check rejected: "
                                  << client_version;
                          }
                      });
}

void Session::forward_business(const Frame& frame) {
    // IO strand. Copy the frame (the parser reuses its buffers) and post to
    // the global strand for the business handler (step 5/6 routes further to
    // account system / room strand).
    //
    // Section 4.5: last_active_time is refreshed ONLY when a complete legal
    // business message is received and successfully parsed. The business
    // handler (dispatch_business_message) validates protobuf format for
    // framework messages and calls touch_activity() only after validation
    // succeeds. For game-logic messages (0x1000-0xFFFF, raw bytes per §4.3)
    // the handler always runs and calls touch_activity() on dispatch — the
    // framework cannot validate unregistered protobuf types.
    auto self = shared_from_this();
    Frame copy = frame;  // deep copy of payload
    concurrency::post_to_strand(monitor_, global_strand_,
                      [self, f = std::move(copy)]() mutable {
                          if (self->business_handler_) {
                              self->business_handler_(self, f);
                          }
                      });
}

void Session::send_version_check_response(bool success, int error_code,
                                          const std::string& message) {
    // Global strand. Build the VersionCheckResponse protobuf, wrap it in a
    // galaxy frame, and send it (section 4.7).
    galaxy::framework::VersionCheckResponse resp;
    resp.set_success(success);
    resp.set_error_code(error_code);
    resp.set_message(message);

    std::string out;
    if (!resp.SerializeToString(&out)) {
        LOG_ERROR("net") << "session " << session_id_
                         << " failed to serialize VersionCheckResponse";
        return;
    }

    std::vector<std::uint8_t> payload(out.begin(), out.end());
    // Section 4.3: build_frame_auto_compress transparently gzip-compresses
    // payloads at or above kCompressionThreshold and sets the gzip flag. The
    // receiver decompresses transparently before dispatch. Tiny framework
    // responses (like this one) stay uncompressed since they are below the
    // threshold, but routing every sender through this helper keeps the
    // compression policy consistent across the framework.
    std::vector<std::uint8_t> frame_bytes = build_frame_auto_compress(
        msg_id::VersionCheck,
        static_cast<std::uint8_t>(SerializationType::Protobuf),
        payload.data(), payload.size());

    send(std::make_shared<std::vector<std::uint8_t>>(std::move(frame_bytes)));
}

}  // namespace galaxy::core::net
