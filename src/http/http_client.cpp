// http/http_client.cpp
//
// Implementation of the asynchronous HTTP client (section 3.1).
#include "http_client.hpp"

#include <cstring>
#include <memory>
#include <utility>
#include <variant>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>        // beast::ssl_stream (deferred item 35)
#include <boost/beast/version.hpp>

#include "log/logger.hpp"

namespace galaxy::http {

namespace beast = boost::beast;
namespace http = boost::beast::http;
namespace ssl = boost::asio::ssl;
using boost::asio::ip::tcp;

// ---------------------------------------------------------------------------
// HttpTask: one in-flight HTTP request.
// ---------------------------------------------------------------------------
//
// Lifecycle: created as shared_ptr, passed through every async handler. The
// final handler (success or error) decrements the client's active_count_ and
// posts the callback to the caller's executor. The shared_ptr is captured in
// each handler to keep the task alive until the last operation completes.
//
// Timeout design: two steady_timers — one for connect (short), one for total
// (longer). The connect timer is cancelled after TCP connect succeeds. The
// total timer covers the entire request. Either timer firing closes the
// socket and completes the task with the corresponding error.
//
// Stream model (deferred item 35): the underlying stream is a variant of a
// plain beast::tcp_stream (http://) and a beast::ssl_stream<beast::tcp_stream>
// (https://). The active alternative is selected in start() after parseUrl().
// All async operations (connect / handshake / write / read / cancel) dispatch
// through std::visit so a single code path serves both transport modes. The
// shared ssl::context is owned by HttpClient; HttpTask holds a reference and
// sets SNI from the URL host before the TLS handshake.
class HttpClient::HttpTask
    : public std::enable_shared_from_this<HttpClient::HttpTask> {
public:
    HttpTask(boost::asio::io_context& ioc,
             ssl::context& ssl_ctx,
             ::galaxy::HttpRequest req,
             ResponseCallback callback,
             boost::asio::any_io_executor caller_executor,
             std::atomic<int>& active_count,
             std::size_t max_response_size)
        : ioc_(ioc),
          ssl_ctx_(ssl_ctx),
          resolver_(ioc),
          strand_(ioc.get_executor()),
          stream_(std::in_place_index<0>, ioc),
          req_(std::move(req)),
          callback_(std::move(callback)),
          caller_executor_(std::move(caller_executor)),
          active_count_(active_count),
          connect_timer_(ioc),
          total_timer_(ioc),
          max_response_size_(max_response_size) {}

    void start() {
        // Parse the URL (scheme://host:port/path). Both http:// and https://
        // are accepted; https:// selects the SSL stream alternative.
        if (!parseUrl()) {
            completeWithError("invalid_url");
            return;
        }

        // Construct the stream alternative now that use_ssl_ is known. Index 0
        // is the plain tcp_stream (default-constructed in the variant); index 1
        // is the ssl_stream. No async op has started, so re-emplacement is
        // safe (the temporary default tcp_stream holds no resources).
        if (use_ssl_) {
            stream_.emplace<SslStream>(ioc_.get_executor(), ssl_ctx_);
            // SNI: set the host name so a virtual-hosted TLS endpoint selects
            // the correct certificate (RFC 6066). Errors here are fatal: an
            // SNI failure means the handshake would use the wrong/missing
            // certificate, so fail fast rather than proceed.
            auto& ssl_stream = std::get<SslStream>(stream_);
            if (!SSL_set_tlsext_host_name(ssl_stream.native_handle(),
                                          host_.c_str())) {
                LOG_ERROR("http") << "SNI set failed for host: " << host_;
                completeWithError("tls_sni_failed");
                return;
            }
            // Hostname verification (deferred item 35 review): verify_peer
            // alone only checks the trust chain, NOT that the certificate was
            // issued for this host. Without this, any CA-trusted cert for a
            // different host would pass — a classic MITM gap. Bind
            // ssl::host_name_verification so the certificate's SAN/CN must
            // match host_; a mismatch fails the handshake (surfaced as
            // "tls_handshake_failed: <details>"). This aligns with Go
            // net/http's default behaviour, as required by section 3.1.
            ssl_stream.set_verify_callback(
                ssl::host_name_verification(host_));
        }

        // Arm the total timeout (section 3.1). All handlers below are bound
        // to strand_ so that a timer firing on one HTTP pool thread cannot
        // race the main chain (resolve/connect/handshake/write/read) running
        // on another — the standard Beast multi-threaded pattern (the HTTP
        // pool defaults to 2 threads).
        if (req_.totalTimeoutMs > 0) {
            total_timer_.expires_after(
                std::chrono::milliseconds(req_.totalTimeoutMs));
            total_timer_.async_wait(
                boost::asio::bind_executor(strand_,
                [self = shared_from_this()](const boost::system::error_code& ec) {
                    if (ec == boost::asio::error::operation_aborted) {
                        return;
                    }
                    self->completeWithError("timeout");
                }));
        }

        // Arm the connect timeout (section 3.1). The connect phase covers TCP
        // connect only; for HTTPS the (longer) total timer covers the TLS
        // handshake and transfer.
        if (req_.connectTimeoutMs > 0) {
            connect_timer_.expires_after(
                std::chrono::milliseconds(req_.connectTimeoutMs));
            connect_timer_.async_wait(
                boost::asio::bind_executor(strand_,
                [self = shared_from_this()](const boost::system::error_code& ec) {
                    if (ec == boost::asio::error::operation_aborted) {
                        return;
                    }
                    self->completeWithError("connect_timeout");
                }));
        }

        // DNS resolve -> connect -> (TLS handshake if https) -> write -> read.
        resolver_.async_resolve(
            host_, port_,
            boost::asio::bind_executor(strand_,
            [self = shared_from_this()](
                const boost::system::error_code& ec,
                tcp::resolver::results_type results) {
                self->onResolve(ec, results);
            }));
    }

private:
    using PlainStream = beast::tcp_stream;
    using SslStream = beast::ssl_stream<beast::tcp_stream>;
    using StreamVariant = std::variant<PlainStream, SslStream>;

    // Parse "http(s)://host:port/path" into host_, port_, target_, use_ssl_.
    bool parseUrl() {
        const std::string& url = req_.url;
        static const std::string kHttp = "http://";
        static const std::string kHttps = "https://";
        std::size_t host_start = 0;
        if (url.compare(0, kHttp.size(), kHttp) == 0) {
            use_ssl_ = false;
            host_start = kHttp.size();
        } else if (url.compare(0, kHttps.size(), kHttps) == 0) {
            use_ssl_ = true;
            host_start = kHttps.size();
        } else {
            LOG_WARN("http") << "unsupported URL scheme (only http:// and "
                                "https://): " << url;
            return false;
        }
        std::size_t path_start = url.find('/', host_start);
        if (path_start == std::string::npos) {
            path_start = url.size();
            target_ = "/";
        } else {
            target_ = url.substr(path_start);
        }
        std::string authority = url.substr(host_start, path_start - host_start);
        std::size_t colon = authority.find(':');
        if (colon != std::string::npos) {
            host_ = authority.substr(0, colon);
            port_ = authority.substr(colon + 1);
        } else {
            host_ = authority;
            port_ = use_ssl_ ? "443" : "80";
        }
        if (host_.empty()) {
            return false;
        }
        // Deferred item 11: validate that the port is numeric and in range.
        // A non-numeric or out-of-range port is a malformed URL, so report
        // invalid_url here rather than letting it fail later as resolve_failed.
        if (port_.empty()) {
            return false;
        }
        for (char c : port_) {
            if (c < '0' || c > '9') {
                LOG_WARN("http") << "non-numeric port in URL: " << url;
                return false;
            }
        }
        // Port field is at most 5 digits; reject anything that cannot fit in an
        // int or is outside the valid TCP port range [1, 65535].
        if (port_.size() > 5) {
            return false;
        }
        long port_val = 0;
        for (char c : port_) {
            port_val = port_val * 10 + (c - '0');
            if (port_val > 65535) {
                return false;
            }
        }
        if (port_val < 1) {
            return false;
        }
        return true;
    }

    void onResolve(const boost::system::error_code& ec,
                   tcp::resolver::results_type results) {
        if (ec) {
            completeWithError("resolve_failed: " + ec.message());
            return;
        }
        // async_connect targets the lowest-layer tcp::socket, which is the
        // same for both plain and SSL streams (beast::get_lowest_layer recurses
        // to the bottom-most tcp_stream.socket() in both cases).
        std::visit([&results, self = shared_from_this()](auto& s) {
            boost::asio::async_connect(
                boost::beast::get_lowest_layer(s).socket(),
                results,
                boost::asio::bind_executor(self->strand_,
                [self](const boost::system::error_code& ec,
                       const tcp::endpoint& /*ep*/) {
                    self->onConnect(ec);
                }));
        }, stream_);
    }

    void onConnect(const boost::system::error_code& ec) {
        if (ec) {
            completeWithError("connect_failed: " + ec.message());
            return;
        }
        // Connect succeeded — cancel the connect timer.
        connect_timer_.cancel();

        if (use_ssl_) {
            // For HTTPS, perform the TLS handshake before building/writing the
            // HTTP request. The handshake is covered by the total timer.
            auto& ssl_stream = std::get<SslStream>(stream_);
            ssl_stream.async_handshake(
                ssl::stream_base::client,
                boost::asio::bind_executor(strand_,
                [self = shared_from_this()](const boost::system::error_code& ec) {
                    self->onHandshake(ec);
                }));
            return;
        }

        buildAndWriteRequest();
    }

    void onHandshake(const boost::system::error_code& ec) {
        if (ec) {
            completeWithError("tls_handshake_failed: " + ec.message());
            return;
        }
        buildAndWriteRequest();
    }

    void buildAndWriteRequest() {
        // Build the HTTP request.
        request_.method_string(req_.method);
        request_.target(target_);
        request_.version(11);  // HTTP/1.1
        // Host header: include the original port only when non-default, to
        // match common client behaviour and avoid surprising virtual-host
        // mismatches (RFC 7230 section 5.4).
        const std::string default_port = use_ssl_ ? "443" : "80";
        if (port_ == default_port) {
            request_.set(http::field::host, host_);
        } else {
            request_.set(http::field::host, host_ + ":" + port_);
        }
        request_.set(http::field::user_agent, BOOST_BEAST_VERSION_STRING);
        for (const auto& [k, v] : req_.headers) {
            request_.set(k, v);
        }
        if (!req_.body.empty()) {
            request_.body() = std::string(
                reinterpret_cast<const char*>(req_.body.data()),
                req_.body.size());
            request_.prepare_payload();
        }

        // Write the request through whichever stream alternative is active.
        std::visit([self = shared_from_this()](auto& s) {
            http::async_write(s, self->request_,
                boost::asio::bind_executor(self->strand_,
                [self](const boost::system::error_code& ec,
                       std::size_t /*bytes*/) {
                    self->onWrite(ec);
                }));
        }, stream_);
    }

    void onWrite(const boost::system::error_code& ec) {
        if (ec) {
            completeWithError("write_failed: " + ec.message());
            return;
        }
        // Read the response through a parser so we can cap the body size
        // (deferred item 10): a response body larger than max_response_size_
        // is aborted with http::error::body_limit, defending against an
        // unbounded body streaming into memory.
        response_parser_.body_limit(max_response_size_);
        std::visit([self = shared_from_this()](auto& s) {
            http::async_read(s, self->buffer_, self->response_parser_,
                boost::asio::bind_executor(self->strand_,
                [self](const boost::system::error_code& ec,
                       std::size_t bytes) {
                    self->onRead(ec, bytes);
                }));
        }, stream_);
    }

    void onRead(const boost::system::error_code& ec, std::size_t /*bytes*/) {
        if (ec) {
            if (ec == http::error::body_limit) {
                completeWithError("response_too_large");
            } else {
                completeWithError("read_failed: " + ec.message());
            }
            return;
        }

        // Cancel timers immediately on success — BEFORE the response body is
        // copied below (up to max_response_size_, 16 MB by default). Cancelling
        // first closes the window in which a total_timer firing during the copy
        // could race completeWithError and misreport a timeout for a request
        // that actually succeeded. (All handlers are strand-bound, so this
        // cancel and any pending timer handler serialize; the completed_ guard
        // still backstops the rare already-queued case.)
        connect_timer_.cancel();
        total_timer_.cancel();

        // Success — release the parsed response and build the HttpResponse.
        http::response<http::string_body> response = response_parser_.release();
        ::galaxy::HttpResponse resp;
        resp.statusCode = static_cast<int>(response.result_int());
        for (const auto& field : response) {
            resp.headers.emplace_back(
                std::string(field.name_string()),
                std::string(field.value()));
        }
        const auto& body = response.body();
        const uint8_t* body_data = reinterpret_cast<const uint8_t*>(body.data());
        resp.body.assign(body_data, body_data + body.size());

        deliverResponse(resp);
    }

    // Complete with an error response. Called exactly once (guarded by
    // completed_ in deliverResponse).
    void completeWithError(const std::string& error) {
        // Cancel the lowest-layer stream (closes the underlying socket for
        // both plain and SSL). For SSL this also aborts any in-flight
        // handshake/read/write by closing the transport. Beast's
        // tcp_stream::cancel() takes no error_code argument (v360); under
        // BOOST_ASIO_NO_EXCEPTIONS it does not throw.
        std::visit([](auto& s) {
            boost::beast::get_lowest_layer(s).cancel();
        }, stream_);
        connect_timer_.cancel();
        total_timer_.cancel();

        ::galaxy::HttpResponse resp;
        resp.error = error;
        deliverResponse(resp);
    }

    // Post the callback to the caller's executor (section 3.1). If the
    // executor is invalid, invoke synchronously.
    void deliverResponse(const ::galaxy::HttpResponse& resp) {
        // Guard: ensure we only complete once.
        if (completed_.exchange(true)) {
            return;
        }
        --active_count_;

        if (caller_executor_) {
            boost::asio::post(caller_executor_,
                [self = shared_from_this(), resp]() {
                    if (self->callback_) {
                        self->callback_(resp);
                    }
                });
        } else {
            if (callback_) {
                callback_(resp);
            }
        }
    }

    boost::asio::io_context& ioc_;
    ssl::context& ssl_ctx_;
    tcp::resolver resolver_;
    // Strand serializing every async handler for this task. The HTTP pool
    // runs http_threads (default 2) io_context threads; without a strand a
    // timer handler and a main-chain handler could run concurrently on two
    // pool threads. Binding all completion tokens to strand_ makes the task
    // single-threaded by construction, matching the standard Beast client
    // pattern and removing the (narrow) cancel-vs-async_read race window.
    boost::asio::strand<boost::asio::io_context::executor_type> strand_;
    StreamVariant stream_;  // constructed as PlainStream; re-emplaced as SslStream for https
    ::galaxy::HttpRequest req_;
    ResponseCallback callback_;
    boost::asio::any_io_executor caller_executor_;
    std::atomic<int>& active_count_;

    boost::asio::steady_timer connect_timer_;
    boost::asio::steady_timer total_timer_;

    std::string host_;
    std::string port_;
    std::string target_;
    bool use_ssl_ = false;

    http::request<http::string_body> request_;
    http::response_parser<http::string_body> response_parser_;
    beast::flat_buffer buffer_;

    std::size_t max_response_size_;
    std::atomic<bool> completed_{false};
};

// ---------------------------------------------------------------------------
// HttpClient
// ---------------------------------------------------------------------------

HttpClient::HttpClient(const HttpClientConfig& cfg)
    : config_(cfg),
      work_(boost::asio::make_work_guard(io_)) {
    // Build the shared client TLS context (deferred item 35). TLS 1.2 client
    // matches the server-side baseline (section 4.4); legacy protocols are
    // disabled. Verification defaults to on with the system CA store.
    ssl_ctx_ = std::make_shared<ssl::context>(ssl::context::tlsv12_client);
    ssl_ctx_->set_options(
        ssl::context::default_workarounds |
        ssl::context::no_sslv2 |
        ssl::context::no_sslv3 |
        ssl::context::no_tlsv1 |
        ssl::context::no_tlsv1_1);
    if (config_.https_verify_peer) {
        ssl_ctx_->set_verify_mode(ssl::verify_peer);
        // Load the operating system's default trusted CA paths so standard
        // public CAs validate out of the box (matches Go net/http default).
        boost::system::error_code ec;
        ssl_ctx_->set_default_verify_paths(ec);
        if (ec) {
            LOG_WARN("http") << "set_default_verify_paths failed: "
                             << ec.message()
                             << " (HTTPS verification may be limited)";
        }
    } else {
        LOG_WARN("http") << "HTTPS peer verification DISABLED via config; "
                            "this is insecure and intended only for dev";
        ssl_ctx_->set_verify_mode(ssl::verify_none);
    }

    int n = std::max(1, config_.http_threads);
    threads_.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        threads_.emplace_back([this]() { runIoContext(); });
    }
}

HttpClient::~HttpClient() {
    work_.reset();       // Allow io_context to run out of work.
    io_.stop();          // Stop any remaining handlers.
    for (auto& t : threads_) {
        if (t.joinable()) {
            t.join();
        }
    }
}

void HttpClient::runIoContext() {
    // BOOST_ASIO_NO_EXCEPTIONS is defined globally; io_.run() does not throw.
    io_.run();
}

void HttpClient::request(const ::galaxy::HttpRequest& req,
                         ResponseCallback callback,
                         boost::asio::any_io_executor caller_executor) {
    // Concurrency cap (section 3.1): reject immediately if at the limit.
    int current = active_count_.load(std::memory_order_relaxed);
    while (current < config_.max_concurrent) {
        if (active_count_.compare_exchange_weak(current, current + 1,
                std::memory_order_relaxed)) {
            // We acquired a slot — dispatch the task to the HTTP pool.
            auto task = std::make_shared<HttpTask>(
                io_, *ssl_ctx_, req, std::move(callback),
                std::move(caller_executor), active_count_,
                config_.max_response_size);
            boost::asio::post(io_, [task]() { task->start(); });
            return;
        }
    }

    // At capacity — synchronous rejection (section 3.1: "too_many_requests").
    LOG_WARN("http") << "concurrency limit reached ("
                     << config_.max_concurrent << "), rejecting request";
    ::galaxy::HttpResponse resp;
    resp.error = "too_many_requests";
    if (callback) {
        callback(resp);
    }
}

}  // namespace galaxy::http
