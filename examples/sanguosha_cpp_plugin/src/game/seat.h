// src/game/seat.h —— 插件业务层（namespace sgs_plugin），★不属于 sgs_core
//
// 【定位】sgs_core 的对局内角色状态是 sgs::PlayerState；Seat 是"会话管理层"
//   的座位，额外承载 trustee / fled / flee_deadline_ms 等框架侧会话状态。
//
// 【被三处共用】7.3.2（PveSessionCtx::seats_）、7.6（create_game_session 入参）、
//   8.11（GameSession::seats_）。
//
// 【排列约定】座位表一经构造即按下标排列且不变序，seats_[i].seat == i
//   （0..N-1 连续），对局中途不增删，seats_[seat] 可直接索引（8.11 依赖此约定）。

#ifndef SGS_PLUGIN_GAME_SEAT_H
#define SGS_PLUGIN_GAME_SEAT_H

#include <cstdint>
#include <string>

namespace sgs_plugin {

struct Seat {
    int32_t     seat       = 0;      // 座位下标，★约定 seats_[i].seat == i
    int64_t     player_id  = 0;      // 真实玩家 = 框架 playerId；AI 虚拟座位固定 0
                                     //   （框架 players 表 AUTOINCREMENT 从 1 起，0 永不作为真实 id）
    bool        is_ai      = false;  // AI 座位
    std::string ai_name;             // AI 名（9.2 希腊字母序列），is_ai=false 时为空
    std::string nickname;            // 真实玩家昵称（AI 为空）
    bool        trustee    = false;  // 托管中（8.10）：由 AI 代答
    bool        fled       = false;  // 已判逃跑（8.10）
    int64_t     flee_deadline_ms = 0;// 逃跑宽限到期时间（ms，单调钟；0=无）
};

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_GAME_SEAT_H
