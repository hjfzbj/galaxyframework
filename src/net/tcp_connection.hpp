// net/tcp_connection.hpp
//
// TCP binary frame connection with optional TLS (section 4.1/4.4 of
// server_design.md).
//
// Implements the ConnectionBase interface over a raw TCP socket or a
// TLS-wrapped TCP socket (boost::asio::ssl::stream). The same class handles
// both transports via a std::variant; the listener decides which to create
// based on the server.tcp.tls_* configuration (section 4.4).
//
// All I/O is serialized on a per-connection strand (section 4.1: connection
// create/read/write/destroy must run on the owning IO thread's strand). The
// strand is created from the socket's executor at construction time.
//
// Frame parsing uses FrameParser (section 4.2): bytes received via
// async_read_some are fed to the parser; complete frames are delivered to
// the upper layer via the frame callback. Illegal frame lengths trigger
// immediate disconnect (section 4.2).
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

#include "connection_base.hpp"
#include "frame.hpp"
#include "galaxy_export.h"

namespace galaxy::core::net {

// TCP connection supporting both plain and TLS transports (section 4.1/4.4).
class GALAXY_API TcpConnection : public ConnectionBase,
                                  public std::enable_shared_from_this<TcpConnection> {
public:
    using PlainSocket = boost::asio::ip::tcp::socket;
    using SslStream   = boost::asio::ssl::stream<PlainSocket>;
    using SocketVariant = std::variant<PlainSocket, SslStream>;

    // Construct a plain (non-TLS) TCP connection. The socket must already be
    // connected (accepted by the listener).
    TcpConnection(PlainSocket socket, int max_message_size);

    // Construct a TLS TCP connection. The ssl_stream must already be connected
    // at the TCP level; the TLS handshake is performed in start().
    TcpConnection(SslStream stream, int max_message_size);

    ~TcpConnection() override;

    // ConnectionBase interface.
    void start() override;
    void send(std::shared_ptr<std::vector<uint8_t>> data) override;
    void close() override;
    std::string remote_address() const override { return remote_address_; }
    uint16_t remote_port() const override { return remote_port_; }
    bool is_open() const override { return open_.load(std::memory_order_acquire); }
    bool is_websocket() const noexcept override { return false; }

private:
    // Initiate the TLS handshake (TLS connections only). On success, begins
    // the read loop; on failure, closes the connection.
    void do_handshake();

    // Begin/continue the async read loop. Reads available bytes into
    // read_buffer_, feeds them to the frame parser, and dispatches complete
    // frames.
    void do_read();

    // Completion handler for async_read_some.
    void on_read(const boost::system::error_code& ec, std::size_t bytes_transferred);

    // Begin the next pending write if one is not already in flight.
    void do_write();

    // Completion handler for async_write.
    void on_write(const boost::system::error_code& ec);

    // Internal close: called on the strand. Cancels the socket, drains the
    // write queue, and notifies the disconnect callback exactly once.
    void close_internal();

    // Dispatch an async_read_some to whichever socket type is active.
    template <typename Handler>
    void async_read_some(const boost::asio::mutable_buffer& buf, Handler&& handler) {
        std::visit([&](auto& s) {
            s.async_read_some(buf, std::forward<Handler>(handler));
        }, socket_);
    }

    // Strand serializing all I/O for this connection (section 4.1). Bound to
    // io_context::executor_type (not any_io_executor) so Beast's internal
    // saved_handler can use executor work tracking (on_work_started/finished),
    // which any_io_executor does not expose. Recovered from the accepted
    // socket's owning io_context at construction.
    boost::asio::strand<boost::asio::io_context::executor_type> strand_;

    // The underlying socket (plain or TLS). Constructed once; never reassigned.
    SocketVariant socket_;

    // True when the socket variant holds an SslStream.
    const bool is_tls_;

    // Max legal frame payload (section 4.2). Passed to FrameParser.
    const int max_message_size_;

    // Remote endpoint snapshot, captured at construction for thread-safe
    // access from any thread.
    std::string remote_address_;
    uint16_t remote_port_ = 0;

    // Atomic open flag for thread-safe is_open() queries.
    std::atomic<bool> open_{false};

    // True once close_internal() has run; prevents re-entrant close.
    std::atomic<bool> closing_{false};

    // Frame parser (section 4.2). Accumulates bytes and emits complete frames.
    FrameParser parser_;

    // Read buffer for async_read_some.
    std::vector<uint8_t> read_buffer_;

    // Write queue: pending frames to send. Writes are serialized (one
    // async_write in flight at a time). The shared_ptr enables zero-copy
    // broadcast (section 4.2).
    std::deque<std::shared_ptr<std::vector<uint8_t>>> write_queue_;
    bool write_in_progress_ = false;
};

}  // namespace galaxy::core::net
