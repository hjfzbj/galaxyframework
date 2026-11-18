// concurrency/compute_pool.hpp
//
// Compute thread pool (server_design.md section 3.1, "Compute pool").
//
// A bare std::thread pool with a thread-safe task queue. It does NOT depend
// on boost::asio::io_context for executing work; it owns its own worker
// threads. CPU-intensive work (e.g. bcrypt hash/verify) is run here so it
// never blocks an io_context event loop. After the work completes the
// completion handler is posted back to a caller-provided io_context (the
// main-thread global strand's io_context) so business logic resumes on the
// correct thread.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <boost/asio.hpp>

#include "galaxy_export.h"

namespace galaxy::core::concurrency {

// A unit of compute work executed on a pool worker thread.
using ComputeTask = std::function<void()>;

class GALAXY_API ComputePool {
public:
    // thread_count: number of worker threads (at least 1 is spawned if 0 is
    // passed). max_queue_size: hard cap on queued tasks; submit() rejects new
    // tasks once the queue reaches this size so the caller can immediately
    // return a "server busy" error (security.compute_max_queue_size, default
    // 256).
    ComputePool(std::size_t thread_count, std::size_t max_queue_size);
    ~ComputePool();

    ComputePool(const ComputePool&) = delete;
    ComputePool& operator=(const ComputePool&) = delete;

    // Queue a task. Returns false (without enqueueing) if the pool has been
    // shut down or the queue is full.
    bool submit(ComputeTask task);

    // Set the io_context that completion handlers are posted to. If never set
    // (or set to nullptr), completion handlers run inline on the pool worker
    // thread instead.
    void set_completion_io_context(boost::asio::io_context* io);

    // Run `work` on a pool thread, then deliver `completion`. If a completion
    // io_context has been set, `completion` is posted to it (so it runs on the
    // main-thread global strand's context); otherwise `completion` runs inline
    // on the pool worker thread. Returns false if the task was rejected (pool
    // shutting down or queue full).
    template <typename Completion>
    bool submit_with_completion(ComputeTask work, Completion completion);

    // Shutdown the pool. Rejects new submits, lets in-flight (and already
    // queued) tasks finish naturally, and joins all worker threads. Idempotent
    // and also called by the destructor. Per section 3.1 shutdown ordering,
    // the caller MUST shut down the compute pool before destroying the main
    // io_context so that no completion post targets a destroyed io_context.
    void shutdown();

private:
    void workerLoop();

    const std::size_t max_queue_size_;
    std::atomic<boost::asio::io_context*> completion_io_{nullptr};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<ComputeTask> queue_;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

template <typename Completion>
bool ComputePool::submit_with_completion(ComputeTask work, Completion completion) {
    boost::asio::io_context* io = completion_io_.load(std::memory_order_relaxed);
    return submit([io, work = std::move(work),
                   completion = std::move(completion)]() mutable {
        work();
        if (io != nullptr) {
            boost::asio::post(*io,
                [completion = std::move(completion)]() mutable {
                    completion();
                });
        } else {
            // No completion io_context configured: run inline on the pool
            // worker thread (documented behaviour).
            completion();
        }
    });
}

}  // namespace galaxy::core::concurrency
