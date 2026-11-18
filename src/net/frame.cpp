// net/frame.cpp
//
// Implementation of the binary frame format and streaming parser
// (section 4.2 of server_design.md).
#include "frame.hpp"

#include <algorithm>

namespace galaxy::core::net {

std::vector<uint8_t> build_frame(uint16_t msg_id, uint8_t flags,
                                 uint8_t ser_type,
                                 const uint8_t* payload, size_t payload_len) {
    // Reject invalid input: non-zero length with null payload is a caller bug.
    // Return an empty vector (consistent with gzip_compress's failure convention)
    // rather than emitting a frame with zeroed payload bytes.
    if (payload_len > 0 && payload == nullptr) {
        return {};
    }
    // Length field value = message ID (2) + flags (1) + ser type (1) + payload.
    const uint32_t length = static_cast<uint32_t>(kFrameHeaderSize + payload_len);
    std::vector<uint8_t> frame(kFrameLengthFieldSize + length);
    write_be32(frame.data(), length);
    write_be16(frame.data() + kFrameLengthFieldSize, msg_id);
    frame[kFrameLengthFieldSize + 2] = flags;
    frame[kFrameLengthFieldSize + 3] = ser_type;
    if (payload_len > 0) {
        std::memcpy(frame.data() + kFrameLengthFieldSize + kFrameHeaderSize,
                    payload, payload_len);
    }
    return frame;
}

FrameParser::FrameParser(int max_message_size)
    : max_message_size_(max_message_size) {
    // Pre-allocate a small buffer to avoid frequent reallocation for the
    // common case of small frames.
    buffer_.reserve(256);
}

void FrameParser::feed(const uint8_t* data, size_t len) {
    if (illegal_ || len == 0) {
        return;
    }
    buffer_.insert(buffer_.end(), data, data + len);
    try_parse();
}

bool FrameParser::has_frame() const {
    return !complete_frames_.empty();
}

Frame FrameParser::next_frame() {
    Frame f = std::move(complete_frames_.front());
    complete_frames_.pop_front();
    return f;
}

void FrameParser::reset() {
    state_ = State::ReadingLength;
    illegal_ = false;
    buffer_.clear();
    buffer_pos_ = 0;
    payload_length_ = 0;
    complete_frames_.clear();
}

void FrameParser::try_parse() {
    while (!illegal_) {
        if (state_ == State::ReadingLength) {
            if (buffer_.size() - buffer_pos_ < kFrameLengthFieldSize) {
                break;  // need more bytes
            }
            const uint32_t length = read_be32(buffer_.data() + buffer_pos_);
            // Section 4.2: payload total length must be >= 4 (header size) and
            // <= max_message_size. Illegal length triggers immediate disconnect.
            if (length < kFrameHeaderSize || 
                static_cast<int>(length) > max_message_size_) {
                illegal_ = true;
                break;
            }
            payload_length_ = length;
            buffer_pos_ += kFrameLengthFieldSize;
            state_ = State::ReadingPayload;
        }

        if (state_ == State::ReadingPayload) {
            if (buffer_.size() - buffer_pos_ < payload_length_) {
                break;  // need more bytes
            }
            // Extract the complete frame.
            Frame frame;
            frame.msg_id = read_be16(buffer_.data() + buffer_pos_);
            frame.flags = buffer_[buffer_pos_ + 2];
            frame.ser_type = buffer_[buffer_pos_ + 3];
            const size_t payload_len = payload_length_ - kFrameHeaderSize;
            if (payload_len > 0) {
                frame.payload.assign(
                    buffer_.data() + buffer_pos_ + kFrameHeaderSize,
                    buffer_.data() + buffer_pos_ + kFrameHeaderSize + payload_len);
            }
            complete_frames_.push_back(std::move(frame));
            buffer_pos_ += payload_length_;
            state_ = State::ReadingLength;

            // Compact the buffer when the consumed prefix grows large, to keep
            // memory usage bounded across many frames.
            if (buffer_pos_ > 4096 && buffer_pos_ > buffer_.size() / 2) {
                buffer_.erase(buffer_.begin(),
                              buffer_.begin() + static_cast<ptrdiff_t>(buffer_pos_));
                buffer_pos_ = 0;
            }
        }
    }
}

}  // namespace galaxy::core::net
