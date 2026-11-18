// account/bcrypt_wrapper.cpp
//
// Implementation of the libbcrypt wrapper (section 2.1 / 1.2 crypto).
#include "bcrypt_wrapper.hpp"

#include <cstring>

#include <bcrypt.h>

#include "log/logger.hpp"

namespace galaxy::core::account {

// bcrypt_newhash writes into a caller-provided buffer; BCRYPT_HASHSIZE (64) is
// sufficient for the modular crypt format including the NUL terminator.
std::string hash_password(const std::string& password, int cost) {
    if (cost < 4 || cost > 31) {
        LOG_ERROR("account") << "hash_password rejected: invalid bcrypt cost="
                             << cost;
        return {};
    }
    char buf[BCRYPT_HASHSIZE];
    std::memset(buf, 0, sizeof(buf));
    // bcrypt_newhash: 0 on success (hash filled), -1 on failure.
    if (bcrypt_newhash(password.c_str(), cost, buf, sizeof(buf)) != 0) {
        LOG_ERROR("account") << "bcrypt_newhash failed for cost=" << cost;
        return {};
    }
    return std::string(buf);
}

bool verify_password(const std::string& password, const std::string& hash) {
    if (hash.empty()) {
        return false;
    }
    // bcrypt_checkpass: 0 on match, -1 on mismatch or failure. The comparison
    // inside is constant-time (OpenBSD reference), satisfying section 2.1's
    // constant-time-comparison requirement for password hashes.
    return bcrypt_checkpass(password.c_str(), hash.c_str()) == 0;
}

}  // namespace galaxy::core::account
