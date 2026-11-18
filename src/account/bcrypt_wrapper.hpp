// account/bcrypt_wrapper.hpp
//
// Thin RAII-free wrapper around libbcrypt (section 2.1 / 1.2 crypto constraints
// of server_design.md). The account module must never self-implement password
// hashing; it delegates to the OpenBSD bcrypt reference installed under
// third_party/install/libbcrypt.
//
// Both entry points are blocking (bcrypt is intentionally CPU-heavy) and MUST
// be invoked off the global strand — the AccountEngine submits them to the
// ComputePool so the main io_context event loop is never stalled.
#pragma once

#include <string>

#include "galaxy_export.h"

namespace galaxy::core::account {

// Hash `password` with a fresh random salt at the given bcrypt cost
// (`log_rounds`, 4..31, default 12 per SecurityConfig). Returns the modular
// crypt-format hash string (e.g. "$2b$12$..."). Returns an empty string on
// failure (invalid cost or OOM); the caller treats an empty hash as a
// ServerBusy-style internal error and does not persist a row.
GALAXY_API std::string hash_password(const std::string& password, int cost);

// Verify `password` against a stored bcrypt hash in constant time. libbcrypt's
// bcrypt_checkpass performs the full re-derivation and a constant-time
// comparison internally, so no additional timing protection is needed here.
// Returns true on a match, false on mismatch or malformed hash.
GALAXY_API bool verify_password(const std::string& password,
                                const std::string& hash);

}  // namespace galaxy::core::account
