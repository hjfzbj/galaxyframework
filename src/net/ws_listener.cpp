// net/ws_listener.cpp
//
// Implementation of the WebSocket listener (section 4.4/3.1).
#include "ws_listener.hpp"

#include <stdexcept>
#include <string>
#include <utility>

#include "log/logger.hpp"

namespace galaxy::core::net {

WsListener::WsListener(boost::asio::io_context& acceptor_io,
                       galaxy::core::concurrency::IoContextPool& worker_pool,
                       WsListenerConfig cfg,
                       WsConnectionHandler handler)
    : acceptor_io_(acceptor_io),
      worker_pool_(worker_pool),
      config_(std::move(cfg)),
      handler_(std::move(handler)),
      acceptor_(acceptor_io_) {}

WsListener::~WsListener() {
    stop();
}

void WsListener::start() {
    if (listening_.load(std::memory_order_acquire)) {
        return;
    }
    try {
        acceptor_.open(boost::asio::ip::tcp::v4());
        acceptor_.set_option(boost::asio::ip::tcp::acceptor::reuse_address(true));
        acceptor_.bind(boost::asio::ip::tcp::endpoint(
            boost::asio::ip::tcp::v4(), static_cast<unsigned short>(config_.port)));
        acceptor_.listen();
    } catch (const std::exception& ex) {
        boost::system::error_code ec;
        acceptor_.close(ec);
        throw std::runtime_error(
            std::string("WsListener: failed to listen on port ")
            + std::to_string(config_.port) + ": " + ex.what());
    }

    listening_.store(true, std::memory_order_release);
    stopping_.store(false, std::memory_order_release);
    LOG_INFO("net") << "WebSocket listener started on port " << config_.port
                    << (config_.tls_context ? " (wss/TLS)" : " (ws/plain)");
    do_accept();
}

void WsListener::stop() {
    if (!listening_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    stopping_.store(true, std::memory_order_release);
    boost::system::error_code ec;
    acceptor_.cancel(ec);
    acceptor_.close(ec);
    LOG_INFO("net") << "WebSocket listener stopped on port " << config_.port;
}

bool WsListener::is_listening() const noexcept {
    return listening_.load(std::memory_order_acquire);
}

void WsListener::do_accept() {
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }
    // Round-robin assign the worker io_context that will own this connection
    // (section 3.1). The accepted socket is bound to this executor so the HTTP
    // upgrade read, WS accept and frame loop all run on the assigned thread.
    boost::asio::io_context& target = worker_pool_.next_io_context();
    auto self = shared_from_this();
    acceptor_.async_accept(
        target.get_executor(),
        [self](const boost::system::error_code& ec,
               boost::asio::ip::tcp::socket socket) {
            self->on_accept(ec, std::move(socket));
        });
}

void WsListener::on_accept(const boost::system::error_code& ec,
                           boost::asio::ip::tcp::socket socket) {
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }

    if (ec) {
        if (ec == boost::asio::error::operation_aborted
            || ec == boost::asio::error::bad_descriptor) {
            return;
        }
        LOG_WARN("net") << "WebSocket accept failed on port " << config_.port
                        << ": " << ec.message();
        do_accept();
        return;
    }

    std::shared_ptr<ConnectionBase> conn;
    if (config_.tls_context) {
        // wss://: wrap in an SSL stream. The handshake + HTTP upgrade are
        // driven by WsConnection::start() on the assigned worker thread.
        WsConnection::SslStream stream(std::move(socket), *config_.tls_context);
        conn = std::make_shared<WsConnection>(std::move(stream),
                                              config_.ws_conn_config);
    } else {
        // ws://: plain WebSocket. The HTTP upgrade is read directly off the
        // socket in WsConnection::do_read_http().
        conn = std::make_shared<WsConnection>(std::move(socket),
                                              config_.ws_conn_config);
    }

    if (handler_) {
        handler_(conn);
    } else {
        LOG_WARN("net") << "WebSocket listener has no connection handler; "
                           "closing accepted socket on port " << config_.port;
    }

    do_accept();
}

}  // namespace galaxy::core::net
