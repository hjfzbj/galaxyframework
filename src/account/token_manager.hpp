// account/token_manager.hpp
//
// In-memory access/refresh token store (section 2.1 "login" / "session
// management" of server_design.md).
//
// Responsibilities:
//   * Generate cryptographically random access (32 B) and refresh (64 B)
//     tokens via OpenSSL RAND_bytes, store only their SHA-256 digest, and
//     return the raw value (hex-encoded for transport safety) to the caller.
//   * Track per-player sessions: each session is one access token plus its
//     paired refresh token. The access token has a sliding expiry (extended
//     on every validated message via touch()); the refresh token has a fixed
//     expiry (30 d default).
//   * Implement token rotation on refresh: the old refresh token is
//     invalidated and a brand-new pair is issued (replay-attack mitigation).
//   * Provide constant-time comparison for token digests (OpenSSL
//     CRYPTO_memcmp) so timing analysis cannot leak prefix information.
//   * Expose session enumeration (getActiveSessions) and targeted revocation
//     (revokeByTokenHash / revokeBySession / revokeAll) for the security-
//     management APIs.
//
// Threading: TokenManager holds no synchronization of its own. Every method
// MUST be invoked on the global strand (section 3.1: the global strand
// serializes all session-table mutations). The AccountEngine is the sole
// owner and guarantees this.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "galaxy_export.h"
#include "galaxy/types.h"

namespace galaxy::core::account {

// One session = one access/refresh token pair bound to a TCP/WS connection.
struct TokenEntry {
    std::string accessTokenHash;   // SHA-256 hex of the raw access token
    std::string refreshTokenHash;  // SHA-256 hex of the raw refresh token
    int64_t createdAt = 0;         // wall-clock ms (system_now_ms), display
    int64_t lastActiveAt = 0;      // wall-clock ms, display value (SessionInfo)
    int64_t refreshExpireAt = 0;   // wall-clock ms, display value
    // Monotonic anchors (problem 4 / section 3.1): all expiry differences are
    // computed on steady_clock, never system_clock. lastActiveSteady slides
    // forward on every valid message; refreshExpireSteady is fixed at issue.
    int64_t lastActiveSteady = 0;
    int64_t refreshExpireSteady = 0;
    std::string clientIp;
    std::uint64_t sessionId = 0;   // bound Session id (0 until a connection binds)
};

// A freshly issued token pair. `accessToken` / `refreshToken` are the raw
// hex-encoded values handed back to the client; the digests have already been
// stored. `tokenHash` is the access-token digest used to identify the session
// in getActiveSessions / revokeSession.
struct TokenPair {
    std::string accessToken;
    std::string refreshToken;
    std::string tokenHash;
};

// Result of validating a presented access token.
struct AccessValidation {
    bool ok = false;
    int playerId = 0;
    std::string tokenHash;
    std::uint64_t sessionId = 0;
};

// Result of rotating tokens via a refresh token.
struct RefreshOutcome {
    enum class Status { kOk, kInvalid, kExpired };
    Status status = Status::kInvalid;
    int playerId = 0;
    TokenPair pair;          // populated on kOk
    std::uint64_t sessionId = 0;
};

class GALAXY_API TokenManager {
public:
    TokenManager() = default;
    ~TokenManager() = default;

    TokenManager(const TokenManager&) = delete;
    TokenManager& operator=(const TokenManager&) = delete;

    // Issue a new access/refresh token pair for `player_id`, bound to the
    // given client IP. `session_id` is the connection's Session id (may be 0
    // if binding happens immediately after; use bind_session() to fill it in
    // later). Returns an empty TokenPair on RAND_bytes failure.
    TokenPair issue(int player_id, const std::string& client_ip,
                    int access_expire_sec, int refresh_expire_sec,
                    std::uint64_t session_id);

    // Validate a presented access token (hex string). Performs SHA-256 and a
    // constant-time lookup. Sliding expiry: an expired access token is reported
    // as kInvalid (callers route the client to refresh-token rotation).
    AccessValidation validateAccess(const std::string& access_token,
                                    int access_expire_sec) const;

    // Rotate the token pair identified by `refresh_token` (hex string). On
    // success the old entry is removed and a fresh pair is issued for the same
    // player / session / IP. Returns kInvalid if the refresh token is unknown;
    // kExpired if it has passed its fixed expiry.
    RefreshOutcome refresh(const std::string& refresh_token,
                           int access_expire_sec, int refresh_expire_sec);

    // Slide the access-token expiry forward for the session owning `token_hash`
    // (called whenever a valid business message updates last_active_time).
    // `now_ms` is a steady_clock millisecond timestamp (problem 4); the
    // display field lastActiveAt is refreshed with system_now_ms().
    void touch(int player_id, const std::string& token_hash, int64_t now_ms);

    // Slide the access-token expiry forward for the session bound to
    // `session_id`. Used by the business-message activity hook which knows the
    // player_id + session_id but not the token hash (section 2.1: the access
    // token's lastActiveAt must be refreshed on every valid business message).
    // `now_ms` is steady_clock ms (problem 4); lastActiveAt display value is
    // refreshed from system_now_ms() in the same place.
    void touchBySession(int player_id, std::uint64_t session_id,
                        int64_t now_ms);

    // Bind (or rebind) a Session id to the session owning `token_hash`.
    void bind_session(int player_id, const std::string& token_hash,
                      std::uint64_t session_id);

    // Look up the Session id bound to a session by its access-token digest.
    // Returns 0 if no matching entry exists.
    std::uint64_t session_id_for(int player_id,
                                 const std::string& token_hash) const;

    // Enumerate active sessions for a player (section 2.1 getActiveSessions).
    // Expired entries are skipped. Order is unspecified.
    std::vector<galaxy::SessionInfo> activeSessions(int player_id,
                                                    int access_expire_sec,
                                                    int refresh_expire_sec) const;

    // Revoke a single session by its access-token digest. Returns true if an
    // entry was removed.
    bool revokeByTokenHash(int player_id, const std::string& token_hash);

    // Revoke the session bound to a given Session id. Returns true on removal.
    bool revokeBySession(int player_id, std::uint64_t session_id);

    // Revoke every session for a player (password change, account delete).
    // Returns the number of sessions removed.
    std::size_t revokeAll(int player_id);

    // Remove all entries whose access token has slid past expiry AND whose
    // refresh token has passed its fixed expiry. Called by the periodic
    // cleanup timer on the global strand (section 2.1: default 1 h cadence).
    // `now_ms` is steady_clock milliseconds (problem 4). Returns the number
    // of entries purged.
    std::size_t cleanupExpired(int access_expire_sec, int refresh_expire_sec,
                               int64_t now_ms);

    // Number of live entries (debug / metrics). Includes not-yet-purged
    // expired entries.
    std::size_t size() const noexcept;

private:
    // player_id -> list of active sessions (one per concurrent connection).
    std::unordered_map<int, std::vector<TokenEntry>> table_;
};

}  // namespace galaxy::core::account
