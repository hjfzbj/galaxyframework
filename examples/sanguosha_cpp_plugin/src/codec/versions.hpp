// src/codec/versions.hpp
//
// 0x1008 ServerVersionsReq/Rsp 的编解码封装（方案书 4.1 / 5.4）。
//
// 【本层的设计意图：隔离序列化实现】
//   所有 protobuf wire 读写都收在本文件对应的 .cpp 内，对外只暴露稳定的
//   C++ 结构体与 encode/decode 函数。这样"换序列化库"时只改 .cpp，
//   业务层（plugin_main.cpp）与协议字段号都不受影响。
//
// 【wire 格式】Protobuf（proto3），字段号严格对齐方案书 5.4：
//   ServerVersionsReq { uint32 req_id = 1; }
//   ServerVersionsRsp { uint32 req_id = 1; int32 code = 2;
//                       string sgs_core_version = 3; string sgs_protocol_version = 4;
//                       string server_version = 5; string min_client_version = 6; }
//
// 【req_id 必须 >= 1 的原因（方案书 5.4 / 2.5）】
//   proto3 下字段取类型默认值**不产生任何字节**。req_id=0 且其余字段为空时
//   整包 0 字节，会被框架 onBeforeMessage 判为"空 payload"拦截并回错误码 3
//   （不是业务码）。故客户端须从 1 起递增，服务端原样回显。
//
// 【序列化库】protozero v1.7.1（header-only，BSD-2-Clause/Apache-2.0）。
//   选型依据见方案书评审结论：零拷贝解码，实测较 nanopb 快一个数量级，
//   且无需 protoc 代码生成。放在 sgs_core/third_party/protozero/。

#ifndef SGS_PLUGIN_CODEC_VERSIONS_HPP
#define SGS_PLUGIN_CODEC_VERSIONS_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {
namespace codec {

struct ServerVersionsReq {
    uint32_t req_id = 0;
};

struct ServerVersionsRsp {
    uint32_t req_id = 0;
    int32_t code = 0;  // 0 = 成功
    std::string sgs_core_version;      // 服务端 SGS_CORE_VERSION
    std::string sgs_protocol_version;  // 服务端 SGS_PROTOCOL_VERSION
    std::string server_version;        // 框架版本，仅排查用，不参与门禁
    std::string min_client_version;    // 当前门槛，供客户端提示
};

// 解码 ServerVersionsReq。
// data 为 nullptr 或 len==0 时返回 false（不应发生：空 payload 已被
// onBeforeMessage 拦截回错误码 3；此处仅作防御）。
// wire 数据损坏（非法 varint / 长度越界）时返回 false，不抛异常。
bool decode_server_versions_req(const uint8_t* data, std::size_t len,
                                ServerVersionsReq* out);

// 编码 ServerVersionsRsp。out 被清空后填入字节。
// 绝不会返回"空 buffer"：req_id 必填且客户端传 >=1，proto3 下仍会产生字节。
// （调用方仍需判空：handler 返回空 buffer = 不回包，是框架语义。）
bool encode_server_versions_rsp(const ServerVersionsRsp& in,
                                std::vector<uint8_t>* out);

}  // namespace codec
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CODEC_VERSIONS_HPP
