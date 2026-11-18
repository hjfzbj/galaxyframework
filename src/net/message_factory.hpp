// net/message_factory.hpp
//
// Protobuf message factory (section 4.3 of server_design.md).
//
// The framework core uses Protobuf and maintains a message factory that maps
// message IDs to protobuf message types. Framework built-in messages
// (0x0000-0x0FFF) are registered at startup; business messages (0x1000-0xFFFF)
// are registered by the game logic layer (step 6).
//
// All received Protobuf messages must be format-validated before dispatch to
// the business layer (section 4.3: parse failure → discard + warning log, no
// business callback). The parse() method performs this validation.
//
// Deserialized object lifetime (section 4.3): objects returned by parse() are
// valid only during the current message-handling callback. Plugins/scripts
// must not cache pointers or extend the lifetime. After the callback returns,
// the framework releases the message object.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <google/protobuf/message_lite.h>

#include "galaxy_export.h"

namespace galaxy::core::net {

// Factory function that creates a fresh default-constructed protobuf message
// for a given message ID. Used for parsing incoming messages.
using MessageCreator = std::function<std::unique_ptr<google::protobuf::MessageLite>()>;

// Protobuf message factory (section 4.3). Maps message IDs to protobuf types,
// parses incoming payloads with format validation, and serializes outgoing
// messages. Thread-safety: all methods must be called from the same thread
// (the IO thread or the global strand that owns the factory).
class GALAXY_API MessageFactory {
public:
    MessageFactory();
    ~MessageFactory();

    // Non-copyable, non-movable (holds internal state).
    MessageFactory(const MessageFactory&) = delete;
    MessageFactory& operator=(const MessageFactory&) = delete;

    // Register a message type for a given message ID. Used by the framework
    // for built-in messages and by the business layer (step 6) for custom
    // messages. Duplicate registrations overwrite the previous one and log a
    // WARNING (section 6.3: same message ID duplicate registration).
    void register_msg(uint16_t msg_id, MessageCreator creator);

    // Register all framework built-in messages (0x0001 Heartbeat, 0x0002
    // VersionCheckRequest, 0x0004 Logout). Called once during initialization.
    void register_framework_messages();

    // Parse raw bytes into a protobuf message for the given message ID.
    // Performs format validation (section 4.3). Returns nullptr if the msg_id
    // is not registered or if parsing fails (invalid format).
    std::shared_ptr<google::protobuf::MessageLite> parse(
        uint16_t msg_id, const uint8_t* data, size_t len) const;

    // Serialize a protobuf message to raw bytes. Returns an empty vector on
    // failure. This is a static utility; the caller already has the message
    // object and does not need the factory.
    static std::vector<uint8_t> serialize(
        const google::protobuf::MessageLite& msg);

    // Returns true if a message type is registered for the given msg_id.
    bool is_registered(uint16_t msg_id) const;

private:
    std::unordered_map<uint16_t, MessageCreator> registry_;
};

}  // namespace galaxy::core::net
