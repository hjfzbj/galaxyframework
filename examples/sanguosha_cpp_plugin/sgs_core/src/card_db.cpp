// sgs_core/src/card_db.cpp —— 卡牌库加载（方案书 8.2 / 8.3）
//
// ★JSON 解析统一用 nlohmann/json（第三方红线 2.5 第 3 条），且必须
//   ignore_comments=true（数据文件允许 // 与 /* */ 注释）。
// ★sgs_core 不做 I/O：文本由调用方读入后传入。
#include "sgs/card_db.h"

#include <unordered_map>

#include "nlohmann/json.hpp"

namespace sgs {
namespace {

std::unordered_map<uint32_t, CardSpec> g_specs;
std::vector<CardId>                    g_all;
std::unordered_map<std::string, uint8_t> g_basic = {
    {"SHA", static_cast<uint8_t>(BasicName::SHA)},
    {"SHAN", static_cast<uint8_t>(BasicName::SHAN)},
    {"TAO", static_cast<uint8_t>(BasicName::TAO)}};
std::unordered_map<std::string, uint8_t> g_trick = {
    {"JUEDOU", static_cast<uint8_t>(TrickName::JUEDOU)},
    {"WUZHONG", static_cast<uint8_t>(TrickName::WUZHONG)},
    {"GUOHE", static_cast<uint8_t>(TrickName::GUOHE)},
    {"SHUNSHOU", static_cast<uint8_t>(TrickName::SHUNSHOU)},
    {"JIEDAO", static_cast<uint8_t>(TrickName::JIEDAO)},
    {"NANMAN", static_cast<uint8_t>(TrickName::NANMAN)},
    {"WANJIAN", static_cast<uint8_t>(TrickName::WANJIAN)},
    {"TAOYUAN", static_cast<uint8_t>(TrickName::TAOYUAN)},
    {"WUGU", static_cast<uint8_t>(TrickName::WUGU)},
    {"WUXIE", static_cast<uint8_t>(TrickName::WUXIE)},
    {"SHANDIAN", static_cast<uint8_t>(TrickName::SHANDIAN)},
    {"LEBUSISHU", static_cast<uint8_t>(TrickName::LEBUSISHU)}};
std::unordered_map<std::string, uint8_t> g_equip = {
    {"CIXIONG", static_cast<uint8_t>(EquipName::CIXIONG)},
    {"QINGGANG", static_cast<uint8_t>(EquipName::QINGGANG)},
    {"QINGLONG", static_cast<uint8_t>(EquipName::QINGLONG)},
    {"ZHANGBA", static_cast<uint8_t>(EquipName::ZHANGBA)},
    {"GUANSHI", static_cast<uint8_t>(EquipName::GUANSHI)},
    {"FANGTIAN", static_cast<uint8_t>(EquipName::FANGTIAN)},
    {"QILIN", static_cast<uint8_t>(EquipName::QILIN)},
    {"ZHUGELIAN", static_cast<uint8_t>(EquipName::ZHUGELIAN)},
    {"HANBING", static_cast<uint8_t>(EquipName::HANBING)},
    {"BAGUA", static_cast<uint8_t>(EquipName::BAGUA)},
    {"RENWANG", static_cast<uint8_t>(EquipName::RENWANG)},
    {"DELU", static_cast<uint8_t>(EquipName::DELU)},
    {"JUEYING", static_cast<uint8_t>(EquipName::JUEYING)},
    {"ZHUAHUANG", static_cast<uint8_t>(EquipName::ZHUAHUANG)},
    {"CHITU", static_cast<uint8_t>(EquipName::CHITU)},
    {"DAWAN", static_cast<uint8_t>(EquipName::DAWAN)},
    {"ZIXING", static_cast<uint8_t>(EquipName::ZIXING)}};
std::unordered_map<std::string, CardType> g_type = {
    {"BASIC", CardType::BASIC},
    {"TRICK_DELAYED", CardType::TRICK_DELAYED},
    {"TRICK_INSTANT", CardType::TRICK_INSTANT},
    {"EQUIP_WEAPON", CardType::EQUIP_WEAPON},
    {"EQUIP_ARMOR", CardType::EQUIP_ARMOR},
    {"EQUIP_HORSE_MINUS", CardType::EQUIP_HORSE_MINUS},
    {"EQUIP_HORSE_PLUS", CardType::EQUIP_HORSE_PLUS},
    {"EQUIP_TREASURE", CardType::EQUIP_TREASURE}};

// CardId 位布局：pack(2) | name(10) | suit(2) | rank(4) | seq(6)
uint32_t make_id(uint32_t pack, uint32_t name, uint32_t suit, uint32_t rank, uint32_t seq) {
    return ((pack & 0x3u) << 22) | ((name & 0x3FFu) << 12) |
           ((suit & 0x3u) << 10) | ((rank & 0xFu) << 6) | (seq & 0x3Fu);
}

}  // namespace

bool load_card_db(const std::string& json_utf8, std::string* err) {
    nlohmann::json j = nlohmann::json::parse(json_utf8, nullptr, true);  // ignore_comments
    if (!j.contains("cards") || !j["cards"].is_array()) {
        if (err) *err = "cards_standard.json: missing 'cards' array";
        return false;
    }
    g_specs.clear();
    g_all.clear();
    std::unordered_map<std::string, uint32_t> name_idx;   // code → 稳定 name 位
    for (const auto& c : j["cards"]) {
        const std::string code = c.value("code", "");
        const std::string type = c.value("type", "");
        const std::string suit = c.value("suit", "");
        const std::string rank = c.value("rank", "");
        const std::string pack = c.value("pack", "standard");
        if (!g_type.count(type)) {
            if (err) *err = "unknown card type: " + type;
            return false;
        }
        auto it = name_idx.find(code);
        if (it == name_idx.end()) {
            const uint32_t idx = static_cast<uint32_t>(name_idx.size());
            name_idx.emplace(code, idx);
            it = name_idx.find(code);
        }
        CardSpec sp;
        const uint32_t p = (pack == "standard_ex") ? 1u : 0u;
        const uint32_t rk = static_cast<uint32_t>(parse_rank(rank));
        const uint32_t st = static_cast<uint32_t>(parse_suit(suit));
        sp.id.raw = make_id(p, it->second, st, rk, c.value("seq", 0));
        sp.suit = parse_suit(suit);
        sp.rank = parse_rank(rank);
        sp.type = g_type[type];
        sp.name_cn = c.value("name", "");
        sp.code = code;
        sp.range = c.value("range", 0);
        if (sp.type == CardType::BASIC)        sp.name = g_basic.count(code) ? g_basic[code] : 0;
        else if (sp.type == CardType::TRICK_INSTANT || sp.type == CardType::TRICK_DELAYED)
            sp.name = g_trick.count(code) ? g_trick[code] : 0;
        else                                   sp.name = g_equip.count(code) ? g_equip[code] : 0;
        g_specs[sp.id.raw] = sp;
        g_all.push_back(sp.id);
    }
    return true;
}

void init_game_data() {
    // S5.1：卡牌/武将运行时索引已在 load_*_db 内建立；技能注册（8.6 八类入口）
    // 由 sgs_core/src/heroes/*.cpp 静态初始化期完成（S5.3/S5.4），此处仅占位。
}

const CardSpec* card_spec(CardId id) {
    auto it = g_specs.find(id.raw);
    return it == g_specs.end() ? nullptr : &it->second;
}
std::vector<CardId> all_card_ids() { return g_all; }
std::size_t card_db_size() { return g_all.size(); }

std::vector<CardId> build_deck(const std::vector<std::string>& packs) {
    std::vector<CardId> out;
    for (const auto& id : g_all) {
        const CardSpec* sp = card_spec(id);
        if (sp == nullptr) continue;
        // pack 位：0=standard，1=standard_ex
        const uint32_t p = (sp->id.raw >> 22) & 0x3u;
        const std::string want = (p == 1u) ? "standard_ex" : "standard";
        for (const auto& pk : packs) {
            if (pk == want) { out.push_back(id); break; }
        }
    }
    return out;
}

}  // namespace sgs
