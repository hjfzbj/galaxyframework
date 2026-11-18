// net/tcp_listener.hpp
//
// TCP listener (acceptor) per section 4.4 of server_design.md.
//
// Section 4.4: "TCP and WebSocket each listen on an independent port, and
// each can independently configure enable/disable and TLS." This listener
// binds a TCP acceptor on a configured port and, for each accepted socket,
// constructs a TcpConnection (plain or TLS depending on configuration) and
// hands it to the registered connection handler for session binding.
//
// Thread model (section 3.1): the acceptor runs on thread 0's io_context
// (the pool's first io_context, which also hosts the global strand). New
// connections are round-robin assigned across the worker pool's io_contexts
// via IoContextPool::next_io_context(). The accepted socket is constructed
// directly on the round-robin target io_context (using the
// async_accept(io_context&, handler) overload) so that all subsequent I/O for
// that connection is fixed on the assigned worker thread (section 3.1: "the
// same connection's all subsequent I/O is fixed on the same thread").
//
// Handler contract: the connection is delivered NOT YET STARTED. The handler
// must call set_callbacks() then start() on it. The handler runs on the
// acceptor's io_context (thread 0); it must remain lightweight (section 3.1
// hook time budget) since it runs in the accept loop.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>

#include "connection_base.hpp"
#include "concurrency/io_context_pool.hpp"
#include "galaxy_export.h"

namespace galaxy::core::net {

// Configuration for the TCP listener (section 4.4/8).
struct GALAXY_API TcpListenerConfig {
    // TCP port to listen on (section 8: server.tcp.port, default 7777).
    int port = 7777;

    // Maximum legal frame payload in bytes (section 4.2: server.max_message_size,
    // default 1048576). Passed to each TcpConnection for frame-length validation.
    int max_message_size = 1048576;

    // When non-null, accepted TCP sockets are wrapped in a TLS stream and the
    // connection performs the SSL handshake in start() (section 4.4). When
    // null, plain TCP is used.
    std::shared_ptr<boost::asio::ssl::context> tls_context;
};

// Callback invoked for each newly accepted TCP connection. The connection has
// been constructed but NOT started; the recipient must install frame/disconnect
// callbacks via set_callbacks() and then call start(). Runs on the acceptor's
// io_context (thread 0).
using TcpConnectionHandler =
    std::function<void(std::shared_ptr<ConnectionBase>)>;

class GALAXY_API TcpListener
    : public std::enable_shared_from_this<TcpListener> {
public:
    // Construct the listener. `acceptor_io` is thread 0's io_context (where
    // the acceptor and accept completion handlers run). `worker_pool` provides
    // the round-robin target io_contexts for new connections. The listener
    // does NOT take ownership of either; both must outlive the listener.
    TcpListener(boost::asio::io_context& acceptor_io,
                galaxy::core::concurrency::IoContextPool& worker_pool,
                TcpListenerConfig cfg,
                TcpConnectionHandler handler);

    ~TcpListener();

    TcpListener(const TcpListener&) = delete;
    TcpListener& operator=(const TcpListener&) = delete;

    // Open the acceptor, bind to the configured port on all IPv4 interfaces,
    // and begin the accept loop. Throws std::runtime_error on bind/listen
    // failure (e.g. port in use). Idempotent if already listening.
    void start();

    // Stop accepting new connections: cancels the pending async_accept and
    // closes the acceptor. In-flight accepted connections are unaffected.
    // Idempotent.
    void stop();

    // Whether the acceptor is open and accepting.
    bool is_listening() const noexcept;

    // The configured port.
    int port() const noexcept { return config_.port; }

private:
    // Initiate one asynchronous accept on the next round-robin io_context.
    void do_accept();

    // Completion handler for async_accept.
    void on_accept(const boost::system::error_code& ec,
                   boost::asio::ip::tcp::socket socket);

    boost::asio::io_context& acceptor_io_;
    galaxy::core::concurrency::IoContextPool& worker_pool_;
    TcpListenerConfig config_;
    TcpConnectionHandler handler_;

    boost::asio::ip::tcp::acceptor acceptor_;
    std::atomic<bool> listening_{false};
    std::atomic<bool> stopping_{false};
};

}  // namespace galaxy::core::net
