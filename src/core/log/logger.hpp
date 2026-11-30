// log/logger.hpp
//
// Async logger with a dedicated log thread and a lock-free MPSC queue
// (section 7 of server_design.md).
//
// Design highlights (all mandated by the spec):
//  * A single dedicated log thread (`log_io`) runs an exclusive
//    boost::asio::io_context (section 3.1 thread model: the log thread owns
//    its own io_context). The drain/flush cadence is driven by a
//    steady_timer on that io_context; producers wake it immediately by
//    posting a drain task. The thread is started/stopped by the caller via
//    start()/stop(); this is library code only.
//  * Producers enqueue via a lock-free MPSC intrusive linked list, so the log
//    API is safe to call from ANY thread (main pool, compute pool, db thread,
//    console thread) without blocking.
//  * The Logger owns line formatting: timestamp, level, module, thread id are
//    prepended by the framework; business code passes only the message body.
//  * A global level filter drops records below `global_level` at enqueue time.
//  * `logging.enabled=false` drops everything; the log thread is not started
//    and no file is created.
//
// Sensitive-data constraint (section 7): the caller is responsible for not
// passing password hashes, plaintext passwords, full tokens or sensitive
// business data into the log API. The framework does not redact.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/steady_timer.hpp>

#include "galaxy_export.h"
#include "log/log_sink.hpp"

namespace galaxy::core::log {

// Log level enum (section 7: 0=DEBUG, 1=INFO, 2=WARN, 3=ERROR, 4=FATAL).
enum class Level : int {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3,
    Fatal = 4,
};

// Parse a level string ("DEBUG".."FATAL") into the enum. Returns false on
// unknown strings.
GALAXY_API bool parse_level(const std::string& s, Level& out);

// Logger configuration (mirrors the `logging` section of the config schema).
struct LoggerConfig {
    bool enabled = true;
    Level global_level = Level::Info;
    struct Console {
        bool enabled = true;
        bool color = true;
    } console;
    FileSinkConfig file;
};

// One enqueued log record. The node forms the intrusive MPSC queue.
struct LogRecord {
    std::atomic<LogRecord*> next{nullptr};
    Level level;
    std::string module;
    std::string message;
    int64_t timestamp_ms = 0;      // wall-clock ms, for the timestamp prefix
    uint64_t thread_id = 0;        // producer thread id, for the [thread N] field
};

// The async logger. Obtain the global instance via logger().
class GALAXY_API Logger {
public:
    Logger();
    ~Logger();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    // Configure (without starting) from a LoggerConfig. Idempotent. When
    // cfg.enabled is false the log thread is never started and all log()
    // calls drop. Re-configuration after start() is not supported; stop()
    // first.
    void configure(const LoggerConfig& cfg);

    // Start the dedicated log thread running its own io_context. No-op if
    // disabled or already running.
    void start();
    // Stop the log thread, drain the queue, flush sinks, join. Idempotent.
    void stop();

    // Runtime-reloadable settings (section 7): log level and console toggle
    // can be switched at runtime; file backend settings require restart.
    void set_global_level(Level l);
    void set_console_enabled(bool enabled);

    // Block until every record enqueued so far has been written to all sinks
    // and flushed. Bounded wait (500 ms) — never hangs a caller even if the
    // log thread is stuck. Used by the bootstrap before printing the startup
    // summary banner, so the banner cannot appear ABOVE still-queued log
    // lines (the banner is printed directly, while log lines travel through
    // the async queue).
    void sync();

    // Enqueue a record. Safe from any thread; non-blocking. Drops the record
    // (no allocation) if the logger is disabled or the level is filtered.
    void log(Level level, const std::string& module, const std::string& message);

    // Convenience matching the IGalaxyService::log(int, string) signature.
    void log(int level_int, const std::string& message);

    // Section 7 FATAL termination: drains pending records (ensuring the FATAL
    // record just enqueued is written), flushes all sinks, then calls
    // std::abort(). Called by the LogStream destructor for FATAL level.
    [[noreturn]] void fatal_abort();

private:
    // Lock-free MPSC queue (Vyukov-style): producers push onto head_ (atomic),
    // the consumer drains from tail_ (owned). A sentinel node anchors the list
    // so producers never touch the consumer's pointer during enqueue.
    void enqueue(LogRecord* rec);
    // Drain all pending records, write+delete them, and flush sinks. Runs on
    // the log io_context. Returns the number of records consumed.
    std::size_t drain_once();
    // Re-arming steady_timer handler that drains and reschedules itself.
    void on_drain_timer(const boost::system::error_code& ec);
    // Final drain performed on stop(), after the io_context has stopped, on
    // the caller thread. Frees any leftover nodes.
    void final_drain();

    std::atomic<bool> configured_{false};
    std::atomic<bool> enabled_{false};
    std::atomic<Level> global_level_{Level::Info};
    std::atomic<bool> running_{false};

    // MPSC queue state.
    alignas(64) std::atomic<LogRecord*> head_{nullptr};
    LogRecord* tail_;            // consumer-owned; only touched by log thread
    LogRecord sentinel_;         // stable sentinel node

    // Sinks are touched only by the log thread after start(); constructed in
    // start(). Guarded by sinks_mutex_ for set_console_enabled() reloads.
    std::mutex sinks_mutex_;
    std::vector<LogSinkPtr> sinks_;
    bool console_enabled_ = true;
    bool console_color_ = true;
    FileSinkConfig file_cfg_;

    // The dedicated log io_context (section 3.1: log_io runs its own
    // io_context) and a steady_timer driving periodic drain/flush. Producers
    // post an immediate drain via io_.post() to wake the loop. A work guard
    // keeps the io_context running between timer fires so the periodic flush
    // cadence is maintained.
    boost::asio::io_context io_;
    std::unique_ptr<boost::asio::executor_work_guard<
        boost::asio::io_context::executor_type>> work_;
    boost::asio::steady_timer drain_timer_;
    std::thread thread_;
    int64_t flush_interval_ms_ = 3000;
    int64_t last_flush_ms_ = 0;
    std::atomic<bool> stopping_{false};

    // Format a record into the canonical line:
    //   YYYY-MM-DD HH:MM:SS.mmm [LEVEL] [module] [thread N] message
    static std::string format(const LogRecord& rec);

    // The free function would_log() reads the private enabled_/global_level_
    // atomics to keep the disabled log path allocation-free.
    friend GALAXY_API bool would_log(Level level);
};

// Global singleton accessor. Safe to call before configure(); calls then drop.
GALAXY_API Logger& logger();

}  // namespace galaxy::core::log

// ---------------------------------------------------------------------------
// Streaming macros (section 7: "provide streaming macros (LOG_INFO etc.)").
//
// Usage:  LOG_INFO("net") << "player " << id << " connected";
//
// The macro builds a temporary ostringstream, and on destruction enqueues the
// built string into the global logger. The build is skipped entirely when the
// logger is disabled or the level is filtered, keeping the disabled path cheap.
// ---------------------------------------------------------------------------
#include <sstream>  // IWYU pragma: keep (needed by the macros below)

namespace galaxy::core::log {

// RAII helper that enqueues on destruction. Lives in the header so the macro
// expands inline at the call site.
class LogStream {
public:
    LogStream(Level level, const char* module)
        : level_(level), module_(module) {}
    ~LogStream() {
        // Build the string and enqueue. Even if filtered mid-stream, log()
        // re-checks; the cheap path avoids the ostringstream allocation only
        // when filtered at macro entry (see LOG_* macros).
        logger().log(level_, module_, stream_.str());
        // Section 7: FATAL triggers process termination after the record is
        // flushed. fatal_abort() does not return.
        if (level_ == Level::Fatal) {
            logger().fatal_abort();
        }
    }
    LogStream(const LogStream&) = delete;
    LogStream& operator=(const LogStream&) = delete;
    template <typename T>
    LogStream& operator<<(const T& v) { stream_ << v; return *this; }
private:
    Level level_;
    const char* module_;
    std::ostringstream stream_;
};

// Cheap pre-check: returns true if a record at `level` would be dropped.
// Inlined so the macro can skip allocating the LogStream entirely.
GALAXY_API bool would_log(Level level);

}  // namespace galaxy::core::log

#define GALAXY_LOG_STREAM(level, module) \
    if (::galaxy::core::log::would_log(level)) \
        ::galaxy::core::log::LogStream(level, module)

#define LOG_DEBUG(module) GALAXY_LOG_STREAM(::galaxy::core::log::Level::Debug,   module)
#define LOG_INFO(module)  GALAXY_LOG_STREAM(::galaxy::core::log::Level::Info,    module)
#define LOG_WARN(module)  GALAXY_LOG_STREAM(::galaxy::core::log::Level::Warn,    module)
#define LOG_ERROR(module) GALAXY_LOG_STREAM(::galaxy::core::log::Level::Error,   module)
#define LOG_FATAL(module) GALAXY_LOG_STREAM(::galaxy::core::log::Level::Fatal,   module)
