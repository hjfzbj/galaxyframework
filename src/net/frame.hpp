// net/frame.hpp
//
// Binary frame format and streaming parser (section 4.2 of server_design.md).
//
// Frame layout (all multi-byte fields are big-endian):
//   [ 4 bytes payload total length ]  // = 2 + 1 + 1 + N, excludes this field
//   [ 2 bytes message ID           ]
//   [ 1 byte  flags                ]  // bit0: gzip compression
//   [ 1 byte  serialization type   ]  // 0=Protobuf, 1=FlatBuffers, 2=JSON
//   [ N bytes payload              ]
//
// The 4-byte length field value is the count of bytes following it (message
// ID + flags + serialization type + payload). Minimum value is 4 (header only,
// empty payload). Maximum value is max_message_size (default 1 MB). A frame
// with an illegal length triggers immediate disconnect with no error response
// (section 4.2: length validation).
//
// Frame parsing is performed only on the IO thread. A complete frame must be
// assembled before it is dispatched to the business strand; partial frames
// are accumulated until complete. No business logic runs during parsing
// (section 4.2).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

#include "galaxy_export.h"

namespace galaxy::core::net {

// Size of the 4-byte big-endian length prefix (section 4.2).
constexpr size_t kFrameLengthFieldSize = 4;

// Size of the frame header after the length field: message ID (2) + flags (1)
// + serialization type (1) = 4 bytes. This is also the minimum legal value of
// the length field (section 4.2: payload total length >= 4).
constexpr size_t kFrameHeaderSize = 4;

// Flag bit definitions (section 4.2).
constexpr uint8_t kFlagGzip = 0x01;  // bit0: payload is gzip-compressed

// Serialization type enumeration (section 4.2).
enum class SerializationType : uint8_t {
    Protobuf    = 0,
    FlatBuffers = 1,
    Json        = 2,
};

// A parsed frame (section 4.2). Produced by FrameParser when a complete frame
// has been assembled from the byte stream.
struct GALAXY_API Frame {
    uint16_t msg_id = 0;
    uint8_t flags = 0;
    uint8_t ser_type = 0;
    std::vector<uint8_t> payload;

    // Returns true if the gzip flag bit is set.
    bool is_gzip() const { return (flags & kFlagGzip) != 0; }
};

// Write a 32-bit big-endian value to a buffer (section 4.2 length field).
inline void write_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

// Read a 32-bit big-endian value from a buffer.
inline uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

// Write a 16-bit big-endian value to a buffer (section 4.2 message ID).
inline void write_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

// Read a 16-bit big-endian value from a buffer.
inline uint16_t read_be16(const uint8_t* p) {
    return (static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]);
}

// Build a complete frame from its components. The returned vector contains
// the 4-byte length prefix + message ID + flags + serialization type +
// payload. Used for sending messages and broadcasts.
GALAXY_API std::vector<uint8_t> build_frame(uint16_t msg_id, uint8_t flags,
                                             uint8_t ser_type,
                                             const uint8_t* payload,
                                             size_t payload_len);

// Convenience overload for building a frame from a vector payload.
inline std::vector<uint8_t> build_frame(uint16_t msg_id, uint8_t flags,
                                         uint8_t ser_type,
                                         const std::vector<uint8_t>& payload) {
    return build_frame(msg_id, flags, ser_type, payload.data(), payload.size());
}

// Streaming frame parser (section 4.2). Consumes raw bytes from the transport
// layer and emits complete frames. All methods are non-blocking and must be
// called on the IO thread that owns the connection.
//
// Usage:
//   FrameParser parser(max_message_size);
//   parser.feed(data, len);
//   while (parser.has_frame()) {
//       Frame f = parser.next_frame();
//       // dispatch f to business strand
//   }
//   if (parser.illegal()) { /* disconnect */ }
class GALAXY_API FrameParser {
public:
    explicit FrameParser(int max_message_size);

    // Feed received bytes into the parser. Multiple complete frames may become
    // available; check has_frame() and call next_frame() in a loop.
    void feed(const uint8_t* data, size_t len);

    // Returns true if at least one complete frame is available.
    bool has_frame() const;

    // Extract the next complete frame. Caller must ensure has_frame() is true.
    Frame next_frame();

    // Returns true if an illegal frame length was encountered. The caller must
    // disconnect the connection immediately (section 4.2: length validation).
    bool illegal() const { return illegal_; }

    // Reset the parser to the initial state (e.g. after a reconnect).
    void reset();

private:
    void try_parse();

    enum class State { ReadingLength, ReadingPayload };
    State state_ = State::ReadingLength;
    int max_message_size_ = 0;
    bool illegal_ = false;

    // Accumulation buffer for the current frame being assembled.
    std::vector<uint8_t> buffer_;
    size_t buffer_pos_ = 0;          // bytes consumed so far in current state
    uint32_t payload_length_ = 0;    // parsed length field value

    // Completed frames ready for extraction. A deque so next_frame() is O(1)
    // (item 3: a vector here made the previous erase(begin()) an O(n) shift).
    std::deque<Frame> complete_frames_;
};

}  // namespace galaxy::core::net
