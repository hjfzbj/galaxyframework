// account/account_constants.hpp
//
// Compile-time constants for the account system engine (section 2.1 of
// server_design.md). Sizes, field-length limits and the virtual-email domain
// templates used by device / custom-id authentication live here so the engine
// and any future message-routing layer share a single source of truth.
//
// Token sizing (section 2.1 "login"):
//   * access token  - 32 cryptographically random bytes (256 bits of entropy)
//   * refresh token - 64 cryptographically random bytes (512 bits of entropy)
// Both are generated with OpenSSL RAND_bytes (section 2.1 crypto constraints)
// and only their SHA-256 digest is held in memory; the raw value is returned
// to the client.
#pragma once

#include <cstddef>
#include <cstdint>

namespace galaxy::core::account {

// ---- Token sizes (section 2.1) ------------------------------------------------
constexpr std::size_t kAccessTokenBytes  = 32;   // raw random bytes
constexpr std::size_t kRefreshTokenBytes = 64;   // raw random bytes

// ---- Field-length limits (section 2.1) ---------------------------------------
constexpr std::size_t kPasswordMinLength     = 8;     // characters
constexpr std::size_t kDeviceIdMaxBytes      = 64;    // [A-Za-z0-9_]
constexpr std::size_t kCustomIdMaxBytes      = 64;    // business-defined unique
constexpr std::size_t kDisplayNameMaxBytes   = 64;    // UTF-8
constexpr std::size_t kAvatarUrlMaxBytes     = 256;
// Language is an ISO 639-1 code (e.g. "en", "zh"): exactly two lowercase
// ASCII letters, or the empty string (meaning "not set", matching the
// players.language TEXT DEFAULT '' schema). Validation lives in
// AccountEngine::validate_language (deferred item 42); there is deliberately
// no separate byte-cap constant here because the canonical length (2) is the
// only accepted non-empty form, so a generic max-bytes bound would only
// invite the previous ISO 639-3 forward-compat ambiguity back.
constexpr std::size_t kMetadataMaxBytes      = 4096;  // JSON string
constexpr std::size_t kEmailMaxBytes         = 320;   // practical upper bound

// ---- Virtual-email domains (section 2.1 device / custom auth) ----------------
// Device and custom-id authentication auto-generate a virtual mailbox so the
// account reuses the same accounts/players schema without a password. The
// local part embeds the device/custom id verbatim (after character validation)
// so a returning client resolves to the same row.
// Device and custom auth use DISTINCT domains to prevent namespace collisions
// (a custom id "device_x" must not collide with device id "x"): device auth
// prefixes the local part with "device_" AND uses a dedicated domain, while
// custom auth keeps the raw id under a separate domain.
constexpr const char* kDeviceVirtualEmailDomain = "@galaxy.device";
constexpr const char* kCustomVirtualEmailDomain = "@galaxy.custom";

// Sentinel password hash stored for device/custom-id accounts that have no
// real password. bcrypt_newhash is never called for these; a marker that can
// never validate against any real password is stored instead. We use a
// syntactically invalid bcrypt string so bcrypt_checkpass always rejects it.
constexpr const char* kNoPasswordHashMarker = "!nopassword";

// ---- Default expiry / cleanup (section 2.1) ----------------------------------
// Expiry values themselves come from SecurityConfig; these are the
// housekeeping cadences owned by the engine.
constexpr int kTokenCleanupIntervalSec = 3600;  // 1 hour, per spec

// Wallet operator strings (section 2.1 wallet).
constexpr const char* kWalletOpSet  = "set";
constexpr const char* kWalletOpIncr = "incr";
constexpr const char* kWalletOpDecr = "decr";

// Initial in-memory wallet version for a freshly loaded online player.
constexpr int64_t kInitialWalletVersion = 0;

}  // namespace galaxy::core::account
