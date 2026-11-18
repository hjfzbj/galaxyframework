// concurrency/compute_pool.cpp
//
// Implementation of the compute thread pool (server_design.md section 3.1).
#include "concurrency/compute_pool.hpp"

#include <utility>

namespace galaxy::core::concurrency {

ComputePool::ComputePool(std::size_t thread_count, std::size_t max_queue_size)
    : max_queue_size_(max_queue_size) {
    if (thread_count == 0) {
        thread_count = 1;
    }
    threads_.reserve(thread_count);
    for (std::size_t i = 0; i < thread_count; ++i) {
        threads_.emplace_back([this] { workerLoop(); });
    }
}

ComputePool::~ComputePool() {
    shutdown();
}

bool ComputePool::submit(ComputeTask task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return false;
        }
        if (queue_.size() >= max_queue_size_) {
            return false;  // queue full: caller returns "server busy"
        }
        queue_.push_back(std::move(task));
    }
    cv_.notify_one();
    return true;
}

void ComputePool::set_completion_io_context(boost::asio::io_context* io) {
    completion_io_.store(io, std::memory_order_relaxed);
}

void ComputePool::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return;  // idempotent
        }
        stopping_ = true;
    }
    cv_.notify_all();
    for (auto& t : threads_) {
        if (t.joinable()) {
            t.join();
        }
    }
}

void ComputePool::workerLoop() {
    for (;;) {
        ComputeTask task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_ && queue_.empty()) {
                return;
            }
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        task();
    }
}

}  // namespace galaxy::core::concurrency
