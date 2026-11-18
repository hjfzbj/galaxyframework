// src/codec/leaderboard.hpp
//
// 0x1060 / 0x1062 排行榜区消息编解码（S7，方案书 10.2）。
//
// 【为什么排行榜查询走插件消息】框架 `protocol_constants.hpp` **没有**排行榜
//   消息 ID（方案书 2.1 框架约束表），故查询只能落在 0x1000+ 插件消息区。
//
// 【0x1060 走 handler 返回值 → 不要自构帧】
//   由框架 `sendFrameToSession` 自动建帧（≥256B 自动 gzip）。
//   与之相对，0x1062 是**插件主动推送**，必须自构完整 wire 帧
//   （方案书 2.5 推送红线：broadcastGlobal 只裸写字节，不建帧）。
//
// 【字段号契约】sgs_core/src/proto/sgs_leaderboard.proto（只作契约，不参与构建）。

#ifndef SGS_PLUGIN_CODEC_LEADERBOARD_HPP
#define SGS_PLUGIN_CODEC_LEADERBOARD_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {
namespace codec {

// 榜单条目。rank 为 **ordinal ranking**（框架无并列名次：同分按 playerId
// 升序占据不同连续名次，方案书 10.3 验收不得按"并列同名次"断言）。
struct LeaderboardEntry {
    int32_t  rank      = 0;   // ordinal ranking；不在榜时 = 0
    int64_t  player_id = 0;
    std::string nickname;
    int64_t  score = 0;
};

// ---- 0x1060 排行榜查询 ----
struct LeaderboardQueryReq {
    uint32_t req_id = 0;   // ★恒非零（方案书 2.5：0 字节 payload 会被 onBeforeMessage 拦截）
    uint64_t etag   = 0;   // 本地缓存版本号；0 = 强制全量返回
};

struct LeaderboardQueryRsp {
    uint32_t req_id = 0;
    int32_t  code   = 0;   // 0=成功；10021 请求非法
    uint64_t etag   = 0;   // 未变化时回同一 etag，且 top/surrounding 留空
    bool     unchanged = false;  // true = 客户端沿用本地缓存（不填 top/surrounding）
    std::vector<LeaderboardEntry> top;
    LeaderboardEntry self;                      // 恒填（不在榜则 score=0 rank=0）
    std::vector<LeaderboardEntry> surrounding;  // ±N 名
};

// ---- 0x1062 排行榜已刷新推送（单向，插件自构帧 broadcastGlobal）----
struct LeaderboardRefreshedPush {
    uint64_t etag = 0;          // ★字段 1：与 0x1060 的 etag 同源，客户端可据此判定是否需要重拉
    std::string board_name;     // 字段 2
    int32_t entry_count = 0;    // 字段 3
    int64_t refreshed_at = 0;   // 字段 4（ms epoch）
};

bool decode_leaderboard_query_req(const uint8_t* data, std::size_t len,
                                  LeaderboardQueryReq* out);
bool encode_leaderboard_query_rsp(const LeaderboardQueryRsp& in,
                                  std::vector<uint8_t>* out);
bool encode_leaderboard_refreshed_push(const LeaderboardRefreshedPush& in,
                                       std::vector<uint8_t>* out);

}  // namespace codec
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CODEC_LEADERBOARD_HPP
