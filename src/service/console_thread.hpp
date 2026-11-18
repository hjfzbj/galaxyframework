// service/console_thread.hpp
//
// Console thread for operations management (section 2.6 of server_design.md).
//
// Section 3.1 thread model: the console thread is a bare thread (no
// io_context) that blocks reading stdin, parses the command text, then posts
// the parsed command to the global strand for execution. It does NOT access
// any framework internal data — it only handles text input and dispatch
// (section 3.1: "only handles text input and dispatch").
//
// Section 2.6 line 316: single-line console input is limited to 1KB; anything
// longer is dropped with a warning to prevent buffer overflow.
//
// The command handler runs on the global strand (posted there by this thread)
// and has full access to the server state. The console thread itself holds
// only a reference to the global strand and the handler callback.
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include <boost/asio.hpp>

#include "concurrency/global_strand_monitor.hpp"
#include "galaxy_export.h"
#include "session.hpp"  // GlobalStrand

namespace galaxy {

// Console thread (section 2.6 / section 3.1). Spawns a dedicated background
// thread that reads stdin lines, enforces the 1KB limit, parses the command
// name + arguments, and posts execution to the global strand.
class GALAXY_API ConsoleThread {
public:
    // Handler invoked on the global strand with the raw command line (already
    // truncated to 1KB). The handler is responsible for parsing and executing.
    // Using a single string (rather than pre-parsed tokens) keeps the console
    // thread free of any command-specific logic (section 3.1: "only handles
    // text input and dispatch").
    using CommandHandler = std::function<void(const std::string&)>;

    // Maximum single-line input length (section 2.6 line 316: 1KB).
    static constexpr std::size_t kMaxInputBytes = 1024;

    ConsoleThread(core::net::GlobalStrand& global_strand,
                  CommandHandler handler,
                  core::concurrency::GlobalStrandMonitor* monitor = nullptr);
    ~ConsoleThread();

    ConsoleThread(const ConsoleThread&) = delete;
    ConsoleThread& operator=(const ConsoleThread&) = delete;
    ConsoleThread(ConsoleThread&&) = delete;
    ConsoleThread& operator=(ConsoleThread&&) = delete;

    // Spawn the background thread. Must be called once.
    void start();

    // Signal the thread to stop and join it. Safe to call multiple times.
    void stop();

private:
    // Thread main loop: polls stdin with a short sleep, enforces the 1KB
    // limit, and posts each valid line to the global strand.
    void run();

    core::net::GlobalStrand& global_strand_;
    CommandHandler handler_;
    // Non-owning. May be nullptr; when set, posts to the global strand are
    // routed through post_to_strand so the backlog monitor counts them
    // (section 3.1).
    core::concurrency::GlobalStrandMonitor* monitor_ = nullptr;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

}  // namespace galaxy
