// net/compression.hpp
//
// Transparent gzip compression / decompression for frame payloads
// (section 4.3 of server_design.md).
//
// When a payload is at or above the compression threshold, it is automatically gzip-
// compressed and the frame header's flags bit0 is set. The receiver checks
// this flag and transparently decompresses the payload before dispatching it
// to the business layer. All compression / decompression runs on the IO
// thread as part of frame processing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "frame.hpp"
#include "galaxy_export.h"

namespace galaxy::core::net {

// Minimum payload size (in bytes) before gzip compression is attempted.
// Payloads smaller than this are sent uncompressed because the gzip header
// overhead would exceed any savings (section 4.3: transparent compression).
constexpr size_t kCompressionThreshold = 256;

// Gzip-compress data. Returns an empty vector if compression fails or if the
// compressed output is not smaller than the input (in which case the caller
// should send the original uncompressed payload).
GALAXY_API std::vector<uint8_t> gzip_compress(const uint8_t* data, size_t len);

// Gzip-decompress data. `max_size` caps the decompressed output to prevent
// decompression bombs (a small compressed input expanding to a huge buffer).
// Returns an empty vector on failure or if the output would exceed max_size.
GALAXY_API std::vector<uint8_t> gzip_decompress(const uint8_t* data, size_t len,
                                                 size_t max_size);

// Build a complete galaxy frame with automatic transparent compression
// (section 4.3: payloads at or exceeding kCompressionThreshold are gzip-
// compressed and the gzip flag bit is set in the frame header). If compression
// fails or does not reduce the size, the original payload is sent uncompressed.
// This is the send-side entry point used by every framework sender so that
// compression is applied consistently and exactly once (important for zero-copy
// broadcast: the same compressed buffer is shared across all recipients).
//
// `ser_type` is the serialization type byte (section 4.2). The returned vector
// contains the 4-byte length prefix + header + (possibly compressed) payload.
GALAXY_API std::vector<uint8_t> build_frame_auto_compress(
    uint16_t msg_id, uint8_t ser_type,
    const uint8_t* payload, size_t payload_len);

// Transparently decompress a received frame's payload in place (section 4.3:
// the receiver checks the gzip flag and decompresses before dispatching to the
// business layer). Runs on the IO thread as part of frame processing
// (decompression is transport-layer work, like TLS decryption, not business
// logic; section 4.2 only forbids business logic / hooks / scripts during
// parsing).
//
// `max_payload_size` caps the decompressed output (defends against decompression
// bombs); pass the connection's max_message_size. On success the payload is
// replaced with the decompressed bytes and the gzip flag is cleared so the
// frame is fully transparent to the business layer. Returns false if the frame
// was compressed but decompression failed (caller must disconnect, section 4.3
// invalid message handling). A non-compressed frame is a no-op success.
GALAXY_API bool decompress_frame_in_place(Frame& frame, size_t max_payload_size);

}  // namespace galaxy::core::net
