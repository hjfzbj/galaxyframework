// account/token_manager.cpp
//
// Implementation of the in-memory access/refresh token store (section 2.1).
#include "token_manager.hpp"

#include <cstring>
#include <utility>

#include <openssl/crypto.h>
#include <openssl/rand.h>

#include "account_constants.hpp"
#include "log/logger.hpp"
#include "utils/crypto_utils.hpp"
#include "utils/platform/platform.hpp"

namespace galaxy::core::account {

using galaxy::core::platform::steady_now_ms;
using galaxy::core::platform::system_now_ms;
using galaxy::core::utils::sha256_hash;

namespace {

// Hex-encode a byte buffer into a lowercase string. Used to produce the
// transport-safe token string handed to the client (the raw random bytes
// would not fit cleanly into a protobuf string field). This is plain
// encoding, NOT cryptography.
std::string hex_encode(const unsigned char* data, std::size_t len) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0F]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

// Constant-time comparison of two equal-length byte buffers. Returns false
// immediately when lengths differ (token digests are fixed-width SHA-256 hex,
// so a length mismatch already proves inequality and leaks nothing secret).
bool constant_time_equal(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return b.empty();
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

// Generate `len` cryptographically random bytes and hex-encode them. Returns
// an empty string if RAND_bytes fails (the caller treats this as a hard
// failure and does not issue a session).
std::string random_token_hex(std::size_t len) {
    std::vector<unsigned char> buf(len);
    if (RAND_bytes(buf.data(), static_cast<int>(len)) != 1) {
        LOG_ERROR("account") << "RAND_bytes failed for token (len=" << len << ")";
        return {};
    }
    return hex_encode(buf.data(), len);
}

}  // namespace

TokenPair TokenManager::issue(int player_id, const std::string& client_ip,
                              int access_expire_sec, int refresh_expire_sec,
                              std::uint64_t session_id) {
    TokenPair pair;
    pair.accessToken = random_token_hex(kAccessTokenBytes);
    pair.refreshToken = random_token_hex(kRefreshTokenBytes);
    if (pair.accessToken.empty() || pair.refreshToken.empty()) {
        return {};
    }
    pair.tokenHash = sha256_hash(pair.accessToken);

    int64_t now = system_now_ms();
    int64_t now_steady = steady_now_ms();
    TokenEntry e;
    e.accessTokenHash = pair.tokenHash;
    e.refreshTokenHash = sha256_hash(pair.refreshToken);
    e.createdAt = now;
    e.lastActiveAt = now;
    e.refreshExpireAt = now + static_cast<int64_t>(refresh_expire_sec) * 1000;
    e.lastActiveSteady = now_steady;
    e.refreshExpireSteady =
        now_steady + static_cast<int64_t>(refresh_expire_sec) * 1000;
    e.clientIp = client_ip;
    e.sessionId = session_id;
    (void)access_expire_sec;  // access expiry is sliding, checked at validate time
    table_[player_id].push_back(std::move(e));
    return pair;
}

AccessValidation TokenManager::validateAccess(const std::string& access_token,
                                              int access_expire_sec) const {
    AccessValidation out;
    if (access_token.empty()) return out;
    std::string digest = sha256_hash(access_token);
    int64_t now = steady_now_ms();
    int64_t window = static_cast<int64_t>(access_expire_sec) * 1000;
    for (const auto& kv : table_) {
        for (const auto& e : kv.second) {
            if (!constant_time_equal(e.accessTokenHash, digest)) continue;
            // Sliding expiry: the access token is valid while the connection
            // has been active within the access-token window (monotonic
            // steady_clock anchor, problem 4).
            if (now - e.lastActiveSteady > window) {
                return out;  // expired -> treated as invalid (use refresh)
            }
            out.ok = true;
            out.playerId = kv.first;
            out.tokenHash = e.accessTokenHash;
            out.sessionId = e.sessionId;
            return out;
        }
    }
    return out;
}

RefreshOutcome TokenManager::refresh(const std::string& refresh_token,
                                     int access_expire_sec,
                                     int refresh_expire_sec) {
    RefreshOutcome out;
    if (refresh_token.empty()) return out;
    std::string digest = sha256_hash(refresh_token);
    int64_t now = steady_now_ms();

    // Linear scan: refresh is infrequent (at most once per access-token
    // lifetime per player), so a full table walk is cheaper than maintaining
    // a second reverse index that must stay in sync with every revoke.
    for (auto& kv : table_) {
        for (auto it = kv.second.begin(); it != kv.second.end(); ++it) {
            if (!constant_time_equal(it->refreshTokenHash, digest)) continue;
            if (now > it->refreshExpireSteady) {
                out.status = RefreshOutcome::Status::kExpired;
                // Problem 2: report the owning identity so the caller can
                // locate and close the still-bound connection whose token was
                // just purged.
                out.playerId = kv.first;
                out.sessionId = it->sessionId;
                // Purge the expired entry while we are here.
                kv.second.erase(it);
                return out;
            }
            int player_id = kv.first;
            std::uint64_t session_id = it->sessionId;
            std::string client_ip = it->clientIp;
            // Token rotation (section 2.1): old refresh token invalidated, a
            // brand-new pair issued for the same session.
            kv.second.erase(it);
            TokenPair np = issue(player_id, client_ip, access_expire_sec,
                                 refresh_expire_sec, session_id);
            if (np.accessToken.empty()) {
                // RAND_bytes failed mid-rotation; the old tokens are already
                // gone, so the client must re-authenticate from scratch.
                // Problem 2: report the owning identity so the caller can
                // close the still-bound connection.
                out.status = RefreshOutcome::Status::kInvalid;
                out.playerId = player_id;
                out.sessionId = session_id;
                return out;
            }
            out.status = RefreshOutcome::Status::kOk;
            out.playerId = player_id;
            out.pair = np;
            out.sessionId = session_id;
            return out;
        }
    }
    return out;
}

void TokenManager::touch(int player_id, const std::string& token_hash,
                         int64_t now_ms) {
    auto it = table_.find(player_id);
    if (it == table_.end()) return;
    for (auto& e : it->second) {
        if (constant_time_equal(e.accessTokenHash, token_hash)) {
            e.lastActiveSteady = now_ms;
            e.lastActiveAt = system_now_ms();
            return;
        }
    }
}

void TokenManager::touchBySession(int player_id, std::uint64_t session_id,
                                  int64_t now_ms) {
    auto it = table_.find(player_id);
    if (it == table_.end()) return;
    for (auto& e : it->second) {
        if (e.sessionId == session_id) {
            // Problem 4: monotonic anchor drives expiry logic; the display
            // field keeps a wall-clock timestamp for getActiveSessions.
            e.lastActiveSteady = now_ms;
            e.lastActiveAt = system_now_ms();
            return;
        }
    }
}

void TokenManager::bind_session(int player_id, const std::string& token_hash,
                                std::uint64_t session_id) {
    auto it = table_.find(player_id);
    if (it == table_.end()) return;
    for (auto& e : it->second) {
        if (constant_time_equal(e.accessTokenHash, token_hash)) {
            e.sessionId = session_id;
            return;
        }
    }
}

std::uint64_t TokenManager::session_id_for(int player_id,
                                           const std::string& token_hash) const {
    auto it = table_.find(player_id);
    if (it == table_.end()) return 0;
    for (const auto& e : it->second) {
        if (constant_time_equal(e.accessTokenHash, token_hash)) {
            return e.sessionId;
        }
    }
    return 0;
}

std::vector<galaxy::SessionInfo> TokenManager::activeSessions(
    int player_id, int access_expire_sec, int refresh_expire_sec) const {
    // Each entry already carries its own monotonic refresh deadline
    // (refreshExpireSteady), so the per-call refresh window is not needed.
    (void)refresh_expire_sec;
    std::vector<galaxy::SessionInfo> out;
    auto it = table_.find(player_id);
    if (it == table_.end()) return out;
    int64_t now = steady_now_ms();
    int64_t access_window = static_cast<int64_t>(access_expire_sec) * 1000;
    for (const auto& e : it->second) {
        // A session is "active" if its access token is still within the
        // sliding window OR its refresh token has not yet expired (the client
        // may still be able to resume via refresh). Both comparisons use the
        // monotonic anchors (problem 4); display fields stay wall-clock.
        bool access_live = (now - e.lastActiveSteady) <= access_window;
        bool refresh_live = now <= e.refreshExpireSteady;
        if (!access_live && !refresh_live) continue;
        galaxy::SessionInfo info;
        info.tokenHash = e.accessTokenHash;
        info.createdAt = e.createdAt;
        info.lastActiveAt = e.lastActiveAt;
        info.clientIp = e.clientIp;
        out.push_back(std::move(info));
    }
    return out;
}

bool TokenManager::revokeByTokenHash(int player_id, const std::string& token_hash) {
    auto it = table_.find(player_id);
    if (it == table_.end()) return false;
    for (auto eit = it->second.begin(); eit != it->second.end(); ++eit) {
        if (constant_time_equal(eit->accessTokenHash, token_hash)) {
            it->second.erase(eit);
            if (it->second.empty()) table_.erase(it);
            return true;
        }
    }
    return false;
}

bool TokenManager::revokeBySession(int player_id, std::uint64_t session_id) {
    auto it = table_.find(player_id);
    if (it == table_.end()) return false;
    for (auto eit = it->second.begin(); eit != it->second.end(); ++eit) {
        if (eit->sessionId == session_id) {
            it->second.erase(eit);
            if (it->second.empty()) table_.erase(it);
            return true;
        }
    }
    return false;
}

std::size_t TokenManager::revokeAll(int player_id) {
    auto it = table_.find(player_id);
    if (it == table_.end()) return 0;
    std::size_t n = it->second.size();
    table_.erase(it);
    return n;
}

std::size_t TokenManager::cleanupExpired(int access_expire_sec,
                                         int refresh_expire_sec,
                                         int64_t now_ms) {
    std::size_t purged = 0;
    int64_t access_window = static_cast<int64_t>(access_expire_sec) * 1000;
    (void)refresh_expire_sec;
    for (auto it = table_.begin(); it != table_.end();) {
        auto& vec = it->second;
        for (auto eit = vec.begin(); eit != vec.end();) {
            bool access_expired = (now_ms - eit->lastActiveSteady) > access_window;
            bool refresh_expired = now_ms > eit->refreshExpireSteady;
            if (access_expired && refresh_expired) {
                eit = vec.erase(eit);
                ++purged;
            } else {
                ++eit;
            }
        }
        if (vec.empty()) {
            it = table_.erase(it);
        } else {
            ++it;
        }
    }
    return purged;
}

std::size_t TokenManager::size() const noexcept {
    std::size_t n = 0;
    for (const auto& kv : table_) n += kv.second.size();
    return n;
}

}  // namespace galaxy::core::account
