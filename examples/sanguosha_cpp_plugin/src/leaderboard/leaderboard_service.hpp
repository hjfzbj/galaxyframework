// src/leaderboard/leaderboard_service.hpp
//
// 排行榜服务（S7，方案书 10.2）：建榜 / 0x1060 查询 / 每日快照 / 分片对账。
//
// 【strand】本模块所有函数均**只能在 global strand 调用**（排行榜 API 全为
//   global-only；0x1060 handler、cron 回调、global 定时器回调都在 global strand）。
//
// 【★解包口径（方案书 10.2 第 4 条）】
//   getTopPlayers / getSurroundingPlayers / getLeaderboardPage 在 SDK 边界是
//   `GalaxyBuffer`，由 `encode_pairs_buffer` 打包为**定长 12 字节/条**：
//     `[4B int32 playerId][8B int64 score]`
//   **memcpy 原生字节序（非网络序）** —— 插件与宿主同机同 ABI，直接按本机布局
//   解包即可，**禁止再做字节序转换**（转换即错）。
//   **不含 metadata/昵称** —— 昵称必须由插件在 global strand 补调
//   getPlayerProfile 填充。
//   **空结果返回 data=nullptr, length=0**，必须先判空再解包。
//
// 【★getRank 语义（以源码为准，方案书 2.1）】
//   `src/leaderboard/leaderboard.cpp::Leaderboard::getRank()`：
//     不在榜 → 返回 **0**；在榜 → **1-based** 名次（第 1 名 = 1）。
//   注意 SDK 头注释写的是 "-1 if not ranked"，与源码**不一致**——
//   按方案书 2.1「框架结论一律以源码为准」，取源码结论（0 = 不在榜）。

#ifndef SGS_PLUGIN_LEADERBOARD_SERVICE_HPP
#define SGS_PLUGIN_LEADERBOARD_SERVICE_HPP

#include <cstdint>
#include <utility>
#include <vector>

#include "../codec/leaderboard.hpp"

namespace sgs_plugin {
namespace lb {

// 解包"定长 12 字节/条"的 (playerId, score) 序列。
// 空/非法输入返回空向量。len 不是 12 的整数倍时，只解出完整的前 N 条。
std::vector<std::pair<int32_t, int64_t>> unpack_pairs(const uint8_t* data, int32_t len);

// 建榜（init 内调用一次，幂等）。board 不存在时 createLeaderboard。
void init_board();

// 榜单版本号（etag）。任何分数写入后 bump，用于 0x1060 节流。
uint64_t version();
void bump_version();

// 0x1060 查询业务体。player_id = 查询者。
void handle_query(int32_t player_id, const codec::LeaderboardQueryReq& req,
                  codec::LeaderboardQueryRsp* rsp);

// 每日快照 cron 回调：落盘快照 + （可选）启动分片对账。
void on_snapshot_cron();

// 分片对账续跑（global 定时器回调）。返回当前 timer id（0 = 无待续跑）。
void on_recon_timer();
uint64_t recon_timer_id();

// 广播"排行榜已刷新"（**自构 wire 帧**，方案书 10.2 红线）。
void broadcast_refreshed();

// 关停：撤销未完成的对账定时器（★否则热重载必崩，方案书 8.15）。
void shutdown();

}  // namespace lb
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_LEADERBOARD_SERVICE_HPP
