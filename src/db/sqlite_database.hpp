// db/sqlite_database.hpp
//
// Thin RAII wrapper around a single sqlite3* connection.
//
// Threading invariant (section 3.1): there is exactly one database connection
// in the whole process, and it is created, used and destroyed ONLY on the
// db_io thread. SQLite is compiled with SQLITE_THREADSAFE=0 (single-thread),
// so NO synchronization is added here — every method MUST be called from the
// db_io thread. Callers that live on other threads post their work to db_io
// via DbIoThread (see db_io_thread.hpp); they never touch this object
// directly.
//
// Error handling (section 5.2): a single failed SQL statement logs an ERROR
// and is NOT retried (so bad data is not re-executed forever). Truly fatal
// conditions (corruption, disk unwritable, connection lost) are reported via
// the fatal callback so the framework can trigger an emergency shutdown
// instead of running sick.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "galaxy_export.h"

namespace galaxy::core::db {

// Severity of a database operation outcome reported to the caller.
enum class DbResult {
    Ok,          // statement succeeded
    Done,        // statement finished (no more rows)
    Error,       // recoverable SQL error: log + no retry
    Fatal,       // unrecoverable: corruption / disk / connection loss
    Busy,        // lock contention under retry budget exhausted (treated as Error)
};

// RAII prepared statement. Created by Database::prepare(). Lives on the db_io
// thread. Reset/finalize happens automatically on destruction.
class GALAXY_API Statement {
public:
    Statement() = default;
    Statement(class Database* owner, sqlite3* db, const char* sql);
    ~Statement();

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;

    bool valid() const { return stmt_ != nullptr; }

    // Bind by 1-based index. Return false on type/size error.
    bool bind(int idx, int value);
    bool bind(int idx, int64_t value);
    bool bind(int idx, const std::string& value);
    bool bind(int idx, const void* data, int bytes);  // BLOB
    bool bind_null(int idx);

    // Step the statement. Returns Done when there are no more rows (or for
    // non-SELECT statements after they executed). Returns Error/Fatal on
    // failure; the caller decides retry policy (we never retry here).
    DbResult step();

    // Column accessors. Use after a successful step() that returned Ok.
    int       column_int(int idx) const;
    int64_t   column_int64(int idx) const;
    std::string column_text(int idx) const;
    // Returns a copy of the blob bytes.
    std::vector<uint8_t> column_blob(int idx) const;
    bool      column_is_null(int idx) const;

    // Reset bindings + cursor for re-execution of the same prepared statement.
    void reset_bindings();

    sqlite3_stmt* raw() { return stmt_; }

private:
    sqlite3_stmt* stmt_ = nullptr;
    // Back-pointer to the owning Database (may be null for a default-constructed
    // Statement). Used by step() to classify fatal SQLite errors and invoke the
    // fatal callback (section 5.2: fatal conditions must trigger emergency
    // shutdown, never run silently sick).
    Database* db_owner_ = nullptr;
};

// RAII transaction. BEGIN on construction; COMMIT on success(), ROLLBACK on
// destruction otherwise. Nested transactions are not supported (the db_io
// design batches work into a single outer transaction).
class GALAXY_API Transaction {
public:
    explicit Transaction(class Database& db);
    ~Transaction();

    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    Transaction(Transaction&&) = delete;
    Transaction& operator=(Transaction&&) = delete;

    // Mark the transaction successful so the destructor commits.
    void commit();
    // Explicitly roll back now (also done by the destructor if not committed).
    void rollback();

private:
    Database& db_;
    bool committed_ = false;
    bool active_ = true;
};

// Wrapper around the single sqlite3* connection. Owned by DbIoThread.
class GALAXY_API Database {
public:
    // Fatal-error callback. Invoked synchronously on the db_io thread when a
    // fatal condition is detected; the framework wires this to the emergency
    // shutdown path in step 7 assembly.
    using FatalCallback = std::function<void(const std::string& reason)>;

    Database();
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Open the database file. Must be called on the db_io thread. Applies:
    //   * journal_mode = WAL  (section 5.2: reads are non-blocking micro-ms)
    //   * synchronous = NORMAL
    //   * busy_timeout (ms) so transient lock waits retry inside SQLite
    //   * wal_autocheckpoint = pages (section 5.2 line 1182, default 2000)
    //   * foreign_keys = ON
    // Returns true on success. On failure returns false and the Database
    // remains closed; the caller treats this as fatal.
    bool open(const std::string& path, int busy_timeout_ms,
              int wal_autocheckpoint_pages, FatalCallback on_fatal);

    // Close the connection. Safe to call on a closed Database. Must be called
    // on the db_io thread.
    void close();

    bool is_open() const { return db_ != nullptr; }

    // Execute one or more statements that do not return rows (DDL, PRAGMA,
    // etc.). Logs ERROR on failure (section 5.2: no retry). Returns the
    // underlying result. Fatal conditions trigger the fatal callback.
    DbResult exec(const std::string& sql);

    // Prepare a single statement. Returns an invalid Statement on failure
    // (check valid()).
    Statement prepare(const std::string& sql);

    // Convenience: run a statement with no rows expected, return result.
    DbResult execute(const std::string& sql);

    int64_t last_insert_rowid() const;
    int     changes() const;

    // Returns the most recent SQLite extended error code for this connection
    // (e.g. SQLITE_CONSTRAINT_UNIQUE). Valid immediately after a step()/exec()
    // that returned Error/Fatal; the value persists until the next operation
    // on the connection. Used by callers that need to distinguish failure
    // causes beyond the coarse DbResult (deferred item 40: precise UNIQUE
    // violation detection vs. a generic constraint/disk error).
    int     extended_errcode() const;

    // Create all built-in tables and indexes if they do not exist. Idempotent.
    // Covers accounts, players, chat_messages, notifications, storage_objects,
    // wallet_ledger (section 2.1 / 2.3 / 2.7 / 5.3). Runs in one transaction.
    bool init_schema();

    sqlite3* raw() { return db_; }

private:
    // Statement needs classify() so step() can detect fatal SQLite errors
    // and invoke the fatal callback (section 5.2).
    friend class Statement;

    // Map an sqlite result code to DbResult and, when fatal, invoke the
    // callback. Used by exec/prepare/step.
    DbResult classify(int rc, const char* context);

    sqlite3* db_ = nullptr;
    FatalCallback on_fatal_;
};

}  // namespace galaxy::core::db
