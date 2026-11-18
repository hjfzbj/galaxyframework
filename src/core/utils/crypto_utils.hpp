// utils/crypto_utils.hpp
//
// Core cryptographic and encoding utilities (server_design.md section 6.1,
// "utility functions: pure, callable from any strand").
//
// Pure functions: no global mutable state, safe to call from any thread or
// strand. UUID generation is backed by OpenSSL RAND_bytes; SHA-256 uses the
// OpenSSL EVP API (section 1.2: use mature open-source crypto libs, never
// self-implement cryptography). Base64 is a plain encoding (not cryptography)
// and is hand-rolled here.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "galaxy_export.h"

namespace galaxy::core::utils {

// Generate a UUID v4 string in canonical 8-4-4-4-12 hex form with hyphens,
// e.g. "550e8400-e29b-41d4-a716-446655440000". Randomness comes from
// OpenSSL RAND_bytes; the version (4) and variant (RFC 4122) bits are set
// per RFC 4122. Returns an empty string if RAND_bytes fails (the caller may
// retry or abort).
GALAXY_API std::string generate_uuid();

// Base64-encode a byte buffer using the standard alphabet
// "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/" with '='
// padding. Returns the encoded string (empty input yields an empty string).
GALAXY_API std::string base64_encode(const std::vector<std::uint8_t>& data);

// Base64-decode a string. Whitespace is ignored. Returns an empty vector on
// malformed input (invalid characters, bad padding, or a length that is not
// a multiple of 4); never throws.
GALAXY_API std::vector<std::uint8_t> base64_decode(const std::string& str);

// Compute the SHA-256 digest of `input` and return it as a 64-character
// lowercase hex string. Uses the OpenSSL EVP API (EVP_Digest one-shot).
// Returns an empty string only if the EVP call fails (which should not happen
// for the built-in SHA-256 implementation); never throws.
GALAXY_API std::string sha256_hash(const std::string& input);

}  // namespace galaxy::core::utils
