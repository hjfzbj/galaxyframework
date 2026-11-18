// src/room/mode_registry.hpp —— 模式注册表（进程级单例，方案书 7.1）

#ifndef SGS_PLUGIN_ROOM_MODE_REGISTRY_HPP
#define SGS_PLUGIN_ROOM_MODE_REGISTRY_HPP

#include <string>
#include <unordered_map>
#include <vector>

#include "room/mode.h"

namespace sgs_plugin {

class ModeRegistry {
public:
    static ModeRegistry& instance();

    void register_mode(const GameMode& m);
    const GameMode* lookup(const std::string& mode_id) const;
    std::vector<const GameMode*> all_modes() const;

    // 按 category + label 中的 mode= 反查（竞技场 category 为 matchmade）
    const GameMode* lookup_by_category(const std::string& category) const;

    // 清空模式表（galaxy_plugin_shutdown 释放全局状态用）。
    void clear() { modes_.clear(); order_.clear(); }

private:
    ModeRegistry() = default;
    std::unordered_map<std::string, GameMode> modes_;
    std::vector<std::string> order_;  // 保持注册顺序（0x1040 下发顺序稳定）
};

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_ROOM_MODE_REGISTRY_HPP
