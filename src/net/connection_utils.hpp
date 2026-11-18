// net/connection_utils.hpp
//
// Shared helpers for the TCP and WebSocket connection implementations
// (section 4.1 / 4.4 of server_design.md).
//
// Both tcp_connection.cpp and ws_connection.cpp previously defined their own
// copies of extract_remote() and io_context_of(); the two were near-identical
// and drifted only in the lowest-layer accessor used (item 5: dedup). They are
// collected here so there is a single source of truth.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include <boost/asio/io_context.hpp>
#include <boost/asio/any_io_executor.hpp>
#include <boost/beast/core/stream_traits.hpp>

namespace galaxy::core::net {

// Recover the io_context that owns the given executor. Accepted sockets are
// always created on an io_context from IoContextPool (section 3.1), so the
// downcast from execution_context to io_context is safe. The resulting
// io_context::executor_type supports the executor work tracking
// (on_work_started/finished) that Beast's saved_handler requires; the
// polymorphic any_io_executor does not expose those members.
inline boost::asio::io_context& io_context_of(
    const boost::asio::any_io_executor& ex) {
    return static_cast<boost::asio::io_context&>(ex.context());
}

// Extract the remote endpoint (address, port) from any stream whose lowest
// layer exposes remote_endpoint() - i.e. plain TCP, SSL, plain WebSocket and
// SSL-WebSocket streams. boost::beast::get_lowest_layer recurses to the
// bottom-most layer (the tcp::socket) for every variant, so a single template
// covers all connection kinds. Returns {"", 0} if the endpoint cannot be read
// (e.g. the socket is already closed).
template <typename Stream>
std::pair<std::string, uint16_t> extract_remote(const Stream& s) {
    boost::system::error_code ec;
    auto ep = boost::beast::get_lowest_layer(s).remote_endpoint(ec);
    if (ec) {
        return {"", 0};
    }
    return {ep.address().to_string(), ep.port()};
}

}  // namespace galaxy::core::net
