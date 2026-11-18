// src/room/config_loader.hpp —— 两层房间配置加载与校验（方案书 7.2）

#ifndef SGS_PLUGIN_ROOM_CONFIG_LOADER_HPP
#define SGS_PLUGIN_ROOM_CONFIG_LOADER_HPP

#include <cstdint>
#include <string>
#include <vector>

#include "room/mode.h"
#include "sgs/engine.h"

namespace sgs_plugin {

// 配置项：是否允许用户（房主）修改
struct EditableMask {
    bool seat_count = false;       // 系统锁定（普通场）；PVE 由创建者指定
    bool play_time_sec = true;
    bool allow_chat = true;
    bool allow_spectate = true;
};

struct ModeConfigEntry {
    bool valid = false;
    std::string mode_id;
    std::string display_name;

    int32_t seat_default = 5, seat_min = 3, seat_max = 8;
    int32_t play_time_default = 30, play_time_min = 15, play_time_max = 90;
    bool allow_chat_default = false;
    bool allow_spectate_default = false;

    // ★S-12：牌堆/武将包（系统层配置，下发到 GameConfigBrief field6/7）。
    //   由 load_rooms_config 解析 hero_packs / card_packs 两个 JSON 数组；
    //   缺键或空数组由解析器回落默认，见 config_loader.cpp。
    std::vector<std::string> hero_packs;
    std::vector<std::string> card_packs;

    int64_t auto_kick_unready_ms = 120000;
    int64_t auto_kick_owner_ms = 180000;
    int64_t preparing_offline_kick_ms = 120000;
    int64_t settle_delay_ms = 10000;
    // ★S4b：三段式降级每段之间的宽限（方案书 7.3.1 第 6/7 条的三段式）。
    //   缺省 15s；测试时可把 degrade_grace_sec 调小（如 3）以便快速跑完。
    int64_t degrade_grace_ms = 15000;

    bool use_framework_room = true;
    std::string score_rule;

    EditableMask editable;

    // 身份表：seat_count -> {lord, loyal, rebel, spy}（只存每档第一个方案）
    bool identity_table[9] = {false};  // 下标 = 人数（3..8）
    int  identity_counts[9][4] = {};   // [人数][lord/loyal/rebel/spy]
};

// 加载 config/sanguosha_rooms.json（系统层）。成功返回 true。
// 解析用 nlohmann/json + ignore_comments=true（允许 // 与 /* */ 注释）。
bool load_rooms_config(const std::string& path, std::string* err);

// 加载 config/sanguosha_room_defaults.json（用户层：可改项建房默认值）。
// 失败只记 WARN 并走系统层默认值，不阻断建房。
bool load_room_defaults(const std::string& path, std::string* err);

// 取某个模式的配置；未找到返回 nullptr。
const ModeConfigEntry* find_mode_config(const std::string& mode_id);

// 按 mode_id 构造默认 GameConfig（系统层 + 用户层默认值合并）。
bool build_default_config(const std::string& mode_id, GameConfig* out, std::string* err);

// 校验：校验失败时 out_code 填 10001（锁定项）或 10002（越界），err 填原因。
// mode: 0=建房（默认值校验）；1=改配置（锁定项按 mask 判定）
bool validate_config(const std::string& mode_id, const GameConfig& cfg,
                     int check_mode, int32_t* out_code, std::string* err);

// 身份表是否存在该人数档
bool has_identity_table(const std::string& mode_id, int seat_count);

// ★P2-1（S5 精审）：把 config/sanguosha_rooms.json 的 identity_table
//   注入 sgs::GameConfig，供 IdentityRules 使用（sgs_core 零 I/O，只能注入）。
//   未找到/为空时**不填表**，规则侧回退内置缺省表（保证不会开不了局）。
void fill_identity_table(const std::string& mode_id, sgs::GameConfig* out);

// ---- metadata / label 解析（建房链路）----
// 从房间 metadata（JSON）提取 mode_id；失败返回空串。
std::string parse_mode_id_from_metadata(const uint8_t* data, int32_t len);

// ★S-13：解析建房 metadata 里的可改项，叠加到 build_default_config 的结果上。
//   只认 play_time_sec / allow_chat / allow_spectate 三键（客户端
//   makeRoomMetadata 产出 mode_id/seat_count/play_time_sec/allow_chat/
//   allow_spectate 共 5 键，seat_count 刻意不解析——以框架钳制的 maxPlayers
//   为准）。缺键或类型非法一律回落配置默认；play_time_sec 候选值经
//   validate_config(mode_id, cfg, 0) 校验（尤其 [15,90] 边界），越界回落
//   默认并把原因写进 err（供调用方 log_warn）。返回 true 表示解析完成
//   （即便发生回落），无 metadata / 坏 JSON 也返回 true，不阻断建房。
bool parse_room_config_from_metadata(const uint8_t* data, int32_t len,
                                     const std::string& mode_id, GameConfig* cfg,
                                     std::string* err);
// 从 label（"k=v" 分号或空格分隔）提取 mode= 的值；失败返回空串。
// ★label 过滤是**全 kv 精确匹配**（源码 label_matches），拼装时键值必须完全一致。
std::string parse_mode_from_label(const char* label);

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_ROOM_CONFIG_LOADER_HPP
