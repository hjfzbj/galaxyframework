// src/codec/frame.cpp
// 实现见 frame.hpp 的约定说明。

#include "codec/frame.hpp"

namespace sgs_plugin {
namespace codec {

std::vector<uint8_t> make_push_frame(uint16_t msgId,
                                     const std::vector<uint8_t>& body) {
    std::vector<uint8_t> out;
    // length = msgId(2) + flags(1) + ser_type(1) + 负载 N
    const uint32_t length = 4u + static_cast<uint32_t>(body.size());
    out.reserve(4u + length);
    append_be32(out, length);
    append_be16(out, msgId);
    out.push_back(0);  // flags：bit0=0 不压缩（插件侧无 deflate 源码）
    out.push_back(0);  // ser_type = 0
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<uint8_t> make_push_frame(uint16_t msgId, const std::string& body) {
    std::vector<uint8_t> bytes(body.begin(), body.end());
    return make_push_frame(msgId, bytes);
}

}  // namespace codec
}  // namespace sgs_plugin
