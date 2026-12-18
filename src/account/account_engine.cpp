// account/account_engine.cpp
//
// Implementation of the account system engine (section 2.1 of server_design.md).
//
// Covers registration (atomic INSERT + UNIQUE catch with bcrypt hashing on the
// compute pool), three authentication methods (email+password / device id /
// custom id), connection-bound session management with single-end-login
// replacement, access/refresh token issuance & rotation, brute-force
// protection (email + IP sliding windows), the in-memory wallet with ledger
// audit trail, player profile, and GDPR export / delete.
//
// Threading invariant: every public method runs on the global strand. bcrypt
// work is dispatched to the ComputePool; the completion handler re-posts onto
// the global strand so all state mutation stays serialised. Database reads
// use the sync-blocking post_read (sanctioned global-strand block under WAL);
// database writes are async via post() / post_sync_write().
#include "account_engine.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "bcrypt_wrapper.hpp"
#include "concurrency/compute_pool.hpp"
#include "config/config_loader.hpp"
#include "db_io_thread.hpp"
#include "galaxy/types.h"
#include "log/logger.hpp"
#include "protocol_constants.hpp"
#include "session.hpp"
#include "session_manager.hpp"
#include "sqlite_database.hpp"
#include "token_manager.hpp"
#include "utils/crypto_utils.hpp"
#include "utils/platform/platform.hpp"

namespace galaxy::core::account {

using galaxy::core::concurrency::ComputePool;
using galaxy::core::db::Database;
using galaxy::core::db::DbIoThread;
using galaxy::core::db::DbResult;
using galaxy::core::db::DbTaskType;
using galaxy::core::db::PostResult;
using galaxy::core::db::Statement;
using galaxy::core::db::Transaction;
using galaxy::core::net::GlobalStrand;
using galaxy::core::net::Session;
using galaxy::core::net::SessionManager;
using galaxy::core::platform::steady_now_ms;
using galaxy::core::platform::system_now_ms;
using galaxy::core::utils::sha256_hash;

// err_code is a namespace (galaxy::core::net::err_code), not a type, so a
// using-declaration is illegal; a namespace alias makes err_code::Success etc.
// resolve without sprinkling the full qualification across every call site.
namespace err_code = galaxy::core::net::err_code;

namespace {

// No dedicated profile-validation error code exists in err_code (section 4.6);
// 1099 lives in the account range (1000-1999) and is currently unallocated, so
// we use it for field-length violations reported by updateProfile.
constexpr int kProfileValidationFailed = 1099;

// Checked 64-bit add/sub (problem 5): overflow is reported instead of
// invoking signed-overflow UB (wallet mutation rejects with ServerBusy and
// writes neither wallet nor ledger). Uses compiler builtins when available
// and a portable fallback otherwise.
#if defined(__GNUC__) || defined(__clang__)
inline bool checked_add_i64(int64_t a, int64_t b, int64_t& out) {
    return !__builtin_add_overflow(a, b, &out);
}
inline bool checked_sub_i64(int64_t a, int64_t b, int64_t& out) {
    return !__builtin_sub_overflow(a, b, &out);
}
#else
inline bool checked_add_i64(int64_t a, int64_t b, int64_t& out) {
    if ((b > 0 && a > std::numeric_limits<int64_t>::max() - b) ||
        (b < 0 && a < std::numeric_limits<int64_t>::min() - b)) {
        return false;
    }
    out = a + b;
    return true;
}
inline bool checked_sub_i64(int64_t a, int64_t b, int64_t& out) {
    if ((b > 0 && a < std::numeric_limits<int64_t>::min() + b) ||
        (b < 0 && a > std::numeric_limits<int64_t>::max() + b)) {
        return false;
    }
    out = a - b;
    return true;
}
#endif

// Parse a wallet JSON string into a json object. A missing or malformed
// payload degrades to an empty object so a corrupt row never aborts a wallet
// mutation (the player simply starts from a zero balance).
nlohmann::json parse_wallet(const std::string& wallet_json) {
    if (wallet_json.empty()) {
        return nlohmann::json::object();
    }
    try {
        nlohmann::json j = nlohmann::json::parse(wallet_json);
        if (!j.is_object()) {
            return nlohmann::json::object();
        }
        return j;
    } catch (const std::exception& e) {
        LOG_WARN("account") << "wallet JSON parse failed, resetting to {}: "
                            << e.what();
        return nlohmann::json::object();
    }
}

// Read an int64 balance for a currency from the wallet JSON. Non-integer
// values are treated as 0 (defensive against manually edited rows).
int64_t wallet_balance(const nlohmann::json& wallet,
                       const std::string& currency) {
    if (!wallet.contains(currency) || !wallet[currency].is_number_integer()) {
        return 0;
    }
    return wallet[currency].get<int64_t>();
}

// Tables holding framework-managed rows owned by a player (section 2.1
// deleteAccount). Order matters only in that `players` (the FK child) must go
// before `accounts` (the FK parent); the four owned tables have no inter-row
// dependency. Shared by delete_account and purge_inactive_players so the two
// paths can never drift apart.
const char* const kPlayerOwnedTables[] = {
    "DELETE FROM storage_objects WHERE owner_id = ?;",
    "DELETE FROM wallet_ledger WHERE player_id = ?;",
    "DELETE FROM chat_messages WHERE sender_id = ?;",
    "DELETE FROM notifications WHERE player_id = ?;",
};

// Delete every framework-managed row for one player EXCEPT the players /
// accounts rows themselves. Must run inside a caller-owned Transaction.
// `account_id` (0 = unknown) selects whether the accounts row is removed too;
// callers that resolve it once per batch pass it explicitly.
void delete_player_owned_rows(Database& db, int player_id) {
    for (const char* sql : kPlayerOwnedTables) {
        Statement stmt = db.prepare(sql);
        if (stmt.valid()) {
            stmt.bind(1, player_id);
            stmt.step();
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction / lifecycle
// ---------------------------------------------------------------------------
AccountEngine::AccountEngine(DbIoThread& db_io,
                             ComputePool& compute_pool,
                             SessionManager& session_manager,
                             GlobalStrand& global_strand,
                             const galaxy::core::config::SecurityConfig& security,
                             const galaxy::core::config::DatabaseConfig& database)
    : db_io_(db_io),
      compute_pool_(compute_pool),
      session_manager_(session_manager),
      global_strand_(global_strand),
      security_(security),
      critical_debounce_ms_(database.critical_debounce_ms),
      sync_interval_sec_(database.sync_interval_sec),
      debounce_timer_(global_strand.get_inner_executor().context()),
      sync_timer_(global_strand.get_inner_executor().context()),
      token_cleanup_timer_(global_strand.get_inner_executor().context()),
      brute_force_cleanup_timer_(global_strand.get_inner_executor().context()) {
    // Route compute-pool completion handlers back to the global strand's
    // io_context. The AccountEngine is the canonical user of the pool for
    // bcrypt work; the completion then re-posts onto the global strand so all
    // state mutation stays serialised (section 2.1 threading model).
    boost::asio::io_context& io = global_strand_.get_inner_executor().context();
    compute_pool_.set_completion_io_context(&io);
}

AccountEngine::~AccountEngine() = default;

void AccountEngine::set_hooks(AccountHooks hooks) {
    hooks_ = std::move(hooks);
}

// ---------------------------------------------------------------------------
// Validation helpers (pure, static)
// ---------------------------------------------------------------------------
std::string AccountEngine::ascii_lower(const std::string& s) {
    // ASCII-only A-Z -> a-z. Never locale-dependent (section 2.1: the lower
    // case transformation MUST be ASCII-only and locale-independent).
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

bool AccountEngine::validate_email(const std::string& email) {
    // Simplified RFC 5322 (section 2.1): exactly one '@', non-empty local and
    // domain, domain contains at least one dot, no whitespace or control
    // characters. Caller is responsible for ASCII-lowercasing beforehand.
    if (email.empty() || email.size() > kEmailMaxBytes) {
        return false;
    }
    std::size_t at = std::count(email.begin(), email.end(), '@');
    if (at != 1) {
        return false;
    }
    std::size_t at_pos = email.find('@');
    if (at_pos == 0 || at_pos == email.size() - 1) {
        return false;  // empty local or domain
    }
    const std::string local = email.substr(0, at_pos);
    const std::string domain = email.substr(at_pos + 1);
    if (domain.find('.') == std::string::npos) {
        return false;  // domain must contain at least one dot
    }
    for (char c : email) {
        if (c == '@') continue;
        if (c <= 32 || c == 127) {
            return false;  // no whitespace or control characters
        }
    }
    (void)local;
    return true;
}

bool AccountEngine::validate_password(const std::string& password) {
    // Section 2.1: >= 8 chars, at least 2 of {upper, lower, digit}. Special
    // characters are allowed but do not count toward the category requirement.
    // Passwords are restricted to ASCII printable characters (0x21-0x7E):
    // this makes byte length == character length (so the >= 8 check counts
    // characters, not bytes), avoids Unicode homoglyph attacks, and aligns
    // with the category check below which only recognises ASCII classes.
    if (password.size() < kPasswordMinLength) {
        return false;
    }
    bool has_upper = false, has_lower = false, has_digit = false;
    for (char c : password) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x21 || uc > 0x7E) {
            return false;  // non-printable or non-ASCII rejected
        }
        if (c >= 'A' && c <= 'Z') has_upper = true;
        else if (c >= 'a' && c <= 'z') has_lower = true;
        else if (c >= '0' && c <= '9') has_digit = true;
    }
    int classes = (has_upper ? 1 : 0) + (has_lower ? 1 : 0) + (has_digit ? 1 : 0);
    return classes >= 2;
}

bool AccountEngine::validate_device_id(const std::string& id) {
    // Section 2.1: [A-Za-z0-9_], <= kDeviceIdMaxBytes.
    if (id.empty() || id.size() > kDeviceIdMaxBytes) {
        return false;
    }
    for (char c : id) {
        const bool ok =
            (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '_';
        if (!ok) return false;
    }
    return true;
}

bool AccountEngine::validate_custom_id(const std::string& id) {
    // Section 2.1: custom id reuses the device-id character policy
    // ([A-Za-z0-9_]) but is bounded by kCustomIdMaxBytes (a distinct
    // constant so a future length-policy divergence does not silently affect
    // device auth). The character policy is kept identical pending a user
    // decision on widening custom-id to allow e.g. '-' for UUID-style ids.
    if (id.empty() || id.size() > kCustomIdMaxBytes) {
        return false;
    }
    for (char c : id) {
        const bool ok =
            (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '_';
        if (!ok) return false;
    }
    return true;
}

bool AccountEngine::validate_language(const std::string& language) {
    // Section 2.1: language is an ISO 639-1 code (e.g. "en", "zh"). ISO 639-1
    // is exactly two lowercase ASCII letters. An empty string is allowed (it
    // means "not set", matching the players.language TEXT DEFAULT '' schema).
    // Uppercase, digits, longer codes (e.g. "eng" ISO 639-2 / "en-US" BCP 47)
    // are rejected so the field stays within the documented contract
    // (deferred item 42).
    if (language.empty()) {
        return true;
    }
    if (language.size() != 2) {
        return false;
    }
    for (char c : language) {
        if (c < 'a' || c > 'z') {
            return false;
        }
    }
    return true;
}

std::string AccountEngine::device_virtual_email(const std::string& device_id) {
    // Section 2.1: device id maps to "device_<id>@galaxy.device" so the row
    // reuses the accounts.email UNIQUE constraint for idempotent auto-create.
    // The distinct domain prevents collision with custom-id virtual emails.
    return "device_" + device_id + kDeviceVirtualEmailDomain;
}

std::string AccountEngine::custom_virtual_email(const std::string& custom_id) {
    // Section 2.1: custom id is preserved verbatim in the local part under a
    // distinct domain (@galaxy.custom) so it cannot collide with device-id
    // virtual emails or real mailboxes (no '@' or '.' possible in the id).
    return custom_id + kCustomVirtualEmailDomain;
}

// ---------------------------------------------------------------------------
// Database lookup helpers (sync post_read, run on global strand)
// ---------------------------------------------------------------------------
AccountEngine::AccountRow AccountEngine::lookup_account_by_email(
    const std::string& email) {
    AccountRow row;
    db_io_.post_read<AccountRow>(
        [email](Database& db) -> AccountRow {
            AccountRow r;
            Statement stmt = db.prepare(
                "SELECT a.id, a.password_hash, a.banned_until, p.id"
                " FROM accounts a"
                " JOIN players p ON p.account_id = a.id"
                " WHERE a.email = ?;");
            if (!stmt.valid()) return r;
            stmt.bind(1, email);
            if (stmt.step() == DbResult::Ok) {
                r.found = true;
                r.accountId = stmt.column_int(0);
                r.passwordHash = stmt.column_text(1);
                r.bannedUntil = stmt.column_int64(2);
                r.playerId = stmt.column_int(3);
            }
            return r;
        },
        row);
    return row;
}

AccountEngine::AccountRow AccountEngine::lookup_account_by_player(
    int player_id) {
    AccountRow row;
    db_io_.post_read<AccountRow>(
        [player_id](Database& db) -> AccountRow {
            AccountRow r;
            Statement stmt = db.prepare(
                "SELECT a.id, a.password_hash, a.banned_until, p.id"
                " FROM accounts a"
                " JOIN players p ON p.account_id = a.id"
                " WHERE p.id = ?;");
            if (!stmt.valid()) return r;
            stmt.bind(1, player_id);
            if (stmt.step() == DbResult::Ok) {
                r.found = true;
                r.accountId = stmt.column_int(0);
                r.passwordHash = stmt.column_text(1);
                r.bannedUntil = stmt.column_int64(2);
                r.playerId = stmt.column_int(3);
            }
            return r;
        },
        row);
    return row;
}

int AccountEngine::create_virtual_account(const std::string& virtual_email) {
    // Atomic INSERT of account + player in one transaction. The email UNIQUE
    // constraint is the concurrency guard: a racing device/custom auth that
    // picks the same id will fail with SQLITE_CONSTRAINT and we return 0 so
    // the caller can fall back to lookup_account_by_email.
    struct CreateResult {
        bool ok = false;
        int player_id = 0;
    };
    CreateResult result;
    bool posted = db_io_.post_sync_write<CreateResult>(
        DbTaskType::ImmediateSave,
        [virtual_email](Database& db) -> CreateResult {
            CreateResult r;
            Transaction tx(db);
            int64_t now = system_now_ms();
            Statement ins_acc = db.prepare(
                "INSERT INTO accounts (email, password_hash, created_at)"
                " VALUES (?, ?, ?);");
            if (!ins_acc.valid()) {
                tx.rollback();
                return r;
            }
            ins_acc.bind(1, virtual_email);
            ins_acc.bind(2, std::string(kNoPasswordHashMarker));
            ins_acc.bind(3, now);
            if (ins_acc.step() != DbResult::Done) {
                // UNIQUE constraint (concurrent create) or other failure: the
                // caller falls back to lookup_account_by_email.
                tx.rollback();
                return r;
            }
            int64_t account_id = db.last_insert_rowid();
            Statement ins_pl = db.prepare(
                "INSERT INTO players (account_id) VALUES (?);");
            if (!ins_pl.valid()) {
                tx.rollback();
                return r;
            }
            ins_pl.bind(1, static_cast<int>(account_id));
            if (ins_pl.step() != DbResult::Done) {
                tx.rollback();
                return r;
            }
            int64_t player_id = db.last_insert_rowid();
            tx.commit();
            r.ok = true;
            r.player_id = static_cast<int>(player_id);
            return r;
        },
        result);
    if (!posted || !result.ok) {
        return 0;
    }
    return result.player_id;
}

// ---------------------------------------------------------------------------
// Player data load / save (in-memory online table)
// ---------------------------------------------------------------------------
bool AccountEngine::load_player_data(int player_id) {
    OnlinePlayerData data;
    data.playerId = player_id;
    bool ok = db_io_.post_read<OnlinePlayerData>(
        [player_id](Database& db) -> OnlinePlayerData {
            OnlinePlayerData d;
            d.playerId = player_id;
            Statement stmt = db.prepare(
                "SELECT display_name, avatar_url, language, metadata,"
                " wallet, extra_data"
                " FROM players WHERE id = ?;");
            if (!stmt.valid()) return d;
            stmt.bind(1, player_id);
            if (stmt.step() == DbResult::Ok) {
                d.displayName = stmt.column_text(0);
                d.avatarUrl = stmt.column_text(1);
                d.language = stmt.column_text(2);
                d.metadata = stmt.column_text(3);
                d.walletJson = stmt.column_text(4);
                d.extraData = stmt.column_blob(5);
            }
            d.walletVersion = kInitialWalletVersion;
            return d;
        },
        data);
    if (!ok) {
        return false;
    }
    online_players_[player_id] = std::move(data);
    // Section 5.1: notify the host that the player record (including
    // extra_data) has been loaded, so it can initialize in-memory game state.
    if (hooks_.onPlayerLoaded) {
        hooks_.onPlayerLoaded(player_id, online_players_[player_id].extraData);
    }
    return true;
}

void AccountEngine::save_player_data_async(int player_id) {
    auto it = online_players_.find(player_id);
    if (it == online_players_.end()) {
        return;
    }
    // Section 5.1 / 5.2: collect the host's serialized extra_data before
    // snapshotting. onPlayerSave is a pure function (no side effects); the
    // framework may call it in multiple save paths. If no host is wired,
    // the existing extraData (last loaded / last mutated) is persisted.
    if (hooks_.onPlayerSave) {
        it->second.extraData = hooks_.onPlayerSave(player_id);
    }
    // Snapshot by value: the task runs on db_io and may execute after the
    // online table entry has been erased (logout / kick path). References
    // into the map would dangle.
    OnlinePlayerData snapshot = it->second;
    PostResult pr = db_io_.post(DbTaskType::ImmediateSave,
        [snapshot](Database& db) {
            Statement stmt = db.prepare(
                "UPDATE players SET"
                " display_name = ?, avatar_url = ?, language = ?,"
                " metadata = ?, wallet = ?, extra_data = ?"
                " WHERE id = ?;");
            if (!stmt.valid()) {
                LOG_ERROR("account") << "save_player_data prepare failed"
                                     << " player=" << snapshot.playerId;
                return;
            }
            stmt.bind(1, snapshot.displayName);
            stmt.bind(2, snapshot.avatarUrl);
            stmt.bind(3, snapshot.language);
            stmt.bind(4, snapshot.metadata);
            stmt.bind(5, snapshot.walletJson.empty() ? std::string("{}")
                                                     : snapshot.walletJson);
            const void* blob = snapshot.extraData.empty()
                                   ? static_cast<const void*>("")
                                   : static_cast<const void*>(snapshot.extraData.data());
            stmt.bind(6, blob, static_cast<int>(snapshot.extraData.size()));
            stmt.bind(7, snapshot.playerId);
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("account") << "save_player_data update failed"
                                     << " player=" << snapshot.playerId;
            }
        });
    // Section 5.2: savePlayerData removes the player from the dirty queue so
    // the next dirty-queue sync does not re-save the same data. If the data
    // changes after this call, the caller must markDirty again.
    // Only clear the dirty flag when the post was Accepted; on Timeout the
    // dirty queue must retry the save next cycle (section 5.2: "数据由后续
    // 脏队列同步周期兜底").
    if (pr == PostResult::Accepted) {
        it->second.dirty = false;
    } else if (pr == PostResult::Timeout) {
        LOG_ERROR("account") << "save_player_data timed out (queue full)"
                             << " player=" << player_id
                             << ", dirty flag retained for retry";
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("account") << "save_player_data skipped (db_io shutdown)"
                            << " player=" << player_id;
    }
}

void AccountEngine::mark_dirty(int player_id) {
    auto it = online_players_.find(player_id);
    if (it != online_players_.end()) {
        it->second.dirty = true;
    }
    // Section 5.2: arm the debounce timer if not already armed. Multiple
    // mark_dirty calls within critical_debounce_ms are coalesced into one
    // batch sync when the timer fires.
    if (timers_running_ && !debounce_armed_ && critical_debounce_ms_ >= 0) {
        debounce_armed_ = true;
        debounce_timer_.expires_after(
            std::chrono::milliseconds(
                critical_debounce_ms_ > 0 ? critical_debounce_ms_ : 1));
        // Bind the callback to the global strand: flush_dirty_players()
        // accesses online_players_, which is global-strand-protected.
        debounce_timer_.async_wait(
            boost::asio::bind_executor(global_strand_,
            [this](const boost::system::error_code& ec) {
                on_debounce_timer(ec);
            }));
    }
}

void AccountEngine::start_timers() {
    if (timers_running_) return;
    timers_running_ = true;
    // Arm the fallback periodic sync timer (section 5.2 sync_interval_sec).
    // This catches dirty data that wasn't flushed by the debounce timer
    // (e.g. queue-full SkippedRetry with no subsequent mark_dirty to re-arm).
    sync_timer_.expires_after(std::chrono::seconds(sync_interval_sec_));
    sync_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& ec) {
            on_sync_timer(ec);
        }));
    // Section 2.1 TD3: periodic expired-token cleanup (default 1h cadence).
    token_cleanup_timer_.expires_after(
        std::chrono::seconds(kTokenCleanupIntervalSec));
    token_cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& ec) {
            on_token_cleanup_timer(ec);
        }));
    // Section 2.1 B1/B2: periodic brute-force map pruning to bound memory.
    // Reuse the same cadence as token cleanup (1h); the sliding-window
    // logic already ignores expired entries, this just reclaims memory.
    brute_force_cleanup_timer_.expires_after(
        std::chrono::seconds(kTokenCleanupIntervalSec));
    brute_force_cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& ec) {
            on_brute_force_cleanup_timer(ec);
        }));
}

void AccountEngine::stop_timers() {
    timers_running_ = false;
    debounce_armed_ = false;
    // Cancel pending async_waits. cancel() may throw on rare platform errors;
    // swallow since stop_timers is best-effort during shutdown.
    try {
        debounce_timer_.cancel();
        sync_timer_.cancel();
        token_cleanup_timer_.cancel();
        brute_force_cleanup_timer_.cancel();
        // Problem 10: also stop the framed purge chain (if in flight) so no
        // continuation runs during shutdown.
        if (purge_state_) {
            purge_state_->timer.cancel();
            purge_state_.reset();
        }
    } catch (...) {
        // Ignore: timers are being torn down.
    }
}

void AccountEngine::on_debounce_timer(const boost::system::error_code& ec) {
    debounce_armed_ = false;
    if (ec) {
        // Cancelled (stop_timers / shutdown). Do not flush or re-arm.
        return;
    }
    if (!timers_running_) return;
    // Section 5.2: trigger one batch sync. Coalesces all mark_dirty calls
    // that occurred within the debounce window into a single db_io post
    // per dirty player.
    flush_dirty_players();
}

void AccountEngine::on_sync_timer(const boost::system::error_code& ec) {
    if (ec) {
        // Cancelled (stop_timers / shutdown).
        return;
    }
    if (!timers_running_) return;
    // Fallback flush: catches dirty data left unflushed by the debounce
    // path (e.g. queue-full SkippedRetry with no new mark_dirty).
    flush_dirty_players();
    // Re-arm the periodic timer.
    sync_timer_.expires_after(std::chrono::seconds(sync_interval_sec_));
    sync_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& e) {
            on_sync_timer(e);
        }));
}

void AccountEngine::on_token_cleanup_timer(const boost::system::error_code& ec) {
    if (ec) {
        // Cancelled (stop_timers / shutdown).
        return;
    }
    if (!timers_running_) return;
    // Section 2.1 TD3: remove expired tokens from the in-memory session table.
    cleanup_expired_tokens();
    // Re-arm.
    token_cleanup_timer_.expires_after(
        std::chrono::seconds(kTokenCleanupIntervalSec));
    token_cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& e) {
            on_token_cleanup_timer(e);
        }));
}

void AccountEngine::on_brute_force_cleanup_timer(
    const boost::system::error_code& ec) {
    if (ec) {
        // Cancelled (stop_timers / shutdown).
        return;
    }
    if (!timers_running_) return;
    // Section 2.1 B1/B2: prune expired lock entries and out-of-window failure
    // records to bound memory growth.
    cleanup_brute_force();
    // Re-arm.
    brute_force_cleanup_timer_.expires_after(
        std::chrono::seconds(kTokenCleanupIntervalSec));
    brute_force_cleanup_timer_.async_wait(
        boost::asio::bind_executor(global_strand_,
        [this](const boost::system::error_code& e) {
            on_brute_force_cleanup_timer(e);
        }));
}

// ---------------------------------------------------------------------------
// Single-end login: kick existing sessions + complete_login
// ---------------------------------------------------------------------------
void AccountEngine::kick_existing_sessions(int player_id,
                                           std::uint64_t keep_session_id,
                                           bool in_match) {
    // Section 2.1 single-end-login strict ordering (all on the global strand):
    //   1. find existing online sessions
    //   2. (matchmaker pool exit is a host concern; framework has no
    //      matchmaker dependency here)
    //   3. revoke old tokens (revokeAll BEFORE issuing the new token)
    //   4. post old player data save to db_io (FIFO before the upcoming load)
    //   5. fire onPlayerDisconnected for each old session (intentional=true)
    //   6. close old connections with kKicked (handle_disconnect is then a
    //      no-op because the tokens are already gone)
    // The spec mandates this exact ordering so that by the time the hook fires
    // the old tokens are already invalidated and the old data is already
    // queued for persistence, eliminating any window where the hook could read
    // stale state. The new token issue + data load happen in complete_login
    // AFTER this returns, so db_io sees save-then-load in FIFO order.
    //
    // Section 5.2 掉线保留: `in_match` is captured once by the caller
    // (complete_login) before any hook fires, so the save-skip decision here
    // and the load-skip decision there are based on the same snapshot. An
    // in-match player retains the in-memory object (skip save) so the new
    // connection reuses it for reconnect; the dirty flag stays and is
    // persisted by flush_dirty_players / match-end save. A non-in-match
    // player follows the normal replacement flow (save old data before the
    // new login reloads it).
    auto sessions = session_manager_.find_sessions_by_player(player_id);
    // Step 2: exit matchmaker pool BEFORE revoking tokens (section 2.1 S2:
    // strict ordering mandates matchmaker exit before token invalidation so
    // the matchmaker state is consistent when the old session is torn down).
    if (hooks_.onBeforeSessionReplaced && !sessions.empty()) {
        hooks_.onBeforeSessionReplaced(player_id);
    }
    // Step 3: revoke old tokens before anything else.
    tokens_.revokeAll(player_id);
    // Step 4: queue the old player data save (FIFO before the upcoming load).
    // In-match players skip the save to preserve the in-memory object.
    if (!in_match && online_players_.count(player_id) > 0) {
        save_player_data_async(player_id);
    }
    // Steps 5-6: fire onPlayerDisconnected then close each old connection.
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->session_id() == keep_session_id) continue;
        if (s->phase() == Session::Phase::kClosed) continue;
        s->set_disconnect_reason(Session::DisconnectReason::kKicked);
        if (hooks_.onPlayerDisconnected) {
            hooks_.onPlayerDisconnected(player_id, s->session_id(), true);
        }
        s->close(Session::DisconnectReason::kKicked);
    }
}

TokenPair AccountEngine::complete_login(int player_id,
                                        const std::string& client_ip,
                                        std::shared_ptr<Session> session) {
    const std::uint64_t keep_sid = session ? session->session_id() : 0;
    // Section 5.2 掉线保留: capture the in-match status ONCE before any hook
    // fires. This single snapshot drives both the save-skip in
    // kick_existing_sessions and the load-skip below, so the two decisions
    // cannot diverge if a hook indirectly mutates room state. When the
    // is_player_in_match hook is unset (Step 5: no host), treat as
    // non-in-match so the normal save-then-load replacement flow runs.
    const bool in_match = hooks_.is_player_in_match
        ? hooks_.is_player_in_match(player_id)
        : false;
    // Single-end login replacement: kick old sessions + revoke old tokens +
    // save old data. The save is queued on db_io BEFORE the load below, so the
    // db_io FIFO guarantees old-data-save runs before new-data-load. In-match
    // players skip the save (the in-memory object is retained for reconnect).
    kick_existing_sessions(player_id, keep_sid, in_match);

    // Issue a fresh access/refresh token pair (32 B + 64 B random, SHA-256
    // hashed in memory). RAND_bytes failure yields an empty pair.
    TokenPair pair = tokens_.issue(player_id, client_ip,
                                   security_.access_token_expire_sec,
                                   security_.refresh_token_expire_sec,
                                   keep_sid);
    if (pair.accessToken.empty()) {
        LOG_ERROR("account") << "token issue failed (RAND_bytes) player="
                             << player_id;
        return {};
    }

    // Bind the connection to the player and the token to the session id.
    if (session) {
        session->bind_player(player_id, pair.tokenHash);
        tokens_.bind_session(player_id, pair.tokenHash, keep_sid);
        // Problem 11: register in the SessionManager player -> session index.
        session_manager_.on_player_bound(session);
    }

    // (Re)load the player's framework data. On a re-login this overwrites the
    // stale in-memory copy with the just-saved fresh row. The sync post_read
    // blocks the global strand until db_io returns; under WAL this is
    // micro-to-millisecond (section 5.2).
    // Section 5.2 掉线保留: in-match players skip the reload — the existing
    // OnlinePlayerData (wallet, profile, extra_data) and the host's game
    // state stay intact for reconnect, and onPlayerLoaded is not re-fired
    // (avoiding duplicate game-state initialization). Non-in-match players
    // always reload.
    if (!in_match && !load_player_data(player_id)) {
        LOG_WARN("account") << "load_player_data failed for player="
                            << player_id << " (using defaults)";
    }
    return pair;
}

// ---------------------------------------------------------------------------
// Registration (0x0011)
// ---------------------------------------------------------------------------
void AccountEngine::register_account(const std::string& email,
                                     const std::string& password,
                                     const std::string& client_ip,
                                     ResultCallback cb) {
    (void)client_ip;
    // ASCII-lowercase BEFORE validation, lookup and storage so email
    // comparison is case-insensitive across platforms (section 2.1).
    std::string email_l = ascii_lower(email);
    if (!validate_email(email_l)) {
        cb(err_code::EmailFormatInvalid, 0);
        return;
    }
    if (!validate_password(password)) {
        cb(err_code::PasswordTooWeak, 0);
        return;
    }

    // bcrypt hashing is CPU-intensive: dispatch to the compute pool. The
    // completion handler is posted back to the global strand's io_context
    // (configured in the constructor) and re-posts onto the global strand so
    // the db insert and hook fire serialised.
    const int cost = security_.bcrypt_cost;
    auto hash_out = std::make_shared<std::string>();
    const std::string pw_copy = password;
    bool submitted = compute_pool_.submit_with_completion(
        [pw_copy, cost, hash_out]() {
            *hash_out = hash_password(pw_copy, cost);
        },
        [this, email_l, hash_out, cb]() {
            // Runs on the global strand's io_context. Re-post onto the global
            // strand so all state mutation stays serialised. Routed through
            // post_to_strand so the backlog monitor counts the post (section 3.1).
            core::concurrency::post_to_strand(
                session_manager_.strand_monitor(), global_strand_,
                [this, email_l, hash_out, cb]() {
                    if (hash_out->empty()) {
                        // Section 7: do not log email (PII).
                        LOG_ERROR("account") << "bcrypt hash failed during"
                                             << " registration";
                        cb(err_code::ServerBusy, 0);
                        return;
                    }
                    // Atomic INSERT + UNIQUE catch (section 2.1): no pre-flight
                    // existence check; the accounts.email UNIQUE constraint is
                    // the concurrency guard.
                    struct RegResult {
                        bool ok = false;
                        bool duplicate = false;
                        int player_id = 0;
                    };
                    RegResult result;
                    const std::string hash = *hash_out;
                    bool posted = db_io_.post_sync_write<RegResult>(
                        DbTaskType::ImmediateSave,
                        [email_l, hash](Database& db) -> RegResult {
                            RegResult r;
                            Transaction tx(db);
                            int64_t now = system_now_ms();
                            Statement ins_acc = db.prepare(
                                "INSERT INTO accounts"
                                " (email, password_hash, created_at)"
                                " VALUES (?, ?, ?);");
                            if (!ins_acc.valid()) {
                                tx.rollback();
                                return r;
                            }
                            ins_acc.bind(1, email_l);
                            ins_acc.bind(2, hash);
                            ins_acc.bind(3, now);
                            DbResult rc = ins_acc.step();
                            if (rc != DbResult::Done) {
                                // Deferred item 40: distinguish a true UNIQUE
                                // violation on email from any other INSERT
                                // failure. The accounts.email UNIQUE constraint
                                // is the only UNIQUE column on this INSERT, so
                                // SQLITE_CONSTRAINT_UNIQUE is the precise
                                // duplicate signal; any other error (disk, I/O,
                                // schema) must NOT be reported to the user as
                                // EmailAlreadyExists. classify() maps both to
                                // DbResult::Error, so we re-check the extended
                                // code here.
                                // IMPORTANT: capture the extended errcode BEFORE
                                // rollback(), because ROLLBACK executes a SQL
                                // statement that resets SQLite's error state to
                                // SQLITE_OK, causing extended_errcode() to return
                                // 0 instead of SQLITE_CONSTRAINT_UNIQUE.
                                const bool is_unique_violation =
                                    (db.extended_errcode() == SQLITE_CONSTRAINT_UNIQUE);
                                tx.rollback();
                                if (is_unique_violation) {
                                    r.duplicate = true;
                                }
                                return r;
                            }
                            int64_t account_id = db.last_insert_rowid();
                            Statement ins_pl = db.prepare(
                                "INSERT INTO players (account_id) VALUES (?);");
                            if (!ins_pl.valid()) {
                                tx.rollback();
                                return r;
                            }
                            ins_pl.bind(1, static_cast<int>(account_id));
                            if (ins_pl.step() != DbResult::Done) {
                                tx.rollback();
                                return r;
                            }
                            int64_t player_id = db.last_insert_rowid();
                            tx.commit();
                            r.ok = true;
                            r.player_id = static_cast<int>(player_id);
                            return r;
                        },
                        result);
                    if (!posted || !result.ok) {
                        if (result.duplicate) {
                            cb(err_code::EmailAlreadyExists, 0);
                        } else {
                            // Section 7: do not log email (PII).
                            LOG_ERROR("account") << "registration db insert failed";
                            cb(err_code::ServerBusy, 0);
                        }
                        return;
                    }
                    // Fire the post-commit hook (section 2.1). playerId is the
                    // players.id auto-increment primary key.
                    if (hooks_.onPlayerRegistered) {
                        hooks_.onPlayerRegistered(result.player_id);
                    }
                    cb(err_code::Success, result.player_id);
                });
        });
    if (!submitted) {
        // Section 7: do not log email (PII).
        LOG_WARN("account") << "compute pool full, registration rejected";
        cb(err_code::ServerBusy, 0);
    }
}

// ---------------------------------------------------------------------------
// Email + password login (0x0010)
// ---------------------------------------------------------------------------
void AccountEngine::login_email(const std::string& email,
                                const std::string& password,
                                const std::string& client_ip,
                                std::shared_ptr<Session> session,
                                TokenCallback cb) {
    std::string email_l = ascii_lower(email);
    if (!validate_email(email_l)) {
        cb(err_code::EmailFormatInvalid, 0, {});
        return;
    }
    // Brute-force pre-check (section 2.1): locked emails/IPs reject before
    // the bcrypt verify even runs, so a locked account burns no CPU.
    if (is_account_locked(email_l, client_ip)) {
        cb(err_code::AccountLocked, 0, {});
        return;
    }

    AccountRow row = lookup_account_by_email(email_l);
    if (!row.found) {
        // Record failure but never reveal whether the email exists: return
        // InvalidCredentials either way (section 2.1 error-code standardisation).
        int lock_code = record_login_failure(email_l, client_ip);
        cb(lock_code != 0 ? lock_code : err_code::InvalidCredentials, 0, {});
        return;
    }
    // banned_until: 0 = clean, -1 = permanent, >now = temporary ban.
    if (row.bannedUntil < 0 || row.bannedUntil > system_now_ms()) {
        cb(err_code::AccountBanned, 0, {});
        return;
    }

    // bcrypt verify on the compute pool; completion re-posts to global strand.
    const std::string stored_hash = row.passwordHash;
    const int player_id = row.playerId;
    auto verify_out = std::make_shared<bool>(false);
    const std::string pw_copy = password;
    bool submitted = compute_pool_.submit_with_completion(
        [pw_copy, stored_hash, verify_out]() {
            *verify_out = verify_password(pw_copy, stored_hash);
        },
        [this, email_l, client_ip, player_id, verify_out, session, cb]() {
            core::concurrency::post_to_strand(
                session_manager_.strand_monitor(), global_strand_,
                [this, email_l, client_ip, player_id, verify_out, session, cb]() {
                    if (!*verify_out) {
                        int lock_code = record_login_failure(email_l, client_ip);
                        cb(lock_code != 0 ? lock_code
                                          : err_code::InvalidCredentials,
                           0, {});
                        return;
                    }
                    // Success: clear the email's failure window. IP failures
                    // persist (they aggregate across many accounts).
                    email_failures_.erase(email_l);
                    // Update last_login_at asynchronously (best-effort).
                    db_io_.post(DbTaskType::ImmediateSave,
                        [player_id](Database& db) {
                            Statement stmt = db.prepare(
                                "UPDATE accounts SET last_login_at = ?"
                                " WHERE id = (SELECT account_id FROM players"
                                " WHERE id = ?);");
                            if (stmt.valid()) {
                                stmt.bind(1, system_now_ms());
                                stmt.bind(2, player_id);
                                stmt.step();
                            }
                        });
                    TokenPair pair = complete_login(player_id, client_ip, session);
                    if (pair.accessToken.empty()) {
                        cb(err_code::ServerBusy, 0, {});
                        return;
                    }
                    cb(err_code::Success, player_id, pair);
                });
        });
    if (!submitted) {
        cb(err_code::ServerBusy, 0, {});
    }
}

// ---------------------------------------------------------------------------
// Device-id authentication (0x0014)
// ---------------------------------------------------------------------------
void AccountEngine::login_virtual(const std::string& virtual_email,
                                  const std::string& client_ip,
                                  std::shared_ptr<Session> session,
                                  TokenCallback cb,
                                  std::function<void(int)> auth_hook) {
    // Shared body of device/custom id auth (section 2.1): IP blacklist check,
    // lookup-or-create the virtual account, ban check, single-end-login
    // replacement + token issue, then fire the auth hook. The caller validates
    // the id and builds the virtual email.
    if (is_ip_blacklisted(client_ip)) {
        cb(err_code::AccountLocked, 0, {});
        return;
    }
    AccountRow row = lookup_account_by_email(virtual_email);
    int player_id = row.found ? row.playerId : 0;
    if (player_id == 0) {
        // First-use auto-create (section 2.1): no password, virtual email.
        player_id = create_virtual_account(virtual_email);
        if (player_id == 0) {
            // Lost a concurrent-create race: the row now exists, look it up.
            row = lookup_account_by_email(virtual_email);
            if (!row.found) {
                cb(err_code::ServerBusy, 0, {});
                return;
            }
            player_id = row.playerId;
        }
    }
    if (row.bannedUntil < 0 || row.bannedUntil > system_now_ms()) {
        cb(err_code::AccountBanned, 0, {});
        return;
    }
    TokenPair pair = complete_login(player_id, client_ip, session);
    if (pair.accessToken.empty()) {
        cb(err_code::ServerBusy, 0, {});
        return;
    }
    if (auth_hook) {
        auth_hook(player_id);
    }
    cb(err_code::Success, player_id, pair);
}

// ---------------------------------------------------------------------------
// Device-id authentication (0x0014)
// ---------------------------------------------------------------------------
void AccountEngine::login_device(const std::string& device_id,
                                 const std::string& client_ip,
                                 std::shared_ptr<Session> session,
                                 TokenCallback cb) {
    if (!validate_device_id(device_id)) {
        cb(err_code::DeviceIdInvalid, 0, {});
        return;
    }
    login_virtual(device_virtual_email(device_id), client_ip, session, cb,
        [this, device_id](int player_id) {
            if (hooks_.onDeviceAuth) {
                hooks_.onDeviceAuth(player_id, device_id);
            }
        });
}

// ---------------------------------------------------------------------------
// Custom-id authentication (0x0015)
// ---------------------------------------------------------------------------
void AccountEngine::login_custom(const std::string& custom_id,
                                 const std::string& client_ip,
                                 std::shared_ptr<Session> session,
                                 TokenCallback cb) {
    if (!validate_custom_id(custom_id)) {
        cb(err_code::DeviceIdInvalid, 0, {});
        return;
    }
    login_virtual(custom_virtual_email(custom_id), client_ip, session, cb,
        [this, custom_id](int player_id) {
            if (hooks_.onCustomAuth) {
                hooks_.onCustomAuth(player_id, custom_id);
            }
        });
}

// ---------------------------------------------------------------------------
// Reconnect (0x0012)
// ---------------------------------------------------------------------------
void AccountEngine::reconnect(const std::string& access_token,
                              std::shared_ptr<Session> session,
                              ResultCallback cb) {
    // Validate the presented access token against the in-memory store
    // (constant-time SHA-256 compare). Sliding expiry: an access token past
    // its window is reported as invalid so the client routes to refresh.
    AccessValidation v = tokens_.validateAccess(
        access_token, security_.access_token_expire_sec);
    if (!v.ok) {
        cb(err_code::TokenInvalid, 0);
        return;
    }
    const int player_id = v.playerId;
    const std::uint64_t old_sid = v.sessionId;

    // Section 2.1: re-check banned_until on reconnect. Framework ban_account
    // revokes all tokens so this path is normally unreachable, but an out-of-
    // band ban (direct DB update) would leave the access token valid until
    // expiry. Checking banned_until here closes that window so a banned
    // account cannot reconnect via 0x0012 (section 2.1: ban -> immediate
    // token destruction). Uses the same convention as login_email:
    // 0 = clean, -1 = permanent, >now = temporary.
    AccountRow row = lookup_account_by_player(player_id);
    if (row.found && (row.bannedUntil < 0 || row.bannedUntil > system_now_ms())) {
        cb(err_code::AccountBanned, 0);
        return;
    }

    // Problem 1: the room-seat restore is asynchronous (RoomEngine runs the
    // second check on the room strand and always reports back on the global
    // strand). Binding, token rebind, old-connection kick and data load all
    // happen only AFTER the room result arrives and succeeds; on failure the
    // connection stays unauthenticated (kPhase2PostVersionCheck), the token's
    // sessionId stays old_sid and the old connection is not kicked.
    auto finish = [this, player_id, old_sid, v, access_token, session, cb](int rc) {
        if (rc != err_code::Success) {
            cb(rc, player_id);
            return;
        }
        // The seat restore is asynchronous: if the connection was closed
        // while waiting for the room strand, do not bind a dead session,
        // register it in the reverse index, rebind the token or kick the
        // still-valid old connection.
        if (session && session->phase() == Session::Phase::kClosed) {
            cb(err_code::ReconnectFailed, player_id);
            return;
        }
        // The wait for the room strand yields the global strand, so the token
        // may have been revoked (logout / ban / revokeSession / password
        // change), rotated (refresh), or rebound by a concurrent reconnect in
        // the meantime. Re-validate that the same token/session is still
        // valid before binding; otherwise a revoked token or stale sessionId
        // could be bound to a fresh kBound connection.
        const AccessValidation recheck =
            tokens_.validateAccess(access_token,
                                   security_.access_token_expire_sec);
        if (!recheck.ok || recheck.playerId != player_id ||
            recheck.tokenHash != v.tokenHash || recheck.sessionId != old_sid) {
            LOG_INFO("account") << "reconnect aborted: token/session changed "
                                   "while awaiting room restore player="
                                << player_id;
            cb(err_code::ReconnectFailed, player_id);
            return;
        }
        // Bind the new connection to the player and rebind the token's
        // session id (single-token-single-connection: the old connection, if
        // any, is kicked).
        if (session) {
            session->bind_player(player_id, v.tokenHash);
            tokens_.bind_session(player_id, v.tokenHash, session->session_id());
            // Problem 11: register in the SessionManager reverse index right
            // after bind_player (in the async completion, not before).
            session_manager_.on_player_bound(session);
        }

        // Single-end-login: kick the old connection bound to this token. The
        // old session's handle_disconnect will see kKicked (intentional) and
        // no-op (tokens were already re-bound, not revoked).
        if (old_sid != 0 && (!session || old_sid != session->session_id())) {
            auto sessions = session_manager_.find_sessions_by_player(player_id);
            for (auto& s : sessions) {
                if (!s || s->session_id() != old_sid) continue;
                if (s->phase() == Session::Phase::kClosed) break;
                s->set_disconnect_reason(Session::DisconnectReason::kKicked);
                if (hooks_.onPlayerDisconnected) {
                    hooks_.onPlayerDisconnected(player_id, old_sid, true);
                }
                s->close(Session::DisconnectReason::kKicked);
                break;
            }
        }

        // Ensure the player's framework data is in the online table. On a
        // fresh reconnect after cleanup_expired_tokens purged the entry, this
        // reloads from db; otherwise the existing in-memory copy is reused.
        if (online_players_.find(player_id) == online_players_.end()) {
            load_player_data(player_id);
        }
        cb(err_code::Success, player_id);
    };

    // Section 2.2: reconnect the player to their preserved room seat (if
    // any). The hook is asynchronous and calls `finish` exactly once on the
    // global strand; failure (room dissolved / player fled) surfaces as
    // ReconnectFailed without binding the connection.
    if (hooks_.reconnect_player_to_room) {
        hooks_.reconnect_player_to_room(player_id, finish);
    } else {
        finish(err_code::Success);
    }
}

// ---------------------------------------------------------------------------
// Refresh-token rotation (0x0013)
// ---------------------------------------------------------------------------
void AccountEngine::refresh_token(const std::string& refresh_token,
                                  const std::string& client_ip,
                                  TokenCallback cb) {
    (void)client_ip;
    RefreshOutcome outcome = tokens_.refresh(
        refresh_token,
        security_.access_token_expire_sec,
        security_.refresh_token_expire_sec);
    // Locate the bound connection for the token's session id (problem 2).
    auto find_bound_session = [this, &outcome]() -> std::shared_ptr<Session> {
        if (outcome.playerId == 0 || outcome.sessionId == 0) {
            return nullptr;
        }
        auto sessions = session_manager_.find_sessions_by_player(
            outcome.playerId);
        for (auto& s : sessions) {
            if (!s) continue;
            if (s->phase() == Session::Phase::kClosed) continue;
            if (s->session_id() != outcome.sessionId) continue;
            return s;
        }
        return nullptr;
    };
    switch (outcome.status) {
        case RefreshOutcome::Status::kInvalid:
        case RefreshOutcome::Status::kExpired: {
            // Problem 2: the old entry was already erased from the token
            // store, so a still-bound kBound connection must not keep
            // sending business messages. Reply TokenInvalid / TokenExpired
            // first so the frame is queued (closing first would drop it),
            // then close that connection precisely by session id.
            auto bound = find_bound_session();
            cb(outcome.status == RefreshOutcome::Status::kInvalid
                   ? err_code::TokenInvalid
                   : err_code::TokenExpired,
               0, {});
            if (bound) {
                bound->set_disconnect_reason(
                    Session::DisconnectReason::kKicked);
                bound->close(Session::DisconnectReason::kKicked);
            }
            return;
        }
        case RefreshOutcome::Status::kOk:
        default:
            // Problem 2: keep Session::token_hash() in sync with the rotated
            // access token so revokeSession(precise hash) matches this
            // connection.
            if (auto s = find_bound_session()) {
                s->update_token_hash(outcome.pair.tokenHash);
            }
            cb(err_code::Success, outcome.playerId, outcome.pair);
            return;
    }
}

// ---------------------------------------------------------------------------
// Active logout (0x0004)
// ---------------------------------------------------------------------------
void AccountEngine::logout(std::shared_ptr<Session> session) {
    if (!session) return;
    const int player_id = session->player_id();
    if (player_id == 0) return;
    const std::uint64_t sid = session->session_id();

    // Section 2.1: immediately destroy the token, save data, disconnect.
    // The token is revoked BEFORE close() so the window between logout and
    // the async on_disconnect carrying the connection cannot be misused.
    tokens_.revokeBySession(player_id, sid);
    save_player_data_async(player_id);
    online_players_.erase(player_id);

    if (hooks_.onPlayerDisconnected) {
        hooks_.onPlayerDisconnected(player_id, sid, true);
    }
    session->set_disconnect_reason(Session::DisconnectReason::kLogout);
    session->close(Session::DisconnectReason::kLogout);
    // The subsequent handle_disconnect (kLogout -> intentional) is a no-op:
    // the token is already revoked and the hook already fired.
}

// ---------------------------------------------------------------------------
// Change password
// ---------------------------------------------------------------------------
void AccountEngine::change_password(int player_id,
                                    const std::string& old_password,
                                    const std::string& new_password,
                                    StatusCallback cb) {
    if (!validate_password(new_password)) {
        cb(err_code::PasswordTooWeak);
        return;
    }
    AccountRow row = lookup_account_by_player(player_id);
    if (!row.found) {
        cb(err_code::InvalidCredentials);
        return;
    }
    // Two-stage bcrypt work on the compute pool: verify old, then hash new.
    // Both run on a pool thread; the completion re-posts to the global strand
    // for the db update, token revocation, and session disconnect.
    const std::string stored_hash = row.passwordHash;
    const std::string old_pw = old_password;
    const std::string new_pw = new_password;
    const int cost = security_.bcrypt_cost;
    auto new_hash = std::make_shared<std::string>();
    auto result_code = std::make_shared<int>(err_code::ServerBusy);
    bool submitted = compute_pool_.submit_with_completion(
        [old_pw, new_pw, stored_hash, cost, new_hash, result_code]() {
            if (!verify_password(old_pw, stored_hash)) {
                *result_code = err_code::OldPasswordWrong;
                return;
            }
            std::string h = hash_password(new_pw, cost);
            if (h.empty()) {
                *result_code = err_code::ServerBusy;
                return;
            }
            *new_hash = std::move(h);
            *result_code = err_code::Success;
        },
        [this, player_id, new_hash, result_code, cb]() {
            core::concurrency::post_to_strand(
                session_manager_.strand_monitor(), global_strand_,
                [this, player_id, new_hash, result_code, cb]() {
                    if (*result_code != err_code::Success) {
                        cb(*result_code);
                        return;
                    }
                    // Update the password hash asynchronously. If the post
                    // fails (queue full / shutdown), the hash is NOT updated —
                    // we must NOT proceed to revoke tokens and disconnect,
                    // otherwise the user is locked out with the old hash still
                    // in the DB (BUG-1: change_password post-result check).
                    const std::string hash = *new_hash;
                    auto post_result = db_io_.post(DbTaskType::ImmediateSave,
                        [player_id, hash](Database& db) {
                            Statement stmt = db.prepare(
                                "UPDATE accounts SET password_hash = ?"
                                " WHERE id = (SELECT account_id FROM players"
                                " WHERE id = ?);");
                            if (stmt.valid()) {
                                stmt.bind(1, hash);
                                stmt.bind(2, player_id);
                                stmt.step();
                            }
                        });
                    if (post_result != PostResult::Accepted) {
                        LOG_ERROR("account") << "change_password: failed to "
                                             << "persist new hash for player "
                                             << player_id
                                             << ", aborting token revocation";
                        cb(err_code::ServerBusy);
                        return;
                    }
                    // Section 2.1: invalidate ALL tokens and disconnect ALL
                    // connections on password change (security convergence).
                    // Order: revoke tokens BEFORE closing connections so no
                    // in-flight request can authenticate after the close
                    // begins (P1: revoke-then-disconnect).
                    tokens_.revokeAll(player_id);
                    save_player_data_async(player_id);
                    auto sessions = session_manager_.find_sessions_by_player(
                        player_id);
                    for (auto& s : sessions) {
                        if (!s) continue;
                        if (s->phase() == Session::Phase::kClosed) continue;
                        s->set_disconnect_reason(
                            Session::DisconnectReason::kKicked);
                        if (hooks_.onPlayerDisconnected) {
                            hooks_.onPlayerDisconnected(
                                player_id, s->session_id(), true);
                        }
                        s->close(Session::DisconnectReason::kKicked);
                    }
                    online_players_.erase(player_id);
                    cb(err_code::Success);
                });
        });
    if (!submitted) {
        cb(err_code::ServerBusy);
    }
}

// ---------------------------------------------------------------------------
// Shared credential-invalidation tail (see header comment)
// ---------------------------------------------------------------------------
void AccountEngine::revoke_all_and_disconnect(int player_id) {
    // Order matters: revoke tokens BEFORE closing connections so no in-flight
    // request can authenticate after the close begins (P1).
    tokens_.revokeAll(player_id);
    save_player_data_async(player_id);
    auto sessions = session_manager_.find_sessions_by_player(player_id);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == Session::Phase::kClosed) continue;
        s->set_disconnect_reason(Session::DisconnectReason::kKicked);
        if (hooks_.onPlayerDisconnected) {
            hooks_.onPlayerDisconnected(player_id, s->session_id(), true);
        }
        s->close(Session::DisconnectReason::kKicked);
    }
    online_players_.erase(player_id);
}

// ---------------------------------------------------------------------------
// Client-facing change password (message 0x0016)
// ---------------------------------------------------------------------------
void AccountEngine::change_password_authenticated(
    int player_id,
    const std::string& old_password,
    const std::string& new_password,
    StatusCallback cb) {
    // Delegates to the async change_password(): bcrypt verify+hash runs on the
    // compute pool rather than inline on the global strand (the sync variant
    // blocks the strand for the bcrypt duration, which is unacceptable for a
    // client-facing message).
    change_password(player_id, old_password, new_password, std::move(cb));
}

// ---------------------------------------------------------------------------
// Admin (GM) operations (section 2.6)
// ---------------------------------------------------------------------------
int AccountEngine::admin_reset_password(int player_id,
                                        const std::string& new_password) {
    // Password strength applies to GM resets too: a weak forced password
    // would defeat the section 2.1 strength policy.
    if (!validate_password(new_password)) {
        return err_code::PasswordTooWeak;
    }
    AccountRow row = lookup_account_by_player(player_id);
    if (!row.found) {
        return err_code::InvalidCredentials;
    }
    // Section 2.1 contract: device / custom-id accounts carry the sentinel
    // hash and have no password. Writing a real hash would turn the
    // framework-generated virtual mailbox (device_<id>@galaxy.device) into a
    // password-login entry point, so the reset is refused.
    if (row.passwordHash == kNoPasswordHashMarker) {
        LOG_WARN("account") << "admin_reset_password refused for player "
                            << player_id << ": virtual (device/custom-id) "
                            << "account has no password";
        return err_code::DeviceIdInvalid;
    }
    // bcrypt hash inline: this is a console command, not a client message, so
    // blocking the global strand for the bcrypt duration is acceptable (and
    // matches the other console commands' synchronous semantics).
    std::string new_hash = hash_password(new_password, security_.bcrypt_cost);
    if (new_hash.empty()) {
        return err_code::ServerBusy;
    }
    const std::string hash = new_hash;
    auto post_result = db_io_.post(DbTaskType::ImmediateSave,
        [player_id, hash](Database& db) {
            Statement stmt = db.prepare(
                "UPDATE accounts SET password_hash = ?"
                " WHERE id = (SELECT account_id FROM players WHERE id = ?);");
            if (stmt.valid()) {
                stmt.bind(1, hash);
                stmt.bind(2, player_id);
                stmt.step();
            }
        });
    if (post_result != PostResult::Accepted) {
        LOG_ERROR("account") << "admin_reset_password: failed to persist hash "
                             << "for player " << player_id;
        return err_code::ServerBusy;
    }
    revoke_all_and_disconnect(player_id);
    LOG_INFO("account") << "admin_reset_password: password reset for player "
                        << player_id << ", all sessions disconnected";
    return err_code::Success;
}

std::vector<int> AccountEngine::find_inactive_players(int days,
                                                      int limit) const {
    std::vector<int> out;
    if (days <= 0 || limit <= 0) {
        return out;
    }
    const int64_t cutoff_ms =
        system_now_ms() - static_cast<int64_t>(days) * 86400LL * 1000LL;
    // Read-only sync query on db_io (global-strand blocking read, WAL mode).
    const bool read_ok = db_io_.post_read<std::vector<int>>(
        [cutoff_ms, limit](Database& db) -> std::vector<int> {
            std::vector<int> ids;
            // Never-logged-in accounts are measured from created_at.
            Statement stmt = db.prepare(
                "SELECT p.id FROM players p JOIN accounts a"
                " ON a.id = p.account_id"
                " WHERE COALESCE(a.last_login_at, a.created_at) < ?"
                " ORDER BY COALESCE(a.last_login_at, a.created_at) ASC"
                " LIMIT ?;");
            if (!stmt.valid()) return ids;
            stmt.bind(1, cutoff_ms);
            stmt.bind(2, limit);
            while (stmt.step() == DbResult::Ok) {
                ids.push_back(stmt.column_int(0));
            }
            return ids;
        },
        out);
    if (!read_ok) {
        LOG_WARN("account") << "find_inactive_players: db_io read failed";
    }
    return out;
}

std::size_t AccountEngine::purge_inactive_players(int days,
                                                  std::size_t batch_size) {
    if (days <= 0) {
        return 0;
    }
    if (batch_size == 0) {
        batch_size = 100;  // one db_io transaction per 100 accounts
    }
    std::vector<int> ids = find_inactive_players(days, 1000000);
    std::vector<int> victims;
    victims.reserve(ids.size());
    for (int pid : ids) {
        // Skip players that are online right now: a dead account is by
        // definition not logged in, and skipping avoids kicking a long-absent
        // player who happens to be connected at this moment.
        if (online_players_.count(pid) > 0) {
            continue;
        }
        victims.push_back(pid);
    }
    if (victims.empty()) {
        return 0;
    }

    // Problem 10: timed framing + non-blocking DirtyBatchSync. The first frame
    // runs synchronously and posts at most a bounded number of batches; later
    // frames are driven by a steady_timer so the global strand is never
    // blocked waiting on db_io queue space. DirtyBatchSync returns SkippedRetry
    // immediately when the queue is full; the batch offset then stays put and
    // the next frame retries. In-memory cleanup is performed only for players
    // whose DB delete batch was accepted, keeping memory and DB consistent.
    // Only one framed purge chain runs at a time: cancel any previous
    // continuation timer before starting the new sweep.
    if (purge_state_) {
        purge_state_->timer.cancel();
        purge_state_.reset();
    }
    auto state = std::make_shared<PurgeState>(
        global_strand_.get_inner_executor().context());
    const std::size_t total = victims.size();
    state->victims = std::move(victims);
    state->batch_size = batch_size;
    state->days = days;
    purge_state_ = state;
    purge_inactive_frame(state);
    const std::size_t queued_first = state->queued;
    LOG_INFO("account") << "purge_inactive: scheduled " << total
                        << " inactive account(s) (older than " << days
                        << " days); first frame queued " << queued_first
                        << ", remaining frames continue in background";
    return queued_first;
}

void AccountEngine::purge_inactive_frame(std::shared_ptr<PurgeState> state) {
    if (!state || state->off >= state->victims.size()) {
        return;
    }
    // Bound the work per frame: at most kMaxBatchPerFrame batches, each batch
    // one DirtyBatchSync transaction. No blocking wait on the db_io queue.
    constexpr int kMaxBatchPerFrame = 4;
    int posted_this_frame = 0;
    while (state->off < state->victims.size() &&
           posted_this_frame < kMaxBatchPerFrame) {
        const std::size_t off = state->off;
        const std::size_t end =
            std::min(off + state->batch_size, state->victims.size());
        std::vector<int> batch(
            state->victims.begin() + static_cast<std::ptrdiff_t>(off),
            state->victims.begin() + static_cast<std::ptrdiff_t>(end));
        auto pr = db_io_.post(DbTaskType::DirtyBatchSync,
            [batch](Database& db) {
                Transaction tx(db);
                for (int pid : batch) {
                    int account_id = 0;
                    {
                        Statement get = db.prepare(
                            "SELECT account_id FROM players WHERE id = ?;");
                        if (!get.valid()) {
                            tx.rollback();
                            return;
                        }
                        get.bind(1, pid);
                        if (get.step() != DbResult::Ok) {
                            continue;  // already gone; skip
                        }
                        account_id = get.column_int(0);
                    }
                    delete_player_owned_rows(db, pid);
                    Statement del_p = db.prepare(
                        "DELETE FROM players WHERE id = ?;");
                    if (del_p.valid()) {
                        del_p.bind(1, pid);
                        del_p.step();
                    }
                    Statement del_a = db.prepare(
                        "DELETE FROM accounts WHERE id = ?;");
                    if (del_a.valid()) {
                        del_a.bind(1, account_id);
                        del_a.step();
                    }
                }
                tx.commit();
            });
        if (pr != PostResult::Accepted) {
            if (pr == PostResult::SkippedRetry) {
                // Queue full: do not advance offset; retry this batch on the
                // next frame (offset stays put, memory not cleaned yet).
                LOG_WARN("account") << "purge_inactive: db_io full at offset "
                                    << off << "; retrying next frame";
                break;
            }
            LOG_ERROR("account") << "purge_inactive: db_io rejected batch at "
                                 << "offset " << off << " result="
                                 << static_cast<int>(pr) << "; purge aborted";
            if (purge_state_.get() == state.get()) {
                purge_state_.reset();
            }
            return;
        }
        // Memory cleanup for the accepted batch only (consistent with the
        // queued DB deletion).
        for (int pid : batch) {
            tokens_.revokeAll(pid);
            online_players_.erase(pid);
            if (hooks_.remove_player_from_leaderboards) {
                hooks_.remove_player_from_leaderboards(pid);
            }
            if (hooks_.remove_player_from_room) {
                hooks_.remove_player_from_room(pid);
            }
        }
        state->off = end;
        state->queued += (end - off);
        ++posted_this_frame;
    }

    if (state->off >= state->victims.size()) {
        LOG_INFO("account") << "purge_inactive: finished, " << state->queued
                            << " of " << state->victims.size()
                            << " inactive accounts (older than " << state->days
                            << " days) queued for deletion";
        if (purge_state_.get() == state.get()) {
            purge_state_.reset();
        }
        return;
    }

    // Schedule the next frame via a steady_timer (never a synchronous wait).
    state->timer.expires_after(std::chrono::milliseconds(10));
    state->timer.async_wait(boost::asio::bind_executor(global_strand_,
        [this, state](const boost::system::error_code& ec) {
            if (ec) {
                return;  // cancelled (shutdown)
            }
            purge_inactive_frame(state);
        }));
}

int AccountEngine::change_password_sync(int player_id,
                                        const std::string& old_password,
                                        const std::string& new_password) {
    // Synchronous variant (see header comment). Mirrors the async
    // change_password flow but runs bcrypt verify+hash inline on the calling
    // (global strand) thread. Used only by the IGalaxyService::changePassword
    // SDK API, which has no client message ID (section 2.1) and is exercised
    // solely through the test_plugin RPC path.
    if (!validate_password(new_password)) {
        return err_code::PasswordTooWeak;
    }
    AccountRow row = lookup_account_by_player(player_id);
    if (!row.found) {
        return err_code::InvalidCredentials;
    }
    // bcrypt verify + hash inline (blocks the global strand for the bcrypt
    // duration — acceptable for the test-only changePassword path).
    if (!verify_password(old_password, row.passwordHash)) {
        return err_code::OldPasswordWrong;
    }
    std::string new_hash = hash_password(new_password, security_.bcrypt_cost);
    if (new_hash.empty()) {
        return err_code::ServerBusy;
    }
    // Persist the new hash asynchronously (fire-and-forget ImmediateSave,
    // same as the async path). Abort token revocation if the post is rejected
    // to avoid locking the user out with the old hash still in the DB
    // (BUG-1: change_password post-result check).
    const std::string hash = new_hash;
    auto post_result = db_io_.post(DbTaskType::ImmediateSave,
        [player_id, hash](Database& db) {
            Statement stmt = db.prepare(
                "UPDATE accounts SET password_hash = ?"
                " WHERE id = (SELECT account_id FROM players"
                " WHERE id = ?);");
            if (stmt.valid()) {
                stmt.bind(1, hash);
                stmt.bind(2, player_id);
                stmt.step();
            }
        });
    if (post_result != PostResult::Accepted) {
        LOG_ERROR("account") << "change_password_sync: failed to persist "
                             << "new hash for player " << player_id
                             << ", aborting token revocation";
        return err_code::ServerBusy;
    }
    // Section 2.1: invalidate ALL tokens and disconnect ALL connections on
    // password change (revoke-then-disconnect order, same as async path).
    tokens_.revokeAll(player_id);
    save_player_data_async(player_id);
    auto sessions = session_manager_.find_sessions_by_player(player_id);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == Session::Phase::kClosed) continue;
        s->set_disconnect_reason(Session::DisconnectReason::kKicked);
        if (hooks_.onPlayerDisconnected) {
            hooks_.onPlayerDisconnected(player_id, s->session_id(), true);
        }
        s->close(Session::DisconnectReason::kKicked);
    }
    online_players_.erase(player_id);
    return err_code::Success;
}

// ---------------------------------------------------------------------------
// Session management API
// ---------------------------------------------------------------------------
std::vector<galaxy::SessionInfo> AccountEngine::get_active_sessions(
    int player_id) const {
    return tokens_.activeSessions(player_id,
                                  security_.access_token_expire_sec,
                                  security_.refresh_token_expire_sec);
}

bool AccountEngine::revoke_session(int player_id,
                                   const std::string& token_hash) {
    // Section 2.1 revokeSession: immediately disconnect the connection bound
    // to this token, then revoke the token. Used for active session management
    // (multi-device kick, suspicious-session termination).
    bool revoked = tokens_.revokeByTokenHash(player_id, token_hash);
    if (!revoked) {
        return false;
    }
    auto sessions = session_manager_.find_sessions_by_player(player_id);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == Session::Phase::kClosed) continue;
        // Deferred item 41: kick only the session whose bound token matches,
        // not every live session for the player. This makes multi-device
        // revokeSession precise (the player's other devices stay connected).
        if (s->token_hash() != token_hash) {
            continue;
        }
        s->set_disconnect_reason(Session::DisconnectReason::kKicked);
        if (hooks_.onPlayerDisconnected) {
            hooks_.onPlayerDisconnected(player_id, s->session_id(), true);
        }
        s->close(Session::DisconnectReason::kKicked);
        return true;
    }
    // Token was revoked but no live session matched (already disconnected).
    return false;
}

// ---------------------------------------------------------------------------
// Wallet (section 2.1)
// ---------------------------------------------------------------------------
std::string AccountEngine::get_wallet(int player_id) {
    auto it = online_players_.find(player_id);
    if (it != online_players_.end()) {
        return it->second.walletJson.empty() ? std::string("{}")
                                             : it->second.walletJson;
    }
    // Offline player: sync db read (WAL, micro-to-millisecond).
    std::string wallet;
    db_io_.post_read<std::string>(
        [player_id](Database& db) -> std::string {
            Statement stmt = db.prepare(
                "SELECT wallet FROM players WHERE id = ?;");
            if (!stmt.valid()) return "{}";
            stmt.bind(1, player_id);
            if (stmt.step() == DbResult::Ok) {
                std::string w = stmt.column_text(0);
                return w.empty() ? std::string("{}") : w;
            }
            return "{}";
        },
        wallet);
    return wallet;
}

void AccountEngine::append_ledger(int player_id, const std::string& currency,
                                  int64_t amount,
                                  const std::string& metadata_json) {
    // Async ledger write (WalletLedgerWrite drop policy). The balance mutation
    // has already been applied in memory and marked dirty; a dropped ledger
    // entry only loses the audit trace, never the balance.
    PostResult pr = db_io_.post(DbTaskType::WalletLedgerWrite,
        [player_id, currency, amount, metadata_json](Database& db) {
            Statement stmt = db.prepare(
                "INSERT INTO wallet_ledger"
                " (player_id, currency, amount, metadata, timestamp)"
                " VALUES (?, ?, ?, ?, ?);");
            if (!stmt.valid()) {
                LOG_ERROR("account") << "ledger insert prepare failed"
                                     << " player=" << player_id;
                return;
            }
            stmt.bind(1, player_id);
            stmt.bind(2, currency);
            stmt.bind(3, amount);
            stmt.bind(4, metadata_json);
            stmt.bind(5, system_now_ms());
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                // Section 5.2: ledger write failures must include the audit
                // context (player id, currency, amount, metadata) so the lost
                // entry can be reconciled. The specific §5.2 requirement
                // overrides the general §7 "sensitive business data" rule;
                // game currency amounts are audit-trail data, not credentials.
                LOG_ERROR("account") << "ledger insert failed"
                                     << " player=" << player_id
                                     << " currency=" << currency
                                     << " amount=" << amount
                                     << " metadata=" << metadata_json;
            }
        });
    if (pr == PostResult::Dropped) {
        // Section 5.2: queue-full drop must log the audit context (player id,
        // currency, amount, metadata) so the dropped entry can be reconciled
        // via periodic wallet-vs-ledger comparison.
        LOG_ERROR("account") << "ledger write dropped (queue full)"
                             << " player=" << player_id
                             << " currency=" << currency
                             << " amount=" << amount
                             << " metadata=" << metadata_json;
    }
}

int AccountEngine::apply_wallet_mutation(int player_id,
                                         const std::string& currency,
                                         int64_t amount,
                                         const std::string& op,
                                         const std::string& metadata_json) {
    auto it = online_players_.find(player_id);
    if (it == online_players_.end()) {
        // Pull the player into the online table so the mutation lands in the
        // in-memory copy (which is the authoritative source of truth while
        // online). If the load fails we cannot proceed safely.
        if (!load_player_data(player_id)) {
            return err_code::ServerBusy;
        }
        it = online_players_.find(player_id);
        if (it == online_players_.end()) {
            return err_code::ServerBusy;
        }
    }

    nlohmann::json wallet = parse_wallet(it->second.walletJson);
    const int64_t current = wallet_balance(wallet, currency);
    int64_t new_value = current;
    int64_t ledger_delta = 0;

    if (op == kWalletOpSet) {
        // Target value; INT64_MIN is a valid target. The delta to it may not
        // be representable (checked below).
        new_value = amount;
    } else if (op == kWalletOpIncr) {
        // Problem 5: reject negative amount (only decr may subtract) and
        // detect signed overflow instead of invoking UB.
        if (amount < 0) {
            return err_code::ServerBusy;
        }
        if (!checked_add_i64(current, amount, new_value)) {
            LOG_WARN("account") << "apply_wallet_mutation: incr overflow"
                                << " player=" << player_id
                                << " currency=" << currency;
            return err_code::ServerBusy;
        }
    } else if (op == kWalletOpDecr) {
        if (amount < 0) {
            return err_code::ServerBusy;
        }
        if (amount > current) {
            return err_code::InsufficientBalance;
        }
        if (!checked_sub_i64(current, amount, new_value)) {
            LOG_WARN("account") << "apply_wallet_mutation: decr overflow"
                                << " player=" << player_id
                                << " currency=" << currency;
            return err_code::ServerBusy;
        }
    } else {
        LOG_WARN("account") << "apply_wallet_mutation invalid op=" << op;
        return err_code::ServerBusy;
    }

    // Ledger delta must equal the actually written difference. If the
    // difference itself is not representable in int64 (e.g. set INT64_MAX
    // from INT64_MIN), refuse the whole mutation (no wallet write, no ledger).
    if (!checked_sub_i64(new_value, current, ledger_delta)) {
        LOG_WARN("account") << "apply_wallet_mutation: delta overflow"
                            << " player=" << player_id
                            << " currency=" << currency;
        return err_code::ServerBusy;
    }

    wallet[currency] = new_value;
    it->second.walletJson = wallet.dump();
    // Use mark_dirty (not raw dirty=true) so the debounce timer is armed
    // for timely batch persistence (section 5.2 critical_debounce_ms).
    mark_dirty(player_id);

    append_ledger(player_id, currency, ledger_delta, metadata_json);
    return err_code::Success;
}

int AccountEngine::update_wallet(int player_id, const std::string& currency,
                                 int64_t amount, const std::string& op) {
    nlohmann::json meta;
    meta["action"] = "updateWallet";
    meta["op"] = op;
    return apply_wallet_mutation(player_id, currency, amount, op, meta.dump());
}

int AccountEngine::batch_update_wallet(const std::vector<int>& player_ids,
                                       const std::string& currency,
                                       int64_t amount,
                                       const std::string& op) {
    // All-or-nothing (section 2.1): if any decr would go negative, no mutation
    // is applied. Pre-validate by snapshotting each player's current balance.
    if (op == kWalletOpDecr) {
        for (int pid : player_ids) {
            auto it = online_players_.find(pid);
            int64_t current = 0;
            if (it != online_players_.end()) {
                nlohmann::json w = parse_wallet(it->second.walletJson);
                current = wallet_balance(w, currency);
            } else {
                // Offline player: sync db read for the pre-check only.
                std::string wallet_json;
                db_io_.post_read<std::string>(
                    [pid](Database& db) -> std::string {
                        Statement stmt = db.prepare(
                            "SELECT wallet FROM players WHERE id = ?;");
                        if (!stmt.valid()) return "{}";
                        stmt.bind(1, pid);
                        if (stmt.step() == DbResult::Ok) {
                            std::string w = stmt.column_text(0);
                            return w.empty() ? std::string("{}") : w;
                        }
                        return "{}";
                    },
                    wallet_json);
                nlohmann::json w = parse_wallet(wallet_json);
                current = wallet_balance(w, currency);
            }
            if (amount > current) {
                return err_code::InsufficientBalance;
            }
        }
    }
    // Apply the mutation to each player. Track applied (pid, original_balance)
    // so a mid-batch failure can be rolled back (section 2.1: all-or-nothing).
    // For "set" the original balance is restored; for incr/decr the inverse
    // op is applied. This ensures all operations including "set" honour the
    // all-or-nothing contract.
    struct AppliedMut { int pid; int64_t orig_balance; };
    std::vector<AppliedMut> applied;

    auto rollback = [&]() {
        for (const auto& a : applied) {
            nlohmann::json rmeta;
            rmeta["action"] = "batchUpdateWalletRollback";
            int rc = err_code::Success;
            if (op == kWalletOpSet) {
                rmeta["op"] = kWalletOpSet;
                rc = apply_wallet_mutation(a.pid, currency,
                                           a.orig_balance,
                                           kWalletOpSet, rmeta.dump());
            } else {
                std::string rev = (op == kWalletOpIncr) ? kWalletOpDecr
                                                        : kWalletOpIncr;
                rmeta["op"] = rev;
                rc = apply_wallet_mutation(a.pid, currency, amount,
                                           rev, rmeta.dump());
            }
            if (rc != err_code::Success) {
                LOG_ERROR("account")
                    << "batch_update_wallet rollback FAILED for player="
                    << a.pid << " rc=" << rc
                    << " (data may be inconsistent)";
            }
        }
        LOG_ERROR("account")
            << "batch_update_wallet rolled back " << applied.size()
            << " prior mutations";
    };

    for (int pid : player_ids) {
        // Ensure the player is online and snapshot the original balance
        // BEFORE applying (needed for "set" rollback since set overwrites).
        auto it = online_players_.find(pid);
        if (it == online_players_.end()) {
            if (!load_player_data(pid)) {
                rollback();
                return err_code::ServerBusy;
            }
            it = online_players_.find(pid);
            if (it == online_players_.end()) {
                rollback();
                return err_code::ServerBusy;
            }
        }
        nlohmann::json orig_wallet = parse_wallet(it->second.walletJson);
        int64_t orig_balance = wallet_balance(orig_wallet, currency);

        nlohmann::json meta;
        meta["action"] = "batchUpdateWallet";
        meta["op"] = op;
        int rc = apply_wallet_mutation(pid, currency, amount, op, meta.dump());
        if (rc != err_code::Success) {
            rollback();
            LOG_ERROR("account")
                << "batch_update_wallet failed at pid=" << pid
                << " rc=" << rc;
            return rc;
        }
        applied.push_back({pid, orig_balance});
    }
    return err_code::Success;
}

int AccountEngine::purchase_item(int player_id, const std::string& item_id,
                                 int64_t price, const std::string& currency,
                                 int64_t expected_version) {
    // Section 2.1 purchaseItem: all on the global strand, no db_io involved.
    //   1. version check (-1 skip, mismatch -> 5002)
    //   2. balance check (insufficient -> 4001)
    //   3. onPurchaseItem hook (false -> 4003)
    //   4. debit + version increment + markDirty
    auto it = online_players_.find(player_id);
    if (it == online_players_.end()) {
        if (!load_player_data(player_id)) {
            return err_code::ServerBusy;
        }
        it = online_players_.find(player_id);
        if (it == online_players_.end()) {
            return err_code::ServerBusy;
        }
    }

    if (expected_version >= 0 &&
        it->second.walletVersion != expected_version) {
        return err_code::VersionConflict;
    }

    nlohmann::json wallet = parse_wallet(it->second.walletJson);
    const int64_t current = wallet_balance(wallet, currency);
    if (price > current) {
        return err_code::InsufficientBalance;
    }

    // Synchronous hook on the global strand (section 2.1). The hook MUST NOT
    // touch db_io inside (it can only mutate in-memory state + markDirty).
    if (hooks_.onPurchaseItem) {
        if (!hooks_.onPurchaseItem(player_id, item_id, price, currency)) {
            return err_code::HookRejectPurchase;
        }
    }

    // Re-read the iterator (the hook may have triggered a rehash of the map
    // via mark_dirty -> no, mark_dirty doesn't rehash; but to be safe after a
    // user callback that could indirectly touch the table, re-lookup).
    it = online_players_.find(player_id);
    if (it == online_players_.end()) {
        // Hook shouldn't have erased the player; treat as transient failure.
        return err_code::ServerBusy;
    }
    // Re-parse (the hook may have modified extra_data, but wallet is ours).
    wallet = parse_wallet(it->second.walletJson);
    const int64_t current_after_hook = wallet_balance(wallet, currency);
    if (price > current_after_hook) {
        // Hook reduced the balance (rare); re-check.
        return err_code::InsufficientBalance;
    }
    wallet[currency] = current_after_hook - price;
    it->second.walletJson = wallet.dump();
    it->second.walletVersion += 1;
    // Use mark_dirty (not raw dirty=true) so the debounce timer is armed
    // for timely batch persistence (section 5.2 critical_debounce_ms).
    mark_dirty(player_id);

    nlohmann::json meta;
    meta["action"] = "purchase";
    meta["itemId"] = item_id;
    meta["price"] = price;
    append_ledger(player_id, currency, -price, meta.dump());
    return err_code::Success;
}

std::vector<galaxy::LedgerEntry> AccountEngine::get_wallet_ledger(
    int player_id, int limit, int64_t cursor) {
    if (limit <= 0) {
        return {};
    }
    const int64_t effective_cursor = (cursor > 0) ? cursor : INT64_MAX;
    std::vector<galaxy::LedgerEntry> result;
    bool ok = db_io_.post_read<std::vector<galaxy::LedgerEntry>>(
        [player_id, limit, effective_cursor](
            Database& db) -> std::vector<galaxy::LedgerEntry> {
            std::vector<galaxy::LedgerEntry> rows;
            Statement stmt = db.prepare(
                "SELECT id, player_id, currency, amount, metadata, timestamp"
                " FROM wallet_ledger"
                " WHERE player_id = ? AND id < ?"
                " ORDER BY id DESC"
                " LIMIT ?;");
            if (!stmt.valid()) return rows;
            stmt.bind(1, player_id);
            stmt.bind(2, effective_cursor);
            stmt.bind(3, limit);
            while (stmt.step() == DbResult::Ok) {
                galaxy::LedgerEntry e;
                e.id = stmt.column_int64(0);
                e.playerId = stmt.column_int(1);
                e.currency = stmt.column_text(2);
                e.amount = stmt.column_int64(3);
                e.metadata = stmt.column_text(4);
                e.timestamp = stmt.column_int64(5);
                rows.push_back(std::move(e));
            }
            return rows;
        },
        result);
    if (!ok) {
        return {};
    }
    return result;
}

// ---------------------------------------------------------------------------
// Profile (section 2.1)
// ---------------------------------------------------------------------------
int AccountEngine::update_profile(int player_id,
                                  const std::string& display_name,
                                  const std::string& avatar_url,
                                  const std::string& language,
                                  const std::string& metadata) {
    // Field-length limits (section 2.1). display_name is UTF-8 byte-counted.
    if (display_name.size() > kDisplayNameMaxBytes) {
        return kProfileValidationFailed;
    }
    if (avatar_url.size() > kAvatarUrlMaxBytes) {
        return kProfileValidationFailed;
    }
    // language must be a valid ISO 639-1 code (or empty) -- deferred item 42.
    if (!validate_language(language)) {
        return kProfileValidationFailed;
    }
    if (metadata.size() > kMetadataMaxBytes) {
        return kProfileValidationFailed;
    }

    auto it = online_players_.find(player_id);
    if (it != online_players_.end()) {
        it->second.displayName = display_name;
        it->second.avatarUrl = avatar_url;
        it->second.language = language;
        it->second.metadata = metadata;
        // Use mark_dirty (not raw dirty=true) so the debounce timer is armed
        // for timely batch persistence (section 5.2 critical_debounce_ms).
        mark_dirty(player_id);
    } else {
        // Offline player: post a direct UPDATE (no need to load the full row).
        PostResult pr = db_io_.post(DbTaskType::ImmediateSave,
            [player_id, display_name, avatar_url, language, metadata](
                Database& db) {
                Statement stmt = db.prepare(
                    "UPDATE players SET"
                    " display_name = ?, avatar_url = ?, language = ?,"
                    " metadata = ?"
                    " WHERE id = ?;");
                if (!stmt.valid()) {
                    LOG_ERROR("account") << "update_profile prepare failed"
                                         << " player=" << player_id;
                    return;
                }
                stmt.bind(1, display_name);
                stmt.bind(2, avatar_url);
                stmt.bind(3, language);
                stmt.bind(4, metadata);
                stmt.bind(5, player_id);
                DbResult r = stmt.step();
                if (r != DbResult::Done) {
                    LOG_ERROR("account") << "update_profile update failed"
                                         << " player=" << player_id;
                }
            });
        if (pr == PostResult::Timeout) {
            LOG_ERROR("account") << "update_profile timed out"
                                 << " player=" << player_id;
            return err_code::ServerBusy;
        } else if (pr == PostResult::Shutdown) {
            LOG_WARN("account") << "update_profile skipped (db_io shutdown)"
                                << " player=" << player_id;
            return err_code::ServerBusy;
        }
    }
    return err_code::Success;
}

galaxy::PlayerProfile AccountEngine::get_player_profile(int player_id) {
    galaxy::PlayerProfile profile;
    profile.playerId = player_id;
    auto it = online_players_.find(player_id);
    if (it != online_players_.end()) {
        profile.displayName = it->second.displayName;
        profile.avatarUrl = it->second.avatarUrl;
        profile.language = it->second.language;
        profile.metadata = it->second.metadata;
        return profile;
    }
    // Offline: sync db read.
    db_io_.post_read<galaxy::PlayerProfile>(
        [player_id](Database& db) -> galaxy::PlayerProfile {
            galaxy::PlayerProfile p;
            p.playerId = player_id;
            Statement stmt = db.prepare(
                "SELECT display_name, avatar_url, language, metadata"
                " FROM players WHERE id = ?;");
            if (!stmt.valid()) return p;
            stmt.bind(1, player_id);
            if (stmt.step() == DbResult::Ok) {
                p.displayName = stmt.column_text(0);
                p.avatarUrl = stmt.column_text(1);
                p.language = stmt.column_text(2);
                p.metadata = stmt.column_text(3);
            }
            return p;
        },
        profile);
    return profile;
}

// ---------------------------------------------------------------------------
// GDPR export / delete (section 2.1)
// ---------------------------------------------------------------------------
std::string AccountEngine::export_account(int player_id) {
    // Sync db read of all framework-managed data for the player, then assemble
    // into a single JSON string (section 2.1 data portability). WAL makes the
    // read micro-to-millisecond; the global strand is briefly blocked.
    // Leaderboard data lives in memory (global strand); collect it BEFORE the
    // db read so it can be merged into the JSON output (section 2.1 GDPR:
    // export must cover leaderboard records).
    nlohmann::json lb_json = nlohmann::json::array();
    if (hooks_.export_leaderboard_data) {
        auto records = hooks_.export_leaderboard_data(player_id);
        for (const auto& [name, score] : records) {
            nlohmann::json e;
            e["leaderboard"] = name;
            e["score"] = score;
            lb_json.push_back(std::move(e));
        }
    }
    std::string result;
    db_io_.post_read<std::string>(
        [player_id, lb_json = std::move(lb_json)](Database& db) -> std::string {
            nlohmann::json out;
            out["playerId"] = player_id;

            // Account + player core (including extra_data BLOB for GDPR
            // export completeness — section 2.1 G1: export ALL framework-
            // managed data).
            Statement ap = db.prepare(
                "SELECT a.email, a.created_at, a.last_login_at, a.banned_until,"
                " p.display_name, p.avatar_url, p.language, p.metadata,"
                " p.wallet, p.extra_data"
                " FROM accounts a"
                " JOIN players p ON p.account_id = a.id"
                " WHERE p.id = ?;");
            if (ap.valid()) {
                ap.bind(1, player_id);
                if (ap.step() == DbResult::Ok) {
                    out["email"] = ap.column_text(0);
                    out["createdAt"] = ap.column_int64(1);
                    out["lastLoginAt"] = ap.column_int64(2);
                    out["bannedUntil"] = ap.column_int64(3);
                    out["displayName"] = ap.column_text(4);
                    out["avatarUrl"] = ap.column_text(5);
                    out["language"] = ap.column_text(6);
                    out["metadata"] = ap.column_text(7);
                    out["wallet"] = ap.column_text(8);
                    // extra_data is a BLOB; export as hex string for JSON.
                    auto blob = ap.column_blob(9);
                    if (!blob.empty()) {
                        std::string hex;
                        hex.reserve(blob.size() * 2);
                        static const char hexchars[] = "0123456789abcdef";
                        for (uint8_t b : blob) {
                            hex.push_back(hexchars[b >> 4]);
                            hex.push_back(hexchars[b & 0x0F]);
                        }
                        out["extraData"] = hex;
                    } else {
                        out["extraData"] = "";
                    }
                }
            }

            // Wallet ledger entries (newest-first).
            nlohmann::json ledger = nlohmann::json::array();
            Statement wl = db.prepare(
                "SELECT id, currency, amount, metadata, timestamp"
                " FROM wallet_ledger WHERE player_id = ?"
                " ORDER BY id DESC;");
            if (wl.valid()) {
                wl.bind(1, player_id);
                while (wl.step() == DbResult::Ok) {
                    nlohmann::json e;
                    e["id"] = wl.column_int64(0);
                    e["currency"] = wl.column_text(1);
                    e["amount"] = wl.column_int64(2);
                    e["metadata"] = wl.column_text(3);
                    e["timestamp"] = wl.column_int64(4);
                    ledger.push_back(std::move(e));
                }
            }
            out["walletLedger"] = std::move(ledger);

            // Storage objects owned by the player.
            nlohmann::json storage = nlohmann::json::array();
            Statement so = db.prepare(
                "SELECT id, collection, key, permission, version,"
                " created_at, updated_at"
                " FROM storage_objects WHERE owner_id = ?"
                " ORDER BY id;");
            if (so.valid()) {
                so.bind(1, player_id);
                while (so.step() == DbResult::Ok) {
                    nlohmann::json e;
                    e["id"] = so.column_int64(0);
                    e["collection"] = so.column_text(1);
                    e["key"] = so.column_text(2);
                    e["permission"] = so.column_int(3);
                    e["version"] = so.column_int64(4);
                    e["createdAt"] = so.column_int64(5);
                    e["updatedAt"] = so.column_int64(6);
                    storage.push_back(std::move(e));
                }
            }
            out["storageObjects"] = std::move(storage);

            // Chat messages authored by the player.
            nlohmann::json chats = nlohmann::json::array();
            Statement cm = db.prepare(
                "SELECT id, channel_id, message, timestamp"
                " FROM chat_messages WHERE sender_id = ?"
                " ORDER BY id;");
            if (cm.valid()) {
                cm.bind(1, player_id);
                while (cm.step() == DbResult::Ok) {
                    nlohmann::json e;
                    e["id"] = cm.column_int64(0);
                    e["channelId"] = cm.column_text(1);
                    e["message"] = cm.column_text(2);
                    e["timestamp"] = cm.column_int64(3);
                    chats.push_back(std::move(e));
                }
            }
            out["chatMessages"] = std::move(chats);

            // Notifications addressed to the player.
            nlohmann::json notifs = nlohmann::json::array();
            Statement nt = db.prepare(
                "SELECT id, code, content, sender_id, created_at, read"
                " FROM notifications WHERE player_id = ?"
                " ORDER BY id;");
            if (nt.valid()) {
                nt.bind(1, player_id);
                while (nt.step() == DbResult::Ok) {
                    nlohmann::json e;
                    e["id"] = nt.column_int64(0);
                    e["code"] = nt.column_int(1);
                    e["content"] = nt.column_text(2);
                    e["senderId"] = nt.column_int(3);
                    e["createdAt"] = nt.column_int64(4);
                    e["read"] = (nt.column_int(5) != 0);
                    notifs.push_back(std::move(e));
                }
            }
            out["notifications"] = std::move(notifs);

            // Leaderboard records (collected on the global strand before the
            // db read; section 2.1 GDPR: export must cover leaderboard data).
            out["leaderboardRecords"] = lb_json;

            return out.dump();
        },
        result);
    return result;
}

void AccountEngine::delete_account(int player_id) {
    // Section 2.1: revoke all tokens first (so any in-flight authenticated
    // request is rejected), then disconnect all connections, then post a
    // single-transaction delete to db_io (returns immediately; runs
    // asynchronously). This revoke-then-disconnect order matches
    // change_password and ban_account (P1: invalidate credentials before
    // tearing down the connection so the disconnect handler cannot be
    // raced by a reconnect using the old token).
    tokens_.revokeAll(player_id);
    auto sessions = session_manager_.find_sessions_by_player(player_id);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == Session::Phase::kClosed) continue;
        s->set_disconnect_reason(Session::DisconnectReason::kKicked);
        if (hooks_.onPlayerDisconnected) {
            hooks_.onPlayerDisconnected(player_id, s->session_id(), true);
        }
        s->close(Session::DisconnectReason::kKicked);
    }
    online_players_.erase(player_id);
    // Section 2.1 GDPR: remove the player from all in-memory leaderboards
    // (leaderboard data is not in SQLite; the db transaction below only
    // covers persisted rows).
    if (hooks_.remove_player_from_leaderboards) {
        hooks_.remove_player_from_leaderboards(player_id);
    }
    // Section 2.2: drop the room seat before the row disappears, otherwise it
    // lingers until the grace / all-offline timer fires.
    if (hooks_.remove_player_from_room) {
        hooks_.remove_player_from_room(player_id);
    }
    // Brute-force failure windows for the account's email are left to
    // cleanup_brute_force (sliding-window expiry); deleting the account does
    // not auto-clear them, which is the safe default (a re-registered account
    // inherits no special privilege).

    PostResult pr = db_io_.post(DbTaskType::ImmediateSave,
        [player_id](Database& db) {
            // Single transaction: delete all framework-managed rows for the
            // player. accounts is deleted LAST (FK reference from players).
            Transaction tx(db);

            // Resolve account_id for the accounts row delete.
            int account_id = 0;
            {
                Statement get = db.prepare(
                    "SELECT account_id FROM players WHERE id = ?;");
                if (!get.valid()) {
                    tx.rollback();
                    return;
                }
                get.bind(1, player_id);
                if (get.step() != DbResult::Ok) {
                    // Player row not present: nothing to delete.
                    tx.rollback();
                    return;
                }
                account_id = get.column_int(0);
            }

            // Per-table deletes (owner_id / player_id / sender_id columns).
            // Shared helper, identical to the purge path.
            delete_player_owned_rows(db, player_id);

            // Players row (FK child) before accounts row (FK parent).
            {
                Statement stmt = db.prepare(
                    "DELETE FROM players WHERE id = ?;");
                if (stmt.valid()) {
                    stmt.bind(1, player_id);
                    stmt.step();
                }
            }
            {
                Statement stmt = db.prepare(
                    "DELETE FROM accounts WHERE id = ?;");
                if (stmt.valid()) {
                    stmt.bind(1, account_id);
                    stmt.step();
                }
            }

            tx.commit();
            LOG_INFO("account") << "delete_account committed player="
                                << player_id;
        });
    if (pr == PostResult::Timeout) {
        LOG_ERROR("account") << "delete_account timed out (queue full)"
                             << " player=" << player_id;
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("account") << "delete_account skipped (db_io shutdown)"
                            << " player=" << player_id;
    }
}

// ---------------------------------------------------------------------------
// Brute-force protection (section 2.1)
// ---------------------------------------------------------------------------
bool AccountEngine::is_ip_blacklisted(const std::string& ip) const {
    if (ip.empty()) return false;
    auto it = ip_locks_.find(ip);
    if (it == ip_locks_.end()) return false;
    // Monotonic steady_clock (problem 4); NTP/clock changes cannot extend or
    // clear locks.
    return it->second > steady_now_ms();
}

bool AccountEngine::is_account_locked(const std::string& email,
                                      const std::string& ip) const {
    const int64_t now = steady_now_ms();
    auto eit = email_locks_.find(email);
    if (eit != email_locks_.end() && eit->second > now) {
        return true;
    }
    auto iit = ip_locks_.find(ip);
    if (iit != ip_locks_.end() && iit->second > now) {
        return true;
    }
    return false;
}

int AccountEngine::record_login_failure(const std::string& email,
                                        const std::string& ip) {
    // Monotonic steady_clock (problem 4): lock expiry / sliding windows are
    // immune to wall-clock jumps.
    const int64_t now = steady_now_ms();
    const int64_t email_window_ms =
        static_cast<int64_t>(security_.email_lock_window_min) * 60 * 1000;
    const int64_t ip_window_ms =
        static_cast<int64_t>(security_.ip_lock_window_min) * 60 * 1000;

    // Track whether THIS call caused a lock so the documented return value
    // (AccountLocked) is honoured while still falling through to record the
    // IP failure (B2: IP tracking is independent of email tracking).
    bool email_locked_now = false;

    // Email sliding window.
    if (!email.empty()) {
        auto& vec = email_failures_[email];
        vec.push_back(now);
        // Drop entries outside the window.
        const int64_t cutoff = now - email_window_ms;
        vec.erase(std::remove_if(vec.begin(), vec.end(),
                                 [cutoff](int64_t ts) { return ts < cutoff; }),
                  vec.end());
        if (static_cast<int>(vec.size()) >= security_.email_lock_threshold) {
            const int64_t lock_until =
                now + static_cast<int64_t>(security_.email_lock_duration_min)
                          * 60 * 1000;
            email_locks_[email] = lock_until;
            email_locked_now = true;
            // Section 7: do not log email (PII). lock_until is non-sensitive
            // operational metadata needed for ops triage.
            LOG_WARN("account") << "email locked (brute force)"
                                << " until=" << lock_until;
            // Do NOT return early: the IP failure must still be recorded so
            // that an attacker cycling emails cannot evade the IP blacklist
            // (B2: IP tracking is independent of email tracking).
        }
    }

    // IP sliding window (separate tracking, independent threshold).
    if (!ip.empty()) {
        auto& vec = ip_failures_[ip];
        vec.push_back(now);
        const int64_t cutoff = now - ip_window_ms;
        vec.erase(std::remove_if(vec.begin(), vec.end(),
                                 [cutoff](int64_t ts) { return ts < cutoff; }),
                  vec.end());
        if (static_cast<int>(vec.size()) >= security_.ip_lock_threshold) {
            const int64_t lock_until =
                now + static_cast<int64_t>(security_.ip_lock_duration_min)
                          * 60 * 1000;
            ip_locks_[ip] = lock_until;
            // Section 7: do not log ip (PII). lock_until is non-sensitive
            // operational metadata needed for ops triage.
            LOG_WARN("account") << "ip blacklisted (brute force)"
                                << " until=" << lock_until;
            return err_code::AccountLocked;
        }
    }
    // Honour the documented contract: return AccountLocked if the email was
    // locked by this call (even though IP recording fell through above).
    if (email_locked_now) {
        return err_code::AccountLocked;
    }
    return 0;
}

void AccountEngine::cleanup_brute_force() {
    const int64_t now = steady_now_ms();  // monotonic (problem 4)
    const int64_t email_window_ms =
        static_cast<int64_t>(security_.email_lock_window_min) * 60 * 1000;
    const int64_t ip_window_ms =
        static_cast<int64_t>(security_.ip_lock_window_min) * 60 * 1000;

    // Drop expired locks.
    for (auto it = email_locks_.begin(); it != email_locks_.end();) {
        if (it->second <= now) {
            it = email_locks_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = ip_locks_.begin(); it != ip_locks_.end();) {
        if (it->second <= now) {
            it = ip_locks_.erase(it);
        } else {
            ++it;
        }
    }

    // Trim failure timestamps outside the sliding windows.
    const int64_t email_cutoff = now - email_window_ms;
    for (auto& kv : email_failures_) {
        auto& vec = kv.second;
        vec.erase(std::remove_if(vec.begin(), vec.end(),
                                 [email_cutoff](int64_t ts) {
                                     return ts < email_cutoff;
                                 }),
                  vec.end());
    }
    const int64_t ip_cutoff = now - ip_window_ms;
    for (auto& kv : ip_failures_) {
        auto& vec = kv.second;
        vec.erase(std::remove_if(vec.begin(), vec.end(),
                                 [ip_cutoff](int64_t ts) {
                                     return ts < ip_cutoff;
                                 }),
                  vec.end());
    }

    // Drop empty failure vectors so the maps do not grow unbounded.
    for (auto it = email_failures_.begin(); it != email_failures_.end();) {
        if (it->second.empty()) {
            it = email_failures_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = ip_failures_.begin(); it != ip_failures_.end();) {
        if (it->second.empty()) {
            it = ip_failures_.erase(it);
        } else {
            ++it;
        }
    }
}

// ---------------------------------------------------------------------------
// Operations management (section 2.6: ban / unban / kick / list)
// ---------------------------------------------------------------------------

void AccountEngine::ban_account(int player_id, int64_t duration_sec) {
    // banned_until convention: 0 = clean, -1 = permanent, >now = temporary.
    const int64_t banned_until = (duration_sec <= 0)
        ? -1
        : system_now_ms() + duration_sec * 1000;

    // 1. Persist the ban so the login path rejects future logins (section 2.6
    //    line 318: "verify banned_until at login to reject login").
    auto ban_result = db_io_.post(DbTaskType::ImmediateSave,
        [player_id, banned_until](Database& db) {
            Statement stmt = db.prepare(
                "UPDATE accounts SET banned_until = ?"
                " WHERE id = (SELECT account_id FROM players WHERE id = ?);");
            if (stmt.valid()) {
                stmt.bind(1, banned_until);
                stmt.bind(2, player_id);
                stmt.step();
            }
        });
    if (ban_result != PostResult::Accepted) {
        // Persistence failed: the ban is NOT recorded in the DB. If we
        // proceed to revoke tokens and disconnect, the player can immediately
        // re-login (login_email reads banned_until from DB, which is still 0).
        // Abort the real-time effect so the ban is simply not applied — the
        // caller can retry. Logging only would make the ban ineffective.
        LOG_ERROR("account") << "ban_account: failed to persist ban status"
                             << " player=" << player_id
                             << " result=" << static_cast<int>(ban_result)
                             << ", aborting real-time effect";
        return;
    }

    // 2. Real-time effect (section 2.6 line 318): invalidate tokens BEFORE
    //    disconnecting (TD1: immediate token destruction). Order:
    //    revokeAll -> save data -> fire onPlayerDisconnected -> close.
    tokens_.revokeAll(player_id);
    save_player_data_async(player_id);
    auto sessions = session_manager_.find_sessions_by_player(player_id);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == Session::Phase::kClosed) continue;
        s->set_disconnect_reason(Session::DisconnectReason::kKicked);
        if (hooks_.onPlayerDisconnected) {
            hooks_.onPlayerDisconnected(player_id, s->session_id(), true);
        }
        s->close(Session::DisconnectReason::kKicked);
    }
    online_players_.erase(player_id);

    LOG_INFO("account") << "ban_account player=" << player_id
                        << " duration_sec=" << duration_sec
                        << " banned_until=" << banned_until;
}

void AccountEngine::unban_account(int player_id) {
    db_io_.post(DbTaskType::ImmediateSave,
        [player_id](Database& db) {
            Statement stmt = db.prepare(
                "UPDATE accounts SET banned_until = 0"
                " WHERE id = (SELECT account_id FROM players WHERE id = ?);");
            if (stmt.valid()) {
                stmt.bind(1, player_id);
                stmt.step();
            }
        });
    LOG_INFO("account") << "unban_account player=" << player_id;
}

void AccountEngine::kick_player(int player_id) {
    // Section 5.2: kicked players must have their data saved via onPlayerSave
    // and posted to db_io before disconnecting (same as ban_account / logout).
    // Order: save data -> fire onPlayerDisconnected -> close -> erase.
    save_player_data_async(player_id);
    auto sessions = session_manager_.find_sessions_by_player(player_id);
    for (auto& s : sessions) {
        if (!s) continue;
        if (s->phase() == Session::Phase::kClosed) continue;
        s->set_disconnect_reason(Session::DisconnectReason::kKicked);
        if (hooks_.onPlayerDisconnected) {
            hooks_.onPlayerDisconnected(player_id, s->session_id(), true);
        }
        s->close(Session::DisconnectReason::kKicked);
    }
    // Remove from the online table so the dirty-queue sync does not re-save
    // the player (the immediate save above already covers it). Matches
    // ban_account's teardown pattern.
    online_players_.erase(player_id);
    LOG_INFO("account") << "kick_player player=" << player_id;
}

std::vector<AccountEngine::OnlinePlayerSummary>
AccountEngine::list_online_players(int offset, int limit) const {
    std::vector<OnlinePlayerSummary> result;
    if (limit <= 0) return result;
    int idx = 0;
    for (const auto& kv : online_players_) {
        if (idx < offset) { ++idx; continue; }
        if (static_cast<int>(result.size()) >= limit) break;
        OnlinePlayerSummary s;
        s.player_id = kv.first;
        s.display_name = kv.second.displayName;
        result.push_back(std::move(s));
        ++idx;
    }
    return result;
}

// ---------------------------------------------------------------------------
// Disconnect handling (called by SessionManager's disconnect path)
// ---------------------------------------------------------------------------
void AccountEngine::handle_disconnect(std::shared_ptr<Session> session) {
    if (!session) return;
    const int player_id = session->player_id();
    if (player_id == 0) {
        return;  // never bound (Phase 1/2 disconnect, no player session)
    }
    const std::uint64_t sid = session->session_id();
    const auto reason = session->disconnect_reason();
    const bool intentional =
        (reason == Session::DisconnectReason::kKicked ||
         reason == Session::DisconnectReason::kLogout);

    if (intentional) {
        // Logout / single-end-login kick / change_password / delete_account:
        // the caller already revoked the token, saved data, and fired the
        // hook. handle_disconnect is a no-op so disconnect handling is not
        // double-applied (section 2.1: token destruction scenario boundary).
        return;
    }

    // Stale-disconnect guard: if the player already reconnected on a new
    // session (0x0012 reconnect or single-end replacement raced ahead of
    // this old session's async disconnect handler), this handler MUST be a
    // no-op. Otherwise saving the stale snapshot could overwrite newer
    // in-memory state, onPlayerDisconnected(false) would mis-report the
    // still-online player as offline to the host, and erasing the
    // online_players_ entry would corrupt the new session's data. Mirrors
    // the dc_wrapper replaced-session check in server_bootstrap.cpp.
    {
        const auto sessions = session_manager_.find_sessions_by_player(
            player_id);
        for (const auto& other : sessions) {
            if (other &&
                other->session_id() != sid &&
                other->phase() != Session::Phase::kClosed) {
                return;  // replaced; new session owns the player state
            }
        }
    }

    // Unintentional disconnect (network drop / heartbeat timeout / protocol
    // violation / version rejected): per section 2.1, the access token is
    // PRESERVED for the reconnect window (natural expiry, not immediate
    // destruction). Save the player's data and fire the hook with
    // intentional=false so the host can preserve room seats.
    save_player_data_async(player_id);
    if (hooks_.onPlayerDisconnected) {
        hooks_.onPlayerDisconnected(player_id, sid, false);
    }
    // Section 5.2 掉线保留: in-match players retain the in-memory object so a
    // reconnect within the access-token window reuses it (no DB reload); the
    // token stays valid for reconnect (0x0012) and cleanup_expired_tokens
    // eventually purges both once the refresh token expires. Non-in-match
    // players follow the normal offline flow: the data was saved above, so
    // remove them from the online map (a later reconnect reloads from db).
    // When the is_player_in_match hook is unset (Step 5), treat as
    // non-in-match so no player is inadvertently retained.
    const bool in_match = hooks_.is_player_in_match
        ? hooks_.is_player_in_match(player_id)
        : false;
    if (!in_match) {
        online_players_.erase(player_id);
    }
}

// ---------------------------------------------------------------------------
// Periodic maintenance
// ---------------------------------------------------------------------------
std::size_t AccountEngine::cleanup_expired_tokens() {
    // Monotonic steady_clock for expiry checks (problem 4).
    const int64_t now = steady_now_ms();
    std::size_t purged = tokens_.cleanupExpired(
        security_.access_token_expire_sec,
        security_.refresh_token_expire_sec,
        now);

    // Purge online_players_ entries whose tokens have all expired (player
    // disconnected unintentionally and never reconnected within the refresh
    // window). Save the data first so any in-memory changes since the last
    // flush are not lost.
    for (auto it = online_players_.begin(); it != online_players_.end();) {
        auto sessions = tokens_.activeSessions(
            it->first,
            security_.access_token_expire_sec,
            security_.refresh_token_expire_sec);
        if (sessions.empty()) {
            save_player_data_async(it->first);
            it = online_players_.erase(it);
        } else {
            ++it;
        }
    }
    return purged;
}

void AccountEngine::touch_session(int player_id, std::uint64_t session_id) {
    // Global strand. Slide the access-token expiry forward so the 1-hour window
    // tracks real connection activity (section 2.1). The activity hook invoked
    // by the SessionManager on every valid business message calls this.
    // Problem 4: pass a monotonic steady_clock timestamp; TokenManager updates
    // the display wall-clock field itself.
    tokens_.touchBySession(player_id, session_id, steady_now_ms());
}

void AccountEngine::flush_dirty_players() {
    // Dirty-batch flush (DirtyBatchSync: skip + retry next cycle if full).
    // Section 5.2 two-step flow: (1) on the global strand, for each dirty
    // player still online, call onPlayerSave to collect the host's
    // extra_data; (2) post the collected batch to db_io and execute ALL
    // UPDATEs in a SINGLE database transaction.
    //
    // Step 1: collect snapshots on the global strand.
    std::vector<OnlinePlayerData> snapshots;
    for (auto& kv : online_players_) {
        if (!kv.second.dirty) {
            continue;
        }
        if (hooks_.onPlayerSave) {
            kv.second.extraData = hooks_.onPlayerSave(kv.second.playerId);
        }
        snapshots.push_back(kv.second);  // copy snapshot
    }
    if (snapshots.empty()) {
        return;
    }

    // Step 2: post ONE task to db_io that wraps all UPDATEs in a single
    // transaction (section 5.2: "在单个数据库事务中执行所有 UPDATE").
    PostResult pr = db_io_.post(DbTaskType::DirtyBatchSync,
        [snapshots = std::move(snapshots)](Database& db) {
            Transaction tx(db);
            Statement stmt = db.prepare(
                "UPDATE players SET"
                " display_name = ?, avatar_url = ?, language = ?,"
                " metadata = ?, wallet = ?, extra_data = ?"
                " WHERE id = ?;");
            if (!stmt.valid()) {
                LOG_ERROR("account") << "flush_dirty prepare failed";
                return;  // tx rolls back on destruction
            }
            for (const auto& snap : snapshots) {
                stmt.reset_bindings();
                stmt.bind(1, snap.displayName);
                stmt.bind(2, snap.avatarUrl);
                stmt.bind(3, snap.language);
                stmt.bind(4, snap.metadata);
                stmt.bind(5, snap.walletJson.empty()
                                 ? std::string("{}")
                                 : snap.walletJson);
                const void* blob =
                    snap.extraData.empty()
                        ? static_cast<const void*>("")
                        : static_cast<const void*>(snap.extraData.data());
                stmt.bind(6, blob,
                          static_cast<int>(snap.extraData.size()));
                stmt.bind(7, snap.playerId);
                DbResult r = stmt.step();
                if (r != DbResult::Done) {
                    LOG_ERROR("account") << "flush_dirty update failed"
                                         << " player=" << snap.playerId;
                    // Continue with remaining players; the transaction will
                    // commit the successful ones (section 5.2: log + no
                    // retry for individual failures).
                }
            }
            tx.commit();
        });

    // Clear dirty flags only if the batch post was Accepted.
    if (pr == PostResult::Accepted) {
        for (auto& kv : online_players_) {
            if (kv.second.dirty) {
                kv.second.dirty = false;
            }
        }
    }
    // SkippedRetry / Dropped / Shutdown: keep dirty=true for next cycle.
}

}  // namespace galaxy::core::account
