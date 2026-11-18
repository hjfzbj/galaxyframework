// gcsdk/transport/frame_codec.h —— wire 帧编解码（方案书 12.2 / 2.5）
//
// ★本文件为**纯 C++17、零 Qt 依赖**：帧格式是纯字节操作，与网络库无关。
//   这样设计的目的：① 可在无 Qt 环境（如本沙箱）下做编译验证与单元测试；
//   ② 帧格式是协议红线，独立出来避免被网络层代码污染。
//
// 帧格式（严格对齐框架 src/net/frame.cpp，禁止自定义魔数/长度语义）：
//   [4B payload_len Big-Endian]  值 = 2 + 1 + 1 + N，**不含本 4 字节**
//   [2B msgId       Big-Endian]
//   [1B flags]                   bit0=1 表示 payload 经 gzip 压缩
//   [1B ser_type]                0=Protobuf（本期固定）
//   [NB payload]
// 单帧总长 = 4 + payload_len；payload_len ∈ [4, max_message_size(1MB)]。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace gcsdk {
namespace transport {

// 单帧最大负载（框架 server.max_message_size 默认 1048576）
constexpr uint32_t kMaxPayloadLen = 1048576u;
// 帧头长度：payload_len(4) + msgId(2) + flags(1) + ser_type(1)
constexpr std::size_t kFrameHeaderLen = 8u;
// 压缩阈值：与框架 kCompressionThreshold 一致
constexpr std::size_t kCompressionThreshold = 256u;

struct Frame {
    uint16_t              msg_id  = 0;
    uint8_t               flags   = 0;   // bit0 = gzip
    uint8_t               ser_type = 0;
    std::vector<uint8_t>  payload;       // ★已解压的原始 protobuf 字节
};

// —— 出站建帧 ——
// ★出站一律不压缩（flags=0），与插件侧 make_push_frame 同签名同语义。
//   客户端 Req 普遍远小于 256B，压缩无收益；且 SDK 只嵌 zlib 的 inflate 侧，
//   不提供 deflate，因此**禁止**在此处写任何压缩调用。
std::vector<uint8_t> build_frame(uint16_t msg_id, const std::vector<uint8_t>& payload);

// 便捷重载
std::vector<uint8_t> build_frame(uint16_t msg_id, const uint8_t* data, std::size_t len);

// —— 入站解帧 ——
// 返回值：0=成功取出一帧；1=数据不足（需继续收）；-1=非法帧（调用方应断开）
// ★成功时 out.payload 保证为**解压后**的字节（flags bit0=1 时调 gzip_inflate）。
// ★consume 返回本次从 buf 开头消费掉的字节数，调用方据此 erase。
int parse_frame(const std::vector<uint8_t>& buf, Frame* out, std::size_t* consume);

// —— gzip 解压（RFC 1952）——
// 用 zlib 的 inflateInit2(..., 15+16)；失败返回 false。
// ★禁止使用 Qt qUncompress（zlib 封装格式 RFC1950，与框架 gzip RFC1952 不互通）。
bool gzip_inflate(const uint8_t* src, std::size_t src_len, std::vector<uint8_t>* out);

// —— 大端读写工具（供本模块与 SDK 其余部分复用）——
void     append_be16(std::vector<uint8_t>& out, uint16_t v);
void     append_be32(std::vector<uint8_t>& out, uint32_t v);
void     append_be64(std::vector<uint8_t>& out, uint64_t v);
uint16_t read_be16(const uint8_t* p);
uint32_t read_be32(const uint8_t* p);
uint64_t read_be64(const uint8_t* p);

}  // namespace transport
}  // namespace gcsdk
