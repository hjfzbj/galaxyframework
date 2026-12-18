// account/account_engine.hpp
//
// Account system engine (section 2.1 of server_design.md). Owns registration,
// three authentication methods (email+password / device id / custom id),
// connection-bound session management with single-end-login replacement,
// token issuance & rotation, brute-force protection, the in-memory wallet,
// player profile, and GDPR export / delete.
//
// Threading model (section 2.1 / 3.1):
//   * Every public method is invoked on the global strand. The caller (the
//     step-6 message router) is responsible for posting onto the strand; the
//     engine performs no internal locking.
//   * bcrypt work (registration hashing, email-login verification, password
//     change) is CPU-intensive and is dispatched to the ComputePool. Its
//     completion handler is posted back to the global strand's io_context,
//     which then re-posts onto the global strand so all state mutation stays
//     serialised. The methods taking a completion callback return immediately
//     after submitting the work; the callback is later invoked on the global
//     strand with the outcome.
//   * Database reads use the sync-blocking post_read (section 5.2: WAL reads
//     are micro-to-millisecond, the only sanctioned global-strand block).
//     Database writes are async via post() / post_sync_write().
//
// The engine does NOT own the io_context, the db_io thread, the compute pool
// or the session manager; it holds references supplied by the step-7 assembly.
//
// Hooks: the engine drives game-logic notifications through a struct of
// std::function callbacks (AccountHooks). onPlayerDisconnected in particular
// is delivered as a callback so the host can re-post it onto the affected
// connection's room strand without the account module taking a dependency on
// the room subsystem (section 2.1: "post onPlayerDisconnected to the old
// connection's room strand (or global strand)").
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <boost/asio.hpp>

#include <boost/asio/steady_timer.hpp>

#include "account_constants.hpp"
#include "galaxy_export.h"
#include "session.hpp"          // GlobalStrand, Session
#include "token_manager.hpp"

namespace galaxy::core::config { struct SecurityConfig; struct DatabaseConfig; }

namespace galaxy::core::net {
class SessionManager;
class Session;
}  // namespace galaxy::core::net

namespace galaxy::core::db { class DbIoThread; }

namespace galaxy::core::concurrency { class ComputePool; }

namespace galaxy {

// Profile struct re-used from the public types header (section 6.1).
struct PlayerProfile;

}  // namespace galaxy

namespace galaxy::core::account {

// In-memory snapshot of a logged-in player. The wallet JSON and profile fields
// are mutated on the global strand and persisted asynchronously through the
// dirty-flag mechanism (section 2.1 wallet). `walletVersion` is an in-memory
// only optimistic-concurrency counter for purchaseItem (resets to 0 on
// restart; clients pass -1 to skip the check after reconnect).
struct OnlinePlayerData {
    int playerId = 0;
    std::string walletJson;          // serialised wallet object
    int64_t walletVersion = kInitialWalletVersion;
    std::string displayName;
    std::string avatarUrl;
    std::string language;
    std::string metadata;
    std::vector<uint8_t> extraData;
    bool dirty = false;
};

// Game-logic callbacks. Wired by step 6 / step 7. All are invoked on the
// global strand; onPlayerDisconnected may internally re-post onto a room
// strand. Empty callbacks are treated as no-ops.
struct AccountHooks {
    // After a successful registration commit. playerId is players.id.
    std::function<void(int player_id)> onPlayerRegistered;
    // After device-id authentication (login or first-time auto-create).
    std::function<void(int player_id, const std::string& device_id)> onDeviceAuth;
    // After custom-id authentication.
    std::function<void(int player_id, const std::string& custom_id)> onCustomAuth;
    // Synchronous purchase gate (section 2.1 purchaseItem). Returns false to
    // reject the purchase (error 4003). MUST NOT touch db_io inside.
    std::function<bool(int player_id, const std::string& item_id,
                       int64_t price, const std::string& currency)> onPurchaseItem;
    // Player disconnect notification. `intentional` is true for active logout
    // or single-end-login replacement, false for network drop / timeout.
    std::function<void(int player_id, std::uint64_t session_id,
                       bool intentional)> onPlayerDisconnected;
    // Before a single-end-login replacement kicks the old session (section
    // 2.1 S2: exit matchmaker pool BEFORE revoking the old token). Called
    // on the global strand after finding the existing session but before
    // tokens_.revokeAll. Wired to MatchEngine::on_player_disconnect by the
    // bootstrap. No-op if empty or the player is not in the matchmaker.
    std::function<void(int player_id)> onBeforeSessionReplaced;
    // After the player record is loaded from the DB (section 5.1). `data` is
    // the raw extra_data BLOB. The host may use it to initialize in-memory
    // game state. Runs on the global strand.
    std::function<void(int player_id,
                       const std::vector<uint8_t>& data)> onPlayerLoaded;
    // Collect the host's serialized player data before a DB save (section 5.1
    // / 5.2). MUST be a pure function (no side effects): the framework may
    // call it in dirty-queue sync, offline save, and batch save. Returns the
    // bytes to persist into the extra_data BLOB. Runs on the global strand.
    std::function<std::vector<uint8_t>(int player_id)> onPlayerSave;
    // Query whether the player is currently in an active match (section 5.2
    // 掉线保留: only in-match players retain the in-memory object on a passive
    // disconnect / single-end-login replacement; non-in-match players follow
    // the normal offline flow). Wired by the bootstrap to RoomEngine. Returns
    // false when unset (Step 5: no host) so no player is inadvertently
    // retained. Runs on the global strand; reads only global-strand state.
    std::function<bool(int player_id)> is_player_in_match;
    // Reconnect a player to their preserved room seat on a 0x0012 reconnect
    // (section 2.2, problem 1). Asynchronous: the hook must invoke `done`
    // exactly once with ReconnectFailed or Success. Wired by the bootstrap to
    // RoomEngine::reconnect_player (which always delivers its result on the
    // global strand and calls back exactly once); player_id==0 / not in a
    // room calls done(Success) immediately, can_reconnect_to_room failure
    // calls done(ReconnectFailed) immediately. Empty hook = no-op success.
    // Runs on the global strand.
    std::function<void(int player_id, std::function<void(int err_code)> done)>
        reconnect_player_to_room;
    // GDPR export (section 2.1): export all leaderboard records for a player.
    // Returns a list of (board_name, score) pairs. Wired by the bootstrap to
    // LeaderboardEngine. Returns an empty list if unset (Step 5: no host).
    std::function<std::vector<std::pair<std::string, int64_t>>(int player_id)>
        export_leaderboard_data;
    // GDPR delete (section 2.1): remove a player from all leaderboards. Wired
    // by the bootstrap to LeaderboardEngine. No-op if unset (Step 5: no host).
    std::function<void(int player_id)> remove_player_from_leaderboards;
    // Before the row is deleted: drop the player's room seat (section 2.2).
    // Without this the seat lingers until the prepare-disconnect grace timer
    // (60s) or the all-offline timeout (120s) fires, leaving the room's player
    // count wrong for that window. Must hop to the room strand internally.
    std::function<void(int player_id)> remove_player_from_room;
};

// Callback signatures for asynchronous auth operations.
using ResultCallback = std::function<void(int err_code, int player_id)>;
using TokenCallback  = std::function<void(int err_code, int player_id,
                                          const TokenPair& tokens)>;
using StatusCallback = std::function<void(int err_code)>;

class GALAXY_API AccountEngine {
public:
    AccountEngine(galaxy::core::db::DbIoThread& db_io,
                  galaxy::core::concurrency::ComputePool& compute_pool,
                  galaxy::core::net::SessionManager& session_manager,
                  galaxy::core::net::GlobalStrand& global_strand,
                  const galaxy::core::config::SecurityConfig& security,
                  const galaxy::core::config::DatabaseConfig& database);
    ~AccountEngine();

    AccountEngine(const AccountEngine&) = delete;
    AccountEngine& operator=(const AccountEngine&) = delete;

    // Wire game-logic hooks. Must be called once before any auth operation.
    void set_hooks(AccountHooks hooks);

    // ---- Registration (section 2.1) ----------------------------------------
    // Validates email/password, hashes the password asynchronously on the
    // compute pool, then atomically INSERTs account+player in one db_io
    // transaction (catching the UNIQUE constraint for EmailAlreadyExists).
    // On success the onPlayerRegistered hook fires and `cb` receives the new
    // player id. Error codes: EmailFormatInvalid / PasswordTooWeak /
    // EmailAlreadyExists / ServerBusy.
    void register_account(const std::string& email,
                          const std::string& password,
                          const std::string& client_ip,
                          ResultCallback cb);

    // ---- Authentication (section 2.1) --------------------------------------
    // Email + password login. bcrypt verify runs on the compute pool; on
    // success a single-end-login replacement is performed and a fresh token
    // pair is issued. `session` is bound to the player on success.
    void login_email(const std::string& email,
                     const std::string& password,
                     const std::string& client_ip,
                     std::shared_ptr<galaxy::core::net::Session> session,
                     TokenCallback cb);

    // Device-id authentication (0x0014). Auto-creates a virtual account on
    // first use (no password). Synchronous: lookup-or-create via sync db_io,
    // then single-end-login + token issue. `cb` receives the token pair.
    void login_device(const std::string& device_id,
                      const std::string& client_ip,
                      std::shared_ptr<galaxy::core::net::Session> session,
                      TokenCallback cb);

    // Custom-id authentication (0x0015). Same flow as device auth but the id
    // is stored verbatim and the virtual email uses the custom domain.
    void login_custom(const std::string& custom_id,
                      const std::string& client_ip,
                      std::shared_ptr<galaxy::core::net::Session> session,
                      TokenCallback cb);

    // Reconnect (0x0012). Validates the presented access token against the
    // in-memory store and rebinds `session` to the player. The binding,
    // token rebind, old-session kick and data load happen only AFTER the
    // asynchronous room-seat restore succeeds (problem 1); on failure the
    // session stays unauthenticated (kPhase2PostVersionCheck) and cb receives
    // ReconnectFailed. No new tokens are issued.
    void reconnect(const std::string& access_token,
                   std::shared_ptr<galaxy::core::net::Session> session,
                   ResultCallback cb);

    // Refresh-token rotation (0x0013). Validates the refresh token, invalidates
    // it, and issues a brand-new access/refresh pair (replay protection). On
    // success the bound session's token hash is updated in place (problem 2);
    // on kInvalid/kExpired the affected bound connection is closed (its token
    // is already gone) before replying. The new pair is returned via `cb`.
    void refresh_token(const std::string& refresh_token,
                       const std::string& client_ip,
                       TokenCallback cb);

    // Active logout (0x0004). Revokes the session token bound to `session`,
    // persists player data, and closes the connection. Synchronous.
    void logout(std::shared_ptr<galaxy::core::net::Session> session);

    // Change password. Verifies the old password (bcrypt, async), updates the
    // hash, then invalidates ALL tokens and disconnects ALL connections.
    void change_password(int player_id,
                         const std::string& old_password,
                         const std::string& new_password,
                         StatusCallback cb);
    // Synchronous variant for the IGalaxyService::changePassword SDK API
    // (section 2.1: changePassword has no client message ID; exposed via the
    // test_plugin RPC path). bcrypt verify+hash runs INLINE on the calling
    // (global strand) thread instead of the compute pool, so the method
    // returns the error code directly. Same post-result semantics as the
    // async variant: DB write is fire-and-forget (ImmediateSave); tokens are
    // revoked and sessions disconnected before returning.
    int change_password_sync(int player_id,
                             const std::string& old_password,
                             const std::string& new_password);

    // Client-facing change password (message 0x0016, section 2.1). Thin
    // wrapper over the async change_password(): it keeps the bcrypt work on
    // the compute pool (the sync variant would block the global strand for
    // ~250ms per call) and reports the result through StatusCallback.
    // The caller MUST have already verified that the connection is bound and
    // passed that session's player_id; no identifier is taken from the wire.
    void change_password_authenticated(int player_id,
                                       const std::string& old_password,
                                       const std::string& new_password,
                                       StatusCallback cb);

    // ---- Admin (GM) operations (section 2.6) --------------------------------
    // Force-reset a password without knowing the old one. Rejects virtual
    // (device/custom-id) accounts: their password_hash is the sentinel
    // "!nopassword", and writing a real hash would turn the framework-
    // generated virtual mailbox into a password-login entry point, breaking
    // the section 2.1 "virtual accounts have no password" contract.
    // Returns 0 on success, 1002 PasswordTooWeak if the new password fails
    // validation, 1004 InvalidCredentials if the player does not exist,
    // 1009 DeviceIdInvalid if the account is virtual.
    int admin_reset_password(int player_id, const std::string& new_password);
    // Look up how many accounts have not logged in for `days` days
    // (never-logged-in accounts are measured from created_at). Read-only.
    // Returns the matching player ids, capped at `limit`.
    std::vector<int> find_inactive_players(int days, int limit) const;
    // Batch-delete inactive accounts (problem 10: timed framing + non-blocking
    // DirtyBatchSync). Skips players that are currently online. The first
    // frame runs synchronously and posts a bounded number of batches; further
    // frames are driven by a steady_timer so the global strand is never
    // blocked. In-memory cleanup happens per accepted batch (consistent with
    // the queued DB deletion). Returns the number of accounts queued in the
    // first frame; remaining progress is reported by frame logs.
    std::size_t purge_inactive_players(int days, std::size_t batch_size);

    // ---- Session management (section 2.1) ----------------------------------
    std::vector<galaxy::SessionInfo> get_active_sessions(int player_id) const;
    // Revoke the single session bound to `token_hash` and disconnect it.
    // Returns true if a matching session was found and kicked, false if no
    // live session is bound to that token (section 2.1 revokeSession: false =
    // session absent). Global strand only (deferred item 41: precise match).
    bool revoke_session(int player_id, const std::string& token_hash);

    // ---- Wallet (section 2.1) ----------------------------------------------
    // Returns the wallet JSON string. For online players the in-memory copy is
    // returned; otherwise a sync db read is performed.
    std::string get_wallet(int player_id);
    // Atomic currency update. op is "set" / "incr" / "decr". Returns 0 on
    // success, InsufficientBalance(4001) on a decr below zero.
    int update_wallet(int player_id, const std::string& currency,
                      int64_t amount, const std::string& op);
    // Batch update: same op applied to every player. All-or-nothing: if any
    // player would go negative on a decr, no mutation is applied and 4001 is
    // returned.
    int batch_update_wallet(const std::vector<int>& player_ids,
                            const std::string& currency, int64_t amount,
                            const std::string& op);
    // Atomic purchase (section 2.1). expected_version = -1 skips the version
    // check. Returns 0 / InsufficientBalance(4001) / HookRejectPurchase(4003)
    // / VersionConflict(5002).
    int purchase_item(int player_id, const std::string& item_id,
                      int64_t price, const std::string& currency,
                      int64_t expected_version);
    // Paginated ledger query (newest-first). cursor is the id of the last
    // entry of the previous page (0 for the first page).
    std::vector<galaxy::LedgerEntry> get_wallet_ledger(int player_id, int limit,
                                                       int64_t cursor);

    // ---- Profile (section 2.1) ---------------------------------------------
    // Updates display_name / avatar_url / language / metadata. Returns 0 on
    // success, a validation error code otherwise (field-length violations).
    int update_profile(int player_id, const std::string& display_name,
                       const std::string& avatar_url,
                       const std::string& language,
                       const std::string& metadata);
    galaxy::PlayerProfile get_player_profile(int player_id);

    // ---- GDPR (section 2.1) ------------------------------------------------
    // Export all framework-managed data for a player as a JSON string. Sync
    // db read (may briefly block the global strand under WAL).
    std::string export_account(int player_id);
    // Permanently delete a player and all related data. Disconnects all
    // connections first, then posts a single-transaction delete to db_io
    // (returns immediately; the delete runs asynchronously).
    void delete_account(int player_id);

    // ---- Brute-force protection (section 2.1) ------------------------------
    // Check whether `ip` is currently blacklisted. Called by the TCP/WS
    // listener at accept time, before the first byte is read.
    bool is_ip_blacklisted(const std::string& ip) const;
    // Record a login failure and (if thresholds are crossed) lock the email
    // and/or blacklist the IP. Returns AccountLocked(1005) if this failure
    // caused a lock, 0 otherwise.
    int record_login_failure(const std::string& email, const std::string& ip);
    // Check whether the email or IP is currently locked. Returns true if so.
    bool is_account_locked(const std::string& email, const std::string& ip) const;

    // ---- Disconnect handling (called by the SessionManager disconnect path) -
    // Invoked when a bound connection drops. Removes the session (if still
    // tracked), saves player data, and fires onPlayerDisconnected. The
    // `intentional` flag is derived from the session's disconnect reason
    // (kKicked / kLogout -> true, anything else -> false). If the session's
    // token was already revoked (e.g. by single-end-login kick or logout),
    // this is a no-op so disconnect handling is not double-applied.
    void handle_disconnect(std::shared_ptr<galaxy::core::net::Session> session);

    // ---- Token sliding-window refresh (section 2.1) ------------------------
    // Refresh the access-token lastActiveAt for the session bound to
    // (player_id, session_id). Called by the business-message activity hook on
    // every valid inbound message from a bound session, so the access token's
    // 1-hour sliding expiry tracks real connection activity. Global strand.
    void touch_session(int player_id, std::uint64_t session_id);

    // ---- Periodic maintenance ----------------------------------------------
    // Purge expired tokens (section 2.1: default 1 h cadence). Returns the
    // number of entries removed.
    std::size_t cleanup_expired_tokens();
    // Persist all dirty online players to db_io (dirty-queue flush). Driven
    // by the debounce timer (critical_debounce_ms) and the fallback sync
    // timer (sync_interval_sec) — both armed by start_timers(). May also be
    // called directly (shutdown path, batchSavePlayers API).
    void flush_dirty_players();
    // Arm the debounce + sync-interval timers (section 5.2). Must be called
    // once on the global strand after construction, before any mark_dirty.
    // Cancels all timers on stop_timers().
    void start_timers();
    void stop_timers();
    // Mark a single online player dirty (data changed; will be persisted on
    // the next flush_dirty_players or save_player_data). Exposed for the
    // IGalaxyService layer (section 6.1 markDirty). Arms the debounce timer
    // if not already armed (section 5.2 critical_debounce_ms).
    void mark_dirty(int player_id);
    // Persist one player's framework data (wallet/profile/extra_data) to db_io
    // asynchronously (ImmediateSave). Exposed for the IGalaxyService layer
    // (section 6.1 savePlayerData).
    void save_player_data_async(int player_id);
    // Expire stale brute-force failure windows and expired locks.
    void cleanup_brute_force();

    // ---- Operations management (section 2.6) -------------------------------
    // Ban a player. duration_sec==0 means permanent (stored as -1). The ban
    // takes real-time effect: all of the player's online connections are
    // immediately disconnected (kKicked), all tokens are revoked, and the
    // online_players_ entry is erased. The banned_until column is persisted
    // via ImmediateSave so the login path rejects future logins (the login
    // ban check already exists). Must be called on the global strand.
    void ban_account(int player_id, int64_t duration_sec);
    // Lift a ban: sets banned_until back to 0 (clean). Does not reconnect the
    // player; they may log in fresh. Must be called on the global strand.
    void unban_account(int player_id);
    // Kick a player: disconnects all of the player's online connections with
    // kKicked reason. Does NOT invalidate tokens (unlike ban). Must be called
    // on the global strand.
    void kick_player(int player_id);
    // Snapshot of online players for the console list_players command
    // (section 2.6). Returns up to `limit` players starting from `offset`.
    // Must be called on the global strand.
    struct OnlinePlayerSummary {
        int player_id = 0;
        std::string display_name;
    };
    std::vector<OnlinePlayerSummary> list_online_players(int offset,
                                                         int limit) const;

private:
    // ---- Internal helpers (all run on the global strand) -------------------
    // Shared tail of every credential-invalidating operation (change password,
    // admin reset, ban, delete account): revoke ALL tokens first, queue the
    // data save, then disconnect every connection. The revoke-then-disconnect
    // order is mandatory (P1) so no in-flight request can authenticate after
    // the close begins. Global strand only.
    void revoke_all_and_disconnect(int player_id);
    // Email validation: exactly one '@', non-empty local/domain, domain has
    // at least one dot, no whitespace/control, ASCII-lowercased.
    static bool validate_email(const std::string& email);
    // ASCII-only lowercase (A-Z -> a-z), never locale-dependent (section 2.1).
    static std::string ascii_lower(const std::string& s);
    // Password strength: >= 8 chars, at least 2 of {upper, lower, digit}.
    static bool validate_password(const std::string& password);
    // Device id: [A-Za-z0-9_], <= kDeviceIdMaxBytes.
    static bool validate_device_id(const std::string& id);
    // Custom id: same character policy as device id but bounded by
    // kCustomIdMaxBytes (a distinct constant so future divergence in length
    // policy does not silently affect device auth). Char policy is kept
    // identical pending a user decision on widening custom-id charset.
    static bool validate_custom_id(const std::string& id);
    // Language: ISO 639-1 code, exactly two lowercase ASCII letters [a-z]
    // (e.g. "en", "zh"). An empty string is allowed (means "not set",
    // matching the players.language TEXT DEFAULT '' schema). Deferred item 42.
    static bool validate_language(const std::string& language);
    // Build the virtual email for a device / custom id.
    static std::string device_virtual_email(const std::string& device_id);
    static std::string custom_virtual_email(const std::string& custom_id);

    // Account lookup by email. Returns true and fills account_id/player_id/
    // password_hash/banned_until on hit.
    struct AccountRow {
        bool found = false;
        int accountId = 0;
        int playerId = 0;
        std::string passwordHash;
        int64_t bannedUntil = 0;
    };
    AccountRow lookup_account_by_email(const std::string& email);
    AccountRow lookup_account_by_player(int player_id);

    // Create a virtual (no-password) account+player in one transaction.
    // Returns the new player id, or 0 on failure / duplicate (UNIQUE caught).
    int create_virtual_account(const std::string& virtual_email);

    // Shared body of device/custom id auth (0x0014/0x0015): lookup-or-create
    // the virtual account, ban check, complete_login, then fire `auth_hook`.
    // `auth_hook(player_id)` is fired on success (may be null). The caller is
    // responsible for id validation and building the virtual email.
    void login_virtual(const std::string& virtual_email,
                       const std::string& client_ip,
                       std::shared_ptr<galaxy::core::net::Session> session,
                       TokenCallback cb,
                       std::function<void(int)> auth_hook);

    // Load (or reload) a player's wallet/profile/extra_data from db into the
    // online table. Used on login / single-end replacement.
    bool load_player_data(int player_id);

    // Single-end-login replacement (section 2.1). Finds existing sessions for
    // `player_id` (other than `keep_session_id`), kicks them in the mandated
    // order, then loads fresh player data. `keep_session_id` is the new
    // connection's session (never kicked). `in_match` is the player's in-match
    // status captured once by the caller (complete_login) so the save-skip
    // (here) and load-skip (there) decisions use the same snapshot — section
    // 5.2 掉线保留: in-match players retain the in-memory object across the
    // replacement (no save, no reload) to support reconnect.
    void kick_existing_sessions(int player_id,
                                std::uint64_t keep_session_id,
                                bool in_match);
    // Complete a successful authentication: kick old sessions, issue tokens,
    // bind the new session, load player data, fire the appropriate hook.
    // Returns the issued token pair (empty on failure).
    TokenPair complete_login(int player_id, const std::string& client_ip,
                             std::shared_ptr<galaxy::core::net::Session> session);

    // Append a wallet ledger entry asynchronously (section 2.1 ledger).
    void append_ledger(int player_id, const std::string& currency,
                       int64_t amount, const std::string& metadata_json);

    // Timer callbacks (section 5.2). Both run on the global strand.
    void on_debounce_timer(const boost::system::error_code& ec);
    void on_sync_timer(const boost::system::error_code& ec);
    void on_token_cleanup_timer(const boost::system::error_code& ec);
    void on_brute_force_cleanup_timer(const boost::system::error_code& ec);

    // Apply a wallet mutation in-memory. Returns 0 / 4001. `delta_metadata` is
    // recorded in the ledger.
    int apply_wallet_mutation(int player_id, const std::string& currency,
                              int64_t amount, const std::string& op,
                              const std::string& metadata_json);

    // ---- References (not owned) --------------------------------------------
    galaxy::core::db::DbIoThread& db_io_;
    galaxy::core::concurrency::ComputePool& compute_pool_;
    galaxy::core::net::SessionManager& session_manager_;
    galaxy::core::net::GlobalStrand& global_strand_;
    const galaxy::core::config::SecurityConfig& security_;
    const int critical_debounce_ms_;
    const int sync_interval_sec_;

    // ---- State (global-strand-protected) -----------------------------------
    TokenManager tokens_;
    std::unordered_map<int, OnlinePlayerData> online_players_;
    AccountHooks hooks_;

    // Debounce timer (section 5.2 critical_debounce_ms): armed by mark_dirty,
    // fires once after the debounce window to trigger flush_dirty_players.
    // Coalesces all mark_dirty calls within the window into one batch sync.
    boost::asio::steady_timer debounce_timer_;
    bool debounce_armed_ = false;
    // Fallback periodic timer (section 5.2 sync_interval_sec): fires every
    // sync_interval_sec to flush any dirty data that wasn't flushed by the
    // debounce timer (e.g. queue-full SkippedRetry with no new mark_dirty).
    boost::asio::steady_timer sync_timer_;
    bool timers_running_ = false;

    // Periodic token cleanup timer (section 2.1 TD3: default 1h cadence).
    // Removes expired tokens from the in-memory session table.
    boost::asio::steady_timer token_cleanup_timer_;
    // Periodic brute-force cleanup timer (section 2.1 B1/B2: prune expired
    // lock entries and out-of-window failure records to bound memory growth).
    boost::asio::steady_timer brute_force_cleanup_timer_;

    // Brute-force tracking (sliding windows + locks). Timestamps are
    // monotonic steady-clock ms (problem 4); banned_until in the DB stays
    // wall-clock (system_now_ms).
    std::unordered_map<std::string, std::vector<int64_t>> email_failures_;
    std::unordered_map<std::string, int64_t> email_locks_;       // email -> expiry
    std::unordered_map<std::string, std::vector<int64_t>> ip_failures_;
    std::unordered_map<std::string, int64_t> ip_locks_;          // ip -> expiry

    // Framed purge state (problem 10). Each frame posts at most a bounded
    // number of batches via DirtyBatchSync (non-blocking; SkippedRetry keeps
    // the offset for the next frame) and cleans memory for accepted players.
    struct PurgeState {
        std::vector<int> victims;
        std::size_t off = 0;
        std::size_t queued = 0;
        std::size_t batch_size = 100;
        int days = 0;
        boost::asio::steady_timer timer;
        explicit PurgeState(boost::asio::io_context& io) : timer(io) {}
    };
    // Active framed purge (problem 10), if any. Held so stop_timers() can
    // cancel the continuation timer during shutdown and a new purge can
    // cancel a previous in-flight chain. Global strand only.
    std::shared_ptr<PurgeState> purge_state_;
    void purge_inactive_frame(std::shared_ptr<PurgeState> state);
};

}  // namespace galaxy::core::account
