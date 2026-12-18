// concurrency/timer_scheduler.cpp
//
// Implementation of the timer scheduler (server_design.md section 3.1).
#include "concurrency/timer_scheduler.hpp"

#include <chrono>
#include <utility>

namespace galaxy::core::concurrency {

TimerScheduler::TimerScheduler(boost::asio::io_context& io,
                               std::size_t max_timers)
    : io_(io), max_timers_(max_timers) {}

TimerScheduler::~TimerScheduler() {
    // Best-effort cleanup. The caller must have stopped / drained the
    // io_context so no async_wait handler runs after this point; see the
    // lifetime contract in the header.
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& kv : timers_) {
        kv.second->cancelled = true;
        // cancel() may surface a benign error (e.g. no async_wait pending);
        // it is ignored. Under BOOST_ASIO_NO_EXCEPTIONS the throwing cancel()
        // is a no-op on error, which is acceptable here.
        kv.second->timer.cancel();
    }
    timers_.clear();
    count_.store(0, std::memory_order_relaxed);
}

std::uint64_t TimerScheduler::startTimer(int roomId, std::int64_t ms,
                                         bool repeat, TimerCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (count_.load(std::memory_order_relaxed) >= max_timers_) {
        // Limit reached: reject creation. The caller logs the WARNING.
        return 0;
    }
    const std::uint64_t id = next_id_.fetch_add(1, std::memory_order_relaxed);
    auto entry = std::make_shared<TimerEntry>(io_);
    entry->id = id;
    entry->room_id = roomId;
    entry->ms = ms;
    entry->repeat = repeat;
    entry->callback = std::move(cb);
    timers_[id] = entry;
    count_.store(timers_.size(), std::memory_order_relaxed);
    armTimer(entry);
    return id;
}

void TimerScheduler::cancelTimer(std::uint64_t timerId) {
    if (timerId == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = timers_.find(timerId);
    if (it == timers_.end()) {
        return;  // invalid / unknown id: silently ignored
    }
    it->second->cancelled = true;
    it->second->timer.cancel();
    timers_.erase(it);
    count_.store(timers_.size(), std::memory_order_relaxed);
}

void TimerScheduler::cancelRoomTimers(int roomId) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = timers_.begin(); it != timers_.end();) {
        if (it->second->room_id == roomId) {
            it->second->cancelled = true;
            it->second->timer.cancel();
            it = timers_.erase(it);
        } else {
            ++it;
        }
    }
    count_.store(timers_.size(), std::memory_order_relaxed);
}

std::size_t TimerScheduler::timerCount() const {
    return count_.load(std::memory_order_relaxed);
}

void TimerScheduler::armTimer(const std::shared_ptr<TimerEntry>& entry) {
    entry->timer.expires_after(std::chrono::milliseconds(entry->ms));

    // Capture a shared_ptr copy so the entry outlives the map slot (a
    // concurrent cancelTimer erases the slot but the in-flight handler keeps
    // the entry alive until it runs with operation_aborted).
    std::shared_ptr<TimerEntry> captured = entry;
    entry->timer.async_wait(
        [this, captured](const boost::system::error_code& ec) {
            onExpiry(captured, ec);
        });
}

void TimerScheduler::onExpiry(std::shared_ptr<TimerEntry> entry,
                              const boost::system::error_code& ec) {
    if (ec == boost::asio::error::operation_aborted) {
        return;  // timer was cancelled
    }
    if (entry->cancelled) {
        return;
    }
    // Dispatch the user callback without holding the lock: the callback may
    // itself call startTimer / cancelTimer, which would otherwise deadlock.
    if (entry->callback) {
        entry->callback(entry->id);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (entry->cancelled) {
        return;  // cancelled while the callback was running
    }
    auto it = timers_.find(entry->id);
    if (it == timers_.end()) {
        return;  // already removed
    }
    if (entry->repeat) {
        armTimer(entry);
    } else {
        timers_.erase(it);
        count_.store(timers_.size(), std::memory_order_relaxed);
    }
}

}  // namespace galaxy::core::concurrency
