// net/tcp_listener.cpp
//
// Implementation of the TCP listener (section 4.4/3.1).
#include "tcp_listener.hpp"

#include <stdexcept>
#include <string>
#include <utility>

#include "log/logger.hpp"
#include "tcp_connection.hpp"

namespace galaxy::core::net {

TcpListener::TcpListener(boost::asio::io_context& acceptor_io,
                         galaxy::core::concurrency::IoContextPool& worker_pool,
                         TcpListenerConfig cfg,
                         TcpConnectionHandler handler)
    : acceptor_io_(acceptor_io),
      worker_pool_(worker_pool),
      config_(std::move(cfg)),
      handler_(std::move(handler)),
      acceptor_(acceptor_io_) {}

TcpListener::~TcpListener() {
    stop();
}

void TcpListener::start() {
    if (listening_.load(std::memory_order_acquire)) {
        return;
    }
    try {
        // Open, enable SO_REUSEADDR (so a quick restart can rebind a port in
        // TIME_WAIT), bind to all IPv4 interfaces, and begin listening.
        acceptor_.open(boost::asio::ip::tcp::v4());
        acceptor_.set_option(boost::asio::ip::tcp::acceptor::reuse_address(true));
        acceptor_.bind(boost::asio::ip::tcp::endpoint(
            boost::asio::ip::tcp::v4(), static_cast<unsigned short>(config_.port)));
        acceptor_.listen();
    } catch (const std::exception& ex) {
        // Ensure the acceptor is not left half-open on a partial failure.
        boost::system::error_code ec;
        acceptor_.close(ec);
        throw std::runtime_error(
            std::string("TcpListener: failed to listen on port ")
            + std::to_string(config_.port) + ": " + ex.what());
    }

    listening_.store(true, std::memory_order_release);
    stopping_.store(false, std::memory_order_release);
    LOG_INFO("net") << "TCP listener started on port " << config_.port
                    << (config_.tls_context ? " (TLS)" : " (plain)");
    do_accept();
}

void TcpListener::stop() {
    if (!listening_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    stopping_.store(true, std::memory_order_release);
    boost::system::error_code ec;
    // Cancel the pending async_accept so its completion handler fires with
    // operation_aborted, then close the acceptor. on_accept observes
    // stopping_ and does not re-arm.
    acceptor_.cancel(ec);
    acceptor_.close(ec);
    LOG_INFO("net") << "TCP listener stopped on port " << config_.port;
}

bool TcpListener::is_listening() const noexcept {
    return listening_.load(std::memory_order_acquire);
}

void TcpListener::do_accept() {
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }
    // Round-robin select the worker io_context that will own this connection's
    // strand and all its subsequent I/O (section 3.1). The accepted socket is
    // constructed directly on this executor via async_accept(executor, ...).
    boost::asio::io_context& target = worker_pool_.next_io_context();
    auto self = shared_from_this();
    acceptor_.async_accept(
        target.get_executor(),
        [self](const boost::system::error_code& ec,
               boost::asio::ip::tcp::socket socket) {
            self->on_accept(ec, std::move(socket));
        });
}

void TcpListener::on_accept(const boost::system::error_code& ec,
                            boost::asio::ip::tcp::socket socket) {
    if (stopping_.load(std::memory_order_acquire)) {
        // Shutting down: do not re-arm the accept loop.
        return;
    }

    if (ec) {
        // operation_aborted / bad_descriptor arrive when the acceptor is being
        // closed; other transient errors (e.g. too many open files) should not
        // stop the loop, so log and keep accepting.
        if (ec == boost::asio::error::operation_aborted
            || ec == boost::asio::error::bad_descriptor) {
            return;
        }
        LOG_WARN("net") << "TCP accept failed on port " << config_.port
                        << ": " << ec.message();
        do_accept();
        return;
    }

    std::shared_ptr<ConnectionBase> conn;
    if (config_.tls_context) {
        // Wrap the accepted socket in an SSL stream. The stream inherits the
        // socket's executor (the round-robin target), so the TLS handshake and
        // all subsequent I/O run on the assigned worker thread. The actual
        // handshake is performed in TcpConnection::start().
        TcpConnection::SslStream stream(std::move(socket), *config_.tls_context);
        conn = std::make_shared<TcpConnection>(std::move(stream),
                                               config_.max_message_size);
    } else {
        conn = std::make_shared<TcpConnection>(std::move(socket),
                                               config_.max_message_size);
    }

    if (handler_) {
        // The handler is responsible for installing callbacks and calling
        // start(); it runs on the acceptor's io_context (thread 0).
        handler_(conn);
    } else {
        LOG_WARN("net") << "TCP listener has no connection handler; closing "
                           "accepted socket on port " << config_.port;
        // conn drops here, force-closing the socket via the destructor safety
        // net.
    }

    // Re-arm the accept loop for the next connection.
    do_accept();
}

}  // namespace galaxy::core::net
