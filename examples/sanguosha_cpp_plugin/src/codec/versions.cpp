// src/codec/versions.cpp
//
// 0x1008 编解码实现。底层用 protozero；换库时只改本文件（接口见 .hpp）。

#include "codec/versions.hpp"

#include <new>  // std::bad_alloc

#include "protozero/pbf_reader.hpp"
#include "protozero/pbf_writer.hpp"

namespace sgs_plugin {
namespace codec {

bool decode_server_versions_req(const uint8_t* data, std::size_t len,
                                ServerVersionsReq* out) {
    if (data == nullptr || len == 0 || out == nullptr) return false;

    out->req_id = 0;
    try {
        // protozero 以 const char* 为缓冲区类型；uint8_t* 需显式转换
        // （两者布局相同，属安全的 reinterpret）。
        protozero::pbf_reader reader(reinterpret_cast<const char*>(data), len);
        while (reader.next()) {
            switch (reader.tag()) {
                case 1:  // req_id
                    out->req_id = reader.get_uint32();
                    break;
                default:
                    // 未知字段：跳过（向前兼容——服务端新增字段不应打断旧客户端）。
                    reader.skip();
                    break;
            }
        }
    } catch (...) {
        // protozero 在 wire 数据损坏时抛异常（非法 varint / 长度越界等）。
        // ★C ABI 红线：绝不让它越界到框架。转为返回 false 由业务层处理。
        return false;
    }
    return true;
}

bool encode_server_versions_rsp(const ServerVersionsRsp& in,
                                std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    out->clear();

    try {
        std::string buf;
        protozero::pbf_writer writer(buf);
        writer.add_uint32(1, in.req_id);
        writer.add_int32(2, in.code);
        if (!in.sgs_core_version.empty()) {
            writer.add_string(3, in.sgs_core_version);
        }
        if (!in.sgs_protocol_version.empty()) {
            writer.add_string(4, in.sgs_protocol_version);
        }
        if (!in.server_version.empty()) {
            writer.add_string(5, in.server_version);
        }
        if (!in.min_client_version.empty()) {
            writer.add_string(6, in.min_client_version);
        }
        out->assign(buf.begin(), buf.end());
    } catch (...) {
        out->clear();
        return false;
    }
    return true;
}

}  // namespace codec
}  // namespace sgs_plugin
