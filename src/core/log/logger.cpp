// log/logger.cpp
//
// Async logger implementation: lock-free MPSC queue, dedicated log thread
// running its own boost::asio::io_context (section 3.1 thread model), with a
// steady_timer driving periodic drain/flush. Producers wake the loop
// immediately by posting a drain task to the io_context.
#include "log/logger.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <future>
#include <utility>

namespace galaxy::core::log {

namespace {

// File-scope single instance storage. Constructed on first access, destroyed
// at program exit. The logger is usable before configure() (drops records).
Logger& instance() {
    static Logger g;
    return g;
}

const char* level_tag(Level l) {
    switch (l) {
        case Level::Debug: return "DEBUG";
        case Level::Info:  return "INFO";
        case Level::Warn:  return "WARN";
        case Level::Error: return "ERROR";
        case Level::Fatal: return "FATAL";
    }
    return "UNKNOWN";
}

}  // namespace

bool parse_level(const std::string& s, Level& out) {
    if (s == "DEBUG") { out = Level::Debug; return true; }
    if (s == "INFO")  { out = Level::Info;  return true; }
    if (s == "WARN")  { out = Level::Warn;  return true; }
    if (s == "ERROR") { out = Level::Error; return true; }
    if (s == "FATAL") { out = Level::Fatal; return true; }
    return false;
}

Logger::Logger()
    : drain_timer_(io_) {
    // Initialise the Vyukov MPSC queue with a sentinel node. head_ points at
    // the sentinel; tail_ is owned by the consumer and starts at the sentinel.
    sentinel_.next.store(nullptr, std::memory_order_relaxed);
    head_.store(&sentinel_, std::memory_order_relaxed);
    tail_ = &sentinel_;
}

Logger::~Logger() {
    stop();
}

void Logger::configure(const LoggerConfig& cfg) {
    // Reconfiguration after start is not supported.
    if (running_.load(std::memory_order_acquire)) {
        return;
    }
    enabled_.store(cfg.enabled, std::memory_order_relaxed);
    global_level_.store(cfg.global_level, std::memory_order_relaxed);
    console_enabled_ = cfg.console.enabled;
    console_color_ = cfg.console.color;
    file_cfg_ = cfg.file;
    flush_interval_ms_ = (cfg.file.flush_interval_sec > 0)
        ? static_cast<int64_t>(cfg.file.flush_interval_sec) * 1000 : 3000;
    configured_.store(true, std::memory_order_release);
}

void Logger::start() {
    if (running_.exchange(true) == true) return;  // already running
    if (!enabled_.load(std::memory_order_relaxed)) {
        // logging.enabled=false: do not start the thread, do not create files.
        running_.store(false, std::memory_order_relaxed);
        return;
    }

    // Build sinks here (on the calling thread, before the log thread reads them).
    // File sink FIRST: if the console sink ever blocks (e.g. a stalled pipe
    // consumer applying back-pressure), the file sink has already received
    // every record up to that point.
    sinks_.clear();
    if (file_cfg_.enabled) {
        if (auto s = make_file_sink(file_cfg_)) {
            sinks_.push_back(std::move(s));
        }
    }
    if (console_enabled_) {
        if (auto s = make_console_sink(console_color_)) {
            sinks_.push_back(std::move(s));
        }
    }

    stopping_.store(false, std::memory_order_relaxed);
    last_flush_ms_ = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    // Keep the io_context running even when there is no pending work, so the
    // periodic flush timer keeps firing. Reset before launching the thread.
    work_ = std::make_unique<boost::asio::executor_work_guard<
        boost::asio::io_context::executor_type>>(
            boost::asio::make_work_guard(io_));

    // Arm the first periodic drain timer. Subsequent re-arms happen in
    // on_drain_timer().
    drain_timer_.expires_after(std::chrono::milliseconds(flush_interval_ms_));
    drain_timer_.async_wait(
        [this](const boost::system::error_code& ec) { on_drain_timer(ec); });

    thread_ = std::thread([this] { io_.run(); });
}

void Logger::stop() {
    if (!running_.load(std::memory_order_acquire)) return;
    stopping_.store(true, std::memory_order_release);

    // Drop the work guard so io_.run() returns once pending handlers finish.
    work_.reset();
    // Cancel the pending async_wait so the io_context wakes immediately.
    drain_timer_.cancel();
    if (thread_.joinable()) {
        thread_.join();
    }

    // After the io_context has stopped and the thread is joined, the caller
    // thread is the sole consumer of the MPSC queue. Drain anything enqueued
    // during shutdown so no record is lost and no node leaks.
    final_drain();

    {
        std::lock_guard<std::mutex> lk(sinks_mutex_);
        for (auto& s : sinks_) {
            if (s) s->flush();
        }
    }
    running_.store(false, std::memory_order_release);
}

void Logger::set_global_level(Level l) {
    global_level_.store(l, std::memory_order_relaxed);
}

void Logger::sync() {
    // Mirror of fatal_abort()'s wait path, without the abort: post a
    // drain+flush task to the log thread and wait (bounded) for completion.
    // When the log thread is not running there is nothing queued.
    if (!running_.load(std::memory_order_acquire)) {
        return;
    }
    auto prom = std::make_shared<std::promise<void>>();
    auto fut = prom->get_future();
    boost::asio::post(io_, [this, prom]() {
        drain_once();
        {
            std::lock_guard<std::mutex> lk(sinks_mutex_);
            for (auto& s : sinks_) {
                if (s) s->flush();
            }
        }
        prom->set_value();
    });
    fut.wait_for(std::chrono::milliseconds(500));
}

void Logger::set_console_enabled(bool enabled) {
    // Section 7: when logging is globally disabled (logging.enabled=false),
    // start() deliberately skips creating ANY sink. A runtime `reload` must
    // not resurrect one: without this guard, `reload` with
    // logging.enabled=false but logging.file.enabled=true would rebuild the
    // sink list and make_file_sink() would open/create the log file,
    // contradicting the documented "no log file is created when disabled".
    // (No records would be written -- would_log() still returns false -- but
    // the file would exist, which is the visible inconsistency.)
    if (!enabled_.load(std::memory_order_relaxed)) return;
    // Runtime toggle of the console sink. The file backend requires restart.
    // The simplest correct behaviour is to rebuild the whole sink list from
    // the stored config (the LogSink interface does not expose identity, so
    // we cannot surgically remove just the console sink).
    std::lock_guard<std::mutex> lk(sinks_mutex_);
    console_enabled_ = enabled;
    std::vector<LogSinkPtr> rebuilt;
    if (file_cfg_.enabled) {
        if (auto s = make_file_sink(file_cfg_)) {
            rebuilt.push_back(std::move(s));
        }
    }
    if (console_enabled_) {
        if (auto s = make_console_sink(console_color_)) {
            rebuilt.push_back(std::move(s));
        }
    }
    // Flush the old sinks before replacing them so buffered data is not lost.
    for (auto& s : sinks_) {
        if (s) s->flush();
    }
    sinks_ = std::move(rebuilt);
}

bool would_log(Level level) {
    Logger& lg = logger();
    if (!lg.enabled_.load(std::memory_order_relaxed)) return false;
    return static_cast<int>(level) >= static_cast<int>(lg.global_level_.load(std::memory_order_relaxed));
}

void Logger::log(Level level, const std::string& module, const std::string& message) {
    if (!would_log(level)) return;
    // If the log thread is not running (before start() or after stop()), drop
    // the record without touching the shared MPSC queue. This keeps the queue
    // invariant intact and avoids unbounded growth in the non-running window.
    if (!running_.load(std::memory_order_acquire)) {
        return;
    }

    // Allocate the record on the heap; ownership transfers to the log thread
    // which deletes it after writing.
    LogRecord* rec = new LogRecord();
    rec->level = level;
    rec->module = module;
    rec->message = message;
    rec->timestamp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    rec->thread_id = static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));

    // Mark the end of the list for this new node.
    rec->next.store(nullptr, std::memory_order_relaxed);

    enqueue(rec);
    // Wake the log io_context immediately by posting a drain task. The post
    // is non-blocking; if the io_context is busy the handler queues behind
    // pending work. This bounds drain latency to one event-loop turn instead
    // of the full flush interval. The periodic steady_timer handles flushing
    // for the idle case; no per-record timer re-arm is needed here.
    boost::asio::post(io_, [this]() { drain_once(); });
}

void Logger::log(int level_int, const std::string& message) {
    if (level_int < 0 || level_int > 4) return;
    log(static_cast<Level>(level_int), "api", message);
}

void Logger::fatal_abort() {
    // Section 7: FATAL flushes all sinks and terminates the process.
    //
    // When the log thread is running, we post a drain+flush task to it and
    // wait for completion (with a timeout). This keeps all MPSC queue access
    // on the single consumer thread, avoiding data races on tail_. The
    // timeout prevents hanging if the log thread is stuck.
    //
    // When the log thread is not running (before start() or after stop()),
    // final_drain() is safe — the caller is the sole consumer.
    if (running_.load(std::memory_order_acquire)) {
        auto prom = std::make_shared<std::promise<void>>();
        auto fut = prom->get_future();
        boost::asio::post(io_, [this, prom]() {
            drain_once();
            {
                std::lock_guard<std::mutex> lk(sinks_mutex_);
                for (auto& s : sinks_) {
                    if (s) s->flush();
                }
            }
            prom->set_value();
        });
        // Wait up to 500ms for the drain to complete. If the log thread is
        // stuck, proceed to abort anyway — the process must terminate.
        if (fut.wait_for(std::chrono::milliseconds(500)) !=
            std::future_status::ready) {
            std::fputs("FATAL: log drain timed out, aborting\n", stderr);
        }
    } else {
        // Logger not running: drain synchronously (safe, no other consumer).
        final_drain();
        {
            std::lock_guard<std::mutex> lk(sinks_mutex_);
            for (auto& s : sinks_) {
                if (s) s->flush();
            }
        }
    }
    std::abort();
}

void Logger::enqueue(LogRecord* rec) {
    // Vyukov MPSC enqueue: atomically swap head_ to rec, then link the
    // previous head's next to rec. The consumer reads via tail_->next.
    LogRecord* prev = head_.exchange(rec, std::memory_order_acq_rel);
    prev->next.store(rec, std::memory_order_release);
}

std::size_t Logger::drain_once() {
    // Drain all currently-pending records. Runs on the log io_context (single
    // consumer thread), so tail_ is accessed without synchronization.
    std::size_t drained = 0;
    while (true) {
        // The consumer owns tail_. Read tail_->next to see if a producer
        // linked a new node.
        LogRecord* next = tail_->next.load(std::memory_order_acquire);
        if (next == nullptr) break;  // queue empty

        // The node `next` holds the record to process. We advance tail_ to
        // `next` (making it the new anchor) and delete the PREVIOUS tail_
        // (never the current one, since tail_->next is read next iteration).
        // The sentinel is never deleted.
        LogRecord* old_tail = tail_;
        tail_ = next;

        // Format and write using the data in `next` (the new tail). The
        // record payload lives in the node that was just linked.
        std::string line = format(*next);
        {
            std::lock_guard<std::mutex> lk(sinks_mutex_);
            for (auto& s : sinks_) {
                if (s) s->write(line);
            }
        }
        // Delete the previous tail (it is no longer referenced). Skip the
        // sentinel, which is a stable member.
        if (old_tail != &sentinel_) {
            delete old_tail;
        }
        ++drained;
    }

    // Periodic flush: flush when records were drained, or at least every
    // flush_interval_ms_. The steady_timer-driven on_drain_timer() also
    // flushes on its cadence, but flushing here too keeps bursty traffic
    // from holding buffered data unnecessarily.
    if (drained > 0) {
        int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if ((now_ms - last_flush_ms_) >= flush_interval_ms_) {
            std::lock_guard<std::mutex> lk(sinks_mutex_);
            for (auto& s : sinks_) {
                if (s) s->flush();
            }
            last_flush_ms_ = now_ms;
        }
    }
    return drained;
}

void Logger::on_drain_timer(const boost::system::error_code& ec) {
    if (ec == boost::asio::error::operation_aborted) {
        // Timer cancelled during stop(). Do not reschedule.
        return;
    }
    // Drain pending records and flush on the cadence regardless of whether
    // anything was drained (so periodic flush still happens for the file sink).
    drain_once();
    {
        int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if ((now_ms - last_flush_ms_) >= flush_interval_ms_) {
            std::lock_guard<std::mutex> lk(sinks_mutex_);
            for (auto& s : sinks_) {
                if (s) s->flush();
            }
            last_flush_ms_ = now_ms;
        }
    }

    // Reschedule the periodic timer unless we are shutting down.
    if (!stopping_.load(std::memory_order_acquire)) {
        drain_timer_.expires_after(std::chrono::milliseconds(flush_interval_ms_));
        drain_timer_.async_wait(
            [this](const boost::system::error_code& e) { on_drain_timer(e); });
    }
}

void Logger::final_drain() {
    // Called on the caller thread after io_.run() has returned and the log
    // thread is joined. The caller is now the sole consumer of the MPSC
    // queue, so tail_ access is safe without synchronization.
    while (true) {
        LogRecord* next = tail_->next.load(std::memory_order_acquire);
        if (next == nullptr) break;

        LogRecord* old_tail = tail_;
        tail_ = next;

        std::string line = format(*next);
        {
            std::lock_guard<std::mutex> lk(sinks_mutex_);
            for (auto& s : sinks_) {
                if (s) s->write(line);
            }
        }
        if (old_tail != &sentinel_) {
            delete old_tail;
        }
    }
}

std::string Logger::format(const LogRecord& rec) {
    // Timestamp: YYYY-MM-DD HH:MM:SS.mmm — **本地时区**（此前为 UTC，
    // 导致日志时间与运维所在时区相差一个时区偏移，排查问题时极易误判）。
    //
    // ★全框架时区口径（docs/server_design.md §3.1）：
    //   对内（时间值）：一律 Unix epoch 毫秒（system_clock）/ 单调钟
    //     （steady_clock），与时区无关，禁止做任何时区转换；
    //   对外（给人看 / 给人配）：一律本地时间——本日志时间戳、启动 banner
    //     （server_bootstrap.cpp 的 local_time_string()）、以及 cron 表达式
    //     （cron_parser.cpp 的 to_local_tm()，标准 UNIX crontab 语义）。
    //   三者口径一致，配置 cron 时直接按运维所在时区书写即可。
    //
    // 时区由进程的 TZ 环境变量 / 系统时区设置决定；容器环境若未设 TZ，
    // 则按 UTC 显示（此时表现为"日志仍是 UTC"，需设 TZ=Asia/Shanghai）。
    std::time_t secs = static_cast<std::time_t>(rec.timestamp_ms / 1000);
    int millis = static_cast<int>(rec.timestamp_ms % 1000);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &secs);
#else
    localtime_r(&secs, &tm);
#endif
    char ts[96];
    std::snprintf(ts, sizeof(ts), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, millis);

    std::string out;
    out.reserve(64 + rec.module.size() + rec.message.size());
    out.append(ts);
    out.append(" [");
    out.append(level_tag(rec.level));
    out.append("] [");
    out.append(rec.module);
    out.append("] [thread ");
    out.append(std::to_string(rec.thread_id));
    out.append("] ");
    out.append(rec.message);
    out.push_back('\n');
    return out;
}

Logger& logger() {
    return instance();
}

}  // namespace galaxy::core::log
