// db/db_io_thread.cpp
//
// Implementation of the db_io thread and its FIFO write-task scheduler.
#include "db_io_thread.hpp"

#include <utility>

#include "log/logger.hpp"

namespace galaxy::core::db {

DbIoThread::DbIoThread() = default;

DbIoThread::~DbIoThread() {
    stop();
}

void DbIoThread::start(const galaxy::core::config::DatabaseConfig& cfg, FatalCallback on_fatal) {
    if (running_.exchange(true)) return;  // already running
    max_queue_size_ = cfg.max_queue_size;
    save_block_timeout_ms_ = cfg.save_block_timeout_ms;
    on_fatal_ = std::move(on_fatal);

    // Open the database and init schema on the db_io thread itself, so the
    // sqlite3 handle is created there (SQLITE_THREADSAFE=0 single-thread
    // invariant). A promise/future signals completion back to start()
    // race-free (we never read the sqlite3 pointer from another thread).
    auto ready = std::make_shared<std::promise<bool>>();
    std::future<bool> ready_fut = ready->get_future();

    boost::asio::post(io_, [this, &cfg, ready]() {
        // Wire Database's fatal callback back to this thread's fatal handler.
        Database::FatalCallback db_fatal = [this](const std::string& reason) {
            LOG_FATAL("db") << "fatal database condition: " << reason;
            fatal_.store(true, std::memory_order_release);
            if (on_fatal_) on_fatal_(reason);
        };
        const int busy_timeout_ms = 5000;  // §8 has no field; internal default
        bool opened = db_.open(cfg.path, busy_timeout_ms, cfg.wal_autocheckpoint,
                               db_fatal);
        if (opened && !db_.init_schema()) {
            LOG_ERROR("db") << "schema init failed";
            opened = false;
        }
        try { ready->set_value(opened); } catch (...) {}
    });

    // Keep the io_context alive for the lifetime of the thread.
    work_ = std::make_unique<boost::asio::executor_work_guard<
        boost::asio::io_context::executor_type>>(
            boost::asio::make_work_guard(io_));
    thread_ = std::thread([this] { io_.run(); });

    // Block start() until the open+schema work has executed on db_io, so the
    // caller knows the database is ready (or failed) when start() returns.
    if (ready_fut.wait_for(std::chrono::seconds(10)) !=
        std::future_status::ready) {
        LOG_FATAL("db") << "database open did not complete within 10s";
        fatal_.store(true, std::memory_order_release);
        if (on_fatal_) on_fatal_("database open timed out at startup");
        return;
    }
    bool opened = false;
    try { opened = ready_fut.get(); } catch (...) { opened = false; }
    if (!opened) {
        LOG_FATAL("db") << "database open/schema failed at startup";
        fatal_.store(true, std::memory_order_release);
        if (on_fatal_) on_fatal_("database open/schema failed at startup");
    }
}

void DbIoThread::stop() {
    if (!running_.exchange(false)) return;
    work_.reset();  // allow io_.run() to return once pending handlers drain
    if (thread_.joinable()) {
        thread_.join();
    }
    // Close the database on the (now-joined) db_io thread context; after join
    // no handler is running, so it is safe to close here on the caller thread.
    db_.close();
}

bool DbIoThread::claim_slot(DbTaskType type) {
    // Fast path: try to claim without locking if there is room.
    int cur = pending_.load(std::memory_order_acquire);
    while (cur < max_queue_size_) {
        if (pending_.compare_exchange_weak(cur, cur + 1,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            return true;
        }
    }
    // Queue full: apply the type-specific policy.
    switch (type) {
        case DbTaskType::DirtyBatchSync:
            // Skip this cycle; dirty data is retained and retried next cycle.
            return false;
        case DbTaskType::ImmediateSave: {
            // Block the caller until a slot frees or the save timeout elapses.
            std::unique_lock<std::mutex> lk(mtx_);
            if (slot_cv_.wait_for(lk,
                    std::chrono::milliseconds(save_block_timeout_ms_), [this] {
                        return pending_.load(std::memory_order_acquire) <
                               max_queue_size_;
                    })) {
                // A slot freed; claim it.
                pending_.fetch_add(1, std::memory_order_acq_rel);
                return true;
            }
            // Timed out: data is backstopped by the dirty queue (the caller
            // logs ERROR at the savePlayerData layer; here we just report).
            return false;
        }
        case DbTaskType::NotificationWrite:
        case DbTaskType::WalletLedgerWrite:
            // Drop: caller logs ERROR with context.
            return false;
    }
    return false;
}

void DbIoThread::release_pending() {
    pending_.fetch_sub(1, std::memory_order_acq_rel);
    // Wake one blocked ImmediateSave caller (avoid thundering herd).
    slot_cv_.notify_one();
}

PostResult DbIoThread::post(DbTaskType type, Task task) {
    if (!running_.load(std::memory_order_acquire) ||
        fatal_.load(std::memory_order_acquire)) {
        return PostResult::Shutdown;
    }
    if (!claim_slot(type)) {
        switch (type) {
            case DbTaskType::DirtyBatchSync:
                return PostResult::SkippedRetry;
            case DbTaskType::ImmediateSave:
                return PostResult::Timeout;
            case DbTaskType::NotificationWrite:
            case DbTaskType::WalletLedgerWrite:
                return PostResult::Dropped;
        }
        return PostResult::Dropped;
    }
    // Slot claimed. Post the task; release the slot when it finishes so the
    // next write can claim it. FIFO order is guaranteed by io_context.
    boost::asio::post(io_, [this, task = std::move(task)]() {
        try {
            task(db_);
        } catch (const std::exception& e) {
            LOG_ERROR("db") << "db_io task threw: " << e.what();
        } catch (...) {
            LOG_ERROR("db") << "db_io task threw unknown exception";
        }
        release_pending();
    });
    return PostResult::Accepted;
}

}  // namespace galaxy::core::db
