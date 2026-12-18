// concurrency/timer_scheduler.hpp
//
// Timer scheduling subsystem (server_design.md section 3.1, "Timer
// scheduling").
//
// All framework timers are backed by boost::asio::steady_timer on a caller
// provided boost::asio::io_context, using std::chrono::steady_clock
// (monotonic). The system clock is never used for timer logic; it is only
// used for display / DB timestamps (see utils/platform/platform.hpp).
//
// The scheduler deliberately does NOT depend on the logger module (a sibling
// in galaxy_core) to avoid a circular dependency. When creation is rejected
// because the hard timer limit would be exceeded, startTimer returns 0 and
// the caller is expected to emit the WARNING log.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <boost/asio.hpp>
#include <boost/system/error_code.hpp>

#include "galaxy_export.h"

namespace galaxy::core::concurrency {

// Timer callback signature. The callback receives the id of the timer that
// fired. Callbacks execute on the io_context's execution context; if multiple
// threads run the io_context the caller is responsible for strand
// serialization.
using TimerCallback = std::function<void(std::uint64_t timerId)>;

// Cooperative timer scheduler bound to a single boost::asio::io_context
// (which the caller owns and runs). The scheduler enforces a hard upper
// limit on the number of live timers; creation that would exceed the limit
// fails and returns 0.
//
// Lifetime contract: the caller MUST ensure that no async_wait handler is
// outstanding when the scheduler is destroyed. In practice this means
// stopping (or fully draining) the bound io_context before destroying the
// scheduler. The scheduler holds a reference to the io_context, so the
// io_context must outlive the scheduler as well. Multiple schedulers may
// coexist (e.g. one per io_context); they share no state.
class GALAXY_API TimerScheduler {
public:
    // max_timers defaults to the server.max_timers default of 10000.
    explicit TimerScheduler(boost::asio::io_context& io,
                            std::size_t max_timers = 10000);
    ~TimerScheduler();

    TimerScheduler(const TimerScheduler&) = delete;
    TimerScheduler& operator=(const TimerScheduler&) = delete;

    // Create a timer. Returns the new timer id, or 0 on failure (the live
    // timer count is already at the limit). roomId == -1 means a global timer
    // with no room binding; a valid roomId binds the timer so it can be
    // cancelled in bulk via cancelRoomTimers (the framework auto-cancels
    // room-bound timers on room destruction). ms is the delay / period in
    // milliseconds. When repeat is true the timer re-arms itself after each
    // expiry.
    //
    // NOTE (section 3.2): room-bound timer callbacks MUST verify room
    // liveness before running business logic; do not assume that cancelTimer
    // prevents a callback that was already dispatched from running.
    std::uint64_t startTimer(int roomId, std::int64_t ms, bool repeat,
                             TimerCallback cb);

    // Cancel a single timer. An invalid / unknown id is silently ignored.
    void cancelTimer(std::uint64_t timerId);

    // Cancel every timer whose stored room id equals roomId. Passing -1
    // cancels all global (unbound) timers; the framework calls this with a
    // valid room id on room destruction.
    void cancelRoomTimers(int roomId);

    // Current number of live timers (atomic read, safe from any thread).
    std::size_t timerCount() const;

private:
    struct TimerEntry {
        explicit TimerEntry(boost::asio::io_context& io) : timer(io) {}
        std::uint64_t id = 0;
        int room_id = -1;
        // 64-bit delay/period in ms: a legal annual cron delay (~1 year) or
        // other long delay must not be truncated to 32-bit (problem 3).
        std::int64_t ms = 0;
        bool repeat = false;
        bool cancelled = false;
        TimerCallback callback;
        boost::asio::steady_timer timer;
    };

    // (Re)arm a timer's async_wait. Must be called while holding mutex_.
    void armTimer(const std::shared_ptr<TimerEntry>& entry);
    // async_wait completion handler. ec is checked for operation_aborted
    // (cancelled) before any business logic runs.
    void onExpiry(std::shared_ptr<TimerEntry> entry,
                  const boost::system::error_code& ec);

    boost::asio::io_context& io_;
    const std::size_t max_timers_;
    std::atomic<std::uint64_t> next_id_{1};
    std::atomic<std::size_t> count_{0};
    std::mutex mutex_;
    std::unordered_map<std::uint64_t, std::shared_ptr<TimerEntry>> timers_;
};

}  // namespace galaxy::core::concurrency
