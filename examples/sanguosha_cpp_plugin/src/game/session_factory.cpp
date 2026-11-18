// src/game/session_factory.cpp —— 统一开局入口（方案书 7.6 / 8.11，S5.2 交付）
//
// ★本文件是**唯一允许出现模式标识字符串**的会话侧文件（不在 8.6.2 的 CI
//   grep 路径内——该 grep 只覆盖 sgs_core/src/engine.cpp 与 src/game/session.cpp）。
//   模式差异在这里被收敛为一次 `make_mode_rules()` 工厂调用，此后全部经
//   IModeRules 接口，引擎与会话内零分支。
#include "game/session.hpp"

#include "sgs/imode_rules.h"

namespace sgs_plugin {

std::shared_ptr<GameSession> create_game_session(SessionKey key,
                                                 const sgs::GameConfig& cfg,
                                                 std::vector<Seat> seats,
                                                 uint64_t seed) {
    // ★构造期唯一模式分支点：由 cfg.mode_id 选 IModeRules 实现。
    //   选将候选数在构造期取快照传入（8.6.2「构造期取快照」约束：
    //   运行期再读全局配置会破坏配置快照语义）。
    // ★P2-1：把配置注入的身份配比表传给规则实现（配置驱动，2.5.4 红线）
    auto rules = sgs::make_mode_rules(cfg.mode_id, cfg.hero_pick_lord_choice, cfg.identity_table);
    auto gs = std::make_shared<GameSession>(key, cfg, std::move(rules), std::move(seats), seed);
    gs->set_mode_key(cfg.mode_id);      // ★模式标识只在此处（工厂）出现一次
    return gs;
}

}  // namespace sgs_plugin
