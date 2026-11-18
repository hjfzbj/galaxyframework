// src/codec/account.hpp
//
// 0x1000 / 0x1002 / 0x1004 账号区消息的编解码封装（方案书 5.4）。
//
// 【本层的设计意图：隔离序列化实现】
//   所有 protobuf wire 读写都收在本文件对应的 .cpp 内，对外只暴露稳定的
//   C++ 结构体与 encode/decode 函数。换序列化库时只改 .cpp，业务层与字段号
//   都不受影响。
//
// 【wire 格式】Protobuf（proto3），字段号严格对齐方案书 5.4 的
//   `sgs_core/src/proto/sgs_account.proto`（该文件只作字段号契约，不参与构建）。
//
// 【req_id 必须 ≥ 1 的原因（方案书 5.4 / 2.5）】
//   proto3 下字段取类型默认值**不产生任何字节**。req_id=0 且其余字段为空时
//   整包 0 字节，会被框架 onBeforeMessage 判为"空 payload"拦截并回错误码 3
//   （不是业务码）。故客户端须从 1 起递增，服务端原样回显。
//
// 【序列化库】protozero v1.7.1（header-only，BSD-2-Clause）。
//   零拷贝解码、无代码生成、构建期零 protoc。放在
//   sgs_core/third_party/protozero/。
//
// 【长度上限的执行方式（方案书 5.4「运行时校验」）】
//   protozero 为动态内存，不存在编译期静态缓冲截断。本模块做两级防护：
//   ① 解码入口拒绝超过 kMaxPayloadBytes 的整包（防恶意超大包打爆内存）；
//   ② 昵称字符串另有 kNicknameMaxBytes 上限，由**业务层**在 handler 内校验
//      并转成 10003 格式违规（解码层只保证不爆内存，不替业务做语义判断）。

#ifndef SGS_PLUGIN_CODEC_ACCOUNT_HPP
#define SGS_PLUGIN_CODEC_ACCOUNT_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {
namespace codec {

// 昵称在 wire 上的字节上限（方案书 5.4 字段长度/数量上限表 max_size:16）。
// 4 个 BMP 汉字 = 12 字节；扩展区汉字 4 字节/字，4 字 = 16 字节。
constexpr std::size_t kNicknameMaxBytes = 16;

// 单条消息 payload 的硬上限（防御性，远超任何合法消息）。
constexpr std::size_t kMaxPayloadBytes = 4096;

// 战绩统计（方案书 5.2：仅统计与**真实玩家**的对局，人机不计入）。
struct PlayerStats {
    int32_t total_games = 0;
    int32_t wins = 0;
    int32_t lord_games = 0;
    int32_t lord_wins = 0;
    int32_t loyalist_games = 0;
    int32_t loyalist_wins = 0;
    int32_t rebel_games = 0;
    int32_t rebel_wins = 0;
    int32_t spy_games = 0;
    int32_t spy_wins = 0;
    int32_t flee_count = 0;
};

// ---- 0x1000 创建昵称 ----
struct CreateNicknameReq {
    uint32_t req_id = 0;
    std::string nickname;
};
struct CreateNicknameRsp {
    uint32_t req_id = 0;
    int32_t code = 0;  // 0=成功；10003 违规；10004 已占用；10006 已有昵称
    std::string nickname;
    int32_t rule = 0;  // 仅 code=10003 有效：-1=格式违规；≥0=敏感词规则编号
};

// ---- 0x1002 查询资料 ----
struct QueryProfileReq {
    uint32_t req_id = 0;
    int64_t target_player_id = 0;  // 0 或自身 playerId = 查自己
};
struct QueryProfileRsp {
    uint32_t req_id = 0;
    int32_t code = 0;  // 0=成功；10009 目标不存在/请求非法
    int64_t player_id = 0;
    std::string nickname;  // 无昵称时为空串
    int64_t score = 0;     // 实时取自排行榜 sanguosha_points
    PlayerStats stats;
    int64_t nickname_change_cooldown_end = 0;  // 仅查自己时有效，0=无冷却
};

// ---- 0x1004 改昵称 ----
struct ChangeNicknameReq {
    uint32_t req_id = 0;
    std::string nickname;
};
struct ChangeNicknameRsp {
    uint32_t req_id = 0;
    int32_t code = 0;  // 0=成功；10003 违规；10004 已占用；10005 冷却中；10007 尚无昵称
    std::string nickname;
    int32_t rule = 0;
    int64_t cooldown_end = 0;  // 仅 code=10005 有效，ms epoch
};

bool decode_create_nickname_req(const uint8_t* data, std::size_t len,
                                CreateNicknameReq* out);
bool encode_create_nickname_rsp(const CreateNicknameRsp& in,
                                std::vector<uint8_t>* out);

bool decode_query_profile_req(const uint8_t* data, std::size_t len,
                              QueryProfileReq* out);
bool encode_query_profile_rsp(const QueryProfileRsp& in,
                              std::vector<uint8_t>* out);

bool decode_change_nickname_req(const uint8_t* data, std::size_t len,
                                ChangeNicknameReq* out);
bool encode_change_nickname_rsp(const ChangeNicknameRsp& in,
                                std::vector<uint8_t>* out);

}  // namespace codec
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CODEC_ACCOUNT_HPP
