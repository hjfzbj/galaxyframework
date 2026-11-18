// utils/crypto_utils.cpp
//
// Implementation of the core crypto / encoding utilities. OpenSSL headers are
// included here (never in the PCH, which intentionally stays free of OpenSSL
// to remain stable). SHA-256 uses the EVP one-shot; the deprecated SHA256()
// helper is not used.
#include "utils/crypto_utils.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

namespace galaxy::core::utils {

namespace {

// Decode one base64 alphabet character to its 6-bit value (0..63), or -1 if
// `c` is not a valid base64 digit (padding '=' is handled by the caller).
int b64_value(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return static_cast<int>(c - 'A');
    if (c >= 'a' && c <= 'z') return static_cast<int>(c - 'a') + 26;
    if (c >= '0' && c <= '9') return static_cast<int>(c - '0') + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// True if `c` is whitespace that base64 decoders should silently skip.
bool is_base64_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
           c == '\f' || c == '\v';
}

}  // namespace

std::string generate_uuid() {
    unsigned char bytes[16];
    if (RAND_bytes(bytes, 16) != 1) {
        return std::string();
    }
    // Version 4: the top 4 bits of byte 6 are 0100.
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0F) | 0x40);
    // Variant RFC 4122: the top 2 bits of byte 8 are 10.
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3F) | 0x80);

    static const char kHex[] = "0123456789abcdef";
    // Field byte counts: 4 2 2 2 6 -> hex groups 8 4 4 4 12, hyphen-separated.
    static const int kGroupBytes[5] = {4, 2, 2, 2, 6};

    std::string out;
    out.reserve(36);
    int idx = 0;
    for (int g = 0; g < 5; ++g) {
        for (int i = 0; i < kGroupBytes[g]; ++i) {
            out.push_back(kHex[bytes[idx] >> 4]);
            out.push_back(kHex[bytes[idx] & 0x0F]);
            ++idx;
        }
        if (g < 4) {
            out.push_back('-');
        }
    }
    return out;
}

std::string base64_encode(const std::vector<std::uint8_t>& data) {
    static const char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    const std::size_t len = data.size();
    std::string out;
    out.reserve(((len + 2) / 3) * 4);

    std::size_t i = 0;
    for (; i + 3 <= len; i += 3) {
        const std::uint32_t triple =
            (static_cast<std::uint32_t>(data[i]) << 16) |
            (static_cast<std::uint32_t>(data[i + 1]) << 8) |
            (static_cast<std::uint32_t>(data[i + 2]));
        out.push_back(kAlphabet[(triple >> 18) & 0x3F]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3F]);
        out.push_back(kAlphabet[(triple >> 6) & 0x3F]);
        out.push_back(kAlphabet[triple & 0x3F]);
    }

    const std::size_t rem = len - i;
    if (rem == 1) {
        const std::uint32_t triple = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kAlphabet[(triple >> 18) & 0x3F]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const std::uint32_t triple =
            (static_cast<std::uint32_t>(data[i]) << 16) |
            (static_cast<std::uint32_t>(data[i + 1]) << 8);
        out.push_back(kAlphabet[(triple >> 18) & 0x3F]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3F]);
        out.push_back(kAlphabet[(triple >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

std::vector<std::uint8_t> base64_decode(const std::string& str) {
    // Strip whitespace; everything else must be a valid base64 symbol.
    std::string s;
    s.reserve(str.size());
    for (char c : str) {
        if (is_base64_ws(static_cast<unsigned char>(c))) {
            continue;
        }
        s.push_back(c);
    }

    const std::size_t len = s.size();
    if (len == 0) {
        return std::vector<std::uint8_t>();
    }
    if (len % 4 != 0) {
        return std::vector<std::uint8_t>();  // malformed length
    }

    // Padding '=' may only appear as the trailing 1 or 2 characters.
    std::size_t pad = 0;
    if (s[len - 1] == '=') ++pad;
    if (s[len - 2] == '=') ++pad;
    for (std::size_t i = 0; i < len - pad; ++i) {
        if (s[i] == '=') {
            return std::vector<std::uint8_t>();  // '=' before the trailing pad
        }
    }

    std::vector<std::uint8_t> out;
    out.reserve((len / 4) * 3);

    for (std::size_t i = 0; i < len; i += 4) {
        int v[4] = {0, 0, 0, 0};
        for (int j = 0; j < 4; ++j) {
            const char c = s[i + static_cast<std::size_t>(j)];
            if (c == '=') {
                v[j] = 0;  // placeholder, suppressed by group_pad below
            } else {
                const int val = b64_value(static_cast<unsigned char>(c));
                if (val < 0) {
                    return std::vector<std::uint8_t>();  // invalid character
                }
                v[j] = val;
            }
        }
        const std::uint32_t triple =
            (static_cast<std::uint32_t>(v[0]) << 18) |
            (static_cast<std::uint32_t>(v[1]) << 12) |
            (static_cast<std::uint32_t>(v[2]) << 6) |
            (static_cast<std::uint32_t>(v[3]));

        // Number of padding chars within this 4-char group (0, 1 or 2).
        int group_pad = 0;
        if (s[i + 2] == '=') ++group_pad;
        if (s[i + 3] == '=') ++group_pad;

        out.push_back(static_cast<std::uint8_t>((triple >> 16) & 0xFF));
        if (group_pad < 2) {
            out.push_back(static_cast<std::uint8_t>((triple >> 8) & 0xFF));
        }
        if (group_pad < 1) {
            out.push_back(static_cast<std::uint8_t>(triple & 0xFF));
        }
    }
    return out;
}

std::string sha256_hash(const std::string& input) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_len = 0;
    if (EVP_Digest(input.data(), input.size(),
                   digest, &digest_len, EVP_sha256(), nullptr) != 1) {
        return std::string();
    }

    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(static_cast<std::size_t>(digest_len) * 2);
    for (unsigned int i = 0; i < digest_len; ++i) {
        out.push_back(kHex[digest[i] >> 4]);
        out.push_back(kHex[digest[i] & 0x0F]);
    }
    return out;
}

}  // namespace galaxy::core::utils
