// src/game/session_factory.hpp —— 会话标识与统一开局入口声明（方案书 7.3 ③ / 7.6）
//
// 【SessionKey】区分两种载体，避免 roomId 与 pve session_id 撞号。
//   kRoom → id 为框架 roomId；kPve → id 为 PveSessionCtx::session_id_
//
// 【create_game_session】是 S5.2 的交付物（真实 GameSession）。
//   S4 阶段不创建 GameSession（PVE 为占位对局状态，见 7.3.2 第 5 条），
//   故此处只声明 SessionKey，函数声明留待 S5.2 补齐，避免 S4 引入半成品依赖。

#ifndef SGS_PLUGIN_GAME_SESSION_FACTORY_HPP
#define SGS_PLUGIN_GAME_SESSION_FACTORY_HPP

#include <cstdint>

namespace sgs_plugin {

struct SessionKey {
    enum Kind : uint8_t { kRoom = 0, kPve = 1 };
    Kind   kind = kRoom;
    int64_t id  = -1;     // kRoom → 框架 roomId；kPve → PveSessionCtx::session_id_
};

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_GAME_SESSION_FACTORY_HPP
