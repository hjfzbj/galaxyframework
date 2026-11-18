// concurrency/global_strand_monitor.cpp
//
// Implementation of the global strand monitor (server_design.md section 3.1).
#include "concurrency/global_strand_monitor.hpp"

namespace galaxy::core::concurrency {

void GlobalStrandMonitor::on_post() noexcept {
    pending_count_.fetch_add(1, std::memory_order_relaxed);
}

void GlobalStrandMonitor::on_complete() noexcept {
    pending_count_.fetch_sub(1, std::memory_order_relaxed);
}

std::size_t GlobalStrandMonitor::pending_count() const noexcept {
    return pending_count_.load(std::memory_order_relaxed);
}

StrandSampleReport GlobalStrandMonitor::sample_and_report(
    std::int64_t warn_threshold) {
    StrandSampleReport report;
    report.current = pending_count_.load(std::memory_order_relaxed);
    const std::int64_t now_ms = platform::steady_now_ms();

    if (last_sample_time_ms_ != 0) {
        const std::int64_t delta_ms = now_ms - last_sample_time_ms_;
        if (delta_ms > 0) {
            const double delta_count =
                static_cast<double>(report.current) -
                static_cast<double>(last_sample_count_);
            const double seconds = static_cast<double>(delta_ms) / 1000.0;
            report.avg_per_sec = delta_count / seconds;
        }
    }

    report.exceeded =
        (static_cast<std::int64_t>(report.current) > warn_threshold);

    last_sample_time_ms_ = now_ms;
    last_sample_count_ = report.current;
    return report;
}

ScopedTask::ScopedTask(GlobalStrandMonitor& monitor) noexcept
    : monitor_(&monitor) {
    monitor_->on_post();
}

ScopedTask::~ScopedTask() noexcept {
    if (monitor_ != nullptr) {
        monitor_->on_complete();
    }
}

ScopedTask::ScopedTask(ScopedTask&& other) noexcept
    : monitor_(other.monitor_) {
    other.monitor_ = nullptr;
}

ScopedTask& ScopedTask::operator=(ScopedTask&& other) noexcept {
    if (this != &other) {
        if (monitor_ != nullptr) {
            monitor_->on_complete();
        }
        monitor_ = other.monitor_;
        other.monitor_ = nullptr;
    }
    return *this;
}

}  // namespace galaxy::core::concurrency
