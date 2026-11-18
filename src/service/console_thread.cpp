// service/console_thread.cpp
//
// Implementation of the console thread (section 2.6 / section 3.1 of
// server_design.md).
//
// The thread polls stdin via platform::read_console_line_nonblocking (which
// returns immediately when no input is ready) with a short sleep between
// polls so the stopping_ flag is checked promptly. When a full line is
// available, it is length-checked against the 1KB limit (section 2.6 line
// 316) and posted to the global strand for execution.
//
// On shutdown the main thread calls stop(); the polling loop notices
// stopping_==true within the poll interval and the thread joins cleanly.
// For the `shutdown` command, the handler (on the global strand) calls
// begin_shutdown which eventually tears everything down; the console thread
// is stopped as part of the shutdown sequence (before io_pool destruction).

#include "console_thread.hpp"

#include <chrono>
#include <cstring>
#include <utility>

#include "log/logger.hpp"
#include "utils/platform/platform.hpp"

namespace galaxy {

using core::net::GlobalStrand;
using core::platform::read_console_line_nonblocking;

// Poll interval for the non-blocking stdin reader. Short enough to feel
// responsive, long enough to avoid busy-spinning.
static constexpr auto kPollInterval = std::chrono::milliseconds(100);

ConsoleThread::ConsoleThread(GlobalStrand& global_strand,
                             CommandHandler handler,
                             core::concurrency::GlobalStrandMonitor* monitor)
    : global_strand_(global_strand)
    , handler_(std::move(handler))
    , monitor_(monitor) {
}

ConsoleThread::~ConsoleThread() {
    stop();
}

void ConsoleThread::start() {
    if (thread_.joinable()) return;  // already started
    stopping_.store(false, std::memory_order_release);
    thread_ = std::thread([this]() { run(); });
    LOG_INFO("console") << "console thread started";
}

void ConsoleThread::stop() {
    if (!thread_.joinable()) return;
    stopping_.store(true, std::memory_order_release);
    thread_.join();
    LOG_INFO("console") << "console thread stopped";
}

void ConsoleThread::run() {
    std::string line;
    while (!stopping_.load(std::memory_order_acquire)) {
        line.clear();
        if (!read_console_line_nonblocking(line)) {
            // No input ready; sleep briefly and re-check the stopping flag.
            std::this_thread::sleep_for(kPollInterval);
            continue;
        }

        // Section 2.6 line 316: enforce the 1KB single-line input limit.
        if (line.size() > kMaxInputBytes) {
            LOG_WARN("console") << "input exceeded " << kMaxInputBytes
                                << " bytes, dropped";
            continue;
        }

        // Skip empty lines and line-comments (#).
        if (line.empty() || line[0] == '#') continue;

        // Trim trailing CR (Windows CRLF safety; the platform helper already
        // strips LF, but CR may remain in some edge cases).
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) continue;

        // Post the raw command line to the global strand for parsing and
        // execution (section 3.1). Routed through post_to_strand so the
        // backlog monitor counts the post (section 3.1).
        const std::string cmd = line;  // copy for the async capture
        core::concurrency::post_to_strand(monitor_, global_strand_,
            [this, cmd]() {
                if (handler_) handler_(cmd);
            });
    }
}

}  // namespace galaxy
