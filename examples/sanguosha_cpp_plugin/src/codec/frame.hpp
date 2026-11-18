// src/codec/frame.hpp
//
// wire 帧构建（方案书 2.5「统一建帧工具」的服务端实现）。
//
// 【为什么必须有这个工具】
//   框架 SDK 说明与源码均确认：sendMessage / broadcastRoom（三个重载）/
//   broadcastGlobal **只做"按 playerId 找会话裸写字节"，不加帧头、不压缩**。
//   插件调用前必须自行拼出完整 wire 帧，否则客户端收到裸 payload，
//   长度校验失败直接断连，而服务端**无任何报错**（静默故障）。
//
// 【帧格式（严格对齐框架源码 src/net/frame.cpp）】
//   [4B length Big-Endian]  // 值 = 2 + 1 + 1 + N（不含本 4 字节）
//   [2B msgId  Big-Endian]
//   [1B flags]              // bit0=1 表示 payload 经 gzip 压缩
//   [1B ser_type]           // 0=Protobuf；0x1000+ 消息框架不解析该字节，仍填 0
//   [NB payload]
//
// 【压缩：插件侧恒不压缩】
//   按方案书 2.5 三级选型，插件侧未嵌入 zlib 的 deflate.c/trees.c/compress.c
//   （只嵌入 inflate 侧，且那是客户端的事），插件**没有压缩能力**。
//   故 flags 恒为 0；入站方向由框架按 flags bit0 判断，flags=0 即不解压，
//   直接把 payload 交给插件，链路完全可行。
//
// 客户端 SDK 侧（12.2）实现同签名的 make_push_frame，两侧保持一致。

#ifndef SGS_PLUGIN_CODEC_FRAME_HPP
#define SGS_PLUGIN_CODEC_FRAME_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {
namespace codec {

// 大端追加：32 位（用于 4B length）。
inline void append_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

// 大端追加：16 位（用于 2B msgId）。
inline void append_be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

// 构建"插件主动推送"用的完整 wire 帧。
//
// 参数：msgId —— 消息号（0x1000+ 业务区，或框架保留区内由插件自发的消息）；
//       body  —— 业务负载（已序列化的字节；本阶段 dev_ping 直接放裸串）。
// 返回：可直接交给 sendMessage / broadcastRoom / broadcastGlobal 的完整帧字节。
//
// ★length 语义：= 2(msgId) + 1(flags) + 1(ser_type) + N(body)，不含自身 4 字节。
//   单帧总长 = 4 + length，不得超过 server.max_message_size（默认 1048576）。
std::vector<uint8_t> make_push_frame(uint16_t msgId,
                                     const std::vector<uint8_t>& body);

// 便捷重载：直接传 std::string 作为负载。
std::vector<uint8_t> make_push_frame(uint16_t msgId, const std::string& body);

}  // namespace codec
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CODEC_FRAME_HPP
