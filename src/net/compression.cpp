// net/compression.cpp
//
// gzip compression / decompression using zlib (section 4.3).
#include "compression.hpp"

#include <utility>

#include <zlib.h>

namespace galaxy::core::net {

std::vector<uint8_t> gzip_compress(const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0) {
        return {};
    }
    // Allocate the output buffer. The worst-case compressed size is slightly
    // larger than the input for very small or incompressible data.
    std::vector<uint8_t> out(len + 64);
    z_stream strm{};
    strm.next_in = const_cast<Bytef*>(data);
    strm.avail_in = static_cast<uInt>(len);
    strm.next_out = out.data();
    strm.avail_out = static_cast<uInt>(out.size());

    // windowBits = 15 + 16 = gzip format with maximal window.
    if (deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED,
                     15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return {};
    }
    int rc = deflate(&strm, Z_FINISH);
    deflateEnd(&strm);
    if (rc != Z_STREAM_END) {
        return {};
    }
    out.resize(strm.total_out);

    // Only use compression if it actually reduces the size.
    if (out.size() >= len) {
        return {};
    }
    return out;
}

std::vector<uint8_t> gzip_decompress(const uint8_t* data, size_t len,
                                      size_t max_size) {
    if (data == nullptr || len == 0) {
        return {};
    }
    // Start with a reasonable chunk and grow as needed.
    // len >= 1 here (len == 0 returns early above), so min(len*4, 65536) >= 4.
    std::vector<uint8_t> out;
    out.resize(std::min<size_t>(len * 4, 65536));

    z_stream strm{};
    strm.next_in = const_cast<Bytef*>(data);
    strm.avail_in = static_cast<uInt>(len);

    // windowBits = 15 + 32 = auto-detect gzip or zlib header.
    if (inflateInit2(&strm, 15 + 32) != Z_OK) {
        return {};
    }

    size_t produced = 0;
    int rc;
    do {
        if (produced >= out.size()) {
            size_t new_size = out.size() * 2;
            if (new_size > max_size) {
                new_size = max_size;
            }
            if (new_size <= out.size()) {
                inflateEnd(&strm);
                return {};  // would exceed max_size
            }
            out.resize(new_size);
        }
        strm.next_out = out.data() + produced;
        strm.avail_out = static_cast<uInt>(out.size() - produced);
        rc = inflate(&strm, Z_NO_FLUSH);
        produced = out.size() - strm.avail_out;
        if (rc == Z_STREAM_END) {
            break;
        }
        if (rc != Z_OK) {
            inflateEnd(&strm);
            return {};  // corrupt or invalid stream
        }
        if (produced > max_size) {
            inflateEnd(&strm);
            return {};  // decompression bomb guard
        }
    } while (strm.avail_in > 0 || strm.avail_out == 0);

    inflateEnd(&strm);
    if (rc != Z_STREAM_END) {
        return {};
    }
    out.resize(produced);
    return out;
}

std::vector<uint8_t> build_frame_auto_compress(
    uint16_t msg_id, uint8_t ser_type,
    const uint8_t* payload, size_t payload_len) {
    // Section 4.3: payloads at or above the compression threshold are
    // gzip-compressed and the gzip flag bit is set. gzip_compress returns an
    // empty vector if compression fails OR if the result is not smaller than
    // the input, in which case we fall back to the uncompressed payload.
    if (payload_len >= kCompressionThreshold && payload != nullptr) {
        std::vector<uint8_t> compressed = gzip_compress(payload, payload_len);
        if (!compressed.empty()) {
            return build_frame(msg_id, kFlagGzip, ser_type,
                               compressed.data(), compressed.size());
        }
    }
    return build_frame(msg_id, 0, ser_type, payload, payload_len);
}

bool decompress_frame_in_place(Frame& frame, size_t max_payload_size) {
    if (!frame.is_gzip()) {
        return true;  // not compressed; nothing to do
    }
    // Section 4.3: transparently decompress before dispatch. max_payload_size
    // caps the output to defend against decompression bombs (a tiny compressed
    // input that would expand far beyond max_message_size).
    std::vector<uint8_t> decompressed = gzip_decompress(
        frame.payload.data(), frame.payload.size(), max_payload_size);
    if (decompressed.empty()) {
        // gzip_decompress returns empty on corruption, truncation, or if the
        // decompressed size would exceed the cap. Treat all as an invalid
        // message (section 4.3: discard + caller disconnects).
        return false;
    }
    frame.payload = std::move(decompressed);
    // Clear the gzip flag so the frame is fully transparent to the business
    // layer (section 4.3: transparent decompression).
    frame.flags = static_cast<uint8_t>(frame.flags & ~kFlagGzip);
    return true;
}

}  // namespace galaxy::core::net
