// src/room/mode.h —— 玩法模式抽象（方案书 7.1）

#ifndef SGS_PLUGIN_ROOM_MODE_H
#define SGS_PLUGIN_ROOM_MODE_H

#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {

// 一个玩法模式的配置（由两层配置解析构造，S4a 只用到其中的建房/展示项）
struct GameConfig {
    std::string mode_id;
    int32_t seat_count = 5;
    int32_t play_time_sec = 30;
    bool allow_chat = false;
    bool allow_spectate = false;

    // ★S-12：牌堆/武将包（GameConfigBrief field6/7，repeated string）。
    //   由 sanguosha_rooms.json 的 hero_packs / card_packs 解析，
    //   缺失时回落 ["standard"] / ["standard","standard_ex"]（不编造）。
    std::vector<std::string> hero_packs;
    std::vector<std::string> card_packs;

    // 边界（来自系统层 sanguosha_rooms.json）
    int32_t seat_min = 3;
    int32_t seat_max = 8;
    int32_t play_time_min = 15;
    int32_t play_time_max = 90;
    bool play_time_editable = true;
    bool allow_chat_editable = true;
    bool allow_spectate_editable = true;
    bool use_framework_room = true;
};

// 模式信息（0x1040 下发）
struct ModeInfo {
    std::string mode_id;
    std::string display_name;
    int32_t min_seats = 3;
    int32_t max_seats = 8;
    GameConfig default_cfg;
};

// 玩法模式定义
struct GameMode {
    std::string mode_id;             // identity_normal / identity_pve / identity_arena
    std::string category;            // sanguosha_identity（竞技场例外为 matchmade）
    std::string display_name;        // 身份局·普通场 等
    std::string room_config_schema;  // 指向 sanguosha_rooms.json 的键
    std::string score_rule;          // 指向 score_rules 的键

    // ★rules_factory 是 S5.2（IModeRules）的交付物，S4 阶段恒为 nullptr。
    //   7.1 明确：nullptr 时 create_game_session 必须直接失败并打 ERROR，
    //   禁止静默回退到 IdentityRules。
    void* rules_factory = nullptr;
};

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_ROOM_MODE_H
