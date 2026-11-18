// concurrency/io_context_pool.cpp
//
// Implementation of the main worker thread pool (section 3.1).
#include "concurrency/io_context_pool.hpp"

#include <stdexcept>
#include <utility>

#include "log/logger.hpp"

namespace galaxy::core::concurrency {

IoContextPool::IoContextPool(std::size_t thread_count) {
    if (thread_count == 0) {
        throw std::invalid_argument(
            "IoContextPool: thread_count must be >= 1");
    }
    entries_.reserve(thread_count);
    for (std::size_t i = 0; i < thread_count; ++i) {
        Entry e;
        e.io = std::make_unique<boost::asio::io_context>();
        // Keep each io_context running between async operations so the worker
        // thread blocks in run() until stop() resets the guard.
        e.work = std::make_unique<boost::asio::executor_work_guard<
            boost::asio::io_context::executor_type>>(
            e.io->get_executor());
        entries_.push_back(std::move(e));
    }
}

IoContextPool::~IoContextPool() {
    stop();
    wait();
}

void IoContextPool::start() {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) {
        return;  // already running
    }
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        auto& e = entries_[i];
        // The Entry owns the io_context for the pool's lifetime; the thread is
        // joined in wait() before the io_context is destroyed, so the raw
        // pointer captured here stays valid.
        boost::asio::io_context* io = e.io.get();
        e.thread = std::thread([io, i]() {
            try {
                io->run();
            } catch (const std::exception& ex) {
                LOG_ERROR("concurrency")
                    << "io_context pool thread " << i
                    << " terminated with exception: " << ex.what();
            } catch (...) {
                LOG_ERROR("concurrency")
                    << "io_context pool thread " << i
                    << " terminated with unknown exception";
            }
        });
    }
    LOG_INFO("concurrency")
        << "io_context pool started with " << entries_.size() << " thread(s)";
}

void IoContextPool::stop() {
    // Reset the work guards so each run() would return once its queue drains,
    // then force io_context::stop() so run() returns promptly even if a
    // re-posting source (listener accept loop) was not cancelled first. This
    // guarantees the destructor never blocks indefinitely.
    for (auto& e : entries_) {
        if (e.work) {
            e.work.reset();
        }
        if (e.io) {
            e.io->stop();
        }
    }
}

void IoContextPool::wait() {
    for (auto& e : entries_) {
        if (e.thread.joinable()) {
            e.thread.join();
        }
    }
    running_.store(false, std::memory_order_release);
}

boost::asio::io_context& IoContextPool::next_io_context() {
    // Relaxed ordering: the counter only needs to be unique across threads,
    // not ordered with any other memory access. Modulo keeps the index in
    // range; entries_.size() is immutable after construction.
    std::size_t idx = next_.fetch_add(1, std::memory_order_relaxed)
                      % entries_.size();
    return *entries_[idx].io;
}

boost::asio::io_context& IoContextPool::io_context(std::size_t index) const {
    if (index >= entries_.size()) {
        throw std::out_of_range(
            "IoContextPool::io_context: index out of range");
    }
    return *entries_[index].io;
}

std::size_t IoContextPool::size() const noexcept {
    return entries_.size();
}

bool IoContextPool::is_running() const noexcept {
    return running_.load(std::memory_order_acquire);
}

}  // namespace galaxy::core::concurrency
