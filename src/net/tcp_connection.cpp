// net/tcp_connection.cpp
//
// Implementation of the TCP binary frame connection (section 4.1/4.2/4.4).
#include "tcp_connection.hpp"

#include <utility>

#include "compression.hpp"
#include "connection_utils.hpp"
#include "log/logger.hpp"

namespace galaxy::core::net {

TcpConnection::TcpConnection(PlainSocket socket, int max_message_size)
    : strand_(boost::asio::make_strand(io_context_of(socket.get_executor()))),
      socket_(std::move(socket)),
      is_tls_(false),
      max_message_size_(max_message_size),
      parser_(max_message_size),
      read_buffer_(65536) {
    auto [addr, port] = extract_remote(std::get<PlainSocket>(socket_));
    remote_address_ = std::move(addr);
    remote_port_ = port;
}

TcpConnection::TcpConnection(SslStream stream, int max_message_size)
    : strand_(boost::asio::make_strand(io_context_of(stream.get_executor()))),
      socket_(std::move(stream)),
      is_tls_(true),
      max_message_size_(max_message_size),
      parser_(max_message_size),
      read_buffer_(65536) {
    auto [addr, port] = extract_remote(std::get<SslStream>(socket_));
    remote_address_ = std::move(addr);
    remote_port_ = port;
}

TcpConnection::~TcpConnection() {
    // The destructor runs when the last shared_ptr is released. By this point
    // close_internal() should have already been called (cancelling async ops
    // and closing the socket). If not (e.g. exception during construction),
    // force-close here to avoid leaking the socket descriptor.
    if (open_.load(std::memory_order_acquire)) {
        std::visit([](auto& s) {
            boost::system::error_code ec;
            s.lowest_layer().close(ec);
        }, socket_);
    }
}

void TcpConnection::start() {
    // Post to the strand to ensure start() runs serialized with any other
    // strand operations (section 4.1: all I/O on the strand).
    boost::asio::post(strand_, [self = shared_from_this()]() {
        self->open_.store(true, std::memory_order_release);
        if (self->is_tls_) {
            self->do_handshake();
        } else {
            self->do_read();
        }
    });
}

void TcpConnection::do_handshake() {
    auto& ssl = std::get<SslStream>(socket_);
    ssl.async_handshake(
        boost::asio::ssl::stream_base::server,
        boost::asio::bind_executor(strand_,
            [self = shared_from_this()](const boost::system::error_code& ec) {
                if (ec) {
                    LOG_DEBUG("net") << "TLS handshake failed from "
                                     << self->remote_address_ << ":"
                                     << self->remote_port_
                                     << " ec=" << ec.message();
                    self->close_internal();
                    return;
                }
                LOG_DEBUG("net") << "TLS handshake ok from "
                                 << self->remote_address_ << ":"
                                 << self->remote_port_;
                self->do_read();
            }));
}

void TcpConnection::do_read() {
    // If closing, do not initiate new reads.
    if (closing_.load(std::memory_order_acquire)) {
        return;
    }
    async_read_some(boost::asio::buffer(read_buffer_),
        boost::asio::bind_executor(strand_,
            [self = shared_from_this()](
                const boost::system::error_code& ec,
                std::size_t bytes_transferred) {
                self->on_read(ec, bytes_transferred);
            }));
}

void TcpConnection::on_read(const boost::system::error_code& ec,
                             std::size_t bytes_transferred) {
    if (ec) {
        // operation_aborted is expected during close; eof is a normal
        // disconnect. Other errors are logged at DEBUG (disconnects are
        // routine, not errors).
        if (ec != boost::asio::error::operation_aborted &&
            ec != boost::asio::error::eof) {
            LOG_DEBUG("net") << "read error from "
                             << remote_address_ << ":" << remote_port_
                             << " ec=" << ec.message();
        }
        close_internal();
        return;
    }

    // Feed received bytes to the frame parser (section 4.2: parsing runs
    // only on the IO thread, no business logic during parsing).
    parser_.feed(read_buffer_.data(), bytes_transferred);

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

    // Continue the read loop.
    do_read();
}

void TcpConnection::send(std::shared_ptr<std::vector<uint8_t>> data) {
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

void TcpConnection::do_write() {
    if (write_queue_.empty()) {
        write_in_progress_ = false;
        return;
    }
    write_in_progress_ = true;
    auto front = write_queue_.front();
    // Use async_write (composed operation) to ensure the entire buffer is
    // sent before the completion handler fires. The completion handler
    // captures `front` (a shared_ptr copy) so the buffer stays alive until
    // the async write finishes, even if write_queue_ is cleared by a
    // concurrent close_internal() on the same strand. Asio requires the
    // buffer to remain valid until the handler is invoked.
    std::visit([&](auto& s) {
        boost::asio::async_write(s,
            boost::asio::buffer(*front),
            boost::asio::bind_executor(strand_,
                [self = shared_from_this(), front](
                    const boost::system::error_code& ec,
                    std::size_t) {
                    self->on_write(ec);
                }));
    }, socket_);
}

void TcpConnection::on_write(const boost::system::error_code& ec) {
    // close_internal() may have run (clearing write_queue_ and setting
    // closing_) while this async_write completion was pending on the strand.
    // This races when an async_write succeeds (ec=0) just as close_internal()
    // runs on the same strand — e.g. the version-reject path sends a response
    // then immediately closes; the response's async_write can complete
    // successfully before the close's cancel takes effect. Without this guard,
    // the success path below would call pop_front() on an already-cleared
    // deque, which is undefined behavior (ASAN: use-after-free).
    if (closing_.load(std::memory_order_acquire)) {
        write_in_progress_ = false;
        return;
    }
    if (ec) {
        if (ec != boost::asio::error::operation_aborted) {
            LOG_DEBUG("net") << "write error to "
                             << remote_address_ << ":" << remote_port_
                             << " ec=" << ec.message();
        }
        write_queue_.clear();
        write_in_progress_ = false;
        close_internal();
        return;
    }

    // Remove the sent buffer and continue with the next pending write.
    write_queue_.pop_front();
    do_write();
}

void TcpConnection::close() {
    boost::asio::post(strand_, [self = shared_from_this()]() {
        self->close_internal();
    });
}

void TcpConnection::close_internal() {
    if (closing_.exchange(true, std::memory_order_acq_rel)) {
        return;  // already closing
    }

    // Section 4.1 lifecycle: close socket -> cancel pending async ops ->
    // unbind session -> release memory.
    std::visit([](auto& s) {
        boost::system::error_code ec;
        s.lowest_layer().cancel(ec);
        s.lowest_layer().close(ec);
    }, socket_);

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
