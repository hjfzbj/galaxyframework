// src/room/room_ctx.cpp —— room_table() 的唯一定义位置（方案书 7.3 ①）

#include "room/room_ctx.h"

// ★必须包含完整定义：下面 set_session() 的 tick lambda 会调 sp->on_tick(now)，
//   而 room_ctx.h 里 GameSession 只是**前向声明**——只靠前向声明调用成员函数
//   会报 "invalid use of incomplete type"（S5.2 首轮本地编译发现）。
//   不在 room_ctx.h 里包含本头文件：那会让"房间上下文"反向依赖"对局会话"，
//   且 pve_session_ctx.h 等头文件会形成包含环（会话头文件不依赖本头文件，故在
//   .cpp 侧包含即可，无循环）。
#include "game/session.hpp"

namespace sgs_plugin {

std::unordered_map<int, std::unique_ptr<RoomCtx>>& room_table() {
    static std::unordered_map<int, std::unique_ptr<RoomCtx>> t;
    return t;
}

// ★S5.2：真实 GameSession 已交付，此处改为**弱引用捕获**实现
//   （严禁用裸 shared_ptr 捕获，否则延长生命周期导致已结束对局继续被驱动）。
//
//   ★tick 驱动准绳始终是 tick_cb_：严禁 if (session_) session_->on_tick(now)
//     —— session 非空不代表对局仍在进行（释放被延迟）。
void RoomCtx::set_session(std::shared_ptr<GameSession> s) {
    session_ = std::move(s);
    std::weak_ptr<GameSession> wp = session_;
    tick_cb_ = [wp](int64_t now) {
        if (auto sp = wp.lock()) sp->on_tick(now);
    };
}

}  // namespace sgs_plugin
