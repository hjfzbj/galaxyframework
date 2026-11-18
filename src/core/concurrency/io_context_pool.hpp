// concurrency/io_context_pool.hpp
//
// Main worker thread pool (section 3.1 of server_design.md).
//
// Section 3.1 mandates that the main thread pool (main_io) consists of 1..N
// configurable threads, where EACH thread owns and runs its OWN independent
// boost::asio::io_context (NOT a shared io_context). New connections are
// round-robin assigned to a worker thread via next_io_context(); once
// assigned, all subsequent I/O and business logic for that connection is
// fixed on that thread (section 3.1: "the same connection's all subsequent
// I/O is fixed on the same thread"). Thread 0 additionally hosts the global
// strand (section 3.1: "the global strand is bound to the first thread,
// thread 0").
//
// This pool is the home for the main_io threads. It is distinct from:
//  * the compute pool (bare std::thread, no io_context),
//  * the db_io / log_io single-thread io_contexts,
//  * the HTTP client thread pool.
//
// Shutdown contract: the caller (bootstrap layer) must stop all re-posting
// sources (listeners, timers, connections) before calling stop(), so that
// io_context::run() can drain and return. stop() additionally forces every
// io_context to stop so the destructor never blocks indefinitely.
#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <thread>
#include <vector>

#include <boost/asio.hpp>

#include "galaxy_export.h"

namespace galaxy::core::concurrency {

class GALAXY_API IoContextPool {
public:
    // Construct a pool of `thread_count` worker io_contexts. thread_count must
    // be >= 1 (the caller validates this from server.worker_threads). The
    // io_contexts are created eagerly; threads are spawned by start().
    explicit IoContextPool(std::size_t thread_count);

    // Stops the pool and joins all worker threads (see stop()/wait()).
    ~IoContextPool();

    IoContextPool(const IoContextPool&) = delete;
    IoContextPool& operator=(const IoContextPool&) = delete;
    IoContextPool(IoContextPool&&) = delete;
    IoContextPool& operator=(IoContextPool&&) = delete;

    // Spawn the worker threads and start running each io_context. Each thread
    // runs its own io_context::run() with a work guard so it keeps running
    // until stop(). Idempotent: a no-op if already running.
    void start();

    // Stop every io_context: reset the work guards (so run() would return once
    // pending work drains) and force io_context::stop() (so run() returns
    // promptly even if a re-posting source was not stopped). Non-blocking and
    // idempotent. Pending handlers that have not yet started may be dropped.
    void stop();

    // Block until all worker threads have joined. Must be called after stop()
    // for a synchronous shutdown; the destructor calls it automatically.
    void wait();

    // Round-robin select the next io_context for a new connection (section
    // 3.1: "new connections are round-robin assigned to threads"). Thread-safe
    // via an atomic counter. Returns a reference into the pool; the pool must
    // outlive all connections created from it.
    boost::asio::io_context& next_io_context();

    // Access the io_context at `index` (0-based). Index 0 is the thread that
    // hosts the global strand (section 3.1) and is the natural home for the
    // listener acceptors. Throws std::out_of_range if index >= size().
    boost::asio::io_context& io_context(std::size_t index) const;

    // Number of worker io_contexts (== number of threads once started).
    std::size_t size() const noexcept;

    // Whether start() has been called and the pool is running.
    bool is_running() const noexcept;

private:
    struct Entry {
        std::unique_ptr<boost::asio::io_context> io;
        std::unique_ptr<boost::asio::executor_work_guard<
            boost::asio::io_context::executor_type>> work;
        std::thread thread;
    };

    std::vector<Entry> entries_;
    std::atomic<std::size_t> next_{0};
    std::atomic<bool> running_{false};
};

}  // namespace galaxy::core::concurrency
