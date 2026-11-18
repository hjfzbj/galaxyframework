// net/ws_connection.cpp
//
// Implementation of the WebSocket connection (section 4.1/4.4 of
// server_design.md).
//
// Upgrade flow:
//   1. (TLS only) Perform the SSL handshake on the underlying ssl::stream.
//   2. Read the HTTP upgrade request with an 8 KB header limit.
//   3. Validate: GET method, "/ws" target, Origin membership, valid upgrade
//      headers. On failure send the matching HTTP error and close.
//   4. Accept the WebSocket upgrade via Beast's async_accept.
//   5. Enter the binary read/write loop with fragmentation rejection.
//
// Section 4.1 constraints enforced here:
//   * Binary-only frames: a text frame triggers immediate disconnect.
//   * No fragmentation: async_read_some + is_message_done() detects the first
//     fragment and disconnects immediately.
//   * RFC 6455 masking: Beast validates client masking; unmasked frames yield
//     error::bad_unmasked_frame which is treated as a protocol violation.
//   * Origin validation: exact match against allowed_origins (no wildcards).
//   * /ws GET path only: 405 for non-GET, 404 for wrong path.
//   * 8 KB header limit: 431 on exceed.
//   * Close reason <= 128 bytes: enforced by Beast (RFC 6455 payload limit).
//   * Ping/Pong/Close handled in the IO thread via Beast's control callback.
#include "ws_connection.hpp"

#include <chrono>
#include <string>
#include <string_view>
#include <utility>

#include "compression.hpp"
#include "connection_utils.hpp"
#include "log/logger.hpp"

namespace galaxy::core::net {

// 8 KB HTTP upgrade header limit (section 4.1).
static constexpr std::size_t kHttpHeaderLimit = 8192;

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

WsConnection::WsConnection(TcpSocket socket, const WsConnectionConfig& cfg)
    : strand_(boost::asio::make_strand(io_context_of(socket.get_executor()))),
      ws_(WsPlainStream(std::move(socket))),
      is_tls_(false),
      config_(cfg),
      max_message_size_(cfg.max_frame_size),
      parser_(cfg.max_frame_size) {
    auto& ws = std::get<WsPlainStream>(ws_);
    auto [addr, port] = extract_remote(ws);
    remote_address_ = std::move(addr);
    remote_port_ = port;
}

WsConnection::WsConnection(SslStream stream, const WsConnectionConfig& cfg)
    : strand_(boost::asio::make_strand(io_context_of(stream.get_executor()))),
      ws_(WsSslStream(std::move(stream))),
      is_tls_(true),
      config_(cfg),
      max_message_size_(cfg.max_frame_size),
      parser_(cfg.max_frame_size) {
    auto& ws = std::get<WsSslStream>(ws_);
    auto [addr, port] = extract_remote(ws);
    remote_address_ = std::move(addr);
    remote_port_ = port;
}

WsConnection::~WsConnection() {
    // Safety net: if close_internal() was never called (e.g. construction
    // failure), force-close the underlying socket to avoid descriptor leaks.
    if (open_.load(std::memory_order_acquire)) {
        std::visit([](auto& ws) {
            boost::system::error_code ec;
            boost::beast::get_lowest_layer(ws).close(ec);
        }, ws_);
    }
}

// ---------------------------------------------------------------------------
// Phase 0: start
// ---------------------------------------------------------------------------

void WsConnection::start() {
    boost::asio::post(strand_, [self = shared_from_this()]() {
        self->open_.store(true, std::memory_order_release);
        if (self->is_tls_) {
            self->do_handshake();
        } else {
            self->do_read_http();
        }
    });
}

// ---------------------------------------------------------------------------
// Phase 1 (TLS only): SSL handshake
// ---------------------------------------------------------------------------

void WsConnection::do_handshake() {
    auto& ws = std::get<WsSslStream>(ws_);
    ws.next_layer().async_handshake(
        boost::asio::ssl::stream_base::server,
        boost::asio::bind_executor(strand_,
            [self = shared_from_this()](
                const boost::beast::error_code& ec) {
                if (ec) {
                    LOG_DEBUG("net") << "WS TLS handshake failed from "
                                     << self->remote_address_ << ":"
                                     << self->remote_port_
                                     << " ec=" << ec.message();
                    self->close_internal();
                    return;
                }
                LOG_DEBUG("net") << "WS TLS handshake ok from "
                                 << self->remote_address_ << ":"
                                 << self->remote_port_;
                self->do_read_http();
            }));
}

// ---------------------------------------------------------------------------
// Phase 2: read and validate the HTTP upgrade request
// ---------------------------------------------------------------------------

void WsConnection::do_read_http() {
    // Build a fresh parser for the upgrade request. The 8 KB header limit
    // (section 4.1) is enforced by the parser; exceeding it yields
    // http::error::header_limit which we translate into a 431 response.
    http_parser_ = std::make_unique<
        boost::beast::http::request_parser<boost::beast::http::string_body>>();
    http_parser_->header_limit(kHttpHeaderLimit);
    // Upgrade requests must not carry a body.
    http_parser_->body_limit(0);

    std::visit([this](auto& ws) {
        boost::beast::http::async_read(
            ws.next_layer(), read_buffer_, *http_parser_,
            boost::asio::bind_executor(strand_,
                [self = shared_from_this()](
                    const boost::beast::error_code& ec,
                    std::size_t bytes_transferred) {
                    self->on_http_read(ec, bytes_transferred);
                }));
    }, ws_);
}

void WsConnection::on_http_read(const boost::beast::error_code& ec,
                                 std::size_t /*bytes_transferred*/) {
    if (ec) {
        // Header limit exceeded -> 431 (section 4.1).
        if (ec == boost::beast::http::error::header_limit) {
            LOG_WARN("net") << "WS upgrade header too large from "
                            << remote_address_ << ":" << remote_port_;
            send_http_error(431, "Request Header Fields Too Large");
            return;
        }
        // End of stream / partial message: the client disconnected before
        // sending a complete request. operation_aborted is expected during
        // close. Other errors are logged at DEBUG (disconnects are routine).
        if (ec != boost::asio::error::operation_aborted &&
            ec != boost::beast::http::error::end_of_stream &&
            ec != boost::asio::error::eof) {
            LOG_DEBUG("net") << "WS HTTP read error from "
                             << remote_address_ << ":" << remote_port_
                             << " ec=" << ec.message();
        }
        close_internal();
        return;
    }

    // Validate the parsed upgrade request (section 4.1).
    unsigned status = validate_http_request();
    if (status != 0) {
        switch (status) {
            case 400: send_http_error(status, "Bad Request"); break;
            case 403: send_http_error(status, "Forbidden"); break;
            case 404: send_http_error(status, "Not Found"); break;
            case 405: send_http_error(status, "Method Not Allowed"); break;
            default:  send_http_error(status, "Bad Request"); break;
        }
        return;
    }

    do_accept();
}

unsigned WsConnection::validate_http_request() const {
    const auto& req = http_parser_->get();

    // Method must be GET (section 4.1: non-GET -> 405).
    if (req.method() != boost::beast::http::verb::get) {
        LOG_WARN("net") << "WS upgrade rejected: non-GET method '"
                        << req.method_string() << "' from "
                        << remote_address_ << ":" << remote_port_;
        return 405;
    }

    // Path must be exactly "/ws" (section 4.1: wrong path -> 404).
    if (req.target() != "/ws") {
        LOG_WARN("net") << "WS upgrade rejected: bad path '"
                        << req.target() << "' from "
                        << remote_address_ << ":" << remote_port_;
        return 404;
    }

    // Origin validation (section 4.1: exact match, no wildcards).
    // An empty allowed_origins list disables the check.
    if (!config_.allowed_origins.empty()) {
        auto origin = req[boost::beast::http::field::origin];
        bool found = false;
        for (const auto& allowed : config_.allowed_origins) {
            if (origin == allowed) {
                found = true;
                break;
            }
        }
        if (!found) {
            LOG_WARN("net") << "WS upgrade rejected: origin '"
                            << origin << "' not allowed from "
                            << remote_address_ << ":" << remote_port_;
            return 403;
        }
    }

    // Validate the WebSocket upgrade headers (section 4.1: bad upgrade -> 400).
    // is_upgrade checks Upgrade, Connection, Sec-WebSocket-Key and
    // Sec-WebSocket-Version per RFC 6455.
    if (!boost::beast::websocket::is_upgrade(req)) {
        LOG_WARN("net") << "WS upgrade rejected: invalid upgrade headers from "
                        << remote_address_ << ":" << remote_port_;
        return 400;
    }

    return 0;
}

void WsConnection::send_http_error(unsigned status,
                                    std::string_view reason) {
    // Build the HTTP error response. Kept alive via shared_ptr until the
    // async_write completes.
    auto resp = std::make_shared<boost::beast::http::response<
        boost::beast::http::string_body>>(
            static_cast<boost::beast::http::status>(status),
            11,  // HTTP/1.1
            std::string(reason));
    resp->set(boost::beast::http::field::server, "galaxy");
    resp->set(boost::beast::http::field::connection, "close");
    resp->set(boost::beast::http::field::content_type, "text/plain");
    resp->prepare_payload();

    std::visit([this, resp](auto& ws) {
        boost::beast::http::async_write(
            ws.next_layer(), *resp,
            boost::asio::bind_executor(strand_,
                [self = shared_from_this(), resp](
                    const boost::beast::error_code& ec,
                    std::size_t /*bytes_transferred*/) {
                    if (ec && ec != boost::asio::error::operation_aborted) {
                        LOG_DEBUG("net") << "WS HTTP error write failed from "
                                         << self->remote_address_ << ":"
                                         << self->remote_port_
                                         << " ec=" << ec.message();
                    }
                    self->close_internal();
                }));
    }, ws_);
}

// ---------------------------------------------------------------------------
// Phase 3: accept the WebSocket upgrade
// ---------------------------------------------------------------------------

void WsConnection::do_accept() {
    // Release the parsed request; it must outlive async_accept, so hold it via
    // shared_ptr in the completion handler.
    auto req = std::make_shared<
        boost::beast::http::request<boost::beast::http::string_body>>(
            http_parser_->release());
    http_parser_.reset();

    std::visit([this, req](auto& ws) {
        ws.async_accept(*req,
            boost::asio::bind_executor(strand_,
                [self = shared_from_this(), req](
                    const boost::beast::error_code& ec) {
                    self->on_accept(ec);
                }));
    }, ws_);
}

void WsConnection::on_accept(const boost::beast::error_code& ec) {
    if (ec) {
        LOG_DEBUG("net") << "WS accept failed from "
                         << remote_address_ << ":" << remote_port_
                         << " ec=" << ec.message();
        close_internal();
        return;
    }

    // The WS upgrade is complete: subsequent close_internal() calls must
    // send a WS close frame (RFC 6455 close handshake, section 4.1).
    upgraded_.store(true, std::memory_order_release);

    // Configure the stream for the binary read/write loop (section 4.1).
    std::visit([this](auto& ws) {
        // All outgoing frames are binary (we never send text).
        ws.binary(true);
        // Reject messages larger than max_frame_size (section 4.1). Beast's
        // read_message_max caps the total WS message size (= entire galaxy
        // frame = 4-byte length prefix + payload). FrameParser caps the galaxy
        // length-field value at max_frame_size, so the total galaxy frame can
        // be max_frame_size + 4. Align Beast's cap with FrameParser by adding
        // the 4-byte length-prefix size (F-04 fix).
        ws.read_message_max(
            static_cast<std::size_t>(config_.max_frame_size) +
            core::net::kFrameLengthFieldSize);
        // Disable auto-fragmentation on outgoing writes: each galaxy frame
        // is sent as a single WebSocket message.
        ws.auto_fragment(false);
        // Control callback: invoked for Ping/Pong/Close during async reads.
        // Beast auto-responds to Ping with Pong and performs the Close
        // handshake. The callback runs on the IO strand (section 4.1:
        // Ping/Pong/Close handled in the IO thread, not the business strand).
        ws.control_callback(
            [this](boost::beast::websocket::frame_type type,
                   boost::beast::string_view payload) {
                LOG_DEBUG("net") << "WS control frame type="
                                 << static_cast<int>(type) << " len="
                                 << payload.size() << " from "
                                 << remote_address_ << ":" << remote_port_;
            });
    }, ws_);

    LOG_DEBUG("net") << "WS connection established from "
                     << remote_address_ << ":" << remote_port_;

    do_read();
}

// ---------------------------------------------------------------------------
// Phase 4: binary read/write loop
// ---------------------------------------------------------------------------

void WsConnection::do_read() {
    if (closing_.load(std::memory_order_acquire)) {
        return;
    }

    // async_read_some reads a single frame's payload into read_buffer_.
    // The buffer is NOT cleared here: it may hold leftover bytes from the
    // HTTP upgrade read or from a previous frame, which Beast processes
    // before reading from the socket. After on_read consumes the payload
    // the buffer is left clean for the next iteration.
    std::visit([this](auto& ws) {
        ws.async_read_some(
            read_buffer_,
            static_cast<std::size_t>(config_.max_frame_size),
            boost::asio::bind_executor(strand_,
                [self = shared_from_this()](
                    const boost::beast::error_code& ec,
                    std::size_t bytes_transferred) {
                    self->on_read(ec, bytes_transferred);
                }));
    }, ws_);
}

void WsConnection::on_read(const boost::beast::error_code& ec,
                            std::size_t bytes_transferred) {
    if (ec) {
        // error::closed = graceful close handshake completed (section 4.1).
        if (ec == boost::beast::websocket::error::closed) {
            LOG_DEBUG("net") << "WS closed by peer from "
                             << remote_address_ << ":" << remote_port_;
        } else if (ec != boost::asio::error::operation_aborted) {
            LOG_DEBUG("net") << "WS read error from "
                             << remote_address_ << ":" << remote_port_
                             << " ec=" << ec.message();
        }
        close_internal();
        return;
    }

    // Section 4.1: binary-only frames. A text frame triggers disconnect.
    bool got_text = std::visit(
        [](auto& ws) { return ws.got_text(); }, ws_);
    if (got_text) {
        LOG_WARN("net") << "WS text frame received (binary-only) from "
                        << remote_address_ << ":" << remote_port_
                        << ", disconnecting";
        close_internal();
        return;
    }

    // Section 4.1: reject all fragmented frames. async_read_some returns
    // after a single frame; if FIN was not set (first fragment),
    // is_message_done() is false and we disconnect immediately.
    bool msg_done = std::visit(
        [](auto& ws) { return ws.is_message_done(); }, ws_);
    if (!msg_done) {
        LOG_WARN("net") << "WS fragmented frame received from "
                        << remote_address_ << ":" << remote_port_
                        << ", disconnecting";
        close_internal();
        return;
    }

    // Feed the payload bytes to the galaxy frame parser (section 4.2).
    // bytes_transferred is the payload size; the payload sits at the front
    // of the buffer (frame headers are consumed by Beast internally).
    if (bytes_transferred > 0) {
        auto buf = read_buffer_.data();
        parser_.feed(
            static_cast<const uint8_t*>(buf.data()),
            bytes_transferred);
    }
    read_buffer_.consume(bytes_transferred);

    // Illegal frame length: immediate disconnect (section 4.2).
    if (parser_.illegal()) {
        LOG_WARN("net") << "illegal frame length from "
                        << remote_address_ << ":" << remote_port_
                        << ", disconnecting";
        close_internal();
        return;
    }

    // Dispatch all complete frames to the upper layer.
    while (parser_.has_frame()) {
        Frame frame = parser_.next_frame();
        // Section 4.3: transparently decompress gzip-compressed payloads on the
        // IO thread before dispatch (decompression is transport-layer work, not
        // business logic). A failed decompression is an invalid message: log,
        // disconnect, and do not dispatch (section 4.3 invalid message handling).
        if (!decompress_frame_in_place(
                frame, static_cast<size_t>(max_message_size_))) {
            LOG_WARN("net") << "gzip decompress failed from "
                            << remote_address_ << ":" << remote_port_
                            << ", disconnecting";
            close_internal();
            return;
        }
        if (on_frame_) {
            on_frame_(frame);
        }
    }

    do_read();
}

void WsConnection::send(std::shared_ptr<std::vector<uint8_t>> data) {
    if (!data || data->empty()) {
        return;
    }
    boost::asio::post(strand_,
        [self = shared_from_this(), data = std::move(data)]() mutable {
            if (self->closing_.load(std::memory_order_acquire)) {
                return;  // connection closing; drop the send
            }
            self->write_queue_.push_back(std::move(data));
            if (!self->write_in_progress_) {
                self->do_write();
            }
        });
}

void WsConnection::do_write() {
    if (write_queue_.empty()) {
        write_in_progress_ = false;
        return;
    }
    write_in_progress_ = true;
    auto front = write_queue_.front();
    // async_write sends the entire buffer as a single WebSocket binary
    // message (binary mode was set in on_accept). The completion handler
    // captures `front` (a shared_ptr copy) so the buffer stays alive until
    // the async write finishes, even if write_queue_ is cleared by a
    // concurrent close_internal() on the same strand. Asio requires the
    // buffer to remain valid until the handler is invoked.
    std::visit([&](auto& ws) {
        ws.async_write(boost::asio::buffer(*front),
            boost::asio::bind_executor(strand_,
                [self = shared_from_this(), front](
                    const boost::beast::error_code& ec,
                    std::size_t /*bytes_transferred*/) {
                    self->on_write(ec);
                }));
    }, ws_);
}

void WsConnection::on_write(const boost::beast::error_code& ec) {
    // close_internal() may have run (clearing write_queue_ and setting
    // closing_) while this async_write completion was pending on the strand.
    // See TcpConnection::on_write for the full rationale. Without this guard,
    // the success path below would call pop_front() on an already-cleared
    // deque, which is undefined behavior (ASAN: use-after-free).
    if (closing_.load(std::memory_order_acquire)) {
        write_in_progress_ = false;
        return;
    }
    if (ec) {
        if (ec != boost::asio::error::operation_aborted) {
            LOG_DEBUG("net") << "WS write error to "
                             << remote_address_ << ":" << remote_port_
                             << " ec=" << ec.message();
        }
        write_queue_.clear();
        write_in_progress_ = false;
        close_internal();
        return;
    }

    write_queue_.pop_front();
    do_write();
}

// ---------------------------------------------------------------------------
// Close
// ---------------------------------------------------------------------------

void WsConnection::close() {
    boost::asio::post(strand_, [self = shared_from_this()]() {
        self->close_internal();
    });
}

void WsConnection::close_internal() {
    if (closing_.exchange(true, std::memory_order_acq_rel)) {
        return;  // already closing
    }

    // Clear the control callback so it cannot fire during teardown.
    std::visit([](auto& ws) {
        ws.control_callback({});
    }, ws_);

    if (!upgraded_.load(std::memory_order_acquire)) {
        // Pre-upgrade (HTTP phase) or upgrade never completed: no WS close
        // frame to send. Force-close the raw socket and finish teardown
        // synchronously (section 4.1 lifecycle: close socket -> cancel
        // pending async ops -> unbind session -> release memory).
        std::visit([](auto& ws) {
            boost::system::error_code ec;
            boost::beast::get_lowest_layer(ws).cancel(ec);
            boost::beast::get_lowest_layer(ws).close(ec);
        }, ws_);
        finish_close();
        return;
    }

    // Post-upgrade: send a WS close frame to initiate the RFC 6455 close
    // handshake (section 4.1: close reason <= 128 bytes). Beast's async_close
    // sends our close frame and waits for the peer's close response. A
    // non-responsive peer could stall teardown indefinitely, so we arm a short
    // hard-deadline timer; on expiry the lowest layer is force-closed, which
    // causes async_close to complete with an error. Both the async_close
    // handler and the timer handler run on strand_ (serialized) and converge
    // on finish_close() exactly once: the timer handler only force-closes the
    // socket (never calls finish_close); the async_close handler cancels the
    // timer, force-closes the socket, and calls finish_close().
    auto deadline = std::make_shared<boost::asio::steady_timer>(strand_);
    deadline->expires_after(std::chrono::seconds(2));

    auto self = shared_from_this();
    deadline->async_wait(
        boost::asio::bind_executor(strand_,
            [self, deadline](const boost::beast::error_code& ec) {
                if (ec == boost::asio::error::operation_aborted) {
                    return;  // async_close completed first; nothing to do.
                }
                // Hard deadline: force-close the socket. The pending
                // async_close will complete with an error and run finish_close.
                std::visit([](auto& ws) {
                    boost::system::error_code close_ec;
                    boost::beast::get_lowest_layer(ws).cancel(close_ec);
                    boost::beast::get_lowest_layer(ws).close(close_ec);
                }, self->ws_);
            }));

    // Section 4.1: close reason <= 128 bytes. Beast enforces the 125-byte
    // RFC 6455 payload limit; "server shutdown" (15 bytes) is well under it.
    boost::beast::websocket::close_reason reason(
        boost::beast::websocket::close_code::normal, "server shutdown");
    std::visit([this, reason, deadline, self](auto& ws) {
        ws.async_close(reason,
            boost::asio::bind_executor(strand_,
                [self, deadline](const boost::beast::error_code& /*ec*/) {
                    // Cancel the hard-deadline timer (no-op if already fired).
                    deadline->cancel();
                    // Ensure the lowest layer is closed regardless of close
                    // handshake outcome (the peer may have already gone away).
                    std::visit([](auto& ws) {
                        boost::system::error_code close_ec;
                        boost::beast::get_lowest_layer(ws).cancel(close_ec);
                        boost::beast::get_lowest_layer(ws).close(close_ec);
                    }, self->ws_);
                    self->finish_close();
                }));
    }, ws_);
}

void WsConnection::finish_close() {
    open_.store(false, std::memory_order_release);
    write_queue_.clear();
    write_in_progress_ = false;

    // Notify the upper layer. Post-disconnect business logic must be posted
    // to the business strand by the callback (section 4.1).
    if (on_disconnect_) {
        on_disconnect_();
    }
}

}  // namespace galaxy::core::net
