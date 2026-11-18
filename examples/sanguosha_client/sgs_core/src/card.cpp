// sgs_core/src/card.cpp —— 卡牌编码工具（方案书 8.3）
#include "sgs/card.h"

namespace sgs {

const char* to_string(Suit s) {
    switch (s) {
        case Suit::SPADE:   return "SPADE";
        case Suit::HEART:   return "HEART";
        case Suit::CLUB:    return "CLUB";
        case Suit::DIAMOND: return "DIAMOND";
        default:            return "NONE";
    }
}
const char* to_string(Rank r) {
    switch (r) {
        case Rank::A:   return "A";
        case Rank::J:   return "J";
        case Rank::Q:   return "Q";
        case Rank::K:   return "K";
        case Rank::NONE:return "-";
        default:        break;
    }
    static const char* tbl[] = {"-", "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
    const int i = static_cast<int>(r);
    return (i >= 0 && i <= 13) ? tbl[i] : "-";
}
const char* to_string(CardType t) {
    switch (t) {
        case CardType::BASIC:            return "BASIC";
        case CardType::TRICK_DELAYED:    return "TRICK_DELAYED";
        case CardType::TRICK_INSTANT:    return "TRICK_INSTANT";
        case CardType::EQUIP_WEAPON:     return "EQUIP_WEAPON";
        case CardType::EQUIP_ARMOR:      return "EQUIP_ARMOR";
        case CardType::EQUIP_HORSE_MINUS:return "EQUIP_HORSE_MINUS";
        case CardType::EQUIP_HORSE_PLUS: return "EQUIP_HORSE_PLUS";
        case CardType::EQUIP_TREASURE:   return "EQUIP_TREASURE";
    }
    return "?";
}
Suit parse_suit(const std::string& s) {
    if (s == "SPADE") return Suit::SPADE;
    if (s == "HEART") return Suit::HEART;
    if (s == "CLUB")  return Suit::CLUB;
    if (s == "DIAMOND") return Suit::DIAMOND;
    return Suit::NONE;
}
Rank parse_rank(const std::string& s) {
    if (s == "A") return Rank::A;
    if (s == "J") return Rank::J;
    if (s == "Q") return Rank::Q;
    if (s == "K") return Rank::K;
    if (s == "10") return Rank::R10;
    if (s.size() == 1 && s[0] >= '2' && s[0] <= '9')
        return static_cast<Rank>(s[0] - '0');
    return Rank::NONE;
}

}  // namespace sgs
