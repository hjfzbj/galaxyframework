// db/sqlite_database.cpp
//
// Implementation of the SQLite wrapper. All methods execute on the db_io
// thread (see header threading invariant).
#include "sqlite_database.hpp"

#include <cstring>
#include <utility>

#include "log/logger.hpp"

namespace galaxy::core::db {

namespace {

// Codes considered fatal per section 5.2 (connection loss / corruption /
// disk not writable). SQLITE_IOERR_* and SQLITE_CORRUPT* and SQLITE_NOTADB
// fall here; transient BUSY/LOCKED are handled via busy_timeout instead.
bool is_fatal_code(int rc) {
    switch (rc) {
        case SQLITE_CORRUPT:
        case SQLITE_CORRUPT_VTAB:
        case SQLITE_NOTADB:
        case SQLITE_IOERR:
        case SQLITE_IOERR_READ:
        case SQLITE_IOERR_SHORT_READ:
        case SQLITE_IOERR_WRITE:
        case SQLITE_IOERR_FSYNC:
        case SQLITE_IOERR_DIR_FSYNC:
        case SQLITE_IOERR_TRUNCATE:
        case SQLITE_IOERR_CLOSE:
        case SQLITE_IOERR_BLOCKED:
        case SQLITE_IOERR_NOMEM:
        case SQLITE_NOMEM:
        case SQLITE_FULL:    // disk full
        case SQLITE_CANTOPEN:
            return true;
        default:
            return false;
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Statement
// ---------------------------------------------------------------------------
Statement::Statement(Database* owner, sqlite3* db, const char* sql)
    : db_owner_(owner) {
    if (!db || !sql) return;
    // sqlite3_prepare_v2 leaves stmt null on error; the caller checks valid().
    if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
        stmt_ = nullptr;
    }
}

Statement::~Statement() {
    if (stmt_) {
        sqlite3_finalize(stmt_);
        stmt_ = nullptr;
    }
}

Statement::Statement(Statement&& other) noexcept
    : stmt_(other.stmt_), db_owner_(other.db_owner_) {
    other.stmt_ = nullptr;
    other.db_owner_ = nullptr;
}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        if (stmt_) sqlite3_finalize(stmt_);
        stmt_ = other.stmt_;
        db_owner_ = other.db_owner_;
        other.stmt_ = nullptr;
        other.db_owner_ = nullptr;
    }
    return *this;
}

bool Statement::bind(int idx, int value) {
    return sqlite3_bind_int(stmt_, idx, value) == SQLITE_OK;
}

bool Statement::bind(int idx, int64_t value) {
    return sqlite3_bind_int64(stmt_, idx, value) == SQLITE_OK;
}

bool Statement::bind(int idx, const std::string& value) {
    // SQLITE_TRANSIENT makes SQLite copy the bytes; safe for temporary strings.
    return sqlite3_bind_text(stmt_, idx, value.c_str(),
                             static_cast<int>(value.size()),
                             SQLITE_TRANSIENT) == SQLITE_OK;
}

bool Statement::bind(int idx, const void* data, int bytes) {
    return sqlite3_bind_blob(stmt_, idx, data, bytes, SQLITE_TRANSIENT) == SQLITE_OK;
}

bool Statement::bind_null(int idx) {
    return sqlite3_bind_null(stmt_, idx) == SQLITE_OK;
}

DbResult Statement::step() {
    if (!stmt_) return DbResult::Error;
    int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW) return DbResult::Ok;
    if (rc == SQLITE_DONE) return DbResult::Done;
    // Non-OK/DONE: classify via the owning Database so fatal codes (corruption,
    // disk full, IO errors) invoke the fatal callback and trigger emergency
    // shutdown (section 5.2: "禁止静默带病运行"). If there is no back-pointer
    // (default-constructed Statement), fall back to a plain Error.
    if (db_owner_) {
        return db_owner_->classify(rc, "step");
    }
    LOG_ERROR("db") << "sqlite step error (no owner): rc=" << rc;
    return DbResult::Error;
}

int Statement::column_int(int idx) const {
    return sqlite3_column_int(stmt_, idx);
}

int64_t Statement::column_int64(int idx) const {
    return sqlite3_column_int64(stmt_, idx);
}

std::string Statement::column_text(int idx) const {
    const unsigned char* t = sqlite3_column_text(stmt_, idx);
    int n = sqlite3_column_bytes(stmt_, idx);
    if (!t) return {};
    return std::string(reinterpret_cast<const char*>(t), static_cast<size_t>(n));
}

std::vector<uint8_t> Statement::column_blob(int idx) const {
    const void* b = sqlite3_column_blob(stmt_, idx);
    int n = sqlite3_column_bytes(stmt_, idx);
    if (!b || n <= 0) return {};
    const uint8_t* p = static_cast<const uint8_t*>(b);
    return std::vector<uint8_t>(p, p + n);
}

bool Statement::column_is_null(int idx) const {
    return sqlite3_column_type(stmt_, idx) == SQLITE_NULL;
}

void Statement::reset_bindings() {
    if (stmt_) {
        sqlite3_reset(stmt_);
        sqlite3_clear_bindings(stmt_);
    }
}

// ---------------------------------------------------------------------------
// Transaction
// ---------------------------------------------------------------------------
Transaction::Transaction(Database& db) : db_(db) {
    // Use IMMEDIATE so we acquire the write lock up front; the db_io thread
    // is the only writer, so contention only arises with WAL readers.
    db_.execute("BEGIN IMMEDIATE;");
}

Transaction::~Transaction() {
    if (active_ && !committed_) {
        rollback();
    }
}

void Transaction::commit() {
    if (!active_) return;
    db_.execute("COMMIT;");
    active_ = false;
    committed_ = true;
}

void Transaction::rollback() {
    if (!active_) return;
    db_.execute("ROLLBACK;");
    active_ = false;
}

// ---------------------------------------------------------------------------
// Database
// ---------------------------------------------------------------------------
Database::Database() = default;

Database::~Database() {
    close();
}

DbResult Database::classify(int rc, const char* context) {
    if (rc == SQLITE_OK || rc == SQLITE_DONE || rc == SQLITE_ROW) {
        return (rc == SQLITE_ROW) ? DbResult::Ok : DbResult::Done;
    }
    std::string err = sqlite3_errmsg(db_);
    if (is_fatal_code(rc)) {
        LOG_ERROR("db") << "fatal sqlite error in " << context << ": rc=" << rc
                        << " msg=" << err;
        if (on_fatal_) {
            on_fatal_(std::string("fatal sqlite error in ") + context + ": " + err);
        }
        return DbResult::Fatal;
    }
    // Recoverable: log ERROR, do NOT retry (section 5.2).
    LOG_ERROR("db") << "sqlite error in " << context << ": rc=" << rc
                    << " msg=" << err;
    return DbResult::Error;
}

bool Database::open(const std::string& path, int busy_timeout_ms,
                    int wal_autocheckpoint_pages, FatalCallback on_fatal) {
    on_fatal_ = std::move(on_fatal);
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    int rc = sqlite3_open_v2(path.c_str(), &db_, flags, nullptr);
    if (rc != SQLITE_OK) {
        LOG_ERROR("db") << "sqlite3_open failed: " << sqlite3_errmsg(db_);
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }
    // WAL mode (section 5.2): readers never block the writer and vice-versa;
    // reads are micro-to-millisecond and do not fsync.
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=NORMAL;");
    // busy_timeout lets SQLite retry internally on transient lock conflicts.
    {
        std::string sql = "PRAGMA busy_timeout=" + std::to_string(busy_timeout_ms) + ";";
        exec(sql);
    }
    {
        std::string sql = "PRAGMA wal_autocheckpoint=" +
                          std::to_string(wal_autocheckpoint_pages) + ";";
        exec(sql);
    }
    exec("PRAGMA foreign_keys=ON;");
    return true;
}

void Database::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

DbResult Database::exec(const std::string& sql) {
    if (!db_) return DbResult::Error;
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err);
    DbResult r = classify(rc, "exec");
    if (err) {
        // classify already logged via sqlite3_errmsg; free the buffer.
        sqlite3_free(err);
    }
    return r;
}

Statement Database::prepare(const std::string& sql) {
    if (!db_) return Statement();
    Statement s(this, db_, sql.c_str());
    if (!s.valid()) {
        LOG_ERROR("db") << "prepare failed: " << sqlite3_errmsg(db_)
                        << " sql=" << sql;
    }
    return s;
}

DbResult Database::execute(const std::string& sql) {
    return exec(sql);
}

int64_t Database::last_insert_rowid() const {
    return db_ ? sqlite3_last_insert_rowid(db_) : 0;
}

int Database::changes() const {
    return db_ ? sqlite3_changes(db_) : 0;
}

int Database::extended_errcode() const {
    return db_ ? sqlite3_extended_errcode(db_) : SQLITE_OK;
}

bool Database::init_schema() {
    if (!db_) return false;
    Transaction tx(*this);
    // accounts (section 2.1)
    if (exec(
            "CREATE TABLE IF NOT EXISTS accounts ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "email TEXT UNIQUE NOT NULL,"
            "password_hash TEXT NOT NULL,"
            "created_at INTEGER NOT NULL,"
            "last_login_at INTEGER,"
            "banned_until INTEGER DEFAULT 0"
            ");") == DbResult::Fatal) return false;
    // players (section 2.1)
    if (exec(
            "CREATE TABLE IF NOT EXISTS players ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "account_id INTEGER UNIQUE NOT NULL,"
            "extra_data BLOB,"
            "display_name TEXT DEFAULT '',"
            "avatar_url TEXT DEFAULT '',"
            "language TEXT DEFAULT '',"
            "metadata TEXT DEFAULT '{}',"
            "wallet TEXT DEFAULT '{}',"
            "FOREIGN KEY(account_id) REFERENCES accounts(id)"
            ");") == DbResult::Fatal) return false;
    // chat_messages (section 2.4)
    if (exec(
            "CREATE TABLE IF NOT EXISTS chat_messages ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "channel_id TEXT NOT NULL,"
            "sender_id INTEGER NOT NULL,"
            "message TEXT NOT NULL,"
            "timestamp INTEGER NOT NULL"
            ");") == DbResult::Fatal) return false;
    if (exec("CREATE INDEX IF NOT EXISTS idx_chat_channel_time "
             "ON chat_messages(channel_id, timestamp);") == DbResult::Fatal) return false;
    // Id-cursor history pages (problem 16: WHERE channel_id=? AND id<?
    // ORDER BY id DESC LIMIT ?) use this index directly instead of sorting
    // every message of the channel in a temp B-tree.
    if (exec("CREATE INDEX IF NOT EXISTS idx_chat_channel_id "
             "ON chat_messages(channel_id, id);") == DbResult::Fatal) return false;
    if (exec("CREATE INDEX IF NOT EXISTS idx_chat_sender "
             "ON chat_messages(sender_id);") == DbResult::Fatal) return false;
    // notifications (section 2.7)
    if (exec(
            "CREATE TABLE IF NOT EXISTS notifications ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "player_id INTEGER NOT NULL,"
            "code INTEGER NOT NULL,"
            "content TEXT NOT NULL,"
            "sender_id INTEGER NOT NULL DEFAULT -1,"
            "created_at INTEGER NOT NULL,"
            "read INTEGER NOT NULL DEFAULT 0"
            ");") == DbResult::Fatal) return false;
    if (exec("CREATE INDEX IF NOT EXISTS idx_notifications_player "
             "ON notifications(player_id, read, created_at);") == DbResult::Fatal) return false;
    // Id-cursor pull/delete (problem 21: WHERE player_id=? AND id<? [ORDER
    // BY id DESC LIMIT ?]) use this index directly without a temp sort.
    if (exec("CREATE INDEX IF NOT EXISTS idx_notifications_player_id "
             "ON notifications(player_id, id);") == DbResult::Fatal) return false;
    // storage_objects (section 5.3)
    if (exec(
            "CREATE TABLE IF NOT EXISTS storage_objects ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "collection TEXT NOT NULL,"
            "key TEXT NOT NULL,"
            "owner_id INTEGER NOT NULL,"
            "value BLOB,"
            "permission INTEGER DEFAULT 1,"
            "version INTEGER DEFAULT 0,"
            "created_at INTEGER NOT NULL,"
            "updated_at INTEGER NOT NULL,"
            "UNIQUE(collection, owner_id, key)"
            ");") == DbResult::Fatal) return false;
    if (exec("CREATE INDEX IF NOT EXISTS idx_storage_collection_owner "
             "ON storage_objects(collection, owner_id);") == DbResult::Fatal) return false;
    // wallet_ledger (section 5.3)
    if (exec(
            "CREATE TABLE IF NOT EXISTS wallet_ledger ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "player_id INTEGER NOT NULL,"
            "currency TEXT NOT NULL,"
            "amount INTEGER NOT NULL,"
            "metadata TEXT DEFAULT '{}',"
            "timestamp INTEGER NOT NULL"
            ");") == DbResult::Fatal) return false;
    if (exec("CREATE INDEX IF NOT EXISTS idx_wallet_ledger_player "
             "ON wallet_ledger(player_id, timestamp);") == DbResult::Fatal) return false;
    tx.commit();
    return true;
}

}  // namespace galaxy::core::db
