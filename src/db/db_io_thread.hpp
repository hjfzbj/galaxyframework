// db/db_io_thread.hpp
//
// The single database I/O thread (section 3.1) and its FIFO task scheduler
// (section 5.2).
//
// Threading model (section 3.1):
//   * Exactly one db_io thread, owning one boost::asio::io_context and the
//     single sqlite3 connection (Database). All SQLite access happens there.
//   * Tasks are posted from any strand; they execute strictly in posting
//     order (FIFO), serially, with no preemption or concurrency.
//
// Queue-full policy (section 5.2 lines 584-588): the write-task queue is
// capped at `database.max_queue_size` (default 1000). When full, the four
// persistence-task categories are handled differently:
//   * DirtyBatchSync    -> skip this cycle, keep dirty data, retry next cycle
//                          (no drop, no block)
//   * ImmediateSave     -> block the caller until a slot frees or
//                          save_block_timeout_ms elapses; on timeout log
//                          ERROR and return (dirty queue backstops the data)
//   * NotificationWrite -> drop + ERROR log (no block, no retry)
//   * WalletLedgerWrite -> drop + ERROR log (no block, no retry)
// Reads are NOT subject to the drop policy: each read blocks its calling
// strand until db_io executes it and returns the result.
//
// Fatal-error degradation (section 5.2 line 591): when Database reports a
// fatal condition (corruption / disk / connection loss), this thread flips to
// a fatal state, invokes the fatal callback (wired by step-7 assembly to the
// emergency-shutdown path) and refuses further writes.
//
// This is library code: start()/stop() are NOT called by galaxy_server in
// step 3; step 7 assembly wires the runtime lifecycle.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include <boost/asio.hpp>

#include "config/config_loader.hpp"
#include "galaxy_export.h"
#include "log/logger.hpp"
#include "sqlite_database.hpp"

namespace galaxy::core::db {

// Category of a write task; determines its queue-full handling (section 5.2).
enum class DbTaskType {
    DirtyBatchSync,     // skip + retry next cycle
    ImmediateSave,      // block with timeout
    NotificationWrite,  // drop + log
    WalletLedgerWrite,  // drop + log
};

// Outcome of posting a write task.
enum class PostResult {
    Accepted,     // task was enqueued
    SkippedRetry, // dirty batch: queue full, retry next cycle
    Dropped,      // notification / wallet ledger: dropped (caller already logged)
    Timeout,      // immediate save: timed out waiting for a slot
    Shutdown,     // db_io not running or fatal occurred
};

// The database I/O thread. Owns the Database connection and the io_context.
class GALAXY_API DbIoThread {
public:
    using Task = std::function<void(Database&)>;
    using FatalCallback = std::function<void(const std::string&)>;

    DbIoThread();
    ~DbIoThread();

    DbIoThread(const DbIoThread&) = delete;
    DbIoThread& operator=(const DbIoThread&) = delete;

    // Open the database on the db_io thread, apply WAL pragmas, init schema,
    // and start the io_context loop. Idempotent against double-start.
    void start(const galaxy::core::config::DatabaseConfig& cfg, FatalCallback on_fatal);

    // Stop accepting tasks, drain pending work, close the database, join.
    // Idempotent.
    void stop();

    bool is_running() const { return running_.load(std::memory_order_acquire); }
    bool is_fatal() const { return fatal_.load(std::memory_order_acquire); }

    // Post a write task with the queue-full policy for its type. Thread-safe;
    // may block (ImmediateSave only) per section 5.2.
    PostResult post(DbTaskType type, Task task);

    // Post a read task and block the calling strand until db_io executes it
    // and returns the result. Returns false if db_io is not running or fatal.
    // The task runs on db_io and writes its result into `out`.
    template <typename T>
    bool post_read(std::function<T(Database&)> task, T& out);

    // Post a write task that returns a result, blocking the calling strand
    // until db_io executes it and the result is available. Applies the given
    // task type's queue-full policy (claim_slot) before posting. Used by
    // storage writes that need a synchronous outcome (e.g. version-conflict
    // check in writeStorageObject, section 5.3). Returns false if the slot
    // could not be claimed, db_io is not running/fatal, or the future times
    // out.
    template <typename T>
    bool post_sync_write(DbTaskType type, std::function<T(Database&)> task, T& out);

    // Direct access for callers already on the db_io thread (e.g. the schema
    // init step, or tests). DO NOT call from other threads.
    Database& database() { return db_; }

private:
    // Internal: try to claim a queue slot for a write according to the type's
    // policy. Returns true if a slot was claimed (caller must then post and
    // arrange for release_pending() to run after the task).
    bool claim_slot(DbTaskType type);
    // Called on the db_io thread after each task finishes, to decrement the
    // pending counter and wake any blocked ImmediateSave caller.
    void release_pending();

    Database db_;
    boost::asio::io_context io_;
    std::unique_ptr<boost::asio::executor_work_guard<
        boost::asio::io_context::executor_type>> work_;
    std::thread thread_;

    std::atomic<bool> running_{false};
    std::atomic<bool> fatal_{false};
    std::atomic<int> pending_{0};   // write tasks posted but not yet executed
    int max_queue_size_ = 1000;
    int save_block_timeout_ms_ = 500;

    std::mutex mtx_;
    std::condition_variable slot_cv_;  // notified when pending_ decreases
    FatalCallback on_fatal_;
};

// ---------------------------------------------------------------------------
// Template implementation: post_read
// ---------------------------------------------------------------------------
template <typename T>
bool DbIoThread::post_read(std::function<T(Database&)> task, T& out) {
    if (!running_.load(std::memory_order_acquire) ||
        fatal_.load(std::memory_order_acquire)) {
        return false;
    }
    auto promise = std::make_shared<std::promise<T>>();
    std::future<T> fut = promise->get_future();
    // Reads are not subject to the write queue-full drop policy; they always
    // enqueue (the calling strand blocks on the future, so they cannot grow
    // without bound). They execute in FIFO order with surrounding writes.
    boost::asio::post(io_, [this, task = std::move(task), promise]() {
        T result{};
        try {
            result = task(db_);
        } catch (...) {
            // Read failed: deliver a default-constructed result and signal.
            try {
                promise->set_exception(std::current_exception());
            } catch (...) {}
            return;
        }
        try {
            promise->set_value(std::move(result));
        } catch (...) {}
    });
    // Block the calling strand until db_io returns. Section 5.2: read APIs are
    // sync-blocking; this is the ONLY sanctioned blocking on the global strand.
    if (fut.wait_for(std::chrono::milliseconds(
            save_block_timeout_ms_ > 0 ? save_block_timeout_ms_ * 4 : 2000)) !=
        std::future_status::ready) {
        // Read did not return in time; treat as failure. Under WAL this should
        // not happen unless db_io is wedged (which would also be fatal).
        LOG_ERROR("db") << "sync read timed out waiting for db_io";
        return false;
    }
    try {
        out = fut.get();
        return true;
    } catch (...) {
        return false;
    }
}

// ---------------------------------------------------------------------------
// Template implementation: post_sync_write
// ---------------------------------------------------------------------------
template <typename T>
bool DbIoThread::post_sync_write(DbTaskType type, std::function<T(Database&)> task, T& out) {
    if (!running_.load(std::memory_order_acquire) ||
        fatal_.load(std::memory_order_acquire)) {
        return false;
    }
    // Apply the queue-full policy for this write category. ImmediateSave
    // blocks until a slot frees or save_block_timeout_ms elapses; the drop
    // categories return false immediately.
    if (!claim_slot(type)) {
        return false;
    }
    auto promise = std::make_shared<std::promise<T>>();
    std::future<T> fut = promise->get_future();
    boost::asio::post(io_, [this, task = std::move(task), promise]() {
        T result{};
        try {
            result = task(db_);
        } catch (const std::exception& e) {
            LOG_ERROR("db") << "sync write task threw: " << e.what();
            try { promise->set_exception(std::current_exception()); } catch (...) {}
            release_pending();
            return;
        } catch (...) {
            LOG_ERROR("db") << "sync write task threw unknown exception";
            try { promise->set_exception(std::current_exception()); } catch (...) {}
            release_pending();
            return;
        }
        try { promise->set_value(std::move(result)); } catch (...) {}
        release_pending();
    });
    // Block the calling strand until db_io returns. Uses the same timeout
    // budget as post_read (save_block_timeout_ms * 4).
    if (fut.wait_for(std::chrono::milliseconds(
            save_block_timeout_ms_ > 0 ? save_block_timeout_ms_ * 4 : 2000)) !=
        std::future_status::ready) {
        LOG_ERROR("db") << "sync write timed out waiting for db_io";
        return false;
    }
    try {
        out = fut.get();
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace galaxy::core::db
