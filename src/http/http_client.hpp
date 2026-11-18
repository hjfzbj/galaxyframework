// http/http_client.hpp
//
// Asynchronous HTTP client (section 3.1 of server_design.md).
//
// Runs on a dedicated HTTP thread pool (server.http_threads, default 2) with
// its own io_context, completely decoupled from the main IO threads. Requests
// are dispatched to this pool; the completion callback is posted back to the
// caller's strand (global strand or room strand) so business logic never
// runs on the HTTP thread.
//
// Concurrency control (section 3.1):
//   - server.http_max_concurrent (default 100): if the active request count
//     reaches this limit, new requests are immediately rejected with
//     error="too_many_requests" (synchronous, on the caller's strand) and are
//     NOT dispatched to the HTTP pool.
//
// Timeout control (section 3.1):
//   - connectTimeoutMs (default 3000): TCP connect phase only. On timeout the
//     callback fires with error="connect_timeout".
//   - totalTimeoutMs (default 10000): full request lifetime (connect +
//     transfer). On timeout the underlying TCP connection is closed and the
//     callback fires with error="timeout".
//
// Callback delivery (section 3.1): the caller passes its own executor
// (any_io_executor). On completion (success or failure) the HttpClient posts
// the callback to that executor.
//
// Lifetime safety does NOT come from the executor being a no-op when
// destroyed. It comes from the CALLER performing a weak_ptr check inside the
// callback body (section 3.1: "if the caller's lifetime has ended (e.g. room
// destroyed), the weak_ptr check in the callback fails and the callback is
// safely dropped"). HttpClient itself holds no reference to
// the caller's owning object. The GalaxyServiceImpl layer (section 6.1) wraps
// every httpRequest callback with a weak_ptr to a service-level lifetime
// token (deferred item 26); the game logic is responsible for any finer-
// grained weak_ptr checks (e.g. against a room shared_ptr it captured, per
// deferred item 14).
//
// Both plain HTTP (http://) and HTTPS (https://) are supported. HTTPS uses a
// single shared boost::asio::ssl::context (TLS 1.2 client) created once in the
// constructor. Peer certificate verification is ON by default
// (https_verify_peer, loading the system default CA paths); it may be disabled
// by configuration for development against self-signed certificates only.
// SNI (Server Name Indication) is set from the URL host so virtual-hosted TLS
// endpoints resolve the correct certificate (deferred item 35). In addition to
// chain verification, ssl::host_name_verification is bound per request so the
// certificate's SAN/CN must match the URL host — without this, any CA-trusted
// cert for a different host would pass. This matches Go net/http's default
// (section 3.1). A hostname mismatch fails the handshake (error =
// "tls_handshake_failed: <details>").
//
// Concurrency: each in-flight request owns a strand; all async handlers
// (resolve/connect/handshake/write/read + the two timeout timers) are bound to
// it, so a single HttpTask never executes two handlers concurrently even
// though the HTTP pool has http_threads (default 2) io_context threads.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>

#include "galaxy/types.h"

namespace galaxy::http {

// Callback type for completed HTTP requests.
using ResponseCallback = std::function<void(const ::galaxy::HttpResponse&)>;

// Configuration for the HTTP client (section 3.1 / 8).
struct HttpClientConfig {
    int http_threads = 2;          // server.http_threads
    int max_concurrent = 100;      // server.http_max_concurrent
    // Upper bound on the response body size (bytes). A response exceeding this
    // is aborted with error="response_too_large" (deferred item 10: defends
    // against a malicious/buggy server streaming an unbounded body into memory).
    std::size_t max_response_size = 16 * 1024 * 1024;  // 16 MB
    // HTTPS peer verification toggle (deferred item 35). Defaults to true
    // (verify_peer with the system default CA paths). Setting it to false
    // disables verification entirely; this is intended only for development
    // against self-signed certificates and MUST NOT be used in production.
    bool https_verify_peer = true;
};

// Asynchronous HTTP client backed by a dedicated thread pool.
//
// Thread model: the constructor spawns `http_threads` worker threads, each
// running the internal io_context. The destructor stops the io_context and
// joins all threads. All async work runs on the io_context; the public
// request() method is thread-safe and may be called from any strand.
class HttpClient {
public:
    explicit HttpClient(const HttpClientConfig& cfg = {});
    ~HttpClient();

    // Non-copyable, non-movable (owns threads + io_context).
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    // Initiate an asynchronous HTTP request (section 3.1).
    //
    // `caller_executor` is the strand/executor the callback should be posted
    // back to (typically the global strand or a room strand). If the executor
    // is invalid, the callback is invoked synchronously on the HTTP thread.
    //
    // If the concurrency limit is reached, the callback is invoked
    // synchronously (on the current thread) with error="too_many_requests"
    // and the request is NOT dispatched to the HTTP pool.
    void request(const ::galaxy::HttpRequest& req,
                 ResponseCallback callback,
                 boost::asio::any_io_executor caller_executor = {});

private:
    // Internal per-request task. Held via shared_ptr so it survives until the
    // last async operation completes. Implements the connect/write/read cycle
    // with dual timeout (connect + total).
    class HttpTask;

    void runIoContext();

    HttpClientConfig config_;
    boost::asio::io_context io_;
    // Modern Asio work guard (io_context::work was removed). Held by value;
    // reset() in the destructor releases the work so io_.run() can return.
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work_;
    // Shared TLS client context for all HTTPS requests (deferred item 35).
    // boost::asio::ssl::context is thread-safe for use across connections
    // (the standard shared-context pattern), so one context serves every
    // concurrent HttpTask on the HTTP pool. Held by shared_ptr so HttpTask can
    // hold a reference without the full ssl header in this file's consumers.
    std::shared_ptr<boost::asio::ssl::context> ssl_ctx_;
    std::vector<std::thread> threads_;
    std::atomic<int> active_count_{0};
};

}  // namespace galaxy::http
