// src/room/mode_registry.cpp

#include "room/mode_registry.hpp"

namespace sgs_plugin {

ModeRegistry& ModeRegistry::instance() {
    static ModeRegistry r;
    return r;
}

void ModeRegistry::register_mode(const GameMode& m) {
    if (modes_.find(m.mode_id) == modes_.end()) {
        order_.push_back(m.mode_id);
    }
    modes_[m.mode_id] = m;
}

const GameMode* ModeRegistry::lookup(const std::string& mode_id) const {
    auto it = modes_.find(mode_id);
    return it == modes_.end() ? nullptr : &it->second;
}

std::vector<const GameMode*> ModeRegistry::all_modes() const {
    std::vector<const GameMode*> out;
    for (const auto& id : order_) {
        auto it = modes_.find(id);
        if (it != modes_.end()) out.push_back(&it->second);
    }
    return out;
}

const GameMode* ModeRegistry::lookup_by_category(const std::string& category) const {
    // 竞技场由匹配系统建房，category 恒为 "matchmade"，故此处只按普通场分类反查；
    // 更精确的识别在 onRoomCreated 内通过 label 的 mode= 完成（见 7.1）。
    for (const auto& id : order_) {
        auto it = modes_.find(id);
        if (it != modes_.end() && it->second.category == category) {
            return &it->second;
        }
    }
    return nullptr;
}

}  // namespace sgs_plugin
