// net/ws_listener.hpp
//
// WebSocket listener (acceptor) per section 4.4 of server_design.md.
//
// Section 4.4: "TCP and WebSocket each listen on an independent port, and
// each can independently configure enable/disable and TLS." This listener
// binds a TCP acceptor on a configured port and, for each accepted socket,
// constructs a WsConnection (plain ws:// or TLS wss:// depending on
// configuration) and hands it to the registered connection handler.
//
// The HTTP upgrade handshake, Origin validation, /ws path check, 8KB header
// limit, binary-only and no-fragmentation enforcement are all handled inside
// WsConnection (section 4.1). This listener only accepts the underlying TCP
// socket and constructs the connection on the round-robin worker thread.
//
// Thread model (section 3.1): identical to TcpListener. The acceptor runs on
// thread 0's io_context; accepted sockets are constructed directly on the
// round-robin target io_context so all subsequent I/O (HTTP read, WS upgrade,
// frame loop) is fixed on the assigned worker thread.
//
// Handler contract: same as TcpListener. The connection is delivered NOT YET
// STARTED; the handler must call set_callbacks() then start().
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
#include "ws_connection.hpp"

namespace galaxy::core::net {

// Configuration for the WebSocket listener (section 4.4/8).
struct GALAXY_API WsListenerConfig {
    // WebSocket port to listen on (section 8: server.ws.port, default 7778).
    int port = 7778;

    // Per-connection WebSocket settings (section 4.1/8): max frame size and
    // allowed Origin list. Forwarded to each WsConnection.
    WsConnectionConfig ws_conn_config;

    // When non-null, accepted sockets are wrapped in a TLS stream (wss://)
    // and the SSL handshake is performed in WsConnection::start() before the
    // HTTP upgrade. When null, plain ws:// is used.
    std::shared_ptr<boost::asio::ssl::context> tls_context;
};

// Callback invoked for each newly accepted WebSocket connection. Same
// contract as TcpConnectionHandler: the connection is NOT started; the
// recipient must install callbacks and call start().
using WsConnectionHandler =
    std::function<void(std::shared_ptr<ConnectionBase>)>;

class GALAXY_API WsListener
    : public std::enable_shared_from_this<WsListener> {
public:
    // Construct the listener. `acceptor_io` is thread 0's io_context;
    // `worker_pool` provides the round-robin target io_contexts. Neither is
    // owned; both must outlive the listener.
    WsListener(boost::asio::io_context& acceptor_io,
               galaxy::core::concurrency::IoContextPool& worker_pool,
               WsListenerConfig cfg,
               WsConnectionHandler handler);

    ~WsListener();

    WsListener(const WsListener&) = delete;
    WsListener& operator=(const WsListener&) = delete;

    // Open the acceptor, bind to the configured port on all IPv4 interfaces,
    // and begin the accept loop. Throws std::runtime_error on bind/listen
    // failure. Idempotent if already listening.
    void start();

    // Stop accepting new connections. In-flight connections are unaffected.
    // Idempotent.
    void stop();

    // Whether the acceptor is open and accepting.
    bool is_listening() const noexcept;

    // The configured port.
    int port() const noexcept { return config_.port; }

private:
    void do_accept();
    void on_accept(const boost::system::error_code& ec,
                   boost::asio::ip::tcp::socket socket);

    boost::asio::io_context& acceptor_io_;
    galaxy::core::concurrency::IoContextPool& worker_pool_;
    WsListenerConfig config_;
    WsConnectionHandler handler_;

    boost::asio::ip::tcp::acceptor acceptor_;
    std::atomic<bool> listening_{false};
    std::atomic<bool> stopping_{false};
};

}  // namespace galaxy::core::net
