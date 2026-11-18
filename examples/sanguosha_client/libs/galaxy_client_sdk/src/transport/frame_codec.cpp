// gcsdk/transport/frame_codec.cpp —— wire 帧编解码实现（纯 C++17，零 Qt）
#include "gcsdk/transport/frame_codec.h"

#include <cstring>
#include <zlib.h>   // 系统 zlib（inflate 侧）；源码嵌入见 3rdparty/zlib 说明

namespace gcsdk {
namespace transport {

void append_be16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}
void append_be32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 3; i >= 0; --i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
}
void append_be64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 7; i >= 0; --i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
}
uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}
uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
uint64_t read_be64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | static_cast<uint64_t>(p[i]);
    return v;
}

std::vector<uint8_t> build_frame(uint16_t msg_id, const uint8_t* data, std::size_t len) {
    std::vector<uint8_t> out;
    // payload_len = 2(msgId) + 1(flags) + 1(ser_type) + N(payload)
    const uint32_t payload_len = 4u + static_cast<uint32_t>(len);
    out.reserve(4u + payload_len);
    append_be32(out, payload_len);
    append_be16(out, msg_id);
    out.push_back(0);                    // flags: bit0=0 不压缩（★出站恒不压缩）
    out.push_back(0);                    // ser_type = 0（Protobuf）
    if (len > 0 && data != nullptr) out.insert(out.end(), data, data + len);
    return out;
}

std::vector<uint8_t> build_frame(uint16_t msg_id, const std::vector<uint8_t>& payload) {
    return build_frame(msg_id, payload.data(), payload.size());
}

bool gzip_inflate(const uint8_t* src, std::size_t src_len, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();
    if (src == nullptr || src_len == 0) return false;

    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    // 15 + 16 = 解码 gzip（RFC 1952）。★禁止用默认 15（那是 zlib 封装 RFC1950）。
    if (inflateInit2(&zs, 15 + 16) != Z_OK) return false;

    // 先按 4 倍预估，不够再翻倍扩容（避免一次性分配过大）
    std::size_t cap = (src_len < 1024) ? 4096 : src_len * 4;
    out->resize(cap);
    zs.next_in   = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(src));
    zs.avail_in  = static_cast<uInt>(src_len);
    zs.next_out  = reinterpret_cast<Bytef*>(out->data());
    zs.avail_out = static_cast<uInt>(out->size());

    int rc = Z_OK;
    for (;;) {
        rc = inflate(&zs, Z_FINISH);
        if (rc == Z_BUF_ERROR && zs.avail_out == 0) {
            // 输出缓冲不足 → 扩容后继续
            const std::size_t used = out->size();
            out->resize(used * 2);
            zs.next_out  = reinterpret_cast<Bytef*>(out->data() + used);
            zs.avail_out = static_cast<uInt>(out->size() - used);
            continue;
        }
        break;
    }
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) {
        out->clear();
        return false;
    }
    out->resize(zs.total_out);
    return true;
}

int parse_frame(const std::vector<uint8_t>& buf, Frame* out, std::size_t* consume) {
    if (consume != nullptr) *consume = 0;
    if (buf.size() < 4) return 1;                      // 连长度字段都没收全

    const uint32_t payload_len = read_be32(buf.data());
    // 合法性：payload_len 至少覆盖 4 字节帧头字段，且不超过上限
    if (payload_len < 4u || payload_len > kMaxPayloadLen) return -1;

    const std::size_t total = 4u + static_cast<std::size_t>(payload_len);
    if (buf.size() < total) return 1;                  // 数据不足，等下一批

    const uint8_t* h = buf.data() + 4;
    if (out != nullptr) {
        out->msg_id   = read_be16(h);
        out->flags    = h[2];
        out->ser_type = h[3];
        const std::size_t body_len = static_cast<std::size_t>(payload_len) - 4u;
        const uint8_t*  body       = h + 4;
        if (out->flags & 0x01) {
            // ★入站必须支持解压：服务端 handler 返回值路径会走 build_frame_auto_compress
            if (!gzip_inflate(body, body_len, &out->payload)) return -1;
        } else {
            out->payload.assign(body, body + body_len);
        }
    }
    if (consume != nullptr) *consume = total;
    return 0;
}

}  // namespace transport
}  // namespace gcsdk
