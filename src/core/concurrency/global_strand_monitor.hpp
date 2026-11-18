// concurrency/global_strand_monitor.hpp
//
// Global strand performance monitoring (server_design.md section 3.1,
// "Global strand performance monitoring").
//
// Tracks the number of tasks pending on the global strand via an atomic
// counter incremented on post and decremented on completion. A periodic
// sample (the 10s timer is wired by the caller in step 7) computes the
// average growth rate and reports whether the configured warning threshold
// has been exceeded. The monitor does NOT own the sampling timer.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "galaxy_export.h"
#include "utils/platform/platform.hpp"

namespace galaxy::core::concurrency {

// Result of a single monitoring sample.
struct GALAXY_API StrandSampleReport {
    // Pending task count at the moment of sampling.
    std::size_t current = 0;
    // Average growth (tasks per second) since the previous sample.
    double avg_per_sec = 0.0;
    // True when `current` strictly exceeds the warning threshold.
    bool exceeded = false;
};

class GALAXY_API GlobalStrandMonitor {
public:
    GlobalStrandMonitor() = default;
    ~GlobalStrandMonitor() = default;

    GlobalStrandMonitor(const GlobalStrandMonitor&) = delete;
    GlobalStrandMonitor& operator=(const GlobalStrandMonitor&) = delete;

    // Increment the pending counter. Called by the posting side (e.g. wrapped
    // around a boost::asio::post into the global strand).
    void on_post() noexcept;

    // Decrement the pending counter. Called when a posted task finishes.
    void on_complete() noexcept;

    // Current pending task count (atomic read, any thread).
    std::size_t pending_count() const noexcept;

    // Take a sample. Computes avg_per_sec relative to the previous sample
    // (the first call has no baseline and reports avg_per_sec == 0). Returns
    // the current count, the growth rate, and whether the threshold was
    // exceeded. The caller (step 7) invokes this every 10s and logs a WARNING
    // when exceeded is true.
    //
    // MUST be invoked from a single serialized context (the 10s timer on the
    // global strand); on_post / on_complete are lock-free and may be called
    // from any thread.
    StrandSampleReport sample_and_report(std::int64_t warn_threshold);

private:
    std::atomic<std::size_t> pending_count_{0};
    std::int64_t last_sample_time_ms_ = 0;
    std::size_t last_sample_count_ = 0;
};

// RAII helper that increments the monitor on construction and decrements it on
// destruction, making it easy to wrap a posted handler:
//   boost::asio::post(strand, [task = ScopedTask(monitor)]() { ... });
// The increment happens at construction (i.e. at post time on the caller
// side) and the decrement happens when the handler object is destroyed (i.e.
// after the posted task completes).
class GALAXY_API ScopedTask {
public:
    explicit ScopedTask(GlobalStrandMonitor& monitor) noexcept;
    ~ScopedTask() noexcept;

    ScopedTask(const ScopedTask&) = delete;
    ScopedTask& operator=(const ScopedTask&) = delete;
    ScopedTask(ScopedTask&& other) noexcept;
    ScopedTask& operator=(ScopedTask&& other) noexcept;

private:
    GlobalStrandMonitor* monitor_ = nullptr;
};

// Post `handler` onto `strand`, incrementing the monitor's pending counter at
// post time and decrementing it when the handler completes (section 3.1:
// "increment on post, decrement on completion"). When `monitor` is nullptr the
// call degrades to a plain boost::asio::post with no monitoring overhead, so
// callers that do not have a monitor wired can pass nullptr. This is the
// single integration point for the global-strand backlog monitor — every
// module that posts to the global strand SHOULD route through this helper so
// the pending counter reflects true backlog.
template <typename Strand, typename Handler>
void post_to_strand(GlobalStrandMonitor* monitor, Strand& strand,
                    Handler handler) {
    if (monitor != nullptr) {
        boost::asio::post(strand,
            [task = ScopedTask(*monitor),
             handler = std::move(handler)]() mutable {
                handler();
            });
    } else {
        boost::asio::post(strand, std::move(handler));
    }
}

}  // namespace galaxy::core::concurrency
