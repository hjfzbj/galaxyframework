// utils/hook_timer.hpp
//
// Framework-wide hook duration monitoring (section 3.1 of server_design.md).
// Section 3.1 mandates that the framework record the duration of EVERY hook
// invocation (including message-processing callbacks) and log a WARNING when a
// hook exceeds 10ms, an ERROR when it exceeds 50ms, and increment a
// "slow-hook" counter on ERROR for ops triage.
//
// Two usage modes are supported:
//
// 1. RAII HookTimer (legacy, retained for compatibility): construct a
//    HookTimer immediately before calling a host hook; the destructor records
//    the elapsed time and emits the log/counter updates.
//
//      HookTimer timer("service", "onPlayerLoaded", player_id);
//      host->onPlayerLoaded(ctx, player_id, data);
//
// 2. invoke_hook() template (PREFERRED for all new code): wraps the hook call
//    so the timing is automatic and cannot be forgotten. This is the single
//    entry point the framework uses for ALL host-hook dispatch — adding a new
//    hook only requires routing the call through invoke_hook() to inherit the
//    section 3.1 monitoring, eliminating the "forgot to bind HookTimer" class
//    of bugs.
//
//      return invoke_hook("service", "onPlayerLoaded", player_id,
//                         [&] { return host->onPlayerLoaded(ctx, pid, data); });
//
//    A custom-threshold overload exists for hooks with stricter §6.3 limits
//    (onBeforeMessage: 5ms WARN / 10ms ERROR). The slow-hook counter is always
//    fed at >50ms regardless of the custom thresholds, so §3.1's aggregate
//    monitoring covers every hook uniformly.
//
// The slow-hook counter is a single global atomic, exposed for stats/metrics.
// It is a best-effort aggregate across all strands, not a per-hook breakdown.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <type_traits>  // std::invoke_result_t
#include <utility>

#include "log/logger.hpp"

namespace galaxy::core::utils {

// Section 3.1 general hook thresholds (microseconds).
constexpr int64_t kHookWarnUs = 10000;   // 10ms
constexpr int64_t kHookErrorUs = 50000;  // 50ms

// Global slow-hook counter (section 3.1): incremented each time ANY hook
// exceeds kHookErrorUs (50ms). Read via slow_hook_counter() for stats/metrics.
inline std::atomic<uint64_t>& slow_hook_counter() {
    static std::atomic<uint64_t> count{0};
    return count;
}

// RAII hook duration timer. The constructor snapshots steady_clock; the
// destructor computes the elapsed microseconds and logs at the section 3.1
// thresholds, incrementing the slow-hook counter on ERROR (>50ms).
//
// `log_tag` is the logger category to use (e.g. "service", "account").
// `hook_name` is a short label for the log line (e.g. "onAfterMessage").
// `player_id` and `msg_id` are optional context included in the log line.
class HookTimer {
public:
    HookTimer(const char* log_tag, const char* hook_name,
              int64_t player_id = 0, uint16_t msg_id = 0)
        : log_tag_(log_tag), hook_name_(hook_name), player_id_(player_id),
          msg_id_(msg_id), start_(std::chrono::steady_clock::now()) {}

    ~HookTimer() {
        const int64_t elapsed_us =
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start_).count();
        log_elapsed(elapsed_us, kHookWarnUs, kHookErrorUs);
    }

    HookTimer(const HookTimer&) = delete;
    HookTimer& operator=(const HookTimer&) = delete;
    HookTimer(HookTimer&&) = delete;
    HookTimer& operator=(HookTimer&&) = delete;

private:
    // Shared log+counter logic used by both the RAII destructor and
    // invoke_hook(). `warn_us`/`err_us` are the caller-specific thresholds
    // (section 3.1 defaults or section 6.3 stricter values). The slow-hook
    // counter is ALWAYS fed at >kHookErrorUs so §3.1's aggregate metric covers
    // every hook uniformly, regardless of the per-hook log thresholds.
    void log_elapsed(int64_t elapsed_us, int64_t warn_us, int64_t err_us) {
        if (elapsed_us > err_us) {
            if (elapsed_us > kHookErrorUs) {
                slow_hook_counter().fetch_add(1, std::memory_order_relaxed);
            }
            LOG_ERROR(log_tag_) << "hook " << hook_name_
                                << " (player=" << player_id_
                                << " msg=0x" << std::hex
                                << static_cast<int>(msg_id_) << std::dec
                                << ") took " << elapsed_us
                                << "us (>" << (err_us / 1000) << "ms)";
        } else if (elapsed_us > warn_us) {
            LOG_WARN(log_tag_) << "hook " << hook_name_
                               << " (player=" << player_id_
                               << " msg=0x" << std::hex
                               << static_cast<int>(msg_id_) << std::dec
                               << ") took " << elapsed_us
                               << "us (>" << (warn_us / 1000) << "ms)";
        }
    }

    const char* log_tag_;
    const char* hook_name_;
    int64_t player_id_;
    uint16_t msg_id_;
    std::chrono::steady_clock::time_point start_;
};

// invoke_hook(): the PREFERRED single entry point for all host-hook dispatch.
// Wraps the hook call so section 3.1 duration monitoring is automatic and
// cannot be forgotten. Adding a new hook only requires routing the call through
// invoke_hook() — no separate HookTimer binding step.
//
// `fn` is a lambda/functor that performs the actual hook call and returns the
// hook's result (which invoke_hook forwards back to the caller). The timing
// covers only the hook invocation itself, not the lambda capture/setup.
//
// Two overloads:
//   * Default thresholds (§3.1: 10ms WARN / 50ms ERROR).
//   * Custom thresholds (for §6.3 onBeforeMessage: 5ms WARN / 10ms ERROR).
//     The slow-hook counter is always fed at >50ms in both overloads.

template <typename Fn>
auto invoke_hook(const char* log_tag, const char* hook_name, int64_t player_id,
                 Fn&& fn)
    -> std::invoke_result_t<Fn&&> {
    HookTimer timer(log_tag, hook_name, player_id);
    return std::forward<Fn>(fn)();
}

// Custom-threshold overload (section 6.3 onBeforeMessage uses 5ms/10ms).
// `warn_us`/`err_us` override the default §3.1 thresholds for LOG purposes;
// the slow-hook counter is still fed at >kHookErrorUs for §3.1 aggregation.
// `msg_id` is included in the log line (section 6.3 requires "msg id + elapsed").
template <typename Fn>
auto invoke_hook(const char* log_tag, const char* hook_name, int64_t player_id,
                 int64_t warn_us, int64_t err_us, uint16_t msg_id, Fn&& fn)
    -> std::invoke_result_t<Fn&&> {
    const auto start = std::chrono::steady_clock::now();
    auto result = std::forward<Fn>(fn)();
    const auto elapsed_us =
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    if (elapsed_us > err_us) {
        if (elapsed_us > kHookErrorUs) {
            slow_hook_counter().fetch_add(1, std::memory_order_relaxed);
        }
        LOG_ERROR(log_tag) << "hook " << hook_name
                           << " (player=" << player_id
                           << " msg=0x" << std::hex
                           << static_cast<int>(msg_id) << std::dec
                           << ") took " << elapsed_us
                           << "us (>" << (err_us / 1000) << "ms)";
    } else if (elapsed_us > warn_us) {
        LOG_WARN(log_tag) << "hook " << hook_name
                          << " (player=" << player_id
                          << " msg=0x" << std::hex
                          << static_cast<int>(msg_id) << std::dec
                          << ") took " << elapsed_us
                          << "us (>" << (warn_us / 1000) << "ms)";
    }
    return result;
}

}  // namespace galaxy::core::utils
