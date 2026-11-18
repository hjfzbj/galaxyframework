// net/message_factory.cpp
//
// Implementation of the Protobuf message factory (section 4.3).
#include "message_factory.hpp"

#include "log/logger.hpp"
#include "protocol_constants.hpp"

// Generated protobuf headers (section 9: build/generated/). protoc preserves
// the proto subdirectory relative to --proto_path, so framework/framework.proto
// produces framework/framework.pb.h under build/generated/.
#include "framework/framework.pb.h"

namespace galaxy::core::net {

MessageFactory::MessageFactory() = default;
MessageFactory::~MessageFactory() = default;

void MessageFactory::register_msg(uint16_t msg_id, MessageCreator creator) {
    auto it = registry_.find(msg_id);
    if (it != registry_.end()) {
        LOG_WARN("net") << "duplicate message registration for msg_id=0x"
                        << std::hex << static_cast<int>(msg_id)
                        << ", overwriting previous handler";
    }
    registry_[msg_id] = std::move(creator);
}

void MessageFactory::register_framework_messages() {
    // 0x0001 Heartbeat (section 4.5).
    register_msg(msg_id::Heartbeat, []() {
        return std::unique_ptr<google::protobuf::MessageLite>(
            std::make_unique<galaxy::framework::Heartbeat>());
    });
    // 0x0002 VersionCheckRequest (section 4.7).
    register_msg(msg_id::VersionCheck, []() {
        return std::unique_ptr<google::protobuf::MessageLite>(
            std::make_unique<galaxy::framework::VersionCheckRequest>());
    });
    // 0x0004 Logout.
    register_msg(msg_id::Logout, []() {
        return std::unique_ptr<google::protobuf::MessageLite>(
            std::make_unique<galaxy::framework::Logout>());
    });
}

std::shared_ptr<google::protobuf::MessageLite> MessageFactory::parse(
    uint16_t msg_id, const uint8_t* data, size_t len) const {
    auto it = registry_.find(msg_id);
    if (it == registry_.end()) {
        return nullptr;  // not registered
    }
    auto msg = it->second();
    if (!msg) {
        return nullptr;
    }
    // Format validation (section 4.3): parse failure → discard + warning log.
    if (!msg->ParseFromArray(data, static_cast<int>(len))) {
        LOG_WARN("net") << "protobuf parse failed for msg_id=0x"
                        << std::hex << static_cast<int>(msg_id)
                        << ", payload_size=" << std::dec << len
                        << ", discarding message";
        return nullptr;
    }
    return std::shared_ptr<google::protobuf::MessageLite>(std::move(msg));
}

std::vector<uint8_t> MessageFactory::serialize(
    const google::protobuf::MessageLite& msg) {
    std::string out;
    if (!msg.SerializeToString(&out)) {
        return {};
    }
    return std::vector<uint8_t>(out.begin(), out.end());
}

bool MessageFactory::is_registered(uint16_t msg_id) const {
    return registry_.find(msg_id) != registry_.end();
}

}  // namespace galaxy::core::net
