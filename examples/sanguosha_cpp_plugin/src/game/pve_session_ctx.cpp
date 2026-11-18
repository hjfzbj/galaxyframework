// src/game/pve_session_ctx.cpp —— PVE 表定义（方案书 7.3 ②）

#include "game/pve_session_ctx.h"

// ★同上（room_ctx.cpp）：set_session() 的 tick lambda 调 sp->on_tick(now)，
//   pve_session_ctx.h 里 GameSession 只是前向声明，必须在此包含完整定义。
#include "game/session.hpp"

#include <functional>

namespace sgs_plugin {

std::unordered_map<uint64_t, std::unique_ptr<PveSessionCtx>>& pve_table() {
    static std::unordered_map<uint64_t, std::unique_ptr<PveSessionCtx>> t;
    return t;
}

std::unordered_map<int, uint64_t>& pve_player_index() {
    static std::unordered_map<int, uint64_t> t;
    return t;
}

// ★S5.2：真实 GameSession 已交付，改为 weak_ptr 捕获实现
//   （与 RoomCtx::set_session 相同准绳：tick 驱动看 tick_cb_ 而非 session_）。
void PveSessionCtx::set_session(std::shared_ptr<GameSession> s) {
    session_ = std::move(s);
    std::weak_ptr<GameSession> wp = session_;
    tick_cb_ = [wp](int64_t now) {
        if (auto sp = wp.lock()) sp->on_tick(now);
    };
}

}  // namespace sgs_plugin
