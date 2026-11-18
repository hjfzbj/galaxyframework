// sgs_core/include/sgs/card.h —— 卡牌编码（方案书 8.3）
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sgs {

enum class Suit : uint8_t { SPADE = 0, HEART = 1, CLUB = 2, DIAMOND = 3, NONE = 255 };
enum class Rank : uint8_t {
    NONE = 0, A = 1, R2 = 2, R3 = 3, R4 = 4, R5 = 5, R6 = 6, R7 = 7, R8 = 8,
    R9 = 9, R10 = 10, J = 11, Q = 12, K = 13
};
enum class CardType : uint8_t {
    BASIC, TRICK_DELAYED, TRICK_INSTANT,
    EQUIP_WEAPON, EQUIP_ARMOR, EQUIP_HORSE_MINUS, EQUIP_HORSE_PLUS, EQUIP_TREASURE
};
// HORSE_MINUS = −1 马（进攻：我算别人距离 −1）；HORSE_PLUS = +1 马（防御：别人算我 +1）
enum class BasicName : uint8_t { SHA = 0, SHAN = 1, TAO = 2 };
enum class TrickName : uint8_t {
    JUEDOU, WUZHONG, GUOHE, SHUNSHOU, JIEDAO, NANMAN, WANJIAN, TAOYUAN, WUGU,
    WUXIE, SHANDIAN, LEBUSISHU
};
enum class EquipName : uint8_t {
    CIXIONG, QINGGANG, QINGLONG, ZHANGBA, GUANSHI, FANGTIAN, QILIN, ZHUGELIAN,
    HANBING, BAGUA, RENWANG, DELU, JUEYING, ZHUAHUANG, CHITU, DAWAN, ZIXING
};

// pack(2) | name(10) | suit(2) | rank(4) | seq(6)；位编码统一在 card.cpp，外部不操作位。
struct CardId { uint32_t raw = 0; };
inline bool operator==(const CardId& a, const CardId& b) { return a.raw == b.raw; }
inline bool operator!=(const CardId& a, const CardId& b) { return a.raw != b.raw; }

struct CardSpec {
    CardId    id;
    Suit      suit      = Suit::NONE;
    Rank      rank      = Rank::NONE;
    CardType  type      = CardType::BASIC;
    uint8_t   name      = 0;   // 按 type 解释为 BasicName / TrickName / EquipName
    int       range     = 0;   // 仅武器有效（攻击范围）
    std::string name_cn;       // 中文牌名（EX 与标准同名牌复用同一 effect，靠 code 区分）
    std::string code;          // 英文码（SHA / CIXIONG / ...）
};

// 装备槽位（5 个，判定区单独字段 judge_area，不占装备槽）
enum class EquipSlot : uint8_t { WEAPON = 0, ARMOR = 1, HORSE_MINUS = 2, HORSE_PLUS = 3, TREASURE = 4 };

const char* to_string(Suit s);
const char* to_string(Rank r);
const char* to_string(CardType t);
Rank        parse_rank(const std::string& s);
Suit        parse_suit(const std::string& s);

}  // namespace sgs
