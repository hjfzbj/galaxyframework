// src/room/config_loader.cpp —— 两层房间配置加载与校验（方案书 7.2）

#include "room/config_loader.hpp"

#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace sgs_plugin {
namespace {

std::unordered_map<std::string, ModeConfigEntry>& mode_cfg_table() {
    static std::unordered_map<std::string, ModeConfigEntry> t;
    return t;
}

std::unordered_map<std::string, GameConfig>& user_defaults() {
    static std::unordered_map<std::string, GameConfig> t;
    return t;
}

// 从 {"default":v,"min":a,"max":b,"user_editable":bool} 读取
void read_range(const json& j, const char* key, int32_t def, int32_t minv, int32_t maxv,
                int32_t* out_def, int32_t* out_min, int32_t* out_max, bool* editable) {
    *out_def = def; *out_min = minv; *out_max = maxv;
    if (editable) *editable = false;
    if (!j.contains(key) || !j[key].is_object()) return;
    const auto& o = j[key];
    if (o.contains("default") && o["default"].is_number_integer()) {
        *out_def = o["default"].get<int32_t>();
    }
    if (o.contains("min") && o["min"].is_number_integer()) {
        *out_min = o["min"].get<int32_t>();
    }
    if (o.contains("max") && o["max"].is_number_integer()) {
        *out_max = o["max"].get<int32_t>();
    }
    if (editable && o.contains("user_editable") && o["user_editable"].is_boolean()) {
        *editable = o["user_editable"].get<bool>();
    }
}

void read_bool(const json& j, const char* key, bool def, bool* out_def, bool* editable) {
    *out_def = def;
    if (editable) *editable = false;
    if (!j.contains(key)) return;
    const auto& o = j[key];
    if (o.is_boolean()) { *out_def = o.get<bool>(); return; }   // 裸布尔：identity_pve 用法
    if (!o.is_object()) return;
    if (o.contains("default") && o["default"].is_boolean()) {
        *out_def = o["default"].get<bool>();
    }
    if (editable && o.contains("user_editable") && o["user_editable"].is_boolean()) {
        *editable = o["user_editable"].get<bool>();
    }
}

int64_t read_sec_ms(const json& j, const char* key, int64_t def_ms) {
    if (!j.contains(key)) return def_ms;
    const auto& o = j[key];
    if (o.is_number_integer()) return o.get<int64_t>() * 1000;
    if (o.is_object() && o.contains("default") && o["default"].is_number_integer()) {
        return o["default"].get<int64_t>() * 1000;
    }
    return def_ms;
}

// ★S-12：hero_packs / card_packs 的回落默认（不编造，取自方案书既定值）。
const std::vector<std::string>& default_hero_packs() {
    static const std::vector<std::string> v = {"standard"};
    return v;
}
const std::vector<std::string>& default_card_packs() {
    static const std::vector<std::string> v = {"standard", "standard_ex"};
    return v;
}

// 读字符串数组；缺键 / 非数组 / 数组内无字符串 → 回落默认。
void read_string_array(const json& j, const char* key,
                       const std::vector<std::string>& fallback,
                       std::vector<std::string>* out) {
    *out = fallback;
    if (!j.contains(key) || !j[key].is_array()) return;
    std::vector<std::string> tmp;
    for (const auto& v : j[key]) {
        if (v.is_string()) tmp.push_back(v.get<std::string>());
    }
    if (!tmp.empty()) *out = std::move(tmp);
}

}  // namespace

bool load_rooms_config(const std::string& path, std::string* err) {
    std::string text;
    {
        FILE* fp = std::fopen(path.c_str(), "rb");
        if (fp == nullptr) {
            if (err) *err = "cannot open " + path;
            return false;
        }
        char buf[8192];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0) text.append(buf, n);
        std::fclose(fp);
    }

    json root;
    try {
        // 允许 // 与 /* */ 注释（方案书 7.2）
        root = json::parse(text, nullptr, true /*allow_exceptions*/, true /*ignore_comments*/);
    } catch (const std::exception& e) {
        if (err) *err = std::string("json parse failed: ") + e.what();
        return false;
    }

    if (!root.is_object()) {
        if (err) *err = "root is not an object";
        return false;
    }

    mode_cfg_table().clear();
    for (auto it = root.begin(); it != root.end(); ++it) {
        const std::string& cat = it.key();
        const json& cat_obj = it.value();
        if (!cat_obj.is_object()) continue;
        for (auto it2 = cat_obj.begin(); it2 != cat_obj.end(); ++it2) {
            const std::string& mode_id = it2.key();
            const json& m = it2.value();
            if (!m.is_object()) continue;

            ModeConfigEntry e;
            e.valid = true;
            e.mode_id = mode_id;
            e.display_name = cat_obj.value("display_name", cat);

            read_range(m, "seat_count", 5, 3, 8,
                       &e.seat_default, &e.seat_min, &e.seat_max, nullptr);
            read_range(m, "play_time_sec", 30, 15, 90,
                       &e.play_time_default, &e.play_time_min, &e.play_time_max,
                       &e.editable.play_time_sec);
            read_bool(m, "allow_chat", false, &e.allow_chat_default, &e.editable.allow_chat);
            read_bool(m, "allow_spectate", false, &e.allow_spectate_default,
                      &e.editable.allow_spectate);
            // ★S-12：牌堆/武将包（缺键或空数组回落默认，不编造）。
            read_string_array(m, "hero_packs", default_hero_packs(), &e.hero_packs);
            read_string_array(m, "card_packs", default_card_packs(), &e.card_packs);

            e.auto_kick_unready_ms = read_sec_ms(m, "auto_kick_unready_sec", 120000);
            e.auto_kick_owner_ms = read_sec_ms(m, "auto_kick_owner_sec", 180000);
            e.preparing_offline_kick_ms = read_sec_ms(m, "preparing_offline_kick_sec", 120000);
            // S4b：三段式降级每段宽限（缺省 15s；测试可调小）
            e.degrade_grace_ms = read_sec_ms(m, "degrade_grace_sec", 15000);

            if (m.contains("ask_time_ms") && m["ask_time_ms"].is_object()) {
                const auto& a = m["ask_time_ms"];
                if (a.contains("settle_delay") && a["settle_delay"].is_number_integer()) {
                    e.settle_delay_ms = a["settle_delay"].get<int64_t>();
                }
            }
            if (m.contains("use_framework_room") && m["use_framework_room"].is_boolean()) {
                e.use_framework_room = m["use_framework_room"].get<bool>();
            }
            if (m.contains("score_rule") && m["score_rule"].is_string()) {
                e.score_rule = m["score_rule"].get<std::string>();
            }

            // 身份表：{"3":[{"lord":1,"loyal":0,"rebel":1,"spy":1}], ...}
            if (m.contains("identity_table") && m["identity_table"].is_object()) {
                const auto& tbl = m["identity_table"];
                for (auto it3 = tbl.begin(); it3 != tbl.end(); ++it3) {
                    int n = std::atoi(it3.key().c_str());
                    if (n < 0 || n > 8) continue;
                    const json& arr = it3.value();
                    if (!arr.is_array() || arr.empty()) continue;
                    const json& first = arr[0];
                    if (!first.is_object()) continue;
                    e.identity_table[n] = true;
                    e.identity_counts[n][0] = first.value("lord", 0);
                    e.identity_counts[n][1] = first.value("loyal", 0);
                    e.identity_counts[n][2] = first.value("rebel", 0);
                    e.identity_counts[n][3] = first.value("spy", 0);
                }
            }
            mode_cfg_table()[mode_id] = e;
        }
    }
    return true;
}

const ModeConfigEntry* find_mode_config(const std::string& mode_id) {
    auto it = mode_cfg_table().find(mode_id);
    return it == mode_cfg_table().end() ? nullptr : &it->second;
}

// 加载用户层默认值 config/sanguosha_room_defaults.json（可改项的建房默认值）。
// 与系统层不同：这个文件缺/坏只记 WARN 并走系统层默认值，不影响建房。
bool load_room_defaults(const std::string& path, std::string* err) {
    std::string text;
    {
        FILE* fp = std::fopen(path.c_str(), "rb");
        if (fp == nullptr) {
            if (err) *err = "cannot open " + path;
            return false;
        }
        char buf[8192];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0) text.append(buf, n);
        std::fclose(fp);
    }
    json root;
    try {
        root = json::parse(text, nullptr, true, true);
    } catch (const std::exception& e) {
        if (err) *err = std::string("json parse failed: ") + e.what();
        return false;
    }
    if (!root.is_object()) {
        if (err) *err = "root is not an object";
        return false;
    }
    user_defaults().clear();
    for (auto it = root.begin(); it != root.end(); ++it) {
        const json& v = it.value();
        if (!v.is_object()) continue;
        GameConfig c;
        c.mode_id = it.key();
        c.seat_count = v.value("seat_count", 5);
        c.play_time_sec = v.value("play_time_sec", 30);
        c.allow_chat = v.value("allow_chat", false);
        c.allow_spectate = v.value("allow_spectate", false);
        user_defaults()[c.mode_id] = c;
    }
    return true;
}

std::string parse_mode_id_from_metadata(const uint8_t* data, int32_t len) {
    if (data == nullptr || len <= 0) return std::string();
    std::string text(reinterpret_cast<const char*>(data), static_cast<size_t>(len));
    try {
        json j = json::parse(text, nullptr, true, true);
        if (j.is_object() && j.contains("mode_id") && j["mode_id"].is_string()) {
            return j["mode_id"].get<std::string>();
        }
    } catch (...) { return std::string(); }
    return std::string();
}

std::string parse_mode_from_label(const char* label) {
    if (label == nullptr) return std::string();
    std::string s(label);
    // label 形如 "mode=identity_normal" 或多个 kv 以 ';' / ',' / 空格分隔
    size_t pos = 0;
    while (pos < s.size()) {
        size_t end = s.find_first_of(";, \t", pos);
        if (end == std::string::npos) end = s.size();
        std::string kv = s.substr(pos, end - pos);
        size_t eq = kv.find('=');
        if (eq != std::string::npos) {
            std::string k = kv.substr(0, eq);
            if (k == "mode") return kv.substr(eq + 1);
        }
        pos = end + 1;
    }
    return std::string();
}

bool has_identity_table(const std::string& mode_id, int seat_count) {
    const ModeConfigEntry* e = find_mode_config(mode_id);
    if (e == nullptr || seat_count < 0 || seat_count > 8) return false;
    return e->identity_table[seat_count];
}

// ★P2-1（S5 精审）：配置驱动身份配比（2.5.4 红线"数值配置驱动、禁硬编码"）。
//   sgs_core 有"零 I/O"红线，不能自己读 JSON，故在插件层解析后注入 GameConfig。
void fill_identity_table(const std::string& mode_id, sgs::GameConfig* out) {
    if (out == nullptr) return;
    const ModeConfigEntry* e = find_mode_config(mode_id);
    if (e == nullptr) return;
    for (int n = 0; n <= 8; ++n) {
        if (!e->identity_table[n]) continue;
        const int lord  = e->identity_counts[n][0];
        const int loyal = e->identity_counts[n][1];
        const int rebel = e->identity_counts[n][2];
        const int spy   = e->identity_counts[n][3];
        // 脏配置（四项之和 ≠ 人数 / 主公不为 1 / 无反贼）不入表，让规则侧回退缺省
        if (lord != 1 || rebel < 1 || loyal < 0 || spy < 0) continue;
        if (lord + loyal + rebel + spy != n) continue;
        sgs::IdentityRow r;
        r.lord = lord; r.loyal = loyal; r.rebel = rebel; r.spy = spy;
        out->identity_table[n] = r;
    }
}

bool build_default_config(const std::string& mode_id, GameConfig* out, std::string* err) {
    const ModeConfigEntry* e = find_mode_config(mode_id);
    if (e == nullptr) {
        if (err) *err = "unknown mode_id: " + mode_id;
        return false;
    }
    out->mode_id = mode_id;
    out->seat_count = e->seat_default;
    out->play_time_sec = e->play_time_default;
    out->allow_chat = e->allow_chat_default;
    out->allow_spectate = e->allow_spectate_default;
    // ★S-12：牌堆/武将包随默认配置下发（ModeInfo.default_cfg / QueryRoomRsp.cfg /
    //   ConfigChangedEvt.cfg 三处均经 codec::write_cfg 编码 field6/7）。
    //   双保险：若 ModeConfigEntry 未经 load_rooms_config 解析（vector 为空），
    //   仍回落默认，避免客户端收到空列表。
    out->hero_packs = e->hero_packs.empty() ? default_hero_packs() : e->hero_packs;
    out->card_packs = e->card_packs.empty() ? default_card_packs() : e->card_packs;

    // 第二层：用户级默认值覆盖（仅覆盖可改项；锁定项以系统层为准）
    auto dit = user_defaults().find(mode_id);
    if (dit != user_defaults().end()) {
        const GameConfig& d = dit->second;
        if (d.play_time_sec > 0) out->play_time_sec = d.play_time_sec;
        out->allow_chat = d.allow_chat;
        out->allow_spectate = d.allow_spectate;
        // seat_count 属系统锁定项（普通场），不在此覆盖
    }
    out->seat_min = e->seat_min;
    out->seat_max = e->seat_max;
    out->play_time_min = e->play_time_min;
    out->play_time_max = e->play_time_max;
    out->play_time_editable = e->editable.play_time_sec;
    out->allow_chat_editable = e->editable.allow_chat;
    out->allow_spectate_editable = e->editable.allow_spectate;
    out->use_framework_room = e->use_framework_room;
    return true;
}

bool validate_config(const std::string& mode_id, const GameConfig& cfg,
                     int check_mode, int32_t* out_code, std::string* err) {
    const ModeConfigEntry* e = find_mode_config(mode_id);
    if (e == nullptr) {
        if (out_code) *out_code = 10002;
        if (err) *err = "unknown mode_id: " + mode_id;
        return false;
    }

    // 人数：必须在 [min, max]，且身份表有该档
    if (cfg.seat_count < e->seat_min || cfg.seat_count > e->seat_max) {
        if (out_code) *out_code = 10002;
        if (err) *err = "seat_count out of range";
        return false;
    }
    if (!e->identity_table[cfg.seat_count]) {
        if (out_code) *out_code = 10020;   // 终检：身份表缺档
        if (err) *err = "identity_table missing for seat_count";
        return false;
    }

    if (cfg.play_time_sec < e->play_time_min || cfg.play_time_sec > e->play_time_max) {
        if (out_code) *out_code = 10002;
        if (err) *err = "play_time_sec out of range";
        return false;
    }

    // 改配置模式：锁定项判定（房主试图改不可改项 → 10001）
    if (check_mode == 1) {
        if (!e->editable.play_time_sec) {
            if (out_code) *out_code = 10001;
            if (err) *err = "play_time_sec is locked";
            return false;
        }
    }
    return true;
}

// ★S-13：解析建房 metadata 的可改项（详见 config_loader.hpp 声明）。
bool parse_room_config_from_metadata(const uint8_t* data, int32_t len,
                                     const std::string& mode_id, GameConfig* cfg,
                                     std::string* err) {
    if (cfg == nullptr) return false;
    if (data == nullptr || len <= 0) return true;   // 无 metadata → 全默认
    std::string text(reinterpret_cast<const char*>(data), static_cast<size_t>(len));
    json j;
    try {
        j = json::parse(text, nullptr, true, true /*ignore_comments*/);
    } catch (...) {
        return true;                                 // 坏 JSON → 全默认，不阻断建房
    }
    if (!j.is_object()) return true;

    // play_time_sec：仅认整数；候选值经 validate_config(mode_id, cfg, 0) 校验，
    // 尤其 [play_time_min, play_time_max]（默认 15–90）边界；越界 → 回落配置默认。
    if (j.contains("play_time_sec") && j["play_time_sec"].is_number_integer()) {
        const int32_t v = j["play_time_sec"].get<int32_t>();
        const int32_t old = cfg->play_time_sec;
        cfg->play_time_sec = v;
        int32_t code = 0;
        std::string why;
        if (!validate_config(mode_id, *cfg, 0, &code, &why)) {
            cfg->play_time_sec = old;               // 越界 → 回落默认
            if (err) {
                *err += "play_time_sec=" + std::to_string(v) + " rejected(" +
                        why + "), fallback to " + std::to_string(old) + "; ";
            }
        }
    }
    // allow_chat / allow_spectate：仅认布尔；缺键或类型非法保持配置默认。
    if (j.contains("allow_chat") && j["allow_chat"].is_boolean()) {
        cfg->allow_chat = j["allow_chat"].get<bool>();
    }
    if (j.contains("allow_spectate") && j["allow_spectate"].is_boolean()) {
        cfg->allow_spectate = j["allow_spectate"].get<bool>();
    }
    // seat_count 刻意不解析：以框架钳制后的 maxPlayers 为准（on_room_created）。
    return true;
}

}  // namespace sgs_plugin
