// net/ws_connection.hpp
//
// WebSocket connection implementing all section 4.1 constraints
// (binary-only frames, no fragmentation, RFC 6455 masking, Origin
// validation, /ws GET path only, 8KB header limit, close reason <=128B,
// Ping/Pong/Close handled in the IO thread).
//
// Supports both plain (ws://) and TLS (wss://) WebSocket via a std::variant
// of Beast websocket streams. The listener decides which to create based on
// the server.ws.tls_* configuration (section 4.4).
//
// The WebSocket upgrade flow (section 4.1):
//   1. Read the HTTP upgrade request (header limited to 8KB).
//   2. Validate: path == "/ws", method == GET, Origin in allowed_origins
//      (if non-empty), header size <= 8KB.
//   3. If valid, accept the upgrade via Beast's async_accept.
//   4. If invalid, send the appropriate HTTP error (405/403/404/431/400)
//      and close.
//
// After upgrade, the galaxy binary frame (section 4.2) is carried as the
// payload of each WebSocket binary message. FrameParser validates the
// length prefix and extracts complete frames.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>  // async_teardown specialization for ssl::stream

#include "connection_base.hpp"
#include "frame.hpp"
#include "galaxy_export.h"

namespace galaxy::core::net {

// Configuration for a WebSocket connection (section 4.1/4.4/8).
struct GALAXY_API WsConnectionConfig {
    // Maximum WebSocket message size in bytes. Overrides server.max_message_size
    // via ws.max_frame_size (section 4.1).
    int max_frame_size = 1048576;

    // Allowed Origin values for the upgrade request. Empty means no Origin
    // check (section 4.1). Matching is exact (no wildcards).
    std::vector<std::string> allowed_origins;
};

// WebSocket connection supporting both plain and TLS transports.
class GALAXY_API WsConnection : public ConnectionBase,
                                 public std::enable_shared_from_this<WsConnection> {
public:
    using TcpSocket = boost::asio::ip::tcp::socket;
    using SslStream = boost::asio::ssl::stream<TcpSocket>;
    using WsPlainStream = boost::beast::websocket::stream<TcpSocket>;
    using WsSslStream   = boost::beast::websocket::stream<SslStream>;
    using StreamVariant = std::variant<WsPlainStream, WsSslStream>;

    // Construct a plain (ws://) WebSocket connection.
    WsConnection(TcpSocket socket, const WsConnectionConfig& cfg);

    // Construct a TLS (wss://) WebSocket connection. The SSL handshake is
    // performed in start() before the HTTP upgrade.
    WsConnection(SslStream stream, const WsConnectionConfig& cfg);

    ~WsConnection() override;

    // ConnectionBase interface.
    void start() override;
    void send(std::shared_ptr<std::vector<uint8_t>> data) override;
    void close() override;
    std::string remote_address() const override { return remote_address_; }
    uint16_t remote_port() const override { return remote_port_; }
    bool is_open() const override { return open_.load(std::memory_order_acquire); }
    bool is_websocket() const noexcept override { return true; }

private:
    // Phase 1 (TLS only): perform the SSL handshake.
    void do_handshake();

    // Phase 2: read and validate the HTTP upgrade request.
    void do_read_http();
    void on_http_read(const boost::beast::error_code& ec,
                      std::size_t bytes_transferred);

    // Validate the HTTP upgrade request per section 4.1.
    // Returns the HTTP status code to send on failure, or 0 on success.
    unsigned validate_http_request() const;

    // Send an HTTP error response and close the connection.
    void send_http_error(unsigned status, std::string_view reason);

    // Phase 3: accept the WebSocket upgrade.
    void do_accept();
    void on_accept(const boost::beast::error_code& ec);

    // Phase 4: async read/write loop.
    void do_read();
    void on_read(const boost::beast::error_code& ec,
                 std::size_t bytes_transferred);
    void do_write();
    void on_write(const boost::beast::error_code& ec);

    // Internal close entry point. When the WebSocket upgrade has completed,
    // sends a WS close frame (RFC 6455 close handshake, section 4.1) before
    // tearing the socket down; otherwise force-closes the socket directly.
    void close_internal();

    // Final teardown: mark closed, clear write queue, notify disconnect.
    // Called exactly once from close_internal() (directly for pre-upgrade
    // connections, or from the async_close / hard-deadline completion handler
    // for post-upgrade connections).
    void finish_close();

    // Strand serializing all I/O for this connection (section 4.1). Bound to
    // io_context::executor_type (not any_io_executor) so Beast's internal
    // saved_handler can use executor work tracking (on_work_started/finished),
    // which any_io_executor does not expose. Recovered from the accepted
    // stream's owning io_context at construction.
    boost::asio::strand<boost::asio::io_context::executor_type> strand_;

    // The WebSocket stream (plain or TLS). Constructed once.
    StreamVariant ws_;

    const bool is_tls_;
    const WsConnectionConfig config_;

    // Max galaxy frame payload (section 4.2). Same as config_.max_frame_size
    // but kept separately for the FrameParser.
    const int max_message_size_;

    // Remote endpoint snapshot.
    std::string remote_address_;
    uint16_t remote_port_ = 0;

    std::atomic<bool> open_{false};
    std::atomic<bool> closing_{false};
    // True once the WS upgrade (async_accept) has completed successfully.
    // close_internal() uses this to decide whether to send a WS close frame
    // (post-upgrade) or just force-close the raw socket (pre-upgrade).
    std::atomic<bool> upgraded_{false};

    // Beast buffer shared across HTTP read and WS message read.
    boost::beast::flat_buffer read_buffer_;

    // HTTP request parser for the upgrade phase. Reset after upgrade.
    std::unique_ptr<boost::beast::http::request_parser<
        boost::beast::http::string_body>> http_parser_;

    // Frame parser for galaxy binary frames (section 4.2).
    FrameParser parser_;

    // Write queue (same design as TcpConnection).
    std::deque<std::shared_ptr<std::vector<uint8_t>>> write_queue_;
    bool write_in_progress_ = false;
};

}  // namespace galaxy::core::net
