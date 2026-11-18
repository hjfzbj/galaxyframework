// src/game/pve_session_ctx.h —— PVE 会话容器（方案书 7.3 ②）
//
// 【S4a 说明】本阶段只提供**空表占位**（普通场的 PVE 附加约束需要查询
//   pve_player_index()）；完整 PveSessionCtx 与 0x1050/0x1052/0x104C
//   由 S4b 交付（见 7.8）。

#ifndef SGS_PLUGIN_GAME_PVE_SESSION_CTX_H
#define SGS_PLUGIN_GAME_PVE_SESSION_CTX_H

#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include "game/seat.h"

namespace sgs_plugin { class GameSession; }

namespace sgs_plugin {

struct PveSessionCtx {
    uint64_t session_id_ = 0;          // 插件自分配，单调递增
    int      owner_player_id_ = 0;     // 唯一真实玩家
    std::string mode_id_ = "identity_pve";
    std::vector<Seat> seats_;          // seat 0 = owner，其余为 AI（player_id=0）
    std::shared_ptr<GameSession> session_;
    std::function<void(int64_t)> tick_cb_;
    bool     in_game_ = false;
    int64_t  settle_deadline_ms_ = 0;
    int64_t  settle_delay_ms_ = 10000;

    void set_session(std::shared_ptr<GameSession> s);
    void clear_session() { tick_cb_ = nullptr; session_.reset(); }
    void set_in_game(bool v) { in_game_ = v; if (!v) tick_cb_ = nullptr; }
};

// 全局 PVE 会话表（global strand 独占；定义在 .cpp）
std::unordered_map<uint64_t, std::unique_ptr<PveSessionCtx>>& pve_table();
// 反查：玩家是否在 PVE 中
std::unordered_map<int /*playerId*/, uint64_t /*session_id*/>& pve_player_index();

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_GAME_PVE_SESSION_CTX_H
