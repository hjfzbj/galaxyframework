// modules/game/src/game_client.cpp —— 业务层实现（方案书 12.4.1 冻结契约）
//
// ★字段号/消息号权威来源（禁止另行约定）：
//   框架  proto/framework/framework.proto / account.proto / room.proto
//   游戏  sgs_core/src/proto/sgs_game.proto / sgs_room.proto
// ★分层：房间/聊天走 gcsdk::RoomService / ChatService（typed 封装）；
//   游戏消息（0x1000+）在本类解码；框架消息号统一由 framework_pb 提供。
// ★GameStart/Snapshot 的应用逻辑与 --replay 共用 sgs_apply_* 自由函数，
//   避免"录制一套、回放另一套"导致逐帧 fp 漂移。
#include "game_client.h"
#include "client_extra_data.h"
#include "game_client_replay_internal.h"
#include "variant_list_model.h"
#include "gcsdk/session/galaxy_session.h"
#include "gcsdk/service/room_service.h"
#include "gcsdk/service/chat_service.h"
#include "replay/sgsr_format.h"
#include "sgs/ask.h"
#include "sgs/card_db.h"
#include "sgs/event.h"
#include "sgs/hero_db.h"
#include "sgs/query.h"
#include "sgs/skill_db.h"
#include "sgs/version.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStringList>
#include <QTimer>
#include <algorithm>
#include <cstring>
#include <functional>
#include <set>
#include <vector>

#include "framework_pb.h"   // ★B-2：框架消息号/编解码单一权威来源

namespace {
// ★势力 → 中文名（G-12 的 heroInfo.kingdomName）。与 PlayerListModel::kingdom_name
//   口径一致；未知势力（proto 尚未定义的 JIN/DEMON）回落 "?"（决策 Q-09 的 UI 兜底），
//   不崩溃。★必须定义在本文件所有使用点之前。
QString kingdomDisplayName(int kingdom) {
    switch (static_cast<sgs::Kingdom>(kingdom)) {
    case sgs::Kingdom::SHU:   return QStringLiteral("蜀");
    case sgs::Kingdom::WU:    return QStringLiteral("吴");
    case sgs::Kingdom::WEI:   return QStringLiteral("魏");
    case sgs::Kingdom::QUN:   return QStringLiteral("群");
    case sgs::Kingdom::JIN:   return QStringLiteral("晋");
    case sgs::Kingdom::DEMON: return QStringLiteral("神");
    }
    return QStringLiteral("?");
}
}  // namespace

namespace {
using namespace framework_pb;

// —— 插件房间类（sgs_room.proto）——
constexpr quint16 kMsgStartGame    = 0x1044;
constexpr quint16 kMsgRoomEventPush= 0x1048;
constexpr quint16 kMsgPveEvent     = 0x104C;
constexpr quint16 kMsgPveCreate    = 0x1050;
constexpr quint16 kMsgPveCreateRsp = 0x1050;   // 业务消息同号回复（非 +1）
constexpr quint16 kMsgPveLeave     = 0x1052;
constexpr quint16 kMsgPveLeaveRsp  = 0x1052;   // 业务消息同号回复（非 +1）
constexpr quint16 kMsgQueryRoom    = 0x1042;
constexpr quint16 kMsgUpdateConfig = 0x1046;
// —— 对局类（sgs_game.proto）——
constexpr quint16 kMsgGameVersionBind = 0x1100;
constexpr quint16 kMsgGameStart       = 0x1104;
constexpr quint16 kMsgGameOver        = 0x1106;
constexpr quint16 kMsgSeatState       = 0x1108;
constexpr quint16 kMsgSnapshot        = 0x110A;
constexpr quint16 kMsgAskPush         = 0x110C;
constexpr quint16 kMsgEventPush       = 0x110E;
constexpr quint16 kMsgAskTimeout      = 0x1110;
constexpr quint16 kMsgGameLogPush     = 0x1112;
constexpr quint16 kMsgAskStatePush    = 0x1114;  // ★C-06 / D-01：脱敏 Ask 状态广播
constexpr quint16 kMsgAnswerReq       = 0x1200;
constexpr quint16 kMsgSetTrustee      = 0x1204;
constexpr quint16 kMsgRequestSnapshot = 0x1206;
constexpr quint16 kMsgDebugSetHero    = 0x120A;
constexpr quint16 kMsgDebugSetSeed    = 0x120C;

// ---- P-9：补齐 kHandlerTable 中客户端此前缺失的消息号 ----
constexpr quint16 kMsgCreateNickname  = 0x1000;
constexpr quint16 kMsgQueryProfile    = 0x1002;
constexpr quint16 kMsgChangeNickname  = 0x1004;
constexpr quint16 kMsgAnnounceList    = 0x1020;
constexpr quint16 kMsgAnnounceChanged = 0x1022;
// ★0x1023：服务端定时下发的横幅（与 0x1020/0x1022 公告列表是两套机制）
constexpr quint16 kMsgBannerPush      = 0x1023;
constexpr quint16 kMsgGetModeInfo     = 0x1040;
constexpr quint16 kMsgDebugEndGame    = 0x104A;
constexpr quint16 kMsgKickPlayer      = 0x104E;
constexpr quint16 kMsgLeaderboardQuery = 0x1060;
constexpr quint16 kMsgLeaderboardRefresh = 0x1062;
constexpr quint16 kMsgDevPing         = 0x14FF;

// —— 竞技场（方案书 11.3）——
constexpr quint16 kMsgArenaEnqueue       = 0x1082;
constexpr quint16 kMsgArenaQueuePush     = 0x1084;
constexpr quint16 kMsgArenaMatchFound    = 0x1086;
constexpr quint16 kMsgArenaNotify        = 0x1088;

// —— 最小 protobuf 读写（wire 格式）——
void put_varint(QByteArray& o, uint64_t v) {
    while (v >= 0x80) { o.append(char((v & 0x7F) | 0x80)); v >>= 7; }
    o.append(char(v));
}
void put_tag(QByteArray& o, int f, int w) { put_varint(o, (uint64_t(f) << 3) | uint64_t(w)); }
void put_len(QByteArray& o, int f, const QByteArray& v) {
    put_tag(o, f, 2); put_varint(o, uint64_t(v.size())); o.append(v);
}
void put_i32(QByteArray& o, int f, int32_t v) { put_tag(o, f, 0); put_varint(o, uint64_t(v)); }
void put_u32(QByteArray& o, int f, uint32_t v) { put_tag(o, f, 0); put_varint(o, v); }
void put_u64(QByteArray& o, int f, uint64_t v) { put_tag(o, f, 0); put_varint(o, v); }
void put_bool(QByteArray& o, int f, bool v) { put_tag(o, f, 0); put_varint(o, v ? 1u : 0u); }
// ★CardInfo.id 是 fixed32（wire type 5，4 字节小端），不是 varint
void put_fixed32(QByteArray& o, int f, uint32_t v) {
    put_tag(o, f, 5);
    for (int i = 0; i < 4; ++i) o.append(char((v >> (i * 8)) & 0xFF));
}
void put_card_info(QByteArray& o, int f, const QVariantMap& c) {
    QByteArray sub;
    put_fixed32(sub, 1, c.value(QStringLiteral("id")).toUInt());
    put_u32(sub, 2, c.value(QStringLiteral("suit")).toUInt());
    put_u32(sub, 3, c.value(QStringLiteral("rank")).toUInt());
    put_u32(sub, 4, c.value(QStringLiteral("type")).toUInt());
    put_u32(sub, 5, c.value(QStringLiteral("name")).toUInt());
    put_len(o, f, sub);
}

bool rd_varint(const QByteArray& b, int& p, uint64_t* out) {
    uint64_t v = 0; int s = 0;
    for (;;) {
        if (p >= b.size()) return false;
        uint8_t c = uint8_t(b[p++]);
        v |= uint64_t(c & 0x7F) << s;
        if ((c & 0x80) == 0) break;
        s += 7; if (s > 63) return false;
    }
    *out = v; return true;
}
// 逐字段遍历；返回 false 表示 wire 格式非法
bool walk(const QByteArray& b, const std::function<void(int, int, const QByteArray&)>& cb) {
    int p = 0;
    while (p < b.size()) {
        uint64_t k = 0; if (!rd_varint(b, p, &k)) return false;
        const int f = int(k >> 3), w = int(k & 7);
        if (w == 2) {
            uint64_t n = 0; if (!rd_varint(b, p, &n)) return false;
            if (p + int64_t(n) > b.size()) return false;
            cb(f, w, b.mid(p, int(n))); p += int(n);
        } else if (w == 0) {
            uint64_t v = 0; if (!rd_varint(b, p, &v)) return false;
            QByteArray r; put_varint(r, v); cb(f, w, r);
        } else if (w == 5) {
            if (p + 4 > b.size()) return false;
            cb(f, w, b.mid(p, 4)); p += 4;
        } else if (w == 1) {
            if (p + 8 > b.size()) return false;
            cb(f, w, b.mid(p, 8)); p += 8;
        } else return false;
    }
    return true;
}
QByteArray fld_bytes(const QByteArray& b, int want) {
    QByteArray r; bool got = false;
    walk(b, [&](int f, int, const QByteArray& v) { if (f == want && !got) { r = v; got = true; } });
    return got ? r : QByteArray();
}
QList<QByteArray> fld_all_bytes(const QByteArray& b, int want) {
    QList<QByteArray> out;
    walk(b, [&](int f, int, const QByteArray& v) { if (f == want) out.push_back(v); });
    return out;
}
bool fld_i64(const QByteArray& b, int want, int64_t* out) {
    const QByteArray r = fld_bytes(b, want);
    if (r.isEmpty()) return false;
    int p = 0; uint64_t v = 0; if (!rd_varint(r, p, &v)) return false;
    *out = int64_t(v); return true;
}
bool fld_u64(const QByteArray& b, int want, uint64_t* out) {
    const QByteArray r = fld_bytes(b, want);
    if (r.isEmpty()) return false;
    int p = 0; if (!rd_varint(r, p, out)) return false;
    return true;
}
bool fld_bool(const QByteArray& b, int want, bool* out) {
    int64_t v = 0; if (!fld_i64(b, want, &v)) return false;
    *out = (v != 0); return true;
}
QString fld_str(const QByteArray& b, int want) { return QString::fromUtf8(fld_bytes(b, want)); }
// ★第 6 章 C-09 / S-12：repeated int32（同 IP 座位号）与 repeated string（包清单）。
//   int32 两种 wire 都兼容：非 packed 每个 field 一条 varint；packed 一条 bytes 里连排。
QVariantList fld_repeated_i64(const QByteArray& b, int want) {
    QVariantList out;
    walk(b, [&](int f, int w, const QByteArray& v) {
        if (f != want) return;
        if (w == 0) {
            int p = 0; uint64_t x = 0;
            if (rd_varint(v, p, &x)) out.push_back(QVariant::fromValue<qulonglong>(x));
        } else if (w == 2) {
            int p = 0;
            while (p < v.size()) {
                uint64_t x = 0; const int before = p;
                if (!rd_varint(v, p, &x) || p <= before) break;
                out.push_back(QVariant::fromValue<qulonglong>(x));
            }
        }
    });
    return out;
}
QVariantList fld_repeated_str(const QByteArray& b, int want) {
    QVariantList out;
    for (const QByteArray& r : fld_all_bytes(b, want)) out.push_back(QString::fromUtf8(r));
    return out;
}
bool fld_fixed32(const QByteArray& b, int want, uint32_t* out) {
    const QByteArray r = fld_bytes(b, want);
    if (r.size() != 4) return false;
    uint32_t v = 0;
    for (int i = 3; i >= 0; --i) v = (v << 8) | uint32_t(uint8_t(r[i]));
    *out = v; return true;
}
// ★9.1（S10 第 9 章审查补齐）：AskPush 的 CardInfo 只下发 (suit,rank,type,name) 枚举，
//   而方案书 9.1 的 options[].card 明确要求 `{cardId,rawId,suit,rank,type,name,nameCn,code}`。
//   缺 nameCn 的后果：GUI 里**每一张候选牌都显示成「第 N 张」**（面板只在有 nameCn 时显示
//   牌名），而 Mock 的 seedDiagAsk 恰好自带 nameCn → 截图看着完全正常，属典型假绿。
//   ★映射按 (type,name) 而不是按 id 反查：转化技选项的 type/name 是**转化后**的牌面
//     （S5.4：id 仍是实体牌，如【倾国】把黑桃当【闪】），按 id 查会显示成实体牌名，
//     玩家会以为自己在打一张【桃】。
QString card_name_cn_of(const QVariantMap& c) {
    static QHash<int, QString> cache;
    const int type = c.value(QStringLiteral("type")).toInt();
    const int name = c.value(QStringLiteral("name")).toInt();
    const int key = (type << 16) | (name & 0xFFFF);
    const auto it = cache.constFind(key);
    if (it != cache.constEnd()) return it.value();
    QString out;
    for (const sgs::CardId& id : sgs::all_card_ids()) {
        const sgs::CardSpec* sp = sgs::card_spec(id);
        if (sp == nullptr) continue;
        if (int(sp->type) == type && int(sp->name) == name) {
            out = QString::fromStdString(sp->name_cn);
            break;
        }
    }
    cache.insert(key, out);
    return out;
}

// ★第 10 章：事件里的牌只有 raw id（em["card"]），而 10.1 第 4 行要求「中央区展示被使用牌」、
//   10.3.4 B 表要求「按牌名出字效 + 选 audioId」、本地战报要写「使用【杀】」。
//   这两个 helper 只查**静态牌库**（card_spec），不读 state_、不调 Query、不推断规则，
//   属于 10.3.2 允许的展示层查表。查不到返回空串 → 调用方回落牌背/通用音，不编造。
QString card_code_of_raw(uint32_t raw) {
    if (raw == 0) return QString();
    const sgs::CardSpec* sp = sgs::card_spec(sgs::CardId{raw});
    return sp == nullptr ? QString() : QString::fromStdString(sp->code);
}
QString card_name_cn_of_raw(uint32_t raw) {
    if (raw == 0) return QString();
    const sgs::CardSpec* sp = sgs::card_spec(sgs::CardId{raw});
    return sp == nullptr ? QString() : QString::fromStdString(sp->name_cn);
}

QVariantMap decode_card_info(const QByteArray& sub) {
    QVariantMap c;
    uint32_t id = 0;
    if (!fld_fixed32(sub, 1, &id)) return c;   // 没有 id = 根本没有牌（服务端必写 field 1）
    // ★★D9-10（真机取证推翻首版）：proto3 的 uint32 字段**值为 0 时不上线**
    //   ——写入侧是 `if (c.suit) sub.add_uint32(2, ...)` / `if (c.type)` / `if (c.name)`
    //   （codec/game.cpp write_card、session.cpp write_card_info 两处同款）。
    //   所以「wire 上没这个字段」只能解释成 **值 = 0**，不能解释成「这个键不存在」：
    //       suit 0 = 黑桃(SPADE)   type 0 = 基本牌(BASIC)   name 0 = 【杀】/【雌雄双股剑】
    //   ★首版实现用 `if (c.contains("type") && c.contains("name"))` 做门控 → 所有
    //     基本牌(type=0) 与【杀】(name=0) 拿不到 nameCn，GUI 里每张【杀】显示成
    //     「第 N 张」；而 Mock 的 seedDiagAsk 自带 nameCn → 截图完全正常，属典型假绿。
    //     真机 ask_opt 取证里 cardtype=-1 cardname=-1 的行就是这批牌。
    int suit = 0, rank = 0, type = 0, name = 0;
    int64_t v = 0;
    if (fld_i64(sub, 2, &v)) suit = int(v);
    if (fld_i64(sub, 3, &v)) rank = int(v);
    if (fld_i64(sub, 4, &v)) type = int(v);
    if (fld_i64(sub, 5, &v)) name = int(v);
    c[QStringLiteral("id")]     = uint(id);
    c[QStringLiteral("cardId")] = uint(id);   // 9.1 契约别名
    c[QStringLiteral("rawId")]  = uint(id);   // 9.1 契约别名（CardId.raw）
    c[QStringLiteral("suit")]   = suit;
    c[QStringLiteral("rank")]   = rank;
    c[QStringLiteral("type")]   = type;
    c[QStringLiteral("name")]   = name;
    if (const sgs::CardSpec* sp = sgs::card_spec(sgs::CardId{id}))
        c[QStringLiteral("code")] = QString::fromStdString(sp->code);
    c[QStringLiteral("suitName")] =
        QString::fromUtf8(sgs::to_string(static_cast<sgs::Suit>(suit)));
    c[QStringLiteral("rankName")] =
        QString::fromUtf8(sgs::to_string(static_cast<sgs::Rank>(rank)));
    c[QStringLiteral("typeName")] =
        QString::fromUtf8(sgs::to_string(static_cast<sgs::CardType>(type)));
    // 展示名按 (type,name) 反查——转化技下发的是**转化后**牌面（见 card_name_cn_of 注释）
    const QString cn = card_name_cn_of(c);
    if (!cn.isEmpty()) c[QStringLiteral("nameCn")] = cn;
    return c;
}
// ★EventPush 子消息 → sgs::GameEvent（字段号与 session.cpp encode_event_payload 严格互逆）
bool decode_event(uint32_t code, const QByteArray& payload, sgs::GameEvent* e) {
    using sgs::EventType;
    int64_t a = 0, b = 0, c = 0;
    switch (code) {
    case 1:  // TurnChangeEvt{from=1,to=2}
        e->type = EventType::TurnChange;
        if (fld_i64(payload, 2, &a)) e->seat = int(a);
        if (fld_i64(payload, 1, &b)) e->target_seat = int(b);
        return true;
    case 2:  // PhaseChangeEvt{phase=1,skill=2}
        e->type = EventType::PhaseChange;
        if (fld_i64(payload, 1, &a)) e->value = int(a);
        e->skill_id = fld_str(payload, 2).toStdString();
        return true;
    case 3:  // CardMoveEvt{from_area=1,from_seat=2,to_area=3,to_seat=4,count=5,cards=6,reason=7,skill=8}
        e->type = EventType::MoveCards;
        if (fld_i64(payload, 2, &a)) e->seat = int(a);
        if (fld_i64(payload, 1, &b)) e->from_area = sgs::CardArea(uint8_t(b));
        if (fld_i64(payload, 3, &b)) e->to_area = sgs::CardArea(uint8_t(b));
        if (fld_i64(payload, 4, &b)) e->target_seat = int(b);
        if (fld_i64(payload, 5, &c)) e->count = int(c);
        // ★S9（8.9.4）：cards 是 repeated（摸牌可一次多张），必须全量解析。
        //   旧实现只取第一个 field 6 写进 e->card → 摸 2 张只知道 1 张。
        for (const QByteArray& sub : fld_all_bytes(payload, 6)) {
            uint32_t id = 0;
            if (fld_fixed32(sub, 1, &id) && id != 0) {
                e->cards.push_back(sgs::CardId{id});
                if (e->card.raw == 0) e->card = sgs::CardId{id};
            }
        }
        e->reason = fld_str(payload, 7).toStdString();
        e->skill_id = fld_str(payload, 8).toStdString();
        return true;
    case 4:  // CardUseEvt{src=1,card=2,targets=3,view_as_skill=4}
        e->type = EventType::UseCard;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        { const QList<QByteArray> ts = fld_all_bytes(payload, 3);
          if (!ts.isEmpty()) { int q = 0; uint64_t t = 0;
                               if (rd_varint(ts.first(), q, &t)) e->target_seat = int(int64_t(t)); } }
        { const QByteArray sub = fld_bytes(payload, 2);
          if (!sub.isEmpty()) { uint32_t id = 0; if (fld_fixed32(sub, 1, &id)) e->card = sgs::CardId{id}; } }
        e->skill_id = fld_str(payload, 4).toStdString();
        return true;
    case 5:  // DamageEvt{src=1,dst=2,amount=3,property=4,reason=5,skill=6}
        e->type = EventType::Damage;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 2, &b)) e->target_seat = int(b);
        if (fld_i64(payload, 3, &c)) e->value = int(c);
        if (fld_i64(payload, 4, &c)) e->property = uint32_t(c);
        e->reason = fld_str(payload, 5).toStdString();
        e->skill_id = fld_str(payload, 6).toStdString();
        return true;
    case 6:  // HpChangeEvt{seat=1,delta=2,new_hp=3,reason=4}
        e->type = EventType::ReduceHp;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 2, &b)) e->value = -int(b);   // 编码侧写的是 -e.value
        e->reason = fld_str(payload, 4).toStdString();
        return true;
    case 7:  // RecoverEvt{src=1,dst=2,amount=3,skill=4}
        e->type = EventType::RecoverHp;
        if (fld_i64(payload, 2, &a)) e->seat = int(a);
        if (fld_i64(payload, 3, &c)) e->value = int(c);
        e->skill_id = fld_str(payload, 4).toStdString();
        return true;
    case 8: { // DyingEvt{seat=1,current_hp=2,reason=3} —— EVT_DYING
        e->type = EventType::Dying;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 2, &b)) e->value = int(b);
        e->reason = fld_str(payload, 3).toStdString();
        return true;
    }
    case 9:  // DeathEvt{seat=1,role=2,reason=3,skill=4}
        e->type = EventType::Death;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 2, &b)) e->role = sgs::RoleId(uint8_t(b));
        e->reason = fld_str(payload, 3).toStdString();
        e->skill_id = fld_str(payload, 4).toStdString();
        return true;
    case 10: { // JudgeEvt{seat=1,reason=2,card=3,success=4,retrial_by_seat=5,skill=6}
        e->type = EventType::Judge;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        e->reason = fld_str(payload, 2).toStdString();
        { const QByteArray sub = fld_bytes(payload, 3);
          uint32_t id = 0;
          if (!sub.isEmpty() && fld_fixed32(sub, 1, &id)) e->card = sgs::CardId{id}; }
        if (fld_i64(payload, 4, &b)) e->value = int(b);        // 判定是否成功
        if (fld_i64(payload, 5, &c)) e->target_seat = int(c);  // 改判者座位
        e->skill_id = fld_str(payload, 6).toStdString();
        return true;
    }
    case 11: { // PindianEvt{seat_a=1,seat_b=2,card_a=3,card_b=4,winner_seat=5,reason=6}
        e->type = EventType::Pindian;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 2, &b)) e->target_seat = int(b);
        { const QByteArray sub = fld_bytes(payload, 3);
          uint32_t id = 0;
          if (!sub.isEmpty() && fld_fixed32(sub, 1, &id)) e->card = sgs::CardId{id}; }
        if (fld_i64(payload, 5, &c)) e->value = int(c);        // 拼点胜者
        e->reason = fld_str(payload, 6).toStdString();
        return true;
    }
    case 12: // SkillFireEvt{src_seat=1,skill_id=2,targets=3,costs=4,prompt=5}
        e->type = EventType::SkillFire;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        e->skill_id = fld_str(payload, 2).toStdString();
        e->reason = fld_str(payload, 5).toStdString();
        return true;
    case 13: // ChainsEvt{seats=1,chained=2}
        e->type = EventType::Chains;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        { bool ch = false; if (fld_bool(payload, 2, &ch)) e->value = ch ? 1 : 0; }
        return true;
    case 14: // FlipEvt{seats=1,flipped=2}
        e->type = EventType::Flip;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        { bool fl = false; if (fld_bool(payload, 2, &fl)) e->value = fl ? 1 : 0; }
        return true;
    case 15: { // MarkChangeEvt{seat=1,mark_id=2,delta=3,new_value=4} —— EVT_MARK_CHANGE
        // ★GameEvent 无标记事件枚举（sgs_core 只读），借用 SkillFire 作纯展示载体：
        //   apply_event 走 default，不改镜像态，仅推进 next_seq（线上/回放一致）。
        e->type = EventType::SkillFire;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        e->reason = fld_str(payload, 2).toStdString();          // mark_id → em["reason"]
        if (fld_i64(payload, 3, &b)) e->value = int(b);          // delta
        if (fld_i64(payload, 4, &c)) e->target_seat = int(c);    // new_value 借位透出
        return true;
    }
    case 16: // EquipChangeEvt{seat=1,slot=2,new_equip=3,old_equip=4}
        e->type = EventType::Equip;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 2, &b)) e->value = int(b);
        { const QByteArray sub = fld_bytes(payload, 3);
          if (!sub.isEmpty()) { uint32_t id = 0; if (fld_fixed32(sub, 1, &id)) e->card = sgs::CardId{id}; } }
        return true;
    case 17: // KingdomChangeEvt{seat=1,old=2,new=3}
        e->type = EventType::KingdomChange;
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 2, &b)) e->property = uint32_t(b);
        if (fld_i64(payload, 3, &c)) e->value = int(c);
        return true;
    case 18: { // CardShownEvt{seat=1,reason=2,cards=3,source_area=4} —— EVT_CARD_SHOWN
        e->type = EventType::SkillFire;                          // 同上：纯展示载体
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        e->reason = fld_str(payload, 2).toStdString();
        for (const QByteArray& sub : fld_all_bytes(payload, 3)) {
            uint32_t id = 0;
            if (fld_fixed32(sub, 1, &id) && id != 0) e->cards.push_back(sgs::CardId{id});
        }
        if (fld_i64(payload, 4, &b)) e->value = int(b);          // source_area
        return true;
    }
    case 19: { // AskAnsweredEvt{decider_seat=1,ask_seq=2,ask_type=3,answer_indices=4,
              //                chosen_targets=5,chosen_cards=6,timed_out=7}
        e->type = EventType::SkillFire;                          // 纯展示载体
        if (fld_i64(payload, 1, &a)) e->seat = int(a);
        if (fld_i64(payload, 3, &b)) e->value = int(b);          // ask_type
        { bool timedOut = false;
          if (fld_bool(payload, 7, &timedOut)) e->target_seat = timedOut ? 1 : 0; }
        return true;
    }
    case 21: // GameStartEvt{timing=1,reason=2}
        e->type = EventType::GameStart;
        if (fld_i64(payload, 1, &a)) e->value = int(a);
        e->reason = fld_str(payload, 2).toStdString();
        return true;
    case 20: { // MessageEvt{msg_id=1,args=2(repeated string),src_seat=3} —— 系统播报载体
        // ★C-02/C-05：18 个 msg_id 全放行（含空 reason 兜底 evt，不再只放行 round_start）。
        //   msgId 暂存在 e->reason（em["reason"] 已带出），applyEvent 再从 payload
        //   原文补 em["msgId"] / em["args"]，避免改 sgs::GameEvent 结构。
        // ★轮次（round_start）仍是**服务端权威的 round_no**，也是"回合上限"守卫
        //   （B20 / 12.6 第 3 条）唯一可靠的计数源；不能用 TurnChange 计数
        //   （引擎每回合发 4 条，会把轮数放大 4 倍）。args[0] 为轮次文本。
        const QString msgId = fld_str(payload, 1);
        e->reason = msgId.toStdString();
        if (msgId == QLatin1String("round_start")) {
            e->type = EventType::RoundChange;
            e->value = fld_str(payload, 2).toInt();
        } else {
            // 其余 msg_id 纯展示：借用 SkillFire 作载体（apply_event 走 default，
            // 不改镜像态），绝不把 args 文本编造成 e->value。
            e->type = EventType::SkillFire;
        }
        if (fld_i64(payload, 3, &a)) e->seat = int(a);
        return true;
    }
    default:
        return false;
    }
}

// ---- PlayerPublicInfo / PlayerSelfInfo（sgs_game.proto 权威字段号）----
bool decode_public_info(const QByteArray& sub, sgs::PlayerPublicInfo* pi) {
    if (pi == nullptr) return false;
    int64_t v = 0; bool b = false;
    if (!fld_i64(sub, 1, &v)) return false;               // seat 必填
    pi->seat = int32_t(v);
    if (fld_i64(sub, 2, &v))  pi->player_id = v;
    pi->nickname = fld_str(sub, 3).toStdString();
    if (fld_bool(sub, 4, &b)) pi->is_ai = b;
    pi->hero_id = fld_str(sub, 5).toStdString();
    if (fld_i64(sub, 6, &v))  pi->kingdom = uint32_t(v);
    if (fld_i64(sub, 7, &v))  pi->hp = int32_t(v);
    if (fld_i64(sub, 8, &v))  pi->max_hp = int32_t(v);
    if (fld_i64(sub, 9, &v))  pi->armor = int32_t(v);
    if (fld_i64(sub, 10, &v)) pi->role = uint32_t(v);
    if (fld_bool(sub, 11, &b)) pi->role_revealed = b;
    if (fld_bool(sub, 12, &b)) pi->alive = b;
    if (fld_bool(sub, 13, &b)) pi->fled = b;
    if (fld_bool(sub, 14, &b)) pi->trustee = b;
    pi->online = false;                                   // 编码侧仅 true 才写
    if (fld_bool(sub, 15, &b)) pi->online = b;
    if (fld_bool(sub, 16, &b)) pi->left_after_death = b;
    if (fld_bool(sub, 17, &b)) pi->chained = b;
    if (fld_bool(sub, 18, &b)) pi->flipped = b;
    for (const QByteArray& eq : fld_all_bytes(sub, 19)) {
        const QVariantMap c = decode_card_info(eq);
        if (c.contains(QStringLiteral("id")))
            pi->equips.push_back(sgs::CardId{c.value(QStringLiteral("id")).toUInt()});
    }
    for (const QByteArray& jd : fld_all_bytes(sub, 20)) {
        const QVariantMap c = decode_card_info(jd);
        if (c.contains(QStringLiteral("id")))
            pi->judge_area.push_back(sgs::CardId{c.value(QStringLiteral("id")).toUInt()});
    }
    if (fld_i64(sub, 21, &v)) pi->hand_count = int32_t(v);
    return true;
}

struct SelfInfo {
    bool present = false;
    int32_t seat = -1;
    std::vector<sgs::CardId> hand;
    uint32_t role = 255;
    std::vector<std::string> marks;
    std::vector<std::string> skills;
};

SelfInfo decode_self_info(const QByteArray& sub) {
    SelfInfo s;
    if (sub.isEmpty()) return s;
    int64_t v = 0;
    s.present = true;
    if (fld_i64(sub, 1, &v)) s.seat = int32_t(v);
    for (const QByteArray& c : fld_all_bytes(sub, 2)) {
        const QVariantMap cm = decode_card_info(c);
        if (cm.contains(QStringLiteral("id")))
            s.hand.push_back(sgs::CardId{cm.value(QStringLiteral("id")).toUInt()});
    }
    if (fld_i64(sub, 3, &v)) s.role = uint32_t(v);
    for (const QByteArray& m : fld_all_bytes(sub, 4)) s.marks.push_back(m.toStdString());
    for (const QByteArray& g : fld_all_bytes(sub, 5)) s.skills.push_back(g.toStdString());
    return s;
}

void apply_self_info(sgs::GameState* st, const SelfInfo& self) {
    if (st == nullptr || !self.present || self.seat < 0) return;
    sgs::PlayerState* me = st->player(self.seat);
    if (me == nullptr) return;
    me->hand = self.hand;
    me->hand_count = int32_t(self.hand.size());
    me->role = static_cast<sgs::RoleId>(self.role);
    me->marks.clear();
    for (const std::string& m : self.marks) me->marks[m] = 0;   // 协议只下发键名
    me->granted_skills = self.skills;
}

// ---- 手牌镜像辅助 ----
bool hand_contains(const std::vector<sgs::CardId>& hand, uint32_t raw) {
    for (const sgs::CardId& c : hand) if (c.raw == raw) return true;
    return false;
}
bool hand_remove(std::vector<sgs::CardId>* hand, uint32_t raw) {
    if (raw == 0) return false;
    for (auto it = hand->begin(); it != hand->end(); ++it) {
        if (it->raw == raw) { hand->erase(it); return true; }
    }
    return false;
}
QVariantMap decode_seat_brief(const QByteArray& sub) {
    QVariantMap s; int64_t v = 0; bool b = false;
    if (fld_i64(sub, 1, &v)) s[QStringLiteral("seat")] = int(v);
    if (fld_i64(sub, 2, &v)) s[QStringLiteral("playerId")] = static_cast<qlonglong>(v);
    s[QStringLiteral("nickname")] = fld_str(sub, 3);
    if (fld_bool(sub, 4, &b)) s[QStringLiteral("isAi")] = b;
    const QString aiName = fld_str(sub, 5);
    if (s.value(QStringLiteral("nickname")).toString().isEmpty() && !aiName.isEmpty())
        s[QStringLiteral("nickname")] = aiName;
    s[QStringLiteral("ready")] = false;
    if (fld_bool(sub, 6, &b)) s[QStringLiteral("ready")] = b;
    return s;
}

// ---- C-09 同 IP 关系表的小工具（座位号以逗号分隔的字符串形式存在行里）----
QString same_ip_add(const QString& cur, int seat) {
    const QString tok = QString::number(seat);
    if (cur.isEmpty()) return tok;
    QStringList parts = cur.split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (parts.contains(tok)) return cur;
    parts << tok;
    return parts.join(QLatin1Char(','));
}

QString same_ip_del(const QString& cur, int seat) {
    if (cur.isEmpty()) return cur;
    const QString tok = QString::number(seat);
    QStringList parts = cur.split(QLatin1Char(','), Qt::SkipEmptyParts);
    parts.removeAll(tok);
    return parts.join(QLatin1Char(','));
}
}  // namespace

// ==================== 共用解码（线上 / --replay）====================

bool sgs_decode_event_push(const QByteArray& p, sgs::GameEvent* out) {
    if (out == nullptr) return false;
    int64_t code = 0;
    if (!fld_i64(p, 2, &code)) return false;
    return decode_event(uint32_t(code), fld_bytes(p, 3), out);
}

bool sgs_decode_seat_state_push(const QByteArray& p, std::vector<sgs::PlayerPublicInfo>* out) {
    if (out == nullptr) return false;
    out->clear();
    for (const QByteArray& sub : fld_all_bytes(p, 2)) {
        sgs::PlayerPublicInfo pi;
        if (decode_public_info(sub, &pi)) out->push_back(pi);
    }
    return !out->empty();
}

bool sgs_apply_game_start(const QByteArray& p, sgs::GameState* st,
                          sgs::GameStartInfo* info, int* selfSeat,
                          std::vector<sgs::CardId>* selfHand) {
    if (st == nullptr) return false;
    int64_t n = 0;
    if (!fld_i64(p, 6, &n)) return false;             // seat_count 必填
    sgs::GameStartInfo parsed;
    parsed.seat_count = int32_t(n);
    if (fld_i64(p, 5, &n)) parsed.lord_seat = int32_t(n);
    for (const QByteArray& sub : fld_all_bytes(p, 9)) {
        sgs::PlayerPublicInfo pi;
        if (decode_public_info(sub, &pi)) parsed.seats.push_back(pi);
    }
    const SelfInfo self = decode_self_info(fld_bytes(p, 10));

    // ★整局重新开始：清空上一局残留（牌堆/弃牌/阶段/seq），再走四件套之 apply_start。
    st->data_ = sgs::GameStateData{};
    st->data_.self_seat_ = self.present ? self.seat : -1;
    st->apply_start(parsed);
    apply_self_info(st, self);

    if (info != nullptr) *info = parsed;
    if (selfSeat != nullptr) *selfSeat = self.present ? self.seat : -1;
    if (selfHand != nullptr) *selfHand = self.hand;
    return true;
}

bool sgs_apply_snapshot(const QByteArray& p, sgs::GameState* st,
                        sgs::SnapshotInfo* snap, int* selfSeat,
                        std::vector<sgs::CardId>* selfHand) {
    if (st == nullptr) return false;
    sgs::SnapshotInfo parsed;
    int64_t n = 0; uint64_t u = 0;
    const QByteArray start = fld_bytes(p, 3);
    if (!start.isEmpty()) {
        if (fld_i64(start, 6, &n)) parsed.seat_count = int32_t(n);
        if (fld_i64(start, 5, &n)) parsed.lord_seat = int32_t(n);
        for (const QByteArray& sub : fld_all_bytes(start, 9)) {
            sgs::PlayerPublicInfo pi;
            if (decode_public_info(sub, &pi)) parsed.seats.push_back(pi);
        }
    }
    for (const QByteArray& sub : fld_all_bytes(p, 4)) {
        sgs::PlayerPublicInfo pi;
        if (decode_public_info(sub, &pi)) parsed.seats.push_back(pi);
    }
    const SelfInfo self = decode_self_info(fld_bytes(p, 5));
    parsed.self_seat = self.present ? self.seat : -1;
    parsed.self_hand = self.hand;
    // ★协议不下发 current_seat/phase/round：保留本地镜像值（增量事件仍在维护）。
    parsed.current_seat  = st->data_.current_seat;
    parsed.current_phase = int(st->data_.current_phase);
    parsed.round_no      = uint32_t(st->data_.round_no);
    parsed.self_seat = self.present ? self.seat : -1;
    if (fld_u64(p, 2, &u)) st->data_.next_seq = u;
    st->data_.self_seat_ = parsed.self_seat;
    st->apply_snapshot(parsed);
    apply_self_info(st, self);

    if (snap != nullptr) *snap = parsed;
    if (selfSeat != nullptr) *selfSeat = parsed.self_seat;
    if (selfHand != nullptr) *selfHand = self.hand;
    return true;
}

// ============================ 生命周期 ============================

GameClient::GameClient(QObject* parent) : QObject(parent) {
    state_ = new sgs::GameState();
    playersModel_ = new PlayerListModel(this);
    handCardsModel_ = new HandCardsModel(this);
    chatModel_ = new ChatListModel(this);
    roomListModel_ = new VariantListModel(this);
    leaderboardModel_ = new VariantListModel(this);

    matchTimer_ = new QTimer(this);
    matchTimer_->setInterval(1000);
    // ★0x1023 横幅到期自动清除（服务端给的 duration_ms；0 = 由客户端横幅自身收起）
    bannerClearTimer_ = new QTimer(this);
    bannerClearTimer_->setSingleShot(true);
    connect(bannerClearTimer_, &QTimer::timeout, this, [this]() {
        applyBannerPush(QString(), 0, 0, 0);
    });
    connect(matchTimer_, &QTimer::timeout, this, [this]() {
        if (!inMatch_) { matchTimer_->stop(); return; }
        ++matchWaitSec_;
        emit matchStateChanged();
    });

    // ★5.1.1「断开即成功」兜底：改密请求 3s 内无任何响应（回执被丢/连接半死）→ 视为成功。
    //   失败回执走 0x0016 响应、成功走 kKicked 断连，两者都先到；只有静默超时才走这里。
    passwordChangeTimer_ = new QTimer(this);
    passwordChangeTimer_->setSingleShot(true);
    passwordChangeTimer_->setInterval(3000);
    connect(passwordChangeTimer_, &QTimer::timeout, this, [this]() {
        if (!passwordChangeInFlight_) return;
        passwordChangeInFlight_ = false;
        user_.clear(); pwd_.clear();   // 防自动重连后拿旧密码自动重登（须用新密码）
        emit passwordChanged(true, 0, QStringLiteral("密码已修改，请重新登录"));
    });

    // ★6.3.2 刷新纪律④：全房倒计时条共享**一个** 200ms 读数，不在 QML 起 Timer、
    //   不给每个座位各起一个 Timer。服务端 S-14 每秒节流推一次，这里按单调钟续算
    //   到下一帧，广播丢失/重连窗口也不会出现"秒数冻住"（纪律⑤）。
    roomTimerTick_ = new QTimer(this);
    roomTimerTick_->setInterval(200);
    connect(roomTimerTick_, &QTimer::timeout, this, &GameClient::onRoomTimerClockTick);

    sdk_ = new gcsdk::GalaxySession(this);
    roomService_ = new gcsdk::RoomService(sdk_, this);
    chatService_ = new gcsdk::ChatService(sdk_, this);

    // ★退出登录看门狗：0x0004 后服务端按 kLogout 关连接，SDK 会在 1s 后自动重连。
    //   这段时间不翻 connected 态，UI 稳定停在 LoginPage；若 6s 内没重连上，
    //   必须如实回 ServerSelectPage，避免界面停留在「已连接」但发不出任何包的假态。
    logoutWatchdog_ = new QTimer(this);
    logoutWatchdog_->setSingleShot(true);
    logoutWatchdog_->setInterval(6000);
    connect(logoutWatchdog_, &QTimer::timeout, this, [this]() {
        if (!logoutPending_) return;
        logoutPending_ = false;
        // 服务端没关连接（旧服务端 / 本地桩）：只清标记，保持登录页，不做假断连
        if (sdk_ != nullptr && sdk_->isConnected()) return;
        connected_ = false;
        emit connectedChanged(false);
    });

    connect(sdk_, &gcsdk::GalaxySession::connected, this, [this]() {
        // 重连成功（含退出登录后的预期重连）：清标记、停看门狗
        logoutPending_ = false;
        if (logoutWatchdog_ != nullptr) logoutWatchdog_->stop();
        connected_ = true;
        // ★握手超时修复：服务端 handshake_timeout_sec=10s，连接后必须**立即**发版本校验
        //   （协议层握手，与认证无关），否则服务端 10s 后关连接 → 自动重连 → 再关，
        //   造成「服务器选择页 ↔ 登录页」无限交替。
        // ★单飞防重：必须**先**发校验并置 inFlight，**再** emit connectedChanged——
        //   同步槽（无头端/驱动层）会在 connectedChanged 里调 login*()，若此刻
        //   inFlight 未置位会再发一次 VersionCheck → 双响应 → 双重登录。
        versionCheckInFlight_ = true;
        sdk_->sendVersionCheck(QString::fromStdString(sgs::client_version_min()));
        emit connectedChanged(true);
    });
    connect(sdk_, &gcsdk::GalaxySession::disconnected, this, [this]() {
        if (!connected_) return;
        // ★预期内断连（0x0004 Logout 后服务端按 kLogout 主动关闭）：SDK 会自动重连，
        //   这段时间**不翻 connected 态、不发 connectedChanged(false)**，UI 稳定停在
        //   LoginPage；否则 4.3 路由会「服务器选择页 → 登录页 → 首页」三段跳。
        const bool silentLogout = logoutPending_;
        if (!silentLogout) connected_ = false;
        versionCheckInFlight_ = false;
        // ★5.1.1「断开即成功」：改密请求在途时被服务端断开（kKicked）→ 视为改密成功。
        //   成功回执发不出（框架先 close 后回执，TcpConnection closing_ 丢弃），断连是
        //   唯一到达路径（M-7 真实联调证据：change_pwd sent 后只见 connected ok=0）。
        if (passwordChangeInFlight_) {
            passwordChangeInFlight_ = false;
            if (passwordChangeTimer_ != nullptr) passwordChangeTimer_->stop();
            user_.clear(); pwd_.clear();   // 防自动重连后拿旧密码自动重登（须用新密码）
            emit passwordChanged(true, 0, QStringLiteral("密码已修改，请重新登录"));
        }
        if (versionCheckDone_) { versionCheckDone_ = false; emit versionOkChanged(); }
        // ★S10 昵称早判修复：断线 = 会话结束，资料回执标志复位，
        //   重连/重登后必须等新的 0x1002 回执再判无昵称强制流程。
        if (selfProfileLoaded_) { selfProfileLoaded_ = false; emit selfProfileLoadedChanged(); }
        if (!silentLogout) emit connectedChanged(false);
    });
    connect(sdk_, &gcsdk::GalaxySession::versionChecked, this,
            [this](bool ok, int code, const QString& m) {
        versionCheckInFlight_ = false;
        if (!ok) {
            // ★5.2 L1「阻断重连」：版本被拒后必须主动断开并取消 SDK 自动重连，
            //   否则「建连→校验被拒→服务端关连接→自动重连」无限循环（真实联调实测）。
            emit errorOccurred(code, m);
            if (sdk_ != nullptr) sdk_->disconnectFromServer();
            return;
        }
        versionCheckDone_ = true;
        emit versionOkChanged();                 // 5.2：登录按钮解禁（校验通过）
        // ★版本校验通过后：若用户已提交凭据则自动登录；否则保持在登录页等待用户输入
        if (user_.isEmpty()) return;
        if (registerFirst_) { sdk_->registerThenLogin(user_, pwd_); return; }
        sdk_->login(user_, pwd_);
    });
    connect(sdk_, &gcsdk::GalaxySession::loggedIn, this,
            [this](bool ok, int code, const QString& m) {
        if (!ok) {
            // ★--auto-register：首次登录失败（账号不存在）→ 注册并由 SDK 自动登录
            if (autoRegister_ && !registerTried_) {
                registerTried_ = true;
                sdk_->registerThenLogin(user_, pwd_);
                return;
            }
            emit errorOccurred(code, m); return;
        }
        loggedIn_ = true; emit loggedInChanged(true);
        queryProfile(0);    // 登录后拉取昵称/积分，供大厅与竞技场门槛展示
    });
    connect(sdk_, &gcsdk::GalaxySession::messageReceived, this, &GameClient::onMessage);
    connect(sdk_, &gcsdk::GalaxySession::registerFinished, this,
            [this](bool ok, int code, const QString& m) {
        if (ok) return;                       // 成功后 SDK 内部自动 login
        emit errorOccurred(code, QStringLiteral("register failed: %1").arg(m));
    });
    connect(roomService_, &gcsdk::RoomService::errorOccurred,
            this, &GameClient::errorOccurred);
    connect(chatService_, &gcsdk::ChatService::errorOccurred,
            this, &GameClient::errorOccurred);

    // —— 房间服务回调（框架消息只经 service 层，业务层不手写 wire）——
    connect(roomService_, &gcsdk::RoomService::createRoomFinished, this,
            [this](bool ok, quint64 rid, int code, const QString& msg) {
        if (!ok) {
            // ★6.4「失败必有提示」：RoomService 侧的失败只经本回调上报一次
            //   （不再额外 emit errorOccurred），所以这里必须自己上抛，
            //   否则建房失败会静默（首版实测：点了建房毫无反应）。
            pendingCreateCfg_.clear();
            emit errorOccurred(code,
                               msg.isEmpty() ? QStringLiteral("建房失败") : msg);
            return;
        }
        roomId_ = rid;
        inRoom_ = true; isOwner_ = true;
        selfReady_ = false; pendingReady_ = false; allReady_ = false;
        modeId_ = pendingCreateCfg_.value(QStringLiteral("mode_id"), modeId_).toString();
        maxPlayers_ = pendingCreateCfg_.value(QStringLiteral("maxPlayers")).toInt();
        playTimeSec_ = pendingCreateCfg_.value(QStringLiteral("play_time_sec"), playTimeSec_).toInt();
        roomInfo_.clear();
        roomInfo_[QStringLiteral("mode_id")] = modeId_;
        roomInfo_[QStringLiteral("seat_count")] = maxPlayers_;
        roomInfo_[QStringLiteral("max_players")] = maxPlayers_;
        roomInfo_[QStringLiteral("play_time_sec")] = playTimeSec_;
        roomInfo_[QStringLiteral("label")] = pendingCreateCfg_.value(QStringLiteral("label")).toString();
        // ★6.2 刷新纪律：queryRoom 回包前不得闪「默认值」。allow_chat / allow_spectate
        //   原先缺键 → rebuildRoomInfoDefaults() 填 true/true，于是用户选了「关聊天」
        //   也会先显「聊天开」再被真值改回来（实测抓到）。这里先用**用户所选值**预填，
        //   queryRoom 到达后仍以服务端真值覆盖；真正的越界/未生效由
        //   maybeApplyCreateConfig() 的比对与提示负责，不用乐观值冒充「已生效」。
        roomInfo_[QStringLiteral("allow_chat")] =
            pendingCreateApply_.value(QStringLiteral("allow_chat")).toBool();
        roomInfo_[QStringLiteral("allow_spectate")] =
            pendingCreateApply_.value(QStringLiteral("allow_spectate")).toBool();
        playerCount_ = 1;
        playersModel_->clear();
        playersModel_->setOwnerSeat(0);
        rebuildRoomInfoDefaults();
        pendingCreateCfg_.clear();
        emit roomInfoUpdated(); emit roomStateChanged(); emit playersUpdated();
        queryRoom(rid);   // 取回真实座位表/房主座位
    });
    connect(roomService_, &gcsdk::RoomService::joinRoomFinished, this,
            [this](bool ok, int code, const QString& msg) {
        if (!ok) {
            // ★4.5.3 B「失败保持大厅不跳页」+「失败必有 Toast/红字」：
            //   WrongPassword(2004)/PasswordTooLong(2014)/RoomLocked(2003)/
            //   RoomFull(2002)/RoomNotFound(2001) 一律经 errorOccurred 上抛，
            //   禁止静默吞掉（首版实测：点了加入毫无反应）。2001 由大厅页再拦一次
            //   转「是否创建房间」对话框（4.5.3 B 右下操作），不新增契约信号。
            pendingJoinRoomId_ = 0;
            emit errorOccurred(code, msg.isEmpty() ? QStringLiteral("加入房间失败") : msg);
            return;
        }
        roomId_ = pendingJoinRoomId_;
        inRoom_ = true; isOwner_ = false; allReady_ = false;
        selfReady_ = false; pendingReady_ = false;
        playersModel_->clear();
        roomInfo_.clear();
        rebuildRoomInfoDefaults();
        emit roomInfoUpdated(); emit roomStateChanged(); emit playersUpdated();
        if (roomId_ != 0) queryRoom(roomId_);
    });
    connect(roomService_, &gcsdk::RoomService::quickJoinFinished, this,
            [this](bool ok, quint64 rid, int code, const QString& msg) {
        if (!ok) {
            // ★4.5.3 B：RoomNotFound(2001)「暂无可加入的房间」必须弹中文提示 +
            //   「建立房间」直达按钮，不静默、不轮询、不重试（C-08 / V6-23）。
            //   大厅页按 code===2001 拦截转对话框，其余码走通用 Toast。
            emit errorOccurred(code, msg.isEmpty() ? QStringLiteral("快速加入失败") : msg);
            return;
        }
        roomId_ = rid;
        inRoom_ = true; isOwner_ = false; allReady_ = false;
        selfReady_ = false; pendingReady_ = false;
        playersModel_->clear();
        roomInfo_.clear();
        rebuildRoomInfoDefaults();
        emit roomInfoUpdated(); emit roomStateChanged(); emit playersUpdated();
        if (rid != 0) queryRoom(rid);
    });
    connect(roomService_, &gcsdk::RoomService::leaveRoomFinished, this,
            [this](bool ok, int code, const QString& msg) {
        leavePending_ = false;
        if (!ok) {
            // ★2026-11-16 2006 NotInRoom：服务端已经没有这个房间了。
            //   已证实的一种成因——房间建好后 5 分钟未开局，框架 `prepare_timeout`
            //   把房间自然解散，而**框架不向客户端推送 dismissal**（插件侧
            //   onRoomDestroyed 的广播也因房间已移除而 no-op），客户端于是停在
            //   一个「幽灵房间页」上；此时点离开必然拿到 2006。
            //   处置：按「房间已解散」收口（清本地房间态 + 复用 roomDismissed），
            //   用户看到的是「房间已解散」并自然回大厅，而不是死循环的错误提示。
            if (code == 2006) {
                if (inRoom_ || inGame_) {
                    resetRoomState();
                    emit roomDismissed();
                }
                return;
            }
            // ★6.4「失败必有提示」：其余失败仍如实上抛（如对局中判逃跑被拦截）。
            emit errorOccurred(code,
                               msg.isEmpty() ? QStringLiteral("离开房间失败") : msg);
            return;
        }
        resetRoomState();
    });
    connect(roomService_, &gcsdk::RoomService::setReadyFinished, this,
            [this](bool ok, int code, const QString& msg) {
        if (!ok) {
            // 回滚本地准备位，避免 allReady 因失败请求而误判
            selfReady_ = !pendingReady_;
            // ★6.4「失败必有提示」：准备失败必须让用户看到，不能只悄悄回滚。
            emit errorOccurred(code,
                               msg.isEmpty() ? QStringLiteral("准备状态同步失败") : msg);
            return;
        }
        selfReady_ = pendingReady_;
        QVariantMap row;
        row[QStringLiteral("seat")] = mySeat_;
        row[QStringLiteral("ready")] = selfReady_;
        if (mySeat_ >= 0) playersModel_->upsertPlayer(row);
        recomputeAllReady();
        emit playersUpdated();
    });
    connect(roomService_, &gcsdk::RoomService::roomListReceived, this,
            [this](const QVariantList& rooms) {
        roomListModel_->setItems(rooms);
        emit roomListUpdated();
        emit roomListReceived(rooms);
    });

    connect(chatService_, &gcsdk::ChatService::chatMessageReceived,
            this, &GameClient::syncChatPush);
    connect(chatService_, &gcsdk::ChatService::historyReceived, this,
            [this](bool ok, int code, const QVariantList& msgs, const QString& message) {
        if (!ok) { emit errorOccurred(code, message); return; }
        for (const QVariant& v : msgs) syncChatPush(v.toMap());
    });
}
GameClient::~GameClient() {
    if (recorder_) {
        sgs::replay::Footer f; std::string err;
        recorder_->close(f, &err);
        delete recorder_; recorder_ = nullptr;
    }
    delete state_;
}

int GameClient::playerId() const { return sdk_ ? sdk_->playerId() : 0; }
QAbstractListModel* GameClient::roomList() const { return roomListModel_; }
QAbstractListModel* GameClient::leaderboard() const { return leaderboardModel_; }

// ============================ 连接与登录 ============================

void GameClient::connectToServer(const QString& host, quint16 port,
                                 const QString& wsHost, quint16 wsPort,
                                 const QString& transport) {
    // ★方案书 12.4.1 / 4.5.1：wsHost 为空时回落 host；wsPort=0 回落 **port**（不是常量 7778）
    //   —— 4.5.1 字段校验口径「wsPort=0 表示回落 port」，首版误写 7778，导致非 7777
    //   端口的私有服 ws 连错口。7778 只是出厂默认值，不是回落目标。
    const QString wh = wsHost.isEmpty() ? host : wsHost;
    const quint16 wp = (wsPort != 0) ? wsPort : port;
    sdk_->connectToServer(host, port, wh, wp,
                          transport == QStringLiteral("ws") ? gcsdk::GalaxySession::Transport::WebSocket
                                                            : gcsdk::GalaxySession::Transport::Tcp);
}
void GameClient::loginOrRegister(const QString& u, const QString& p) {
    user_ = u; pwd_ = p;
    // 用户重新提交凭据：退出登录的「预期断连」窗口就此结束，不再静默吞后续断连
    logoutPending_ = false;
    if (logoutWatchdog_ != nullptr) logoutWatchdog_->stop();
    autoRegister_ = true; registerTried_ = false; registerFirst_ = false;
    if (versionCheckDone_) { sdk_->login(user_, pwd_); return; }
    // ★单飞防重：校验已在途则只缓存凭据，versionChecked 回调会带凭据登录；
    //   否则（失败重试等场景）自补一次校验。
    if (versionCheckInFlight_) return;
    versionCheckInFlight_ = true;
    sdk_->sendVersionCheck(QString::fromStdString(sgs::client_version_min()));
}
void GameClient::registerAccount(const QString& u, const QString& p) {
    user_ = u; pwd_ = p;
    // 用户重新提交凭据：退出登录的「预期断连」窗口就此结束，不再静默吞后续断连
    logoutPending_ = false;
    if (logoutWatchdog_ != nullptr) logoutWatchdog_->stop();
    autoRegister_ = true; registerTried_ = true; registerFirst_ = true;
    if (versionCheckDone_) { sdk_->registerThenLogin(user_, pwd_); return; }
    if (versionCheckInFlight_) return;
    versionCheckInFlight_ = true;
    sdk_->sendVersionCheck(QString::fromStdString(sgs::client_version_min()));
}
void GameClient::login(const QString& u, const QString& p) {
    user_ = u; pwd_ = p;
    // 用户重新提交凭据：退出登录的「预期断连」窗口就此结束，不再静默吞后续断连
    logoutPending_ = false;
    if (logoutWatchdog_ != nullptr) logoutWatchdog_->stop();
    autoRegister_ = false; registerFirst_ = false;
    if (versionCheckDone_) { sdk_->login(user_, pwd_); return; }
    if (versionCheckInFlight_) return;
    versionCheckInFlight_ = true;
    sdk_->sendVersionCheck(QString::fromStdString(sgs::client_version_min()));
}
void GameClient::logout() {
    // ★2026-11-12 实测缺陷（首页顶部「返回」→ 提示退出登录 → 却瞬间弹回首页）：
    //   服务端收到 0x0004 后按 kLogout 主动关连接 → SDK 自动重连 → 重连后的
    //   versionChecked 回调见 user_ 非空就 sdk_->login(user_, pwd_) 自动重登，
    //   于是路由「服务器选择页 → 登录页 → 首页」连续跳三下。
    //   退出登录必须同时做四件事：① 清缓存凭据 ② 复位自动注册标志 ③ 本地吊销 token
    //   ④ 标记「预期断连」（disconnected 回调不翻 connected 态，UI 稳定停在 LoginPage）。
    logoutPending_ = true;
    if (logoutWatchdog_ != nullptr) logoutWatchdog_->start();
    user_.clear();
    pwd_.clear();
    autoRegister_ = false;
    registerTried_ = false;
    registerFirst_ = false;
    if (sdk_ != nullptr) {
        sdk_->setToken(QByteArray(), QByteArray());
        sdk_->logout();
    }
    loggedIn_ = false;
    emit loggedInChanged(false);
    if (selfProfileLoaded_) { selfProfileLoaded_ = false; emit selfProfileLoadedChanged(); }
    resetRoomState();
}

// ★C-15：断开连接（切换服务器）。状态收尾复用 SDK 的 disconnected 回调，
//   避免两处各写一份"断线后要清什么"。
void GameClient::disconnectFromServer() {
    if (sdk_ != nullptr) sdk_->disconnectFromServer();
    // SDK 在未连接时可能不发 disconnected，这里兜一次，保证 UI 一定能回选择页
    if (connected_) {
        connected_ = false;
        emit connectedChanged(false);
    }
    if (loggedIn_) {
        loggedIn_ = false;
        emit loggedInChanged(false);
    }
    if (selfProfileLoaded_) { selfProfileLoaded_ = false; emit selfProfileLoadedChanged(); }
    resetRoomState();
}
void GameClient::sendGame(quint16 msgId, const QByteArray& payload) {
    if (sdk_ != nullptr) sdk_->sendGameMessage(msgId, payload);
}

// ============================ 房间 ============================

QByteArray GameClient::makeRoomMetadata(const QString& modeId, int seatCount, int playTimeSec,
                                        bool allowChat, bool allowSpectate) {
    // ★A-6：metadata 是插件识别玩法模式的唯一依据，三键缺一不可（≤4KB）。
    // ★S-13（第 6 章）：另带 allow_chat / allow_spectate，插件 on_room_created
    //   解析后写 rc->cfg_，建房参数一次生效；缺键回落配置默认（服务端兼容旧客户端）。
    QVariantMap m;
    m[QStringLiteral("mode_id")]       = modeId;
    m[QStringLiteral("seat_count")]    = seatCount;
    m[QStringLiteral("play_time_sec")] = playTimeSec;
    m[QStringLiteral("allow_chat")]    = allowChat;
    m[QStringLiteral("allow_spectate")] = allowSpectate;
    return QJsonDocument::fromVariant(m).toJson(QJsonDocument::Compact);
}

void GameClient::createRoom(const QVariantMap& cfg) {
    const QString category  = cfg.value(QStringLiteral("category"),
                                        QStringLiteral("sanguosha_identity")).toString();
    const int     maxPlayers= cfg.value(QStringLiteral("maxPlayers")).toInt();
    const QString modeId    = cfg.value(QStringLiteral("mode_id"), modeId_).toString();
    const int     playTime  = cfg.value(QStringLiteral("play_time_sec"), playTimeSec_).toInt();
    // ★C-07（第 6 章）：加密房密码只进 CreateRoomRequest{3,4} 与本次内存，
    //   绝不进 label / metadata / qrc / 日志 / 房间列表文案。
    const bool     encrypted = cfg.value(QStringLiteral("encrypted"), false).toBool();
    const QString  password  = cfg.value(QStringLiteral("password")).toString();
    const bool     allowChat = cfg.value(QStringLiteral("allow_chat"), true).toBool();
    const bool     allowSpec = cfg.value(QStringLiteral("allow_spectate"), false).toBool();
    if (encrypted) {
        if (password.isEmpty()) {
            emit errorOccurred(-1, QStringLiteral("加密房必须填写密码"));
            return;
        }
        if (password.toUtf8().size() > 32) {
            emit errorOccurred(-1, QStringLiteral("房间密码不能超过 32 字节"));
            return;
        }
    }
    QString label = cfg.value(QStringLiteral("label")).toString();
    if (label.isEmpty()) label = roomLabel_;
    if (label.isEmpty()) label = QStringLiteral("ci;mode=%1").arg(modeId);
    if (maxPlayers <= 0) {
        emit errorOccurred(-1, QStringLiteral("createRoom: maxPlayers 必须 > 0"));
        return;
    }
    pendingCreateCfg_ = cfg;
    pendingCreateCfg_[QStringLiteral("maxPlayers")] = maxPlayers;
    pendingCreateCfg_[QStringLiteral("mode_id")] = modeId;
    pendingCreateCfg_[QStringLiteral("play_time_sec")] = playTime;
    pendingCreateCfg_[QStringLiteral("label")] = label;
    // ★C-11：三项暂存到**独立成员**（pendingCreateCfg_ 会被 createRoomFinished 清空）。
    //   只有经 0x1046 补发且服务端回执/quertyRoom 真实值确认后才算生效。
    pendingCreateApply_.clear();
    pendingCreateApply_[QStringLiteral("play_time_sec")]  = playTime;
    pendingCreateApply_[QStringLiteral("allow_chat")]     = allowChat;
    pendingCreateApply_[QStringLiteral("allow_spectate")] = allowSpec;
    createConfigApplied_ = false;
    roomService_->createRoom(category, maxPlayers, encrypted, password,
                             makeRoomMetadata(modeId, maxPlayers, playTime,
                                              allowChat, allowSpec), label);
}

void GameClient::queryRoom(quint64 id) {
    // QueryRoomReq{1=req_id 2=room_id}（插件 0x1042）
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_u64(b, 2, id);
    sendGame(kMsgQueryRoom, b);
}

void GameClient::joinRoom(quint64 id, const QString& pwd) {
    pendingJoinRoomId_ = id;
    roomService_->joinRoom(id, pwd);
}
void GameClient::quickJoin(const QString& category) {
    // ★C-08：此处是**框架 category**（RoomEngine::quick_join 按 category 精确匹配），
    //   不是 label、不是空串；空串/房名都会匹配失败返回 RoomNotFound(2001)。
    roomService_->quickJoin(category);
}
void GameClient::leaveRoom() {
    // ★2026-11-16 幂等：已不在房间（或对局早已结束）时不再发请求——
    //   重复的 LeaveRoom 会被框架回 2006 NotInRoom，UI 侧就变成一句「您不在房间中」。
    if (!inRoom_ && !inGame_) return;
    if (leavePending_) return;          // 上一个离房请求还在飞行中
    leavePending_ = true;
    roomService_->leaveRoom();
}
void GameClient::refreshRoomList() {
    roomService_->refreshRoomList();
}
void GameClient::setReady(bool r) {
    pendingReady_ = r;
    roomService_->setReady(r);
}
void GameClient::kickPlayer(int seat) {
    const QVariantMap row = playersModel_->playerAt(seat);
    const qint64 pid = row.value(QStringLiteral("playerId")).toLongLong();
    if (pid == 0) {
        emit errorOccurred(-1, QStringLiteral("kickPlayer: 座位 %1 无玩家").arg(seat));
        return;
    }
    kickPlayer(pid, 0);
}
void GameClient::updateRoomConfig(const QVariantMap& patch) {
    const int seatCount = patch.value(QStringLiteral("seat_count"),
                                      patch.value(QStringLiteral("seatCount"), 0)).toInt();
    const int playTime  = patch.value(QStringLiteral("play_time_sec"),
                                      patch.value(QStringLiteral("playTimeSec"), 0)).toInt();
    int allowChat = -1, allowSpectate = -1;
    if (patch.contains(QStringLiteral("allow_chat")))
        allowChat = patch.value(QStringLiteral("allow_chat")).toBool() ? 1 : 0;
    if (patch.contains(QStringLiteral("allow_spectate")))
        allowSpectate = patch.value(QStringLiteral("allow_spectate")).toBool() ? 1 : 0;
    updateRoomConfig(seatCount, playTime, allowChat, allowSpectate);
}
void GameClient::startGame() {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_); sendGame(kMsgStartGame, b);
}

// ============================ 竞技场 ============================

void GameClient::startMatch(const QVariantMap& crit) {
    Q_UNUSED(crit)   // 竞技场匹配条件由服务端按模式配置校验，wire 只有 req_id/cancel
    QByteArray b; put_u32(b, 1, ++reqIdSeq_); put_bool(b, 2, false);
    sendGame(kMsgArenaEnqueue, b);
    inMatch_ = true; matchWaitSec_ = 0;
    if (matchTimer_ != nullptr) matchTimer_->start();
    emit matchStateChanged();
}
void GameClient::cancelMatch() {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_); put_bool(b, 2, true);
    sendGame(kMsgArenaEnqueue, b);
    inMatch_ = false; matchWaitSec_ = 0;
    if (matchTimer_ != nullptr) matchTimer_->stop();
    emit matchStateChanged();
}

// ============================ PVE ============================

void GameClient::createPveSession(int seatCount, int playTimeSec, quint64 dbgSeed,
                                  const QString& dbgHero, int dbgSeat) {
    // PveCreateReq{1=req_id 2=seat_count 3=play_time_sec 4=dbg_seed 5=dbg_hero 6=dbg_seat}
    QByteArray b;
    put_u32(b, 1, ++reqIdSeq_);
    put_i32(b, 2, seatCount);
    put_i32(b, 3, playTimeSec);
    if (dbgSeed != 0) put_u64(b, 4, dbgSeed);
    if (!dbgHero.isEmpty()) put_len(b, 5, dbgHero.toUtf8());
    if (dbgSeat >= 0)       put_i32(b, 6, dbgSeat);
    sendGame(kMsgPveCreate, b);
}
// ★S-16 / C-13：带用户配置创建 PVE 会话。
//   ★只在配置非空时才写 7–10 字段 —— 旧服务端（未部署 S-16）忽略未知字段，
//     所以同一个函数对老服务端等价于旧 6 字段路径，不需要运行期探测。
void GameClient::createPveSessionWithConfig(const QVariantMap& cfg) {
    QByteArray b;
    put_u32(b, 1, ++reqIdSeq_);
    put_i32(b, 2, cfg.value(QStringLiteral("seatCount"), 5).toInt());
    put_i32(b, 3, cfg.value(QStringLiteral("playTimeSec"), 30).toInt());
    auto pushStrs = [&b](int tag, const QVariant& v) {
        for (const QVariant& item : v.toList()) {
            const QString s = item.toString().trimmed();
            if (!s.isEmpty()) put_len(b, tag, s.toUtf8());
        }
    };
    pushStrs(7, cfg.value(QStringLiteral("heroPacks")));
    pushStrs(8, cfg.value(QStringLiteral("cardPacks")));
    pushStrs(9, cfg.value(QStringLiteral("bannedHeroes")));
    const QString pref = cfg.value(QStringLiteral("preferredHero")).toString().trimmed();
    if (!pref.isEmpty()) put_len(b, 10, pref.toUtf8());
    sendGame(kMsgPveCreate, b);
}

// ★7.1.2：本地武将目录（点将 / 禁将候选池的唯一数据源，纯查 hero_db）
QVariantList GameClient::heroCatalog() {
    QVariantList out;
    for (const std::string& id : sgs::all_hero_ids()) {
        const sgs::HeroDef* h = sgs::hero_def(id);
        if (h == nullptr) continue;
        QVariantMap m;
        m[QStringLiteral("id")]          = QString::fromStdString(h->id);
        m[QStringLiteral("name")]        = QString::fromStdString(h->name);
        m[QStringLiteral("kingdom")]     = int(h->kingdom);
        m[QStringLiteral("kingdomName")] = kingdomDisplayName(int(h->kingdom));
        m[QStringLiteral("maxHp")]       = h->max_hp;
        m[QStringLiteral("lord")]        = h->lord;
        m[QStringLiteral("pack")]        = heroPackId_;
        out.push_back(m);
    }
    // 第 13 章 EXP-02：新增武将包（数据文件）追加到候选池；同 id 以 sgs_core 为准。
    for (const QVariant& v : sgs_extra::extra().catalog()) {
        const QVariantMap m = v.toMap();
        if (sgs::hero_def(m.value(QStringLiteral("id")).toString().toStdString()) != nullptr)
            continue;
        out.push_back(m);
    }
    return out;
}

// ★7.1.2：某卡牌包在本地实际有多少张（0 = 本地未部署，UI 不展示该包）
int GameClient::cardCountOfPack(const QString& pack) {
    if (pack.isEmpty()) return 0;
    return int(sgs::build_deck(std::vector<std::string>{pack.toStdString()}).size()) +
           sgs_extra::extra().cardCountOfPack(pack);
}

void GameClient::leavePveSession() {
    // ★#191（2026-11-16）：无会话不发（对齐 Mock 口径）。settle 窗口内重复离会 /
    //   已回收后再点「返回大厅」会带 session_id=0 打到服务端 10023「no pve session」，
    //   白白弹一条错误 Toast。
    if (sessionId_ == 0) return;
    QByteArray b; put_u32(b, 1, ++reqIdSeq_); put_u64(b, 2, sessionId_);
    sendGame(kMsgPveLeave, b);
}

// ============================ Ask / Answer ============================

void GameClient::answerAsk(const QVariant& answer) {
    // ★10023 陈旧应答竞态守卫（M-5 局间真实复现）：无待应答询问（已应答 / 已超时清位 /
    //   对局已结束作废）时**不发** AnswerReq——迟到或重复应答带旧 ask_seq 只会被服务端
    //   拒（10021 无待应答 / 10023 对局已结束）。选将不受影响：HeroPickPage 应答时
    //   currentAsk_ 仍是本次询问（页面快照只存展示数据，4.5.8 约束 6）。
    if (lastAskSeq_ == 0 || !currentAsk_.isValid() || currentAsk_.isNull()) return;
    // AnswerReq{1=ask_seq 2=chosen_indices 3=chosen_cards 4=chosen_targets 5=chosen_skill}
    QByteArray b;
    put_u64(b, 1, lastAskSeq_);
    const QVariantMap m = answer.toMap();
    if (m.contains(QStringLiteral("indices"))) {
        for (const QVariant& v : m.value(QStringLiteral("indices")).toList())
            put_u32(b, 2, v.toUInt());
    }
    if (m.contains(QStringLiteral("cards"))) {
        for (const QVariant& v : m.value(QStringLiteral("cards")).toList()) {
            const QVariantMap c = v.toMap();
            if (!c.isEmpty()) put_card_info(b, 3, c);
        }
    }
    if (m.contains(QStringLiteral("targets"))) {
        for (const QVariant& v : m.value(QStringLiteral("targets")).toList())
            put_i32(b, 4, v.toInt());
    }
    if (m.contains(QStringLiteral("skill")))
        put_len(b, 5, m.value(QStringLiteral("skill")).toString().toUtf8());
    sendGame(kMsgAnswerReq, b);
    // ★4.5.5 红线 2：Ask 浮层「必须可关闭/自动消失」。应答发出即消费本次询问：
    //   清 currentAsk_（QML 的 hasAsk→false，浮层与 PromptStrip 按钮行随之卸载）
    //   并广播一次空 ask 让绑定刷新。与 MockGameClient::answerAsk 同口径（V4-4）。
    //   ★选将（type 17）也在本处清空：HeroPickPage 在页面侧**快照**候选与倒计时，
    //   生命周期由 GameStartPush（inGame）收口（4.5.8 强制约束 6），不依赖 currentAsk。
    if (currentAsk_.isValid() && !currentAsk_.isNull()) {
        currentAsk_ = QVariant();
        lastAskSeq_ = 0;
        lastAskType_ = -1;
        clearAskState();                 // ★C-06：应答同步清条
        emit askReceived(currentAsk_);
    }
}
void GameClient::requestToggleTrustee(bool enter) { setTrustee(enter); }

// ============================ 只读合法性（QML 禁止自写规则）============================

QVariantList GameClient::queryLegalCards() {
    QVariantList out;
    if (!inGame_ || mySeat_ < 0) return out;
    sgs::GameState view = *state_;
    if (sgs::PlayerState* me = view.player(mySeat_)) me->hand = selfHand_;
    const sgs::Query q(view);
    for (const sgs::CardId& id : q.legal_cards(mySeat_)) {
        QVariantMap c;
        c[QStringLiteral("cardId")] = id.raw;
        c[QStringLiteral("rawId")]  = id.raw;
        if (const sgs::CardSpec* spec = sgs::card_spec(id)) {
            c[QStringLiteral("nameCn")] = QString::fromStdString(spec->name_cn);
            c[QStringLiteral("code")]   = QString::fromStdString(spec->code);
        }
        out.push_back(c);
    }
    return out;
}
QVariantList GameClient::queryLegalTargets(const QString& cardId) {
    QVariantList out;
    if (!inGame_ || mySeat_ < 0) return out;
    uint32_t raw = 0;
    if (!resolveCardId(cardId, &raw)) return out;
    const sgs::CardSpec* spec = sgs::card_spec(sgs::CardId{raw});
    if (spec == nullptr) return out;
    sgs::UseSpec use;
    use.card = sgs::CardId{raw};
    use.name = spec->name;
    use.type = spec->type;
    sgs::GameState view = *state_;
    if (sgs::PlayerState* me = view.player(mySeat_)) me->hand = selfHand_;
    const sgs::Query q(view);
    for (int seat : q.legal_targets(mySeat_, use)) {
        QVariantMap m;
        m[QStringLiteral("seat")] = seat;
        out.push_back(m);
    }
    return out;
}
bool GameClient::isCardPlayable(const QString& cardId) {
    uint32_t raw = 0;
    if (!resolveCardId(cardId, &raw)) return false;
    for (const QVariant& v : queryLegalCards()) {
        if (v.toMap().value(QStringLiteral("rawId")).toUInt() == raw) return true;
    }
    return false;
}
// ============================================================
// ★G-16 / G-17：只读查询（身份局"能不能打到"的权威来源）
//
// 红线：这三个方法必须是 sgs::Query 的**薄封装**。客户端一旦自写距离/范围/
// 上限算法，必然与服务端分叉——这正是 fp 校验要对拍的东西。
// sgs::Query 只需 GameState（构造时 eng=nullptr 即可），不依赖 Engine。
// ============================================================
int GameClient::distanceTo(int fromSeat, int toSeat) {
    if (!inGame_ || state_ == nullptr) return -1;
    if (fromSeat < 0 || toSeat < 0 || fromSeat == toSeat) return 0;
    sgs::GameState view = *state_;
    if (sgs::PlayerState* me = view.player(mySeat_)) me->hand = selfHand_;
    const sgs::Query q(view);
    return q.distance(fromSeat, toSeat);
}

int GameClient::attackRangeOf(int seat) {
    if (!inGame_ || state_ == nullptr || seat < 0) return -1;
    sgs::GameState view = *state_;
    if (sgs::PlayerState* me = view.player(mySeat_)) me->hand = selfHand_;
    const sgs::Query q(view);
    return q.attack_range(seat);
}

int GameClient::handLimitOf(int seat) {
    if (!inGame_ || state_ == nullptr || seat < 0) return -1;
    const sgs::PlayerState* ps = state_->player(seat);
    if (ps == nullptr) return -1;
    // ★权威值优先：弃牌阶段服务端只下发"需弃张数" over = hand - limit，
    //   故 limit = handCount - min_choose（纯算术反推，非规则判断）。
    // ★G-17/V2-14：反推只在 ASK_DISCARD(5) 且被询问者是我自己时成立。
    //   CHOOSE_CARD 等其它 Ask 同样可能带 min_choose（如"至少选 1 张"），
    //   若不校验 ask_type 会把"选 1 张牌"误算成"手牌上限 = 手牌数 - 1"。
    const QVariantMap ask = currentAsk_.toMap();
    if (!ask.isEmpty() &&
        ask.value(QStringLiteral("type")).toInt() == int(sgs::AskType::DISCARD) &&
        seat == mySeat_ &&
        ask.value(QStringLiteral("seat")).toInt() == seat &&
        ask.value(QStringLiteral("min_choose")).toInt() > 0) {
        const int handCount = (seat == mySeat_) ? int(selfHand_.size()) : ps->hand_count;
        const int limit = handCount - ask.value(QStringLiteral("min_choose")).toInt();
        if (limit >= 0) return limit;
    }
    // 非弃牌阶段：标准规则以体力为上限（HAND_LIMIT 类 RuleMod 走服务端下发为准）
    return ps->hp;
}

// ============================================================
// ★G-12：武将 / 技能查询（纯查表，数据来自 hero_db）
// ============================================================
QVariantMap GameClient::heroInfo(const QString& heroId) {
    QVariantMap out;
    if (heroId.isEmpty()) return out;
    const sgs::HeroDef* h = sgs::hero_def(heroId.toStdString());
    if (h == nullptr) {
        // 新增包：先查聚合层；再按 base id 回落（guanyu@jxts → guanyu，EXP-04 占位名）。
        const QVariantMap ex = sgs_extra::extra().heroInfo(heroId);
        if (!ex.isEmpty()) return ex;
        const sgs::HeroDef* base =
            sgs::hero_def(sgs_extra::ExtraGameData::baseHeroId(heroId).toStdString());
        if (base == nullptr) return out;   // 未知武将 → 空 map（UI 走占位）
        out[QStringLiteral("id")]     = heroId;
        out[QStringLiteral("name")]   = QString::fromStdString(base->name);
        out[QStringLiteral("kingdom")] = int(base->kingdom);
        out[QStringLiteral("kingdomName")] = kingdomDisplayName(int(base->kingdom));
        out[QStringLiteral("male")]   = base->male;
        out[QStringLiteral("maxHp")]  = base->max_hp;
        out[QStringLiteral("lord")]   = base->lord;
        return out;
    }
    out[QStringLiteral("id")]     = QString::fromStdString(h->id);
    out[QStringLiteral("name")]   = QString::fromStdString(h->name);
    out[QStringLiteral("kingdom")] = int(h->kingdom);
    out[QStringLiteral("kingdomName")] = kingdomDisplayName(int(h->kingdom));
    out[QStringLiteral("male")]   = h->male;
    out[QStringLiteral("maxHp")]  = h->max_hp;
    out[QStringLiteral("lord")]   = h->lord;      // 带主公技
    return out;
}

QVariantList GameClient::heroSkills(const QString& heroId) {
    QVariantList out;
    if (heroId.isEmpty()) return out;
    const sgs::HeroDef* h = sgs::hero_def(heroId.toStdString());
    if (h == nullptr) {
        // 新增包 / 界限突破：聚合层命中即用；否则按 base id 回落基础技能。
        const QVariantList ex = sgs_extra::extra().heroSkills(heroId);
        if (!ex.isEmpty()) return ex;
        h = sgs::hero_def(sgs_extra::ExtraGameData::baseHeroId(heroId).toStdString());
        if (h == nullptr) return out;
    }
    for (const sgs::HeroSkillDef& sk : h->skills) {
        QVariantMap m;
        m[QStringLiteral("id")]     = QString::fromStdString(sk.id);
        m[QStringLiteral("name")]   = QString::fromStdString(sk.name);
        m[QStringLiteral("locked")] = sk.locked;   // 锁定技
        m[QStringLiteral("lord")]   = sk.lord;     // 主公技
        m[QStringLiteral("desc")]   = QString::fromStdString(sk.desc);
        // kind：locked / triggered / active / zhugong，取自 skill_db 对账表
        // （C++ 注册与 JSON 双源，JSON 为准；查不到回落按 locked/lord 推导）
        QString kind;
        for (const sgs::SkillRow& row : sgs::skill_rows()) {
            if (row.hero_id == h->id && row.skill_id == sk.id) {
                kind = QString::fromStdString(row.kind);
                break;
            }
        }
        if (kind.isEmpty()) kind = sk.lord ? QStringLiteral("zhugong")
                                           : (sk.locked ? QStringLiteral("locked")
                                                        : QStringLiteral("triggered"));
        m[QStringLiteral("kind")] = kind;
        out.push_back(m);
    }
    return out;
}

// ============================================================
// ★G-13：卡牌中文描述（数据来自 cards_desc_*.json，见 loadGameData）
// ============================================================
QString GameClient::cardDesc(const QString& code) {
    if (code.isEmpty()) return QString();
    const QString d = cardDescMap_.value(code);
    if (!d.isEmpty()) return d;
    QString ex;
    if (sgs_extra::extra().cardDesc(code, &ex)) return ex;
    return QString();
}

// ★契约扩项①（2026-11-16）：raw CardId → 卡牌中文名。
//   唯一数据源是 sgs::card_spec()（与引擎判定同一张表），不做任何本地映射表，
//   避免牌名与规则库漂移；raw==0（事件里「无牌」）直接返回空串。
QString GameClient::cardName(quint32 raw) {
    if (raw == 0) return QString();
    const sgs::CardSpec* spec = sgs::card_spec(sgs::CardId{raw});
    if (spec == nullptr) return QString();
    return QString::fromStdString(spec->name_cn);
}

bool GameClient::resolveCardId(const QString& cardId, uint32_t* raw) const {
    if (raw == nullptr) return false;
    bool ok = false;
    const uint32_t v = cardId.toUInt(&ok);
    if (ok && v != 0) { *raw = v; return true; }
    for (const sgs::CardId& id : selfHand_) {
        const sgs::CardSpec* spec = sgs::card_spec(id);
        if (spec == nullptr) continue;
        if (cardId == QString::fromStdString(spec->code) ||
            cardId == QString::fromStdString(spec->name_cn)) {
            *raw = id.raw;
            return true;
        }
    }
    return false;
}

// ============================ 排行榜/公告/聊天 ============================

void GameClient::refreshLeaderboard(int offset, int count, const QString& name) {
    Q_UNUSED(name)    // 当前仅 rank 榜；offset/count 在响应侧切片
    leaderboardOffset_ = qMax(0, offset);
    leaderboardCount_  = qMax(0, count);
    queryLeaderboard(0);
}
void GameClient::refreshAnnouncements() { listAnnouncements(); }
void GameClient::sendChat(const QString& channel, const QString& msg, int64_t toPlayer) {
    QString ch = channel;
    if (ch.isEmpty()) {
        // ★C-01 修复（UI 方案书 5.5.3）：空 channel 回落值必须与框架权威频道串一致——
        //   世界：__world__（kWorldChannelId）；私聊：dm:<lo>:<hi>（双方 playerId 升序）。
        //   旧回落 "world"/"private:%1" 与框架不一致，服务端会拒收，禁止依赖。
        if (toPlayer != 0) {
            const qlonglong a = static_cast<qlonglong>(playerId());
            const qlonglong b = static_cast<qlonglong>(toPlayer);
            ch = (a <= b) ? QStringLiteral("dm:%1:%2").arg(a).arg(b)
                          : QStringLiteral("dm:%1:%2").arg(b).arg(a);
        } else {
            ch = QStringLiteral("__world__");
        }
    }
    chatService_->sendMessage(ch, msg);
}
void GameClient::syncChatPush(const QVariantMap& msg) {
    QVariantMap m;
    m[QStringLiteral("channel")]    = msg.value(QStringLiteral("channel"));
    m[QStringLiteral("senderId")]   = msg.value(QStringLiteral("sender_id"),
                                                msg.value(QStringLiteral("senderId")));
    m[QStringLiteral("message")]    = msg.value(QStringLiteral("message"));
    m[QStringLiteral("timestamp")]  = msg.value(QStringLiteral("timestamp"));
    m[QStringLiteral("kind")]       = ChatListModel::Chat;
    const qint64 sid = m.value(QStringLiteral("senderId")).toLongLong();
    QString name;
    for (const QVariant& v : playersModel_->players()) {
        const QVariantMap p = v.toMap();
        if (p.value(QStringLiteral("playerId")).toLongLong() == sid) {
            name = p.value(QStringLiteral("nickname")).toString();
            break;
        }
    }
    if (name.isEmpty() && sid != 0 && sid == playerId()) name = myNickname_;
    m[QStringLiteral("senderName")] = name;
    chatModel_->appendMessage(m);
    emit chatReceived(m);
}

// ============================ 调试通道 ============================

void GameClient::requestSnapshot() {
    if (!debugTools_) return;
    QByteArray b; put_u32(b, 1, ++reqIdSeq_); sendGame(kMsgRequestSnapshot, b);
}
void GameClient::requestDebugSeed(quint64 seed) {
    if (!debugTools_) return;
    QByteArray b; put_u32(b, 1, ++reqIdSeq_); put_u64(b, 2, seed); sendGame(kMsgDebugSetSeed, b);
}
void GameClient::requestDebugHero(const QString& heroId, int seat) {
    if (!debugTools_) return;
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_len(b, 2, heroId.toUtf8()); put_i32(b, 3, seat);
    sendGame(kMsgDebugSetHero, b);
}

// ============================ 录像 / 结构化日志 ============================

void GameClient::enableRecording(const QString& dir) {
    recordDir_ = dir;
    if (!dir.isEmpty()) QDir().mkpath(dir);
    if (!dir.isEmpty() && !recordEnabled_) {
        recordEnabled_ = true;
        emit recordEnabledChanged();
    }
}
void GameClient::setRecordEnabled(bool v) {
    if (recordEnabled_ == v) return;
    recordEnabled_ = v;
    if (!v && recorder_ != nullptr) closeRecorder(255, QList<QVariantMap>());
    if (v && recordDir_.isEmpty()) recordDir_ = QStringLiteral(".");
    emit recordEnabledChanged();
}
void GameClient::setJsonLogPath(const QString& path) { jsonLogPath_ = path; }

void GameClient::openRecorder() {
    // ★第 12 章：回放态绝不写录像（回放会重放同一条 GameStart）
    if (replayActive_) return;
    if (!recordEnabled_ || recordDir_.isEmpty() || recorder_ != nullptr) return;
    // ★方案书 12.4：mode_YYYYMMDD_HHMMSS_<id>_rXX.sgsr（id：普通场/PVE 取各自的 id）
    const quint64 key = (sessionId_ != 0) ? sessionId_ : roomId_;
    if (key != recordSeqKey_) { recordSeqKey_ = key; recordSeq_ = 0; }
    else { ++recordSeq_; }
    const QString mode = modeId_.isEmpty() ? QStringLiteral("unknown") : modeId_;
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString round = QStringLiteral("%1").arg(recordSeq_, 2, 10, QChar('0'));
    recordPath_ = QStringLiteral("%1/%2_%3_%4_r%5.sgsr")
                      .arg(recordDir_, mode, ts, QString::number(key), round);

    sgs::replay::Header h;
    h.client_version     = sgs::client_version_min();
    h.sgs_core_version   = sgs::core_version();
    h.protocol_version   = sgs::protocol_version();
    h.mode_id            = mode.toStdString();
    h.seat_count         = uint8_t(qMax(0, playerCount_));
    h.play_time_sec      = playTimeSec_;
    h.lord_seat          = uint8_t(qMax(0, lordSeat_));
    h.record_start_ts_ms = QDateTime::currentMSecsSinceEpoch();
    h.hero_ids.assign(h.seat_count, std::string());
    recorder_ = new sgs::replay::SgsrWriter();
    std::string err;
    if (!recorder_->open(recordPath_.toStdString(), h, &err)) {
        delete recorder_; recorder_ = nullptr;
        emit errorOccurred(-1, QString::fromStdString(err));
    }
    recordedFrames_ = 0;
}
void GameClient::recordFrame(quint16 msgId, const QByteArray& payload) {
    // ★第 12 章：回放态绝不写录像
    if (replayActive_) return;
    if (recorder_ == nullptr || !recorder_->is_open()) return;
    sgs::replay::RecordFrame f;
    f.seq      = recordedFrames_ + 1;
    f.msg_id   = msgId;
    f.payload  = std::vector<uint8_t>(payload.begin(), payload.end());
    f.state_fp = state_->fingerprint64();
    f.recv_ts_ms = uint32_t(QDateTime::currentMSecsSinceEpoch() - gameStartMs_);
    std::string err;
    if (recorder_->append_frame(f, &err)) ++recordedFrames_;
}
void GameClient::closeRecorder(int winnerSide, const QList<QVariantMap>& results) {
    if (recorder_ == nullptr) return;
    sgs::replay::Footer f;
    f.total_frames = uint32_t(recordedFrames_);
    f.winner_side  = uint8_t(winnerSide);
    for (const QVariantMap& r : results) {
        sgs::replay::SeatResult sr;
        sr.seat        = uint8_t(r.value(QStringLiteral("seat")).toInt());
        sr.role        = uint8_t(r.value(QStringLiteral("role")).toUInt());
        sr.score_delta = int32_t(r.value(QStringLiteral("score_delta")).toInt());
        sr.fled        = r.value(QStringLiteral("fled")).toBool();
        f.results.push_back(sr);
    }
    std::string err;
    recorder_->close(f, &err);
    delete recorder_; recorder_ = nullptr;
}
void GameClient::jsonLog(const QString& kind, const QVariantMap& fields) {
    if (jsonLogPath_.isEmpty() && eventLogPath_.isEmpty()) return;
    QVariantMap rec = fields;
    rec[QStringLiteral("kind")] = kind;
    rec[QStringLiteral("ts_ms")] = qlonglong(QDateTime::currentMSecsSinceEpoch());
    rec[QStringLiteral("fp64")]  = QString::number(state_->fingerprint64());
    QByteArray line = QJsonDocument::fromVariant(rec).toJson(QJsonDocument::Compact);
    line.append("\n");
    for (const QString& path : { jsonLogPath_, eventLogPath_ }) {
        if (path.isEmpty()) continue;
        QFile f(path);
        if (f.open(QIODevice::Append | QIODevice::Text)) { f.write(line); f.close(); }
    }
}

// ==================== P-9：补齐 12 项请求 ====================

void GameClient::createNickname(const QString& nickname) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_len(b, 2, nickname.toUtf8());
    sendGame(kMsgCreateNickname, b);
}
void GameClient::queryProfile(qint64 targetPlayerId) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_i32(b, 2, int32_t(targetPlayerId));
    sendGame(kMsgQueryProfile, b);
}
void GameClient::changeNickname(const QString& nickname) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_len(b, 2, nickname.toUtf8());
    sendGame(kMsgChangeNickname, b);
}
// ★C-16：ChangePasswordRequest{1=old_password 2=new_password}（framework_pb.h 权威注释）
//   ★本消息**没有 req_id 字段**，所以 field 1 是 old_password 而不是序号——
//     照抄其它请求的 "put_u32(b,1,++reqIdSeq_)" 会把旧密码位置写成一个整数。
void GameClient::changePassword(const QString& oldPwd, const QString& newPwd) {
    if (sdk_ == nullptr || !connected_) {
        emit passwordChanged(false, -1, QStringLiteral("未连接服务器"));
        return;
    }
    QByteArray b;
    put_len(b, 1, oldPwd.toUtf8());
    put_len(b, 2, newPwd.toUtf8());
    sendGame(kMsgChangePassword, b);
    // ★5.1.1「断开即成功」：置在途标志 + 3s 兜底定时器。回执只可能是失败
    //   （成功回执发不出），成功以断连（kKicked）或 3s 静默到达。
    passwordChangeInFlight_ = true;
    if (passwordChangeTimer_ != nullptr) passwordChangeTimer_->start();
}
void GameClient::listAnnouncements() {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    sendGame(kMsgAnnounceList, b);
}
void GameClient::getModeInfo() {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    sendGame(kMsgGetModeInfo, b);
}
void GameClient::updateRoomConfig(int seatCount, int playTimeSec,
                                  int allowChat, int allowSpectate) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    if (seatCount > 0)   put_i32(b, 2, int32_t(seatCount));
    if (playTimeSec > 0) put_i32(b, 3, int32_t(playTimeSec));
    if (allowChat >= 0)  put_i32(b, 4, int32_t(allowChat));
    if (allowSpectate >= 0) put_i32(b, 5, int32_t(allowSpectate));
    sendGame(kMsgUpdateConfig, b);
}
void GameClient::kickPlayer(qint64 targetPlayerId, int reason) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_i32(b, 2, int32_t(targetPlayerId));
    put_i32(b, 3, int32_t(reason));
    sendGame(kMsgKickPlayer, b);
}
void GameClient::debugEndGame(int forcedResult) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_i32(b, 2, int32_t(forcedResult));
    sendGame(kMsgDebugEndGame, b);
}
void GameClient::devPing() {
    // 服务端虽不解析入参，但空 payload 会被框架钩子拦截 → 必须带 req_id
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    sendGame(kMsgDevPing, b);
}
void GameClient::setTrustee(bool enter) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_bool(b, 2, enter);
    sendGame(kMsgSetTrustee, b);
}
void GameClient::queryLeaderboard(quint64 etag) {
    QByteArray b; put_u32(b, 1, ++reqIdSeq_);
    put_u64(b, 2, etag);
    sendGame(kMsgLeaderboardQuery, b);
}

// ============================ 模型/状态同步辅助 ============================

void GameClient::rebuildRoomInfoDefaults() {
    if (!roomInfo_.contains(QStringLiteral("room_id")))
        roomInfo_[QStringLiteral("room_id")] = QVariant::fromValue<qulonglong>(roomId_);
    if (!roomInfo_.contains(QStringLiteral("label")))
        roomInfo_[QStringLiteral("label")] = QString();
    if (!roomInfo_.contains(QStringLiteral("mode_id")))
        roomInfo_[QStringLiteral("mode_id")] = modeId_;
    if (!roomInfo_.contains(QStringLiteral("seat_count")))
        roomInfo_[QStringLiteral("seat_count")] = maxPlayers_;
    if (!roomInfo_.contains(QStringLiteral("max_players")))
        roomInfo_[QStringLiteral("max_players")] = maxPlayers_;
    if (!roomInfo_.contains(QStringLiteral("play_time_sec")))
        roomInfo_[QStringLiteral("play_time_sec")] = playTimeSec_;
    if (!roomInfo_.contains(QStringLiteral("locked")))
        roomInfo_[QStringLiteral("locked")] = false;
    if (!roomInfo_.contains(QStringLiteral("owner_seat")))
        roomInfo_[QStringLiteral("owner_seat")] = -1;
    if (!roomInfo_.contains(QStringLiteral("is_same_ip")))
        roomInfo_[QStringLiteral("is_same_ip")] = false;
    if (!roomInfo_.contains(QStringLiteral("allow_chat")))
        roomInfo_[QStringLiteral("allow_chat")] = true;
    if (!roomInfo_.contains(QStringLiteral("allow_spectate")))
        roomInfo_[QStringLiteral("allow_spectate")] = true;
}

void GameClient::resetRoomState() {
    inRoom_ = false; isOwner_ = false;
    inGame_ = false;                   // ★无房即无局：对局态随房间态收口（防幽灵对局页）
    allReady_ = false; selfReady_ = false; pendingReady_ = false;
    roomId_ = 0; maxPlayers_ = 0; playerCount_ = 0;
    pendingJoinRoomId_ = 0;
    leavePending_ = false;             // ★离房在途标志随房间态一起复位
    mySeat_ = -1;                      // ★旧座位号不带出房间（防自离/被踢误判）
    clearCurrentAsk();                 // ★10023：离房/复位作废待应答询问
    clearAskState();                   // ★C-06：离房/复位不残留他人倒计时条
    roomInfo_.clear();
    stopRoomTimerClock();              // ★6.3.2：离房停唯一单调钟，不残留秒数
    roomTimer_.clear();                // ★C-12：离房清全部倒计时，不残留秒数
    pendingCreateApply_.clear();       // ★C-11：未落地的建房参数作废
    createConfigApplied_ = false;
    autoKickHandledSeats_.clear();     // ★C-14：幂等位复位
    sameIpMarks_.clear();              // ★C-09：同 IP 关系表随房间复位，不带出房间
    playersModel_->clear();
    playersModel_->setSelfSeat(-1);
    playersModel_->setOwnerSeat(-1);
    playersModel_->setLordSeat(-1);
    emit roomInfoUpdated();
    emit roomStateChanged();
    emit playersUpdated();
    emit roomTimerUpdated();
}

bool GameClient::recomputeAllReady() {
    const int need = (maxPlayers_ > 0) ? maxPlayers_
                                      : roomInfo_.value(QStringLiteral("seat_count")).toInt();
    bool ready = inRoom_ && selfReady_ && playersModel_->count() >= qMax(1, need);
    if (ready) {
        for (const QVariant& v : playersModel_->players()) {
            if (!v.toMap().value(QStringLiteral("ready")).toBool()) { ready = false; break; }
        }
    }
    const bool changed = (ready != allReady_);
    allReady_ = ready;
    return changed;
}

void GameClient::refreshPlayersFromState() {
    QVariantList rows;
    for (const sgs::PlayerState& ps : state_->data_.players) {
        QVariantMap r;
        r[QStringLiteral("seat")]      = ps.seat;
        r[QStringLiteral("playerId")]  = static_cast<qlonglong>(ps.player_id);
        r[QStringLiteral("nickname")]  = QString::fromStdString(ps.nickname);
        r[QStringLiteral("isAi")]      = ps.is_ai;
        r[QStringLiteral("online")]    = ps.online;
        r[QStringLiteral("leftAfterDeath")] = ps.left_after_death;
        r[QStringLiteral("heroId")]    = QString::fromStdString(ps.hero_ids[0]);
        r[QStringLiteral("kingdom")]   = int(ps.kingdom);
        r[QStringLiteral("hp")]        = ps.hp;
        r[QStringLiteral("maxHp")]     = ps.max_hp;
        r[QStringLiteral("armor")]     = ps.armor;
        r[QStringLiteral("handCount")] = (ps.seat == mySeat_) ? int(selfHand_.size())
                                                              : int(ps.hand_count);
        r[QStringLiteral("role")]      = int(ps.role);
        r[QStringLiteral("roleRevealed")] = ps.role_revealed;
        r[QStringLiteral("alive")]     = ps.alive;
        r[QStringLiteral("fled")]      = ps.fled;
        r[QStringLiteral("trustee")]   = ps.trustee;
        r[QStringLiteral("chained")]   = ps.chained;
        r[QStringLiteral("flipped")]   = ps.flipped;
        QVariantList equips;
        for (const auto& slot : ps.equip_slots)
            for (const sgs::CardId& c : slot) equips.push_back(c.raw);
        r[QStringLiteral("equips")] = equips;
        // ★G-06：装备按 5 槽位结构化下发（协议 equips 是扁平列表，槽位由
        //   CardSpec::type 推导，故无需改协议）。
        //   equipSlots 恒长 5，下标 = sgs::EquipSlot（WEAPON/ARMOR/-1马/+1马/宝物）；
        //   每槽为一张 QVariantMap{rawId,code,nameCn,type,range}，**空槽为空 map**
        //   （QML 侧判 `Object.keys(slot).length === 0`）。
        //   ★方案书原设计拆成 equipSlots(rawId 列表) + equipSlotsInfo(详情) 两个
        //     平行数组，实际用一个对象数组即可表达，避免两处易分叉的平行结构。
        // ★变量名不能用 slots：Qt5 的 `slots` 宏会把 `QVariantList slots;` 展开成
        //   `QVariantList ;`（declaration does not declare anything），编译失败。
        QVariantList equipSlotRows;
        // ★13.1「新增装备类型/槽位」：槽位徽标由后端随每槽下发，QML 侧不内置字表；
        //   槽数直接取自核心 equip_slots 数组长度，标签表只按顺序补行，
        //   两者数量不一致时编译期即失败（不在两处各写一个魔数 5）。
        static const char* const kEquipSlotLabels[] = {"武", "防", "−", "+", "宝"};
        constexpr int kSlotCount =
            int(sizeof(ps.equip_slots) / sizeof(ps.equip_slots[0]));
        static_assert(sizeof(kEquipSlotLabels) / sizeof(kEquipSlotLabels[0]) == kSlotCount,
                      "equip slot label table must match sgs::PlayerState::equip_slots");
        for (int si = 0; si < kSlotCount; ++si) {
            QVariantMap cm;
            cm[QStringLiteral("slotLabel")] = QString::fromUtf8(kEquipSlotLabels[si]);
            for (const sgs::CardId& c : ps.equip_slots[si]) {
                if (c.raw == 0) continue;
                cm[QStringLiteral("rawId")] = c.raw;
                if (const sgs::CardSpec* sp = sgs::card_spec(c)) {
                    cm[QStringLiteral("code")]   = QString::fromStdString(sp->code);
                    cm[QStringLiteral("nameCn")] = QString::fromStdString(sp->name_cn);
                    cm[QStringLiteral("type")]   = int(sp->type);
                    cm[QStringLiteral("range")]  = sp->range;   // ★G-14：仅武器有效
                    // ★8.4.1：装备行第 ③ 段要显「花色点数」。equipSlots 此前只填
                    //   code/nameCn/type/range，EquipSlotView 的 suitTxt 恒空。
                    cm[QStringLiteral("suit")]     = int(sp->suit);
                    cm[QStringLiteral("rank")]     = int(sp->rank);
                    cm[QStringLiteral("suitName")] =
                        QString::fromUtf8(sgs::to_string(sp->suit));
                    cm[QStringLiteral("rankName")] =
                        QString::fromUtf8(sgs::to_string(sp->rank));
                    // ★EquipSlotView 的契约键名是 cardType（与 CardFrame 一致），
                    //   这里同时给出别名，避免 QML 侧读不到装备类型导致
                    //   「范围 N」与描边色永不生效。
                    cm[QStringLiteral("cardType")] = int(sp->type);
                }
                break;
            }
            equipSlotRows.push_back(cm);
        }
        r[QStringLiteral("equipSlots")] = equipSlotRows;
        // ★G-05：判定区（乐不思蜀/闪电…）。协议已有 judge_area，此前未进模型，
        //   导致判定区在界面上完全渲染不出来。
        QVariantList judge;
        for (const sgs::CardId& c : ps.judge_area) {
            QVariantMap jm;
            jm[QStringLiteral("rawId")] = c.raw;
            if (const sgs::CardSpec* sp = sgs::card_spec(c)) {
                jm[QStringLiteral("code")]   = QString::fromStdString(sp->code);
                jm[QStringLiteral("nameCn")] = QString::fromStdString(sp->name_cn);
                jm[QStringLiteral("type")]   = int(sp->type);
                jm[QStringLiteral("suit")]   = int(sp->suit);
                jm[QStringLiteral("rank")]   = int(sp->rank);
            }
            judge.push_back(jm);
        }
        r[QStringLiteral("judgeArea")] = judge;
        rows.push_back(r);
    }
    playersModel_->setSelfPlayerId(playerId());
    playersModel_->setSelfSeat(mySeat_);
    playersModel_->setLordSeat(lordSeat_);
    playersModel_->setPlayers(rows);
}

void GameClient::refreshSelfSeatInfo() {
    if (mySeat_ < 0) {
        selfSeatInfo_.clear();
        emit selfSeatUpdated();
        return;
    }
    QVariantMap m = playersModel_->playerAt(mySeat_);
    if (m.isEmpty()) {
        const sgs::PlayerState* ps = state_->player(mySeat_);
        if (ps != nullptr) {
            m[QStringLiteral("seat")]     = ps->seat;
            m[QStringLiteral("playerId")] = static_cast<qlonglong>(ps->player_id);
            m[QStringLiteral("nickname")] = QString::fromStdString(ps->nickname);
            m[QStringLiteral("heroId")]   = QString::fromStdString(ps->hero_ids[0]);
            m[QStringLiteral("hp")]       = ps->hp;
            m[QStringLiteral("maxHp")]    = ps->max_hp;
            m[QStringLiteral("role")]     = int(ps->role);
            m[QStringLiteral("alive")]    = ps->alive;
        }
    }
    m[QStringLiteral("handCount")] = int(selfHand_.size());
    // ★G-11：协议已下发 PlayerSelfInfo.marks / granted_skills 且 apply_self_info
    //   已写入镜像态，但此前未进模型 → 技能标记与"已获得技能"在界面上取不到。
    {
        QVariantMap marks;           // {标记名: 层数}（协议只下发键名，层数本地恒 0）
        QVariantList granted;        // [{id, name}]，name 由 skill_db 对账表补全中文
        if (const sgs::PlayerState* ps = state_->player(mySeat_)) {
            for (const auto& kv : ps->marks)
                marks.insert(QString::fromStdString(kv.first), kv.second);
            for (const std::string& sk : ps->granted_skills) {
                QVariantMap gm;
                gm[QStringLiteral("id")] = QString::fromStdString(sk);
                QString cn;
                for (const sgs::SkillRow& row : sgs::skill_rows()) {
                    if (row.skill_id == sk) { cn = QString::fromStdString(row.skill_cn); break; }
                }
                gm[QStringLiteral("name")] = cn.isEmpty() ? QString::fromStdString(sk) : cn;
                granted.push_back(gm);
            }
        }
        m[QStringLiteral("marks")]         = marks;
        m[QStringLiteral("grantedSkills")] = granted;
    }
    selfSeatInfo_ = m;
    emit selfSeatUpdated();
}

void GameClient::setSelfHand(const std::vector<sgs::CardId>& hand) {
    selfHand_ = hand;
    QVariantList cards;
    for (const sgs::CardId& id : selfHand_) {
        QVariantMap c;
        c[QStringLiteral("id")] = id.raw;
        cards.push_back(c);
    }
    handCardsModel_->setCards(cards);
    QVector<uint32_t> playable;
    if (inGame_ && mySeat_ >= 0) {
        sgs::GameState view = *state_;
        if (sgs::PlayerState* me = view.player(mySeat_)) me->hand = selfHand_;
        const sgs::Query q(view);
        for (const sgs::CardId& id : q.legal_cards(mySeat_)) playable.push_back(id.raw);
    }
    handCardsModel_->setPlayableIds(playable);
    emit handCardsUpdated();
}

// ============================ 消息分发 ============================

void GameClient::onMessage(quint16 msgId, const QByteArray& p) {
    switch (msgId) {
    case kMsgGameVersionBind: {
        const QString core = fld_str(p, 2);
        const QString proto= fld_str(p, 3);
        const QString cmin = fld_str(p, 4);
        if (core != QString::fromStdString(sgs::core_version()) ||
            proto != QString::fromStdString(sgs::protocol_version())) {
            emit versionMismatch(core, proto, cmin);
        }
        break;
    }
    case kMsgGameStart:       applyStart(p); break;
    case kMsgEventPush:       applyEvent(p); break;
    case kMsgSnapshot:        applySnapshot(p); break;
    case kMsgSeatState:       applySeatState(p); break;
    case kMsgAskPush:         onAsk(p); break;
    case kMsgGameOver:        onGameOverPush(p); break;
    case kMsgAskTimeout:      onAskTimeout(p); break;   // ★G-03
    case kMsgAskStatePush:    onAskStatePush(p); break; // ★C-06 / D-01：0x1114 脱敏广播
    case kMsgRoomEventPush:   onRoomEventPush(p); break;
    case kMsgPveEvent:        onPveEventPush(p); break;
    case kMsgAnswerReq:       onAnswerRsp(p); break;
    case kMsgPveCreateRsp:    onPveCreateRsp(p); break;
    case kMsgPveLeaveRsp:     onPveLeaveRsp(p); break;
    case kMsgStartGame:       onStartGameRsp(p); break;
    case kMsgQueryRoom:       onQueryRoomRsp(p); break;
    case kMsgUpdateConfig:    onUpdateConfigRsp(p); break;
    // ---- P-9：12 项请求响应 ----
    case kMsgCreateNickname:  onCreateNicknameRsp(p); break;
    case kMsgQueryProfile:    onQueryProfileRsp(p); break;
    case kMsgChangeNickname:  onChangeNicknameRsp(p); break;
    // ★C-16：改密回执。成功 = 服务端已吊销 token → UI 侧必须引导重登（F-06）
    // ★5.1.1：回执**只可能是失败**（成功回执被框架 closing_ 丢弃，成功以断连到达）；
    //   若已由断连/3s 静默判定过结果，迟到回执忽略——每次请求恰好一次 passwordChanged。
    case kMsgChangePassword: {
        int64_t code = 0;
        fld_i64(p, 1, &code);
        if (passwordChangeInFlight_) {
            passwordChangeInFlight_ = false;
            if (passwordChangeTimer_ != nullptr) passwordChangeTimer_->stop();
            emit passwordChanged(code == 0, int(code), fld_str(p, 2));
        }
        break;
    }
    case kMsgAnnounceList:    onAnnouncementListRsp(p); break;
    case kMsgGetModeInfo:     onGetModeInfoRsp(p); break;
    case kMsgDebugEndGame:    onDebugEndGameRsp(p); break;
    case kMsgKickPlayer:      onKickPlayerRsp(p); break;
    case kMsgLeaderboardQuery: onLeaderboardQueryRsp(p); break;
    case kMsgSetTrustee:      onSetTrusteeRsp(p); break;
    case kMsgRequestSnapshot: onRequestSnapshotRsp(p); break;
    case kMsgDebugSetHero:    onDebugSetHeroRsp(p); break;
    case kMsgDebugSetSeed:    onDebugSetSeedRsp(p); break;
    case kMsgDevPing:         onDevPingRsp(p); break;
    // ---- P-10：推送 ----
    case kMsgAnnounceChanged: onAnnouncementChangedPush(p); break;
    case kMsgBannerPush:      onBannerPush(p); break;
    case kMsgLeaderboardRefresh: onLeaderboardRefreshedPush(p); break;
    case kMsgGameLogPush:     onGameLogPush(p); break;
    // ---- 竞技场（S8 协议；客户端按 11.3 冻结契约实现）----
    case kMsgArenaEnqueue:    onArenaEnqueueRsp(p); break;
    case kMsgArenaQueuePush:  onArenaQueuePush(p); break;
    case kMsgArenaMatchFound: onArenaMatchFoundPush(p); break;
    case kMsgArenaNotify:     onArenaNotifyPush(p); break;
    default: break;
    }
}

// ============================ 对局推送 ============================

void GameClient::applyStart(const QByteArray& p) {
    sgs::GameStartInfo info;
    int selfSeat = -1;
    std::vector<sgs::CardId> hand;
    if (!sgs_apply_game_start(p, state_, &info, &selfSeat, &hand)) {
        emit errorOccurred(-1, QStringLiteral("GameStartPush 解码失败"));
        return;
    }
    int64_t n = 0; uint64_t u = 0;
    mode_ = fld_str(p, 3);
    if (!mode_.isEmpty()) modeId_ = mode_;
    if (fld_u64(p, 15, &u)) sessionId_ = u;
    if (fld_i64(p, 7, &n))  playTimeSec_ = int(n);
    // ★C-04：默认 Ask 时长（GameStartPush field8 preset / field11 default）。
    //   field11 为权威（服务端 cfg_.ask_time_ms_default），field8 作回退；
    //   两者皆缺（proto3 零值不编码）时保留 15000 缺省。gameStateChanged 已在
    //   本函数末尾 emit，故此处更新属性后随既有信号一并通知 QML。
    if (fld_i64(p, 11, &n) && n > 0)      askTimeMsDefault_ = quint32(n);
    else if (fld_i64(p, 8, &n) && n > 0)  askTimeMsDefault_ = quint32(n);
    const QString core  = fld_str(p, 13);
    const QString proto = fld_str(p, 14);
    if (!core.isEmpty() && core != QString::fromStdString(sgs::core_version()))
        emit versionMismatch(core, proto, QString());

    mySeat_ = selfSeat;
    playerCount_ = info.seat_count;
    maxPlayers_ = info.seat_count;
    lordSeat_ = info.lord_seat;
    inGame_ = true;
    const bool wasInRoom = inRoom_;
    inRoom_ = true;
    roomInfo_[QStringLiteral("seat_count")] = info.seat_count;
    roomInfo_[QStringLiteral("max_players")] = info.seat_count;
    roomInfo_[QStringLiteral("play_time_sec")] = playTimeSec_;
    if (!modeId_.isEmpty()) roomInfo_[QStringLiteral("mode_id")] = modeId_;
    rebuildRoomInfoDefaults();

    turnSeat_ = state_->data_.current_seat;
    phaseId_  = int(state_->data_.current_phase);
    gameStartMs_ = QDateTime::currentMSecsSinceEpoch();
    unverifiableWarned_ = 0;      // 软 WARN 限频按局复位
    lastGameStartPush_ = p;
    lastStateFp_ = state_->fingerprint64();

    setSelfHand(hand);
    openRecorder();
    // ★第 12 章：回放 seek 静默应用期间不做模型重建/信号广播（否则一次跳转会
    //   重放上百次 UI 刷新而卡死）；跳转结束由 replayEmitStateBurst 统一刷新一次。
    if (!replaySilent_) {
        refreshPlayersFromState();
        refreshSelfSeatInfo();
    }
    // ★GameStartPush 入帧：录像缺它就没有初始态，回放从第一帧起 fp 漂移。
    recordFrame(kMsgGameStart, p);
    // ★2026-11-24 官方流程：GameStartPush 在选将开始前到达（座位/身份先亮出），
    //   选将完成由 GameStart 事件收口；回放没有选将阶段，直接视为完成。
    heroPickDone_ = replayActive_;

    if (!replaySilent_) {
        emit heroPickDoneChanged();
        emit gameStateChanged();
        if (!wasInRoom) emit roomStateChanged();
        emit roomInfoUpdated();
        emit playersUpdated();
        emit turnChanged(turnSeat_);
        emit phaseChanged(phaseId_);
        emit selfSeatUpdated();
    }

    QVariantMap jf;
    jf[QStringLiteral("seat_count")] = info.seat_count;
    jf[QStringLiteral("lord_seat")]  = info.lord_seat;
    jf[QStringLiteral("mode")]       = mode_;
    jsonLog(QStringLiteral("game_start"), jf);
}

void GameClient::applyEvent(const QByteArray& p) {
    // EventPush{1=event_seq 2=evt_code 3=payload}
    int64_t code = 0; uint64_t seq = 0;
    fld_u64(p, 1, &seq);
    if (!fld_i64(p, 2, &code)) return;
    // ★C-06：EVT_TURN_CHANGE(1) / EVT_ASK_ANSWERED(19) 到达即同步清 askState 展示条，
    //   与超时清条（onAskTimeout）共同满足 8.2.4「超时/应答/回合切换同步清条」。
    if (code == 1 || code == 19) clearAskState();
    const QByteArray payload = fld_bytes(p, 3);
    sgs::GameEvent e;
    const bool decoded = decode_event(uint32_t(code), payload, &e);
    if (decoded) {
        state_->apply_event(e);
        // 手牌镜像：move/use 事件里 owner 可见自己的牌 id。
        // ★S9（8.9.4）：摸牌等多次移动由 e.cards 承载（服务端已按视角裁好，
        //   非 owner 视角为空），必须逐张处理；e.card 仅作单张兼容。
        bool handChanged = false;
        if (e.type == sgs::EventType::MoveCards) {
            std::vector<sgs::CardId> ids = e.cards;
            if (ids.empty() && e.card.raw != 0) ids.push_back(e.card);
            if (e.from_area == sgs::CardArea::HAND && e.seat == mySeat_) {
                for (const sgs::CardId& c : ids) handChanged |= hand_remove(&selfHand_, c.raw);
            }
            if (e.to_area == sgs::CardArea::HAND && e.target_seat == mySeat_) {
                for (const sgs::CardId& c : ids) {
                    if (c.raw == 0 || hand_contains(selfHand_, c.raw)) continue;
                    selfHand_.push_back(c);
                    handChanged = true;
                }
            }
        } else if (e.type == sgs::EventType::UseCard && e.seat == mySeat_) {
            handChanged |= hand_remove(&selfHand_, e.card.raw);
        }
        if (e.type == sgs::EventType::TurnChange) {
            turnSeat_ = e.seat;
            if (!replaySilent_) emit turnChanged(turnSeat_);
            handChanged = true;     // 回合切换 → 可出牌集合变化
        } else if (e.type == sgs::EventType::PhaseChange) {
            phaseId_ = e.value;
            if (!replaySilent_) emit phaseChanged(phaseId_);
            handChanged = true;
        }
        if (handChanged && !replaySilent_) setSelfHand(selfHand_);
        // ★2026-11-24 官方流程：GameStart（timing=game_start）= 全员选将完成、
        //   武将同时亮出、正式开战。UI 的选将浮层/等待条与开局身份提示据此收口。
        if (!heroPickDone_ && e.type == sgs::EventType::GameStart) {
            heroPickDone_ = true;
            if (!replaySilent_) emit heroPickDoneChanged();
        }

        // ★G-04：座位表此前只在 GameStart / Snapshot / SeatState 三处刷新，
        //   伤害、装备变动、横置翻面、亮身份在座位行上**完全不刷新**。
        //   只在 state_ 上 apply 后才刷新，不写回 state_，故不影响 state_fp。
        // ★第 12 章：seek 静默期跳过逐帧重建与广播，跳转结束统一刷新一次。
        if (!replaySilent_) {
            refreshPlayersFromState();
            // 座位表重建后本人信息（含 G-11 的 marks/grantedSkills）与模型信号同步跟上，
            //   否则 QML 侧 selfSeatInfo 仍是旧快照（V2-12 依赖）。
            refreshSelfSeatInfo();
            emit playersUpdated();
        }

        QVariantMap em;
        em[QStringLiteral("seq")]    = static_cast<qlonglong>(seq);
        em[QStringLiteral("evt")]    = int(code);
        em[QStringLiteral("seat")]   = e.seat;
        em[QStringLiteral("target")] = e.target_seat;
        em[QStringLiteral("value")]  = e.value;
        em[QStringLiteral("card")]   = e.card.raw;
        em[QStringLiteral("skill")]  = QString::fromStdString(e.skill_id);
        em[QStringLiteral("reason")] = QString::fromStdString(e.reason);
        // ★第 10 章展示层补键（10.3.2 第 1 条：新增键一律在同函数内多填 QVariantMap，
        //   **不新增属性 / 信号 / 协议字段**）。这三条都是 EventFxLayer 与本地战报的
        //   硬前置，缺了就只能显示"某处发生了某事"：
        //   ① count —— CardMoveEvt.count（本次移动张数）。decode 里存进 e.count，
        //      而 em 原先只透出 value（摸牌事件 value 恒 0）→ 「摸 N 张」拿不到 N，
        //      StageModel 的 `value > 1` 批量判定也恒假。
        //   ② damageProperty —— DamageEvt.damage_property（0 普通 / 1 火 / 2 雷），
        //      10.1 第 5 行要求火/雷用色相区分。
        //   ③ role —— DeathEvt.role（阵亡亮身份），10.1 第 9 行要求"身份亮明"。
        if (code == 3) {
            em[QStringLiteral("count")] = e.count;
        } else if (code == 5) {
            em[QStringLiteral("damageProperty")] = int(e.property);
        } else if (code == 9) {
            em[QStringLiteral("role")] = int(e.role);
        } else if (code == 16) {
            // EquipChangeEvt.old_equip(field 4)：展示层要「旧装备飞向弃牌堆」
            // （10.3.1 装备行）。decode 只解了 new_equip，这里直接从 payload 补 ——
            // 不动 sgs::GameEvent（e.property 另有语义，不借位）。
            const QByteArray oldSub = fld_bytes(payload, 4);
            uint32_t oldId = 0;
            if (!oldSub.isEmpty() && fld_fixed32(oldSub, 1, &oldId))
                em[QStringLiteral("oldCard")] = uint(oldId);
        } else if (code == 12) {
            em[QStringLiteral("prompt")] = fld_str(payload, 5);
        } else if (code == 13 || code == 14) {
            // ChainsEvt/FlipEvt 的 seats 是 repeated，decode 只取了首个写进 e.seat；
            // 这里补全列表，多座位横置/翻面才不会只动第一个。
            QVariantList seats;
            for (const QByteArray& sv : fld_all_bytes(payload, 1)) {
                int q = 0; uint64_t tv = 0;
                if (rd_varint(sv, q, &tv)) seats.push_back(int(int64_t(tv)));
            }
            em[QStringLiteral("seats")] = seats;
        } else if (code == 18) {
            // CardShownEvt.cards（展示牌阵列，10.1 第 18 行 / CardShownFx）。
            // ★这里直接用 decode_card_info 解每张 CardInfo：cards 是 repeated CardInfo，
            //   不是裸 id —— 只给 id 的话前端对"五谷丰登展示的牌"根本查不到牌名
            //   （那些牌不在本人手牌模型里）。同时透出与 cards 等长的 cardNames/cardCodes，
            //   全部是静态牌库查表结果，不读 state_。
            QVariantList shown, shownNames, shownCodes;
            for (const QByteArray& cs : fld_all_bytes(payload, 3)) {
                const QVariantMap ci = decode_card_info(cs);
                if (ci.isEmpty()) continue;
                shown.push_back(ci.value(QStringLiteral("id")));
                shownNames.push_back(ci.value(QStringLiteral("nameCn")));
                shownCodes.push_back(ci.value(QStringLiteral("code")));
            }
            em[QStringLiteral("cards")] = shown;
            em[QStringLiteral("cardNames")] = shownNames;
            em[QStringLiteral("cardCodes")] = shownCodes;
        } else if (code == 11) {
            // PindianEvt.card_b(field 4)：10.3.1 拼点行要求「双方各出一张牌 → 中央并排展示」。
            // decode 只把 card_a 写进 e.card（GameEvent 没有第二张牌字段），
            // 这里直接从 payload 补 B 侧（含牌名），前端才能真并排。
            const QVariantMap cb = decode_card_info(fld_bytes(payload, 4));
            if (!cb.isEmpty()) {
                em[QStringLiteral("cardB")] = cb.value(QStringLiteral("id"));
                em[QStringLiteral("cardBNameCn")] = cb.value(QStringLiteral("nameCn"));
                em[QStringLiteral("cardBCode")] = cb.value(QStringLiteral("code"));
            }
        }
        // ★第 10 章：单张牌事件（出牌 / 判定牌 / 装备）补牌面文字键。
        //   10.1 第 4 行要"展示被使用牌"、10.3.4 B 表要"按牌名出字效"、本地战报要写
        //   「使用【杀】」—— 只给 raw id 一律显示成"某牌"。查静态牌库（card_spec），
        //   不读 state_、不调 Query；查不到就不写这两个键（前端回落牌背/通用音）。
        //   ★code 3 也要补：真机上「使用牌入处理区」走的是 CARD_MOVE(reason=use_card)，
        //     EVT_CARD_USE(4) 只在【流离】改指时产生（engine.cpp:4022）—— 不补的话
        //     中央处理区永远只能显示牌背「?」（10.3.5 五态在真机等于看不见牌面）。
        if (e.card.raw != 0 && (code == 3 || code == 4 || code == 10 || code == 16)) {
            const QString cc = card_code_of_raw(e.card.raw);
            const QString cn = card_name_cn_of_raw(e.card.raw);
            if (!cc.isEmpty()) em[QStringLiteral("cardCode")] = cc;
            if (!cn.isEmpty()) em[QStringLiteral("cardNameCn")] = cn;
            // ★10.3.5「中央处理区牌位显示牌面（牌名 + 花色 + 点数）」：牌名之外的
            //   花色/点数/类别只能从静态牌库取。原实现靠页面 `resolveStageCard()`
            //   **只在本人手牌里找** —— 别人打出的牌不在我手里，于是花色点数恒缺失、
            //   查不到时整张牌退化成「?」（8 人局里处理区基本看不到牌面）。
            if (const sgs::CardSpec* sp = sgs::card_spec(sgs::CardId{e.card.raw})) {
                em[QStringLiteral("cardSuit")] = static_cast<int>(sp->suit);
                em[QStringLiteral("cardRank")] = static_cast<int>(sp->rank);
                em[QStringLiteral("cardType")] = static_cast<int>(sp->type);
            }
        }
        // ★C-02/C-05：EVT_MESSAGE(20) 全放行后透出 msgId / args（field2 原文）。
        //   只有 round_start 的 e->value 才是权威轮次（decode 已转 int），
        //   其余 msg_id 绝不把 args 文本编造成 value。
        if (code == 20) {
            em[QStringLiteral("msgId")] = fld_str(payload, 1);
            QVariantList args;
            for (const QByteArray& a2 : fld_all_bytes(payload, 2))
                args.push_back(QString::fromUtf8(a2));
            em[QStringLiteral("args")] = args;
        }
        // ★C-03：多目标 / 消耗牌 / 牌移动明细透出（只补键，不改 GameEvent、不写 state_）。
        //   所有新增键空值时给空 QVariantList / -1，绝不崩溃。
        if (code == 4 || code == 12) {
            QVariantList targets;
            for (const QByteArray& t : fld_all_bytes(payload, 3)) {
                int q = 0; uint64_t tv = 0;
                if (rd_varint(t, q, &tv)) targets.push_back(int(int64_t(tv)));
            }
            em[QStringLiteral("targets")] = targets;
        }
        if (code == 12) {
            QVariantList costs;
            for (const QByteArray& cs : fld_all_bytes(payload, 4))
                costs.push_back(decode_card_info(cs));
            em[QStringLiteral("costs")] = costs;
        }
        if (code == 3) {
            QVariantList cards;
            for (const QByteArray& cs : fld_all_bytes(payload, 6)) {
                uint32_t cid = 0;
                if (fld_fixed32(cs, 1, &cid)) cards.push_back(uint(cid));
            }
            em[QStringLiteral("cards")] = cards;
            // ★按 proto：CardMoveEvt.from_area=1 / to_area=3（任务书描述的 field4/5
            //   实为 to_seat / count，字段号与文案不符，此处以 proto 为准）。
            int64_t fa = 0, ta = 0;
            em[QStringLiteral("fromArea")] = fld_i64(payload, 1, &fa) ? int(fa) : -1;
            em[QStringLiteral("toArea")]   = fld_i64(payload, 3, &ta) ? int(ta) : -1;
        }
        // ★第 12 章：回放 seek 时不重放特效（否则一次跳转会喷出上百条演出）
        if (!replaySilent_) emit eventPushed(em);

        if (!e.skill_id.empty()) {
            QVariantMap jf;
            jf[QStringLiteral("seq")]   = static_cast<qlonglong>(seq);
            jf[QStringLiteral("evt")]   = int(code);
            jf[QStringLiteral("seat")]  = e.seat;
            jf[QStringLiteral("skill")] = QString::fromStdString(e.skill_id);
            jsonLog(QStringLiteral("skill"), jf);
            if (!replaySilent_)
                emit skillTriggered(QString::fromStdString(e.skill_id));
        }
        // ★L5 确定性对拍：每条 EventPush 都要落日志（含无技能事件）。
        QVariantMap ef;
        ef[QStringLiteral("seq")]   = static_cast<qlonglong>(seq);
        ef[QStringLiteral("evt")]   = int(code);
        ef[QStringLiteral("seat")]  = e.seat;
        ef[QStringLiteral("skill")] = QString::fromStdString(e.skill_id);
        jsonLog(QStringLiteral("event"), ef);
    }
    lastStateFp_ = state_->fingerprint64();
    recordFrame(kMsgEventPush, p);
    if (!replaySilent_) emit gameStateChanged();
}

void GameClient::applySnapshot(const QByteArray& p) {
    sgs::SnapshotInfo snap;
    int selfSeat = -1;
    std::vector<sgs::CardId> hand;
    if (!sgs_apply_snapshot(p, state_, &snap, &selfSeat, &hand)) {
        emit errorOccurred(-1, QStringLiteral("SnapshotPush 解码失败"));
        return;
    }
    // ★C-04：SnapshotPush 顶层无该字段，同名字段在内嵌 GameStartPush(field3) 里，
    //   口径与 applyStart 一致（field11 优先、field8 回退），随末尾 gameStateChanged 通知。
    const QByteArray start = fld_bytes(p, 3);
    int64_t n = 0;
    if (!start.isEmpty()) {
        if (fld_i64(start, 11, &n) && n > 0)      askTimeMsDefault_ = quint32(n);
        else if (fld_i64(start, 8, &n) && n > 0)  askTimeMsDefault_ = quint32(n);
    }
    // ★C-06：重连快照不含 active_ask_state，先清残留；若仍有进行中的 Ask，
    //   服务端会紧接补发一次脱敏 AskStatePush 重新填回（2.7 C-06 二选一支）。
    clearAskState();
    mySeat_ = selfSeat;
    playerCount_ = snap.seat_count;
    lordSeat_ = snap.lord_seat;
    turnSeat_ = state_->data_.current_seat;
    phaseId_  = int(state_->data_.current_phase);

    setSelfHand(hand);
    if (!replaySilent_) {
        refreshPlayersFromState();
        refreshSelfSeatInfo();
    }
    // ★2026-11-24：重连快照可能落在选将期。只要已有任一武将（主公已选）就视为
    //   选将推进中；否则保持「等待主公选将」。进行中的 Ask 由随后的 AskState 补回。
    {
        bool anyHero = false;
        for (const auto& pl : state_->data_.players) {
            if (!pl.hero_id().empty()) { anyHero = true; break; }
        }
        if (anyHero != heroPickDone_) {
            heroPickDone_ = anyHero;
            if (!replaySilent_) emit heroPickDoneChanged();
        }
    }

    lastStateFp_ = state_->fingerprint64();
    const QByteArray fp = fld_bytes(p, 8);
    if (fp.size() >= 8) {
        uint64_t remote = 0;
        for (int i = 7; i >= 0; --i) remote = (remote << 8) | uint64_t(uint8_t(fp[i]));
        if (remote != lastStateFp_) emit snapshotFpMismatched(lastStateFp_, remote);
    }
    recordFrame(kMsgSnapshot, p);

    if (!replaySilent_) {
        emit gameStateChanged();
        emit playersUpdated();
        emit turnChanged(turnSeat_);
        emit phaseChanged(phaseId_);
        emit selfSeatUpdated();
    }
}

void GameClient::applySeatState(const QByteArray& p) {
    std::vector<sgs::PlayerPublicInfo> pis;
    if (!sgs_decode_seat_state_push(p, &pis)) return;
    for (const sgs::PlayerPublicInfo& pi : pis) {
        state_->apply_seat_state(pi);
        if (!pi.hero_id.empty()) {
            QVariantMap jf;
            jf[QStringLiteral("seat")] = pi.seat;
            jf[QStringLiteral("hero")] = QString::fromStdString(pi.hero_id);
            jsonLog(QStringLiteral("seat_hero"), jf);
        }
    }
    lastStateFp_ = state_->fingerprint64();
    if (!replaySilent_) {
        refreshPlayersFromState();
        refreshSelfSeatInfo();
    }
    recordFrame(kMsgSeatState, p);
    if (!replaySilent_) {
        emit gameStateChanged();
        emit playersUpdated();
    }
}

void GameClient::assertOptionsConsistent(int askType, int seat, const QVariantList& opts) {
    // ★方案书 12.6 / B2：options 集合 ⊆ 本地 Query::legal_options(ask_type)。
    //   硬断言只在"本地公开信息足以推导"时启用，推不出的一律降级为**软 WARN**：
    //   客户端既没有 Engine（转化技额外条件、RuleMod 的 EffectCtx 口径都拿不到），
    //   也看不到别人的手牌，无脑对所有座位/所有类型断言只会制造假警
    //   （实测 8 人 50 局单客户端 116 条假 ERROR，还会被 judge.py 记成 illegal）。
    if (state_ == nullptr || !inGame_) return;
    // ① 只断言**自己**的 Ask：本地手牌镜像（selfHand_）只有自己那一份。
    //    AskPush 本就只定向下发给 decider（方案书 8.9.4 可见性表），此判断是防呆。
    if (seat != mySeat_) { softWarnUnverifiable(askType, seat); return; }
    sgs::GameState view = *state_;
    if (sgs::PlayerState* me = view.player(mySeat_)) me->hand = selfHand_;
    const sgs::Query q(view);
    const auto lo = q.legal_options(seat, static_cast<sgs::AskType>(uint16_t(askType)));
    if (!lo.applicable) {
        // ② B2 限定：CHOOSE_CARD/HERO_PICK/CHOOSE_OPTIONS/JUDGE_REPLACE… 本地推不出。
        softWarnUnverifiable(askType, seat);
        return;
    }
    std::vector<int> remote;
    for (const QVariant& v : opts) {
        const QVariantMap o = v.toMap();
        // ③ 转化技选项（viewas_skill 非空）不参与硬断言：武圣/龙胆/奇袭的额外条件
        //    由 Engine::viewas_extra_ok() 判定，本地无 Engine（见 legal_options 注释）。
        if (!o.value(QStringLiteral("viewas_skill")).toString().isEmpty()) continue;
        bool ok = false;
        if (o.contains(QStringLiteral("card"))) {
            const QVariantMap c = o.value(QStringLiteral("card")).toMap();
            const int raw = c.value(QStringLiteral("id"),
                                    c.value(QStringLiteral("raw"))).toInt(&ok);
            if (ok) remote.push_back(raw);
        }
        if (!ok && o.contains(QStringLiteral("option_id"))) {
            const int id = o.value(QStringLiteral("option_id")).toInt(&ok);
            if (ok) remote.push_back(id);
        }
    }
    if (remote.empty()) return;
    const std::set<int> localSet(lo.ids.begin(), lo.ids.end());
    for (int id : remote) {
        if (localSet.count(id) == 0) {
            // ★诊断字段（缺一不可）：本条 ERROR 有两种完全不同的成因——
            //   in_hand=0 → 客户端手牌镜像缺牌（服务端没把该牌 id 下发给 owner）；
            //   in_hand=1 → 牌在镜像里但本地合法性判定与服务端分叉（规则口径 bug）。
            //   没有这几个字段就只能靠猜（实测 62980=TAO♥8 / 123137=SHUNSHOU♠4 两次
            //   排查都卡在这里）。
            const bool in_hand = hand_contains(selfHand_, uint32_t(id));
            const sgs::PlayerState* me = view.player(mySeat_);
            fprintf(stderr,
                    "[sgs][ERROR] AskPush.options 与本地 Query 不一致：ask_seq=%llu "
                    "ask_type=%d seat=%d "
                    "option=%d 不在本地合法集合（本地 %zu 项）in_hand=%d hand_n=%zu "
                    "hp=%d/%d phase=%d\n",
                    static_cast<unsigned long long>(lastAskSeq_),
                    askType, seat, id, lo.ids.size(), in_hand ? 1 : 0,
                    selfHand_.size(),
                    me ? me->hp : -1, me ? me->max_hp : -1, phaseId_);
            jsonLog(QStringLiteral("ask_options_mismatch"),
                    {{QStringLiteral("ask_type"), askType},
                     {QStringLiteral("seat"), seat},
                     {QStringLiteral("option"), id},
                     {QStringLiteral("local_count"), int(lo.ids.size())},
                     {QStringLiteral("in_hand"), in_hand ? 1 : 0},
                     {QStringLiteral("hand_n"), int(selfHand_.size())},
                     {QStringLiteral("hp"), me ? me->hp : -1},
                     {QStringLiteral("max_hp"), me ? me->max_hp : -1},
                     {QStringLiteral("phase"), phaseId_}});
            break;
        }
    }
}

void GameClient::softWarnUnverifiable(int askType, int seat) {
    // ★软 WARN（方案书 12.6 B2）：不是错误，只是"本地无从校验"。
    //   每种 ask_type 每局只打一条——CHOOSE_CARD 一局能来几十次，逐条打会淹掉真 ERROR。
    if (askType < 0 || askType > 30) return;
    const quint32 bit = 1u << uint32_t(askType);
    if (unverifiableWarned_ & bit) return;
    unverifiableWarned_ |= bit;
    fprintf(stderr,
            "[sgs][WARN] AskPush.options 本地不可校验（软告警，非错误）：ask_type=%d seat=%d\n",
            askType, seat);
    jsonLog(QStringLiteral("ask_options_unverifiable"),
            {{QStringLiteral("ask_type"), askType},
             {QStringLiteral("seat"), seat}});
}

void GameClient::onAsk(const QByteArray& p) {
    // AskPush{1=ask_seq 2=ask_type 3=decider_seat 4=actor_seat 5=prompt
    //         6=AskOption 7=min_choose 8=max_choose 9=timeout_ms
    //         10=target_min 11=target_max 12=depth 13=hero_candidates
    //         14=self_role 15=lord_seat 16=lord_hero_id 17=hero_pick_phase
    //         （14..17 仅 HERO_PICK 填值；见 2026-11-24 官方选将流程）}
    int64_t seq = 0, atype = 0, dseat = 0, aseat = -1;
    fld_i64(p, 1, &seq); fld_i64(p, 2, &atype); fld_i64(p, 3, &dseat);
    // ★G-02：actor_seat（发起者）。响应类面板必须显示"谁对你用了什么"，
    //   主公技代打提示也要用它拼出主公座位号。
    if (!fld_i64(p, 4, &aseat)) aseat = -1;
    lastAskSeq_ = uint64_t(seq);
    lastAskType_ = int(atype);
    QVariantMap m;
    m[QStringLiteral("seq")]    = static_cast<qlonglong>(seq);
    m[QStringLiteral("type")]   = int(atype);
    m[QStringLiteral("seat")]   = int(dseat);
    m[QStringLiteral("actor")]  = int(aseat);
    m[QStringLiteral("prompt")] = fld_str(p, 5);
    int64_t v = 0;
    // ★G-01：timeout_ms。倒计时条的唯一数据源；缺省/非法值回落 15000
    //   （与 codec::AskPush::timeout_ms 的默认值一致）。
    m[QStringLiteral("timeout_ms")] = static_cast<qlonglong>(15000);
    if (fld_i64(p, 9, &v) && v > 0) m[QStringLiteral("timeout_ms")] = static_cast<qlonglong>(v);
    if (fld_i64(p, 7, &v))  m[QStringLiteral("min_choose")] = int(v);
    if (fld_i64(p, 8, &v))  m[QStringLiteral("max_choose")] = int(v);
    if (fld_i64(p, 10, &v)) m[QStringLiteral("target_min")] = int(v);
    if (fld_i64(p, 11, &v)) m[QStringLiteral("target_max")] = int(v);
    if (fld_i64(p, 12, &v)) m[QStringLiteral("depth")] = int(v);
    QVariantList opts;
    for (const QByteArray& sub : fld_all_bytes(p, 6)) {
        QVariantMap o;
        QVariantMap card;
        const QByteArray csub = fld_bytes(sub, 1);
        if (!csub.isEmpty()) {
            card = decode_card_info(csub);
            o[QStringLiteral("card")] = card;
        }
        if (fld_i64(sub, 2, &v)) o[QStringLiteral("target_seat")] = int(v);
        if (fld_i64(sub, 3, &v)) o[QStringLiteral("option_id")] = int(v);
        const QString skill = fld_str(sub, 5);
        if (!skill.isEmpty()) o[QStringLiteral("viewas_skill")] = skill;
        if (fld_i64(sub, 6, &v)) o[QStringLiteral("group_id")] = int(v);
        // ★G-09：选项可读名（英文 label）。UI 必须经 i18n.js 映射为中文，
        //   禁止直接展示。此前服务端不下发 → options 里只有裸编号，玩家盲选。
        const QString label = fld_str(sub, 7);
        if (!label.isEmpty()) o[QStringLiteral("option_label")] = label;
        // ★G-10：USE_SKILL 的可用主动技 id。
        const QString skid = fld_str(sub, 8);
        if (!skid.isEmpty()) o[QStringLiteral("skill_id")] = skid;
        opts.push_back(o);
        // ★S9：**不得**再用 AskPush.options 补全手牌镜像。
        //   该启发式（按 is_hand_choice_ask 判定）曾用于绕开"摸牌 id 不下发"，
        //   但 CHOOSE_CARD 的候选池是**目标/牌堆**的牌（过河拆桥、顺手牵羊、
        //   五谷丰登…），把别家的牌 id 塞进 selfHand_ → 手牌镜像出现"幻影牌"
        //   （实测镜像 8 张、服务端真实 4 张），本地 Query 据此算出服务端
        //   **并不存在**的合法集合（AskPush.options 假警的根源）。
        //   根治方式已在协议侧完成：摸牌事件按 owner 下发 e.cards（8.9.4），
        //   手牌镜像只由 GameStartPush/Snapshot + MoveCards 维护。
    }
    m[QStringLiteral("options")] = opts;
    assertOptionsConsistent(int(atype), int(dseat), opts);
    QVariantList heroes;
    for (const QByteArray& h : fld_all_bytes(p, 13)) heroes.push_back(QString::fromUtf8(h));
    m[QStringLiteral("hero_candidates")] = heroes;
    // ★2026-11-24 官方选将流程：HERO_PICK 携带身份 / 主公座位 / 主公已选武将 / 阶段。
    //   四个键恒齐全（缺省 255 / -1 / 空串 / 0），QML 端可直接绑定。
    int64_t hv = 0;
    m[QStringLiteral("self_role")] = 255;
    if (fld_i64(p, 14, &hv)) m[QStringLiteral("self_role")] = int(hv);
    hv = 0;
    m[QStringLiteral("lord_seat")] = -1;
    if (fld_i64(p, 15, &hv)) m[QStringLiteral("lord_seat")] = int(hv);
    m[QStringLiteral("lord_hero_id")] = fld_str(p, 16);
    hv = 0;
    m[QStringLiteral("hero_pick_phase")] = 0;
    if (fld_i64(p, 17, &hv)) m[QStringLiteral("hero_pick_phase")] = int(hv);
    currentAsk_ = m;
    recordFrame(kMsgAskPush, p);
    emit askReceived(currentAsk_);
}

// ★G-03：Ask 超时（0x1110 AskTimeoutPush{1=ask_seq}）
//   修复前本分支是 `break`：超时后面板既不禁用、currentAsk 也不清空，
//   玩家继续点会回 10021（"无待应答询问"），且倒计时条永远停在同一处。
void GameClient::onAskTimeout(const QByteArray& p) {
    // AskTimeoutPush{1=seq（对局序） 2=ask_seq（★本次超时的询问序） 3=default_answer}
    // ★易错点：field1 是**对局 seq**，不是 ask_seq。按 field1 比对会永远匹配不上，
    //   导致 currentAsk_ 不清空、面板不禁用（V2-5 必挂）。
    int64_t askSeq = 0;
    fld_i64(p, 2, &askSeq);
    const qlonglong cur = currentAsk_.toMap().value(QStringLiteral("seq")).toLongLong();
    if (cur != 0 && static_cast<qlonglong>(askSeq) != cur) return;
    currentAsk_ = QVariant();
    lastAskSeq_ = 0;
    lastAskType_ = -1;
    clearAskState();                       // ★C-06：超时同步清条
    emit askTimedOut(static_cast<quint64>(askSeq));
}

// ★C-06 / D-01：AskStatePush(0x1114) 脱敏广播（纯展示态，绝不写 state_）。
//   字段白名单（与服务端编码严格一致，禁止读取/透出任何私有信息）：
//     1=ask_seq(uint64) 2=decider_seat(int32) 3=actor_seat(int32)
//     4=ask_type(uint32) 5=timeout_ms(uint32) 6=turn_seat(int32) 7=phase_id(int32)
//   ★只填 askState_ 并 emit 两个信号：不调 state_->apply_event、不改 lastStateFp_、
//     不 recordFrame（不入录像）、不覆盖 currentAsk_（本人仍优先其 timeout_ms）。
void GameClient::onAskStatePush(const QByteArray& p) {
    // ★7 个键恒齐全：字段缺失（proto3 零值不编码）时回落 0，保证 QML 端
    //   读任意键都不为 undefined；仍严格只读 field1..7，不碰任何私有信息。
    QVariantMap s;
    int64_t v = 0;
    fld_i64(p, 1, &v); s[QStringLiteral("askSeq")]     = static_cast<qlonglong>(v); v = 0;
    fld_i64(p, 2, &v); s[QStringLiteral("deciderSeat")] = int(v); v = 0;
    fld_i64(p, 3, &v); s[QStringLiteral("actorSeat")]   = int(v); v = 0;
    fld_i64(p, 4, &v); s[QStringLiteral("askType")]     = int(v); v = 0;
    const bool hasTimeout = fld_i64(p, 5, &v);
    const qlonglong timeoutMs = v;
    s[QStringLiteral("timeoutMs")] = timeoutMs; v = 0;
    fld_i64(p, 6, &v); s[QStringLiteral("turnSeat")]    = int(v); v = 0;
    fld_i64(p, 7, &v); s[QStringLiteral("phaseId")]     = int(v);
    // ★timeout_ms == 0（含 proto3 零值不编码）视为清条
    askState_ = (!hasTimeout || timeoutMs == 0) ? QVariantMap() : s;
    emit askStateChanged();
    emit askStateReceived(askState_);
}

// ★C-06：超时 / 应答 / 回合切换同步清条（与 8.2.4 一致）。
//   仅当由非空变空时发信号，避免重复刷屏；全程不触碰 state_。
void GameClient::clearAskState() {
    if (askState_.isEmpty()) return;
    askState_ = QVariantMap();
    emit askStateChanged();
    emit askStateReceived(askState_);
}

// ★10023 陈旧应答竞态（M-5 局间真实复现）：对局结束 / 离场后必须**作废待应答询问**，
//   否则迟到的 answerAsk（AutoPlayDriver 尾拍 / 重复点击 / 超时后点击）会带旧 ask_seq
//   把 AnswerReq 发回服务端，被拒 10023（对局已结束）或 10021（无待应答询问）。
//   与 clearAskState()（C-06 展示条）分工：这里清的是应答态 currentAsk_/lastAskSeq_，
//   并按 4.5.5 红线 2 广播一次空 ask（仅由有变空时，避免重复刷屏）。
void GameClient::clearCurrentAsk() {
    const bool had = currentAsk_.isValid() && !currentAsk_.isNull();
    currentAsk_ = QVariant();
    lastAskSeq_ = 0;
    lastAskType_ = -1;
    if (had) emit askReceived(currentAsk_);
}

void GameClient::onGameOverPush(const QByteArray& p) {
    // GameOverPush{1=seq 2=winner_side 3=SeatResult}
    int64_t side = 0;
    fld_i64(p, 2, &side);
    QList<QVariantMap> results;
    for (const QByteArray& sub : fld_all_bytes(p, 3)) {
        QVariantMap r; int64_t v = 0; bool b = false;
        if (fld_i64(sub, 1, &v)) r[QStringLiteral("seat")] = int(v);
        if (fld_i64(sub, 2, &v)) r[QStringLiteral("role")] = int(v);
        if (fld_i64(sub, 3, &v)) r[QStringLiteral("score_delta")] = int(v);
        if (fld_bool(sub, 4, &b)) r[QStringLiteral("fled")] = b;
        results.push_back(r);
    }
    inGame_ = false;
    allReady_ = false;
    clearCurrentAsk();                 // ★10023：对局结束作废待应答询问（防陈旧应答竞态）
    clearAskState();                   // ★C-06：对局结束清条
    recordFrame(kMsgGameOver, p);      // 必须在 closeRecorder 之前
    closeRecorder(int(side), results);
    QVariantMap m;
    m[QStringLiteral("winner_side")] = int(side);
    QVariantList rv;
    rv.reserve(results.size());
    for (const QVariantMap& r : results) rv.push_back(QVariant(r));
    m[QStringLiteral("results")] = rv;
    jsonLog(QStringLiteral("game_over"), m);
    emit gameOver(m);
    emit gameStateChanged();
}

void GameClient::onGameLogPush(const QByteArray& p) {
    uint64_t seq = 0;
    fld_u64(p, 1, &seq);
    const QString text = fld_str(p, 2);
    chatModel_->appendBattleLog(text);
    emit gameLogReceived(seq, text);
}

void GameClient::onRoomEventPush(const QByteArray& p) {
    // RoomEventPush{1=room_id 2=evt_code 3=payload}
    int64_t rid = 0, code = 0;
    fld_i64(p, 1, &rid); fld_i64(p, 2, &code);
    const QByteArray payload = fld_bytes(p, 3);
    if (rid > 0) roomId_ = quint64(rid);
    const bool wasInRoom = inRoom_;
    switch (code) {
    case 1: {   // PlayerJoinEvt{SeatBrief seat=1, repeated same_ip_with=2}
        inRoom_ = true;
        const QVariantMap seat = decode_seat_brief(fld_bytes(payload, 1));
        if (seat.contains(QStringLiteral("seat"))) playersModel_->upsertPlayer(seat);
        // ★C-09（P0）：把 repeated same_ip_with[] 解到**具体座位**，不再只置房间级 bool。
        //   SeatCard.qml 的朱砂「同 IP」条读 players[].sameIpWith；字段缺席时自动隐藏。
        const QVariantList sameIp = fld_repeated_i64(payload, 2);
        const int joinedSeat = seat.value(QStringLiteral("seat")).toInt();
        // ★关系表与行分开维护：行可能此刻还没建出来（后入房者尤其明显），
        //   事件只负责记账，真正的贴标由每次快照应用时统一完成。
        sameIpMarks_.remove(joinedSeat);
        if (!sameIp.isEmpty()) {
            roomInfo_[QStringLiteral("is_same_ip")] = true;
            QString nums;
            for (const QVariant& v : sameIp) {
                if (!nums.isEmpty()) nums += QStringLiteral(",");
                nums += QString::number(v.toInt());
                const int peerSeat = v.toInt();
                sameIpMarks_[peerSeat] = same_ip_add(sameIpMarks_.value(peerSeat), joinedSeat);
            }
            sameIpMarks_[joinedSeat] = nums;
            QVariantMap patch;
            patch[QStringLiteral("sameIpWith")] = nums;
            playersModel_->patchSeat(joinedSeat, patch);
            for (const QVariant& v : sameIp) {
                QVariantMap peer;
                peer[QStringLiteral("sameIpWith")] = QString::number(joinedSeat);
                playersModel_->patchSeat(v.toInt(), peer);
            }
        }
        if (sameIpMarks_.isEmpty()) roomInfo_[QStringLiteral("is_same_ip")] = false;
        playerCount_ = qMax(1, playersModel_->count());
        recomputeAllReady();
        emit playersUpdated(); emit roomInfoUpdated();
        break;
    }
    case 2:     // PlayerLeaveEvt{seat=1,player_id=2}
    case 4: {   // PlayerKickedEvt{seat=1,player_id=2,reason=3}
        int64_t seat = -1; fld_i64(payload, 1, &seat);
        playersModel_->removePlayer(int(seat));
        autoKickHandledSeats_.remove(int(seat));   // ★C-14 幂等位随座位释放
        // ★C-09：同 IP 关系要跟着座位走，否则换人后会把旧标记贴到新玩家头上
        sameIpMarks_.remove(int(seat));
        for (auto it = sameIpMarks_.begin(); it != sameIpMarks_.end();) {
            it.value() = same_ip_del(it.value(), int(seat));
            if (it.value().isEmpty()) {
                it = sameIpMarks_.erase(it);
            } else {
                ++it;
            }
        }
        roomInfo_[QStringLiteral("is_same_ip")] = !sameIpMarks_.isEmpty();
        playerCount_ = playersModel_->count();
        recomputeAllReady();
        emit playersUpdated();
        // ★自己被移出收口（用户实测"被踢出后弹窗不自动关闭/房间态残留"）：
        //   case4 被踢走点对点 PlayerKickedEvt 必达本客户端；case2 自离广播
        //   理论上不含离房者本人，此处一并兜底。不收口会停在幽灵房间页。
        //   2011=PlayerKicked「您已被请离房间」（i18n 错误码表）。
        if (int(seat) == mySeat_) {
            inGame_ = false;
            resetRoomState();
            if (code == 4) {
                emit errorOccurred(2011, QStringLiteral("您已被请离房间"));
            }
        }
        break;
    }
    case 3: {   // PlayerReadyEvt{seat=1,ready=2}
        int64_t seat = -1; bool r = false;
        fld_i64(payload, 1, &seat); fld_bool(payload, 2, &r);
        QVariantMap row;
        row[QStringLiteral("seat")]  = int(seat);
        row[QStringLiteral("ready")] = r;
        // ★6.3.2 刷新纪律①：准备成功即清该座位倒计时条，不残留秒数
        row[QStringLiteral("prepareRemainingMs")] = 0;
        row[QStringLiteral("remainingMs")] = 0;
        playersModel_->upsertPlayer(row);
        recomputeAllReady();
        emit playersUpdated();
        break;
    }
    case 5: {   // OwnerChangedEvt{seat=1,player_id=2}
        int64_t seat = -1; fld_i64(payload, 1, &seat);
        const qint64 pid = playersModel_->playerAt(int(seat))
                               .value(QStringLiteral("playerId")).toLongLong();
        isOwner_ = (pid != 0 && pid == playerId()) ||
                   (mySeat_ >= 0 && int(seat) == mySeat_);
        playersModel_->setOwnerSeat(int(seat));
        roomInfo_[QStringLiteral("owner_seat")] = int(seat);
        // ★C-14：房主金冠 / 非己踢人入口 / 开始游戏按钮归属即时切换
        emit ownerChanged(int(seat), isOwner_);
        emit roomInfoUpdated();
        emit playersUpdated();
        break;
    }
    case 6: {   // SameIpMarkEvt{seat=1, repeated same_ip_with=2}
        int64_t seat = -1; fld_i64(payload, 1, &seat);
        const QVariantList sameIp = fld_repeated_i64(payload, 2);
        sameIpMarks_.remove(int(seat));
        if (!sameIp.isEmpty()) {
            roomInfo_[QStringLiteral("is_same_ip")] = true;
            QString nums;
            for (const QVariant& v : sameIp) {
                if (!nums.isEmpty()) nums += QStringLiteral(",");
                nums += QString::number(v.toInt());
                const int peerSeat = v.toInt();
                sameIpMarks_[peerSeat] = same_ip_add(sameIpMarks_.value(peerSeat), int(seat));
            }
            sameIpMarks_[int(seat)] = nums;
            QVariantMap patch;
            patch[QStringLiteral("sameIpWith")] = nums;
            playersModel_->patchSeat(int(seat), patch);
            for (const QVariant& v : sameIp) {
                QVariantMap peer;
                peer[QStringLiteral("sameIpWith")] = QString::number(seat);
                playersModel_->patchSeat(v.toInt(), peer);
            }
        }
        if (sameIpMarks_.isEmpty()) roomInfo_[QStringLiteral("is_same_ip")] = false;
        emit roomInfoUpdated(); emit playersUpdated();
        break;
    }
    case 7: {   // ConfigChangedEvt{GameConfigBrief cfg=1}
        const QByteArray cfg = fld_bytes(payload, 1);
        int64_t v = 0; bool b = false;
        if (fld_i64(cfg, 1, &v)) {
            roomInfo_[QStringLiteral("seat_count")] = int(v);
            roomInfo_[QStringLiteral("max_players")] = int(v);
            maxPlayers_ = int(v);
        }
        if (fld_i64(cfg, 2, &v)) {
            roomInfo_[QStringLiteral("play_time_sec")] = int(v);
            playTimeSec_ = int(v);
        }
        if (fld_bool(cfg, 3, &b)) roomInfo_[QStringLiteral("allow_chat")] = b;
        if (fld_bool(cfg, 4, &b)) roomInfo_[QStringLiteral("allow_spectate")] = b;
        const QString modeId = fld_str(cfg, 5);
        if (!modeId.isEmpty()) {
            roomInfo_[QStringLiteral("mode_id")] = modeId;
            modeId_ = modeId;
        }
        // ★S-12 / C-10：只增字段；空数组时 RoomInfoBar 走本地镜像降级并标注来源
        const QVariantList hp = fld_repeated_str(cfg, 6);
        const QVariantList cp = fld_repeated_str(cfg, 7);
        if (!hp.isEmpty()) roomInfo_[QStringLiteral("hero_packs")] = hp;
        if (!cp.isEmpty()) roomInfo_[QStringLiteral("card_packs")] = cp;
        recomputeAllReady();
        emit roomInfoUpdated(); emit playersUpdated();
        break;
    }
    case 8:     // AskLeave（三段式①：推给目标玩家）
    case 9: {   // KickSuggest（三段式②：推给房主）
        int64_t seat = -1;
        bool autoAction = false;
        fld_i64(payload, 1, &seat);
        fld_bool(payload, 4, &autoAction);    // ★S-19 / C-14：AntiSquatEvt.auto_action
        if (code == 8) {
            emit askLeaveReceived(int(seat), autoAction);
            // ★2026-11-16 用户红线：防占位移出**恒自动离场**，绝不弹确认框
            //   （"倒计时满后踢出房间，应该直接踢出，然后给个提示就行"）。
            //   autoAction 仅作历史兼容参数透传，真假都自离。
            //   框架自动转移房主并广播 OwnerChanged，房间保持 PREPARING、不解散。
            leaveRoom();
        } else {
            emit kickSuggestReceived(int(seat), autoAction);
            // 兜底：房主客户端自动回 0x104E（caller 合法），带幂等去重复广播只踢一次。
            if (autoAction && isOwner_ && !autoKickHandledSeats_.contains(int(seat))) {
                autoKickHandledSeats_.insert(int(seat));
                kickPlayer(int(seat));
            }
        }
        break;
    }
    case 11:    // ★S-14 / C-12：RoomTimerPush 复用 0x1048（evt=11）
        onRoomTimerPush(payload);
        break;
    case 10:    // RoomDismissEvt{room_id=1, reason=2}
        inGame_ = false;
        stopRoomTimerClock();
        playersModel_->clearSeatTimers();
        roomTimer_.clear();
        emit roomTimerUpdated();
        resetRoomState();
        emit roomDismissed();
        emit gameStateChanged();
        break;
    default:
        break;
    }
    if (inRoom_ && !wasInRoom) emit roomStateChanged();
    emit roomEvent(int(code));
}

void GameClient::onRoomTimerPush(const QByteArray& payload) {
    // ★S-14 / C-12：RoomTimerEvt{1=kind 2=seat 3=player_id 4=remaining_ms
    //                5=total_ms 6=action 7=seq}，复用 0x1048 evt=11。
    // 全部是**相对剩余毫秒**，QML 用本地单调钟续算，不做跨进程时钟对齐。
    int64_t seat = -1, remaining = 0, total = 0;
    uint64_t seq = 0;
    const QString kind   = fld_str(payload, 1);
    fld_i64(payload, 2, &seat);
    fld_i64(payload, 4, &remaining);
    fld_i64(payload, 5, &total);
    fld_u64(payload, 7, &seq);
    const QString action = fld_str(payload, 6);

    QVariantMap t;
    t[QStringLiteral("kind")]        = kind;
    t[QStringLiteral("seat")]        = int(seat);
    t[QStringLiteral("remainingMs")] = int(remaining);
    t[QStringLiteral("totalMs")]     = int(total);
    t[QStringLiteral("action")]      = action;
    t[QStringLiteral("seq")]         = QVariant::fromValue<qulonglong>(seq);
    roomTimer_ = t;

    if (seat >= 0) {
        QVariantMap patch;
        patch[QStringLiteral("prepareRemainingMs")] = int(remaining);
        patch[QStringLiteral("prepareTotalMs")]     = int(total);
        patch[QStringLiteral("remainingMs")]        = int(remaining);
        patch[QStringLiteral("totalMs")]            = int(total);
        // ★契约扩项④（2026-11-16）：座位行必须带上倒计时的**种类**。
        //   对局内只有 kind="offline"（掉线宽限），而等待房同一时刻只会有一个
        //   计时条；QML 侧若只读 remainingMs，无法区分「未准备 120s」与「重连宽限」，
        //   就会在对局里把秒数贴到错误语义上。这里原样透出服务端 kind（不翻译）。
        patch[QStringLiteral("timerKind")]          = kind;
        // ★只更新已有座位，绝不插入新行（空位不能被倒计时条误占位）
        playersModel_->patchSeat(int(seat), patch);
    }
    // ★每条新推送都重设锚点 → 自动校正本地续算的累计误差（6.3.2 纪律⑤）；
    //   remaining_ms=0 是服务端的"清条"指令，停钟且清空全部条。
    if (remaining > 0) {
        startRoomTimerClock(int(seat), remaining, int(total), kind);
    } else {
        stopRoomTimerClock();
        playersModel_->clearSeatTimers();
    }
    emit roomTimerUpdated();
    emit roomTimerReceived(t);
    emit playersUpdated();
}

void GameClient::startRoomTimerClock(int seat, qint64 remainingMs, int totalMs,
                                    const QString& kind) {
    roomTimerAnchorMs_ = remainingMs;
    roomTimerAnchorSeat_ = seat;
    roomTimerAnchorTotalMs_ = totalMs;
    roomTimerAnchorKind_ = kind;
    roomTimerClock_.start();   // ★单调钟：系统时钟回拨/改时区都不影响倒数
    if (roomTimerTick_ != nullptr) roomTimerTick_->start();
}

void GameClient::stopRoomTimerClock() {
    roomTimerAnchorMs_ = 0;
    roomTimerAnchorSeat_ = -1;
    roomTimerAnchorTotalMs_ = 0;
    roomTimerAnchorKind_.clear();
    if (roomTimerTick_ != nullptr) roomTimerTick_->stop();
    roomTimerClock_.invalidate();
}

void GameClient::onRoomTimerClockTick() {
    if (roomTimerAnchorMs_ <= 0 || !roomTimerClock_.isValid()) {
        stopRoomTimerClock();
        return;
    }
    const qint64 left = roomTimerAnchorMs_ - roomTimerClock_.elapsed();
    const int shown = int(left > 0 ? left : 0);
    // ★只改展示态（roomTimer_ 与 players[].remainingMs），绝不改业务态、
    //   绝不 emit roomTimerReceived（那是"收到一条新推送"的语义，续算不是新推送）。
    roomTimer_[QStringLiteral("remainingMs")] = shown;
    if (roomTimerAnchorSeat_ >= 0) {
        QVariantMap patch;
        patch[QStringLiteral("prepareRemainingMs")] = shown;
        patch[QStringLiteral("remainingMs")]        = shown;
        playersModel_->patchSeat(roomTimerAnchorSeat_, patch);
    }
    emit roomTimerUpdated();
    emit playersUpdated();
    if (shown == 0) stopRoomTimerClock();   // 归零即停，不显负数、不编造秒数
}

void GameClient::onPveEventPush(const QByteArray& p) {
    // PveEventPush{1=session_id 2=evt_code 3=payload}
    uint64_t sid = 0; int64_t code = 0;
    fld_u64(p, 1, &sid);
    if (!fld_i64(p, 2, &code)) return;
    if (sid != 0) sessionId_ = sid;
    if (code == 1) {                       // SessionStart
        pveEndNotified_ = false;           // ★#191：新会话重置单发去重闩
        emit pveSessionStarted();
    } else if (code == 2) {                // SessionEndEvt{1=session_id 2=result}
        // ★G-15：payload 里的 result 此前完全未解析 → 结算页拿不到 PVE 结果，
        //   只能靠 gameOver 推断，PVE 与竞技场结算分支无法区分。
        // SessionEndEvt 在 PveEventPush 的 **payload（field3）** 里，
        // 其自身 field2 才是 result（直接对整帧取 field3 会拿到原始 bytes，拿不到值）。
        int64_t result = 0;
        const QByteArray endPayload = fld_bytes(p, 3);
        fld_i64(endPayload, 2, &result);
        inGame_ = false;
        clearCurrentAsk();             // ★10023：会话结束作废待应答询问
        lastPveResult_ = int(result);
        emit gameStateChanged();
    } else if (code == 3) {                // Dismiss → 重建触发点
        // ★#191（2026-11-16）：Dismiss = 服务端 pve_finish_session 已销毁会话
        //   （四步收尾第②步推送，**先于** PveLeaveRsp 到达）。此处必须与
        //   onPveLeaveRsp 成功分支同口径清房间残留态——否则「返回大厅」窗口期
        //   路由仍落 PAGES.room（PVE 无等待页）。
        resetRoomState();
        sessionId_ = 0;
        clearCurrentAsk();             // ★10023：会话销毁作废待应答询问
        if (!pveEndNotified_) {        // ★单发去重：PveLeaveRsp 是同一次结束的第二条通知
            pveEndNotified_ = true;
            emit pveSessionEnded();
        }
        emit gameStateChanged();
    }
}

// ============================ 响应/推送处理 ============================

// ★4.5.2 流程 2：昵称失败码 → 安全文案。
//   10003 违规：**不回显原词**（返回空串，由 QML 给固定中文）；
//   10005 冷却：把剩余秒数（ms epoch 差）放进 msg，由 QML 拼「剩余 N 秒」；
//   其余码（10004 占用 / 10006 已有昵称 / 10007 尚无昵称）：msg 留空，
//   由 QML 按码给固定中文。★绝不能把回执里的 nickname 原样透给 UI。
static QString nicknameFailMsg(const QByteArray& p, int64_t code) {
    if (code == 10005) {
        int64_t cooldownEnd = 0;
        fld_i64(p, 5, &cooldownEnd);
        if (cooldownEnd > 0) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 remain = (cooldownEnd - now + 999) / 1000;   // 向上取整到秒
            return QString::number(remain > 0 ? remain : 0);
        }
    }
    return QString();
}

void GameClient::onCreateNicknameRsp(const QByteArray& p) {
    // CreateNicknameRsp{1=req_id 2=code 3=nickname 4=rule 5=cooldown_end}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    const QString nick = fld_str(p, 3);
    if (code != 0) {
        // ★4.5.2 流程 2：10003 违规**不回显原词** —— 失败回执的 nickname 绝不能进 UI。
        //   10005 冷却把剩余秒数放进 msg（由 QML 拼「剩余 N 秒」）；其余码 msg 留空，
        //   由 QML 按码给固定中文（10004 占用 / 10006 已有昵称 / 10007 尚无昵称）。
        const QString safeMsg = nicknameFailMsg(p, code);
        emit errorOccurred(int(code), safeMsg);
        emit nicknameCreated(false, int(code), safeMsg);
        return;
    }
    myNickname_ = nick;
    if (!selfProfileLoaded_) { selfProfileLoaded_ = true; emit selfProfileLoadedChanged(); }
    emit selfInfoUpdated();
    emit nicknameCreated(true, 0, nick);
}
void GameClient::onQueryProfileRsp(const QByteArray& p) {
    // QueryProfileRsp{1=req_id 2=code 3=player_id 4=nickname 5=score 6=stats 7=cooldown_end}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    if (code != 0) {
        const QString msg = fld_str(p, 4);
        emit errorOccurred(int(code), msg);
        emit profileReceived(false, int(code), QVariantMap());
        return;
    }
    QVariantMap m; int64_t v = 0;
    if (fld_i64(p, 3, &v)) m[QStringLiteral("player_id")] = static_cast<qlonglong>(v);
    m[QStringLiteral("nickname")] = fld_str(p, 4);
    if (fld_i64(p, 5, &v)) m[QStringLiteral("score")] = static_cast<qlonglong>(v);
    if (fld_i64(p, 7, &v)) m[QStringLiteral("cooldown_end")] = static_cast<qlonglong>(v);
    const qint64 pid = m.value(QStringLiteral("player_id")).toLongLong();
    if (pid == playerId() || pid == 0) {
        myNickname_ = m.value(QStringLiteral("nickname")).toString();
        myScore_ = int(m.value(QStringLiteral("score")).toLongLong());
        // ★S10 昵称早判修复：本人资料回执到达——无昵称强制流程自此才可判定。
        if (!selfProfileLoaded_) { selfProfileLoaded_ = true; emit selfProfileLoadedChanged(); }
        emit selfInfoUpdated();
    }
    emit profileReceived(true, 0, m);
}
void GameClient::onChangeNicknameRsp(const QByteArray& p) {
    // ChangeNicknameRsp{1=req_id 2=code 3=nickname 4=rule 5=cooldown_end}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    const QString nick = fld_str(p, 3);
    if (code != 0) {
        // ★同 onCreateNicknameRsp：不回显原词；10005 带剩余秒数（4.5.2 流程 2）。
        const QString safeMsg = nicknameFailMsg(p, code);
        emit errorOccurred(int(code), safeMsg);
        emit nicknameChanged(false, int(code), safeMsg);
        return;
    }
    myNickname_ = nick;
    if (!selfProfileLoaded_) { selfProfileLoaded_ = true; emit selfProfileLoadedChanged(); }
    emit selfInfoUpdated();
    emit nicknameChanged(true, 0, nick);
}
void GameClient::onAnnouncementListRsp(const QByteArray& p) {
    // AnnouncementListRsp{1=req_id 2=code 3=revision 4=Announcement}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    if (code != 0) {
        emit errorOccurred(int(code), QStringLiteral("announcement_list failed"));
        emit announcementListReceived(false, int(code), QVariantList());
        return;
    }
    QVariantList items; int64_t v = 0;
    for (const QByteArray& sub : fld_all_bytes(p, 4)) {
        QVariantMap a;
        if (fld_i64(sub, 1, &v)) a[QStringLiteral("id")] = int(v);
        a[QStringLiteral("title")]   = fld_str(sub, 2);
        a[QStringLiteral("content")] = fld_str(sub, 3);
        if (fld_i64(sub, 4, &v)) a[QStringLiteral("publish_at")] = static_cast<qlonglong>(v);
        items.push_back(a);
    }
    announcements_ = items;
    emit announcementsUpdated();
    emit announcementListReceived(true, 0, items);
}
void GameClient::onGetModeInfoRsp(const QByteArray& p) {
    // GetModeInfoRsp{1=req_id 2=code 3=ModeInfo}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    if (code != 0) {
        emit errorOccurred(int(code), QStringLiteral("get_mode_info failed"));
        emit modeInfoReceived(false, int(code), QVariantList());
        return;
    }
    QVariantList modes; int64_t v = 0;
    for (const QByteArray& sub : fld_all_bytes(p, 3)) {
        QVariantMap m;
        m[QStringLiteral("mode_id")]      = fld_str(sub, 1);
        m[QStringLiteral("display_name")] = fld_str(sub, 2);
        if (fld_i64(sub, 3, &v)) m[QStringLiteral("min_seats")] = int(v);
        if (fld_i64(sub, 4, &v)) m[QStringLiteral("max_seats")] = int(v);
        const QByteArray cfg = fld_bytes(sub, 5);
        if (!cfg.isEmpty()) {
            QVariantMap c;
            if (fld_i64(cfg, 1, &v)) c[QStringLiteral("seat_count")] = int(v);
            if (fld_i64(cfg, 2, &v)) c[QStringLiteral("play_time_sec")] = int(v);
            c[QStringLiteral("mode_id")] = fld_str(cfg, 5);
            // ★S-12 / C-10：GameConfigBrief field6/7 = 武将包 / 卡牌包清单。
            //   只增字段，服务端未下发时为空数组，UI 按本地规则镜像降级并标注来源。
            c[QStringLiteral("hero_packs")] = fld_repeated_str(cfg, 6);
            c[QStringLiteral("card_packs")] = fld_repeated_str(cfg, 7);
            m[QStringLiteral("default_cfg")] = c;
        }
        modes.push_back(m);
    }
    emit modeInfoReceived(true, 0, modes);
}
void GameClient::onQueryRoomRsp(const QByteArray& p) {
    // QueryRoomRsp{1=req_id 2=code 3=room_id 4=mode_id 5=owner_seat 6=state
    //              7=in_game 8=GameConfigBrief 9=SeatBrief}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    if (code != 0) {
        emit errorOccurred(int(code), QStringLiteral("query_room failed"));
        emit roomQueried(false, int(code), QVariantMap());
        return;
    }
    int64_t v = 0; bool b = false; uint64_t rid = 0;
    fld_u64(p, 3, &rid);
    QVariantMap m;
    m[QStringLiteral("room_id")] = QVariant::fromValue<qulonglong>(rid);
    m[QStringLiteral("mode_id")] = fld_str(p, 4);
    if (fld_i64(p, 5, &v)) m[QStringLiteral("owner_seat")] = int(v);
    if (fld_i64(p, 6, &v)) m[QStringLiteral("state")] = int(v);
    m[QStringLiteral("in_game")] = false;
    if (fld_bool(p, 7, &b)) m[QStringLiteral("in_game")] = b;

    int seatCount = 0, playTime = 0;
    bool allowChat = false, allowSpectate = false;
    const QByteArray cfg = fld_bytes(p, 8);
    if (!cfg.isEmpty()) {
        if (fld_i64(cfg, 1, &v)) seatCount = int(v);
        if (fld_i64(cfg, 2, &v)) playTime = int(v);
        if (fld_bool(cfg, 3, &b)) allowChat = b;
        if (fld_bool(cfg, 4, &b)) allowSpectate = b;
        const QString modeId = fld_str(cfg, 5);
        if (!modeId.isEmpty()) m[QStringLiteral("mode_id")] = modeId;
        // ★S-12 / C-10：包清单随 QueryRoomRsp.cfg 下发；空数组时 UI 走本地镜像降级。
        m[QStringLiteral("hero_packs")] = fld_repeated_str(cfg, 6);
        m[QStringLiteral("card_packs")] = fld_repeated_str(cfg, 7);
    }
    m[QStringLiteral("seat_count")]    = seatCount;
    m[QStringLiteral("max_players")]   = seatCount;
    m[QStringLiteral("play_time_sec")] = playTime;
    m[QStringLiteral("allow_chat")]     = allowChat;
    m[QStringLiteral("allow_spectate")] = allowSpectate;

    QVariantList seats;
    int selfSeat = -1;
    const qint64 selfPid = playerId();
    // ★C-09（M6-9 真机抓到）：SeatBrief 只带 seat/playerId/nick/isAi/ready，**不带
    //   same_ip_with**，而全量快照会整表重建 playersModel_。同 IP 角标是增量事件
    //   （0x1048 evt=1/6）获得的事实，快照没带 =「本轮未变更」而不是「已清除」，
    //   所以在这里按座位把 sameIpMarks_ 重新贴回；关系表由事件维护、离房/换人时清理。
    for (const QByteArray& sub : fld_all_bytes(p, 9)) {
        QVariantMap s = decode_seat_brief(sub);
        const int seatNo = s.value(QStringLiteral("seat")).toInt();
        if (s.value(QStringLiteral("sameIpWith")).toString().isEmpty()) {
            auto mit = sameIpMarks_.constFind(seatNo);
            if (mit != sameIpMarks_.constEnd())
                s[QStringLiteral("sameIpWith")] = mit.value();
        }
        if (!s.value(QStringLiteral("sameIpWith")).toString().isEmpty())
            m[QStringLiteral("is_same_ip")] = true;
        seats.push_back(s);
        if (selfPid != 0 && s.value(QStringLiteral("playerId")).toLongLong() == selfPid)
            selfSeat = seatNo;
    }
    m[QStringLiteral("seats")] = seats;

    // 只有"查询的就是当前房间"时才回写业务状态；大厅预览仅走 roomQueried。
    if (inRoom_ && quint64(rid) == roomId_) {
        roomInfo_ = m;
        maxPlayers_ = seatCount;
        if (playTime > 0) playTimeSec_ = playTime;
        playerCount_ = seats.size();
        if (selfSeat >= 0) {
            mySeat_ = selfSeat;
            playersModel_->setSelfSeat(selfSeat);
            emit selfSeatUpdated();
        }
        const int ownerSeat = m.value(QStringLiteral("owner_seat")).toInt();
        isOwner_ = (selfSeat >= 0 && ownerSeat == selfSeat);
        playersModel_->setOwnerSeat(ownerSeat);
        playersModel_->setPlayers(seats);
        rebuildRoomInfoDefaults();
        recomputeAllReady();
        emit roomInfoUpdated();
        emit playersUpdated();
        // ★C-11：queryRoom 回包是「服务端真实值」唯一权威通道，在此决定是否需要
        //   补发一次 0x1046；S-13 已让建房参数一次生效时自动跳过补发（方案书 2170）。
        maybeApplyCreateConfig();
    }
    emit roomQueried(true, 0, m);
}

void GameClient::maybeApplyCreateConfig() {
    if (pendingCreateApply_.isEmpty() || !inRoom_) return;
    const int  wantTime = pendingCreateApply_.value(QStringLiteral("play_time_sec")).toInt();
    const bool wantChat = pendingCreateApply_.value(QStringLiteral("allow_chat")).toBool();
    const bool wantSpec = pendingCreateApply_.value(QStringLiteral("allow_spectate")).toBool();
    const int  gotTime  = roomInfo_.value(QStringLiteral("play_time_sec")).toInt();
    const bool gotChat  = roomInfo_.value(QStringLiteral("allow_chat")).toBool();
    const bool gotSpec  = roomInfo_.value(QStringLiteral("allow_spectate")).toBool();
    if (gotTime == wantTime && gotChat == wantChat && gotSpec == wantSpec) {
        // S-13 已生效 → C-11 补发停用，避免重复写配置。
        pendingCreateApply_.clear();
        createConfigApplied_ = false;
        emit roomInfoUpdated();
        return;
    }
    if (createConfigApplied_) {
        // 已补发过仍不一致：保留服务端真实值，给中文提示，不再重试、不冒充生效。
        pendingCreateApply_.clear();
        createConfigApplied_ = false;
        emit errorOccurred(-1, QStringLiteral("建房参数未全部生效，已保留服务端当前设置"));
        emit roomInfoUpdated();
        return;
    }
    QVariantMap patch;
    patch[QStringLiteral("seat_count")]     = 0;   // 0=不改，避免系统锁定键回 10001
    patch[QStringLiteral("play_time_sec")]  = wantTime;
    patch[QStringLiteral("allow_chat")]     = wantChat;
    patch[QStringLiteral("allow_spectate")] = wantSpec;
    createConfigApplied_ = true;
    updateRoomConfig(patch);   // 成功后 onUpdateConfigRsp → queryRoom() 取回真实值
}
void GameClient::onStartGameRsp(const QByteArray& p) {
    // SGSStartGameRsp{1=req_id 2=code 3=reason}
    int64_t code = 0;
    if (!fld_i64(p, 2, &code)) return;
    if (code != 0) emit errorOccurred(int(code), fld_str(p, 3));
}
void GameClient::onUpdateConfigRsp(const QByteArray& p) {
    int64_t code = 0;
    fld_i64(p, 2, &code);
    const QString reason = fld_str(p, 3);
    if (code != 0) {
        // 10001=系统锁定键（如 seat_count）、10002=参数越界（附 min/max）
        emit errorOccurred(int(code), reason.isEmpty()
                           ? QStringLiteral("房间配置修改失败（10001 系统锁定 / 10002 参数越界）")
                           : reason);
        emit roomConfigUpdated(false, int(code), reason);
        return;
    }
    emit roomConfigUpdated(true, 0, reason);
    // ★6.3.1 刷新纪律①：回执成功立即以服务端真实值刷新整条 RoomInfoBar，
    //   不等下一次进房，也不用客户端乐观值冒充生效。
    if (inRoom_ && roomId_ != 0) queryRoom(roomId_);
}
void GameClient::onDebugEndGameRsp(const QByteArray& p) {
    int64_t code = 0;
    fld_i64(p, 2, &code);
    const QString reason = fld_str(p, 3);
    if (code != 0) emit errorOccurred(int(code), reason);
    emit debugGameEnded(code == 0, int(code), reason);
}
void GameClient::onKickPlayerRsp(const QByteArray& p) {
    int64_t code = 0;
    fld_i64(p, 2, &code);
    const QString reason = fld_str(p, 3);
    if (code != 0) emit errorOccurred(int(code), reason);
    emit playerKicked(code == 0, int(code), reason);
}
void GameClient::onPveCreateRsp(const QByteArray& p) {
    // PveCreateRsp{1=req_id 2=code 3=session_id 4=seats 5=reason}
    int64_t code = 0; uint64_t sid = 0;
    fld_i64(p, 2, &code); fld_u64(p, 3, &sid);
    if (code != 0) { emit errorOccurred(int(code), fld_str(p, 5)); return; }
    // ★S-16：回显实际生效配置（field 6–9）。旧服务端不带这些字段 → 空值，
    //   UI 按"未回显"处理（不拿空值覆盖用户本地设置）。
    {
        QVariantMap echo;
        const QVariantList hp = fld_repeated_str(p, 6);
        const QVariantList cp = fld_repeated_str(p, 7);
        const QVariantList bh = fld_repeated_str(p, 8);
        const QString pf = fld_str(p, 9);
        if (!hp.isEmpty()) echo[QStringLiteral("heroPacks")] = hp;
        if (!cp.isEmpty()) echo[QStringLiteral("cardPacks")] = cp;
        if (!bh.isEmpty() || !hp.isEmpty()) echo[QStringLiteral("bannedHeroes")] = bh;
        if (!pf.isEmpty()) echo[QStringLiteral("preferredHero")] = pf;
        echo[QStringLiteral("echoed")] = !echo.isEmpty();
        pveEcho_ = echo;
        emit pveConfigEchoed();
    }
    sessionId_ = sid;
    pveEndNotified_ = false;           // ★#191：新会话重置单发去重闩
    emit pveSessionStarted();
}
void GameClient::onPveLeaveRsp(const QByteArray& p) {
    // PveLeaveRsp{1=req_id 2=code 3=reason}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    if (code != 0) { emit errorOccurred(int(code), fld_str(p, 3)); return; }
    // ★#191（2026-11-16）：PVE 离场必须清**房间残留态**。applyStart 对 PVE 也置过
    //   inRoom_=true（PVE 不建框架房间，GameStartPush 照置），此前只清 inGame_/sessionId_，
    //   路由 resolve() 会因 inRoom=true 落 PAGES.room——「返回大厅」落进 PVE 根本
    //   不存在的房间等待页，点「准备」报「不在房间中」。对齐 Mock leavePveSession()
    //   →leaveRoom() 全清口径（resetRoomState 清 inRoom_/mySeat_/playersModel_ 等全套）。
    resetRoomState();
    sessionId_ = 0;
    clearCurrentAsk();                 // ★10023/V5-16b：离场作废待应答询问（resetRoomState 内亦调，此处幂等保留判据点）
    if (!pveEndNotified_) {            // ★#191 单发去重：Dismiss（0x104C code=3）若已发过则不重发
        pveEndNotified_ = true;
        emit pveSessionEnded();
    }
    emit gameStateChanged();
}
void GameClient::onLeaderboardQueryRsp(const QByteArray& p) {
    // LeaderboardQueryRsp{1=req_id 2=code 3=etag 4=top 5=self 6=surrounding}
    int64_t code = 0; uint64_t etag = 0;
    fld_i64(p, 2, &code);
    if (code != 0) {
        emit errorOccurred(int(code), QStringLiteral("leaderboard_query failed"));
        emit leaderboardReceived(false, int(code), QVariantMap());
        return;
    }
    fld_u64(p, 3, &etag);
    QVariantMap board;
    board[QStringLiteral("etag")] = QVariant::fromValue<qulonglong>(etag);
    auto parseEntry = [](const QByteArray& sub) {
        QVariantMap e; int64_t v = 0;
        if (fld_i64(sub, 1, &v)) e[QStringLiteral("rank")] = int(v);
        if (fld_i64(sub, 2, &v)) e[QStringLiteral("player_id")] = static_cast<qlonglong>(v);
        e[QStringLiteral("nickname")] = fld_str(sub, 3);
        if (fld_i64(sub, 4, &v)) e[QStringLiteral("score")] = static_cast<qlonglong>(v);
        return e;
    };
    QVariantList top, around;
    for (const QByteArray& sub : fld_all_bytes(p, 4)) top.push_back(parseEntry(sub));
    for (const QByteArray& sub : fld_all_bytes(p, 6)) around.push_back(parseEntry(sub));
    const QByteArray self = fld_bytes(p, 5);
    board[QStringLiteral("top")] = top;
    board[QStringLiteral("surrounding")] = around;
    if (!self.isEmpty()) board[QStringLiteral("self")] = parseEntry(self);
    // 本地切片（协议无 offset/count；name 当前只有 rank 榜）
    QVariantList view;
    const int begin = qMin(leaderboardOffset_, top.size());
    const int end = leaderboardCount_ > 0 ? qMin(begin + leaderboardCount_, top.size())
                                          : top.size();
    for (int i = begin; i < end; ++i) view.push_back(top.at(i));
    if (!top.isEmpty()) leaderboardModel_->setItems(view);
    emit leaderboardUpdated();
    emit leaderboardReceived(true, 0, board);
}
void GameClient::onSetTrusteeRsp(const QByteArray& p) {
    // SetTrusteeRsp{1=req_id 2=code 3=trustee 4=reason}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    bool tr = false; fld_bool(p, 3, &tr);
    const QString reason = fld_str(p, 4);
    if (code != 0) emit errorOccurred(int(code), reason);
    emit trusteeChanged(code == 0, int(code), tr, reason);
}
void GameClient::onRequestSnapshotRsp(const QByteArray& p) {
    int64_t code = 0;
    if (!fld_i64(p, 2, &code)) return;
    if (code != 0) emit errorOccurred(int(code), fld_str(p, 3));
}
void GameClient::onDebugSetHeroRsp(const QByteArray& p) {
    int64_t code = 0;
    if (!fld_i64(p, 2, &code)) return;
    const QString reason = fld_str(p, 3);
    if (code != 0) emit errorOccurred(int(code), reason);
}
void GameClient::onDebugSetSeedRsp(const QByteArray& p) {
    int64_t code = 0;
    if (!fld_i64(p, 2, &code)) return;
    const QString reason = fld_str(p, 3);
    if (code != 0) emit errorOccurred(int(code), reason);
}
void GameClient::onDevPingRsp(const QByteArray& p) {
    emit devPongReceived(QString::fromUtf8(p));
}
void GameClient::onAnswerRsp(const QByteArray& p) {
    // AnswerRsp{1=code 2=ask_seq 3=reason} —— 10021 必须显式暴露
    int64_t code = 0;
    if (!fld_i64(p, 1, &code)) return;
    lastAnswerCode_ = QString::number(code);
    if (code == 0) {
        // ★C-06：应答成功即结束本次 Ask，同步清他人倒计时条；
        //   失败分支不改状态，由 EVT_ASK_ANSWERED(19) / AskTimeoutPush 兜底。
        clearAskState();
    } else {
        int64_t rseq = 0; fld_i64(p, 2, &rseq);
        emit errorOccurred(int(code),
            QStringLiteral("answer rejected: %1 (ask_type=%2 ask_seq=%3 rsp_seq=%4)")
                .arg(fld_str(p, 3)).arg(lastAskType_).arg(qlonglong(lastAskSeq_))
                .arg(qlonglong(rseq)));
    }
}
void GameClient::onAnnouncementChangedPush(const QByteArray& p) {
    // AnnouncementChangedPush{1=revision 2=enabled_count}
    uint64_t rev = 0; int64_t n = 0;
    fld_u64(p, 1, &rev); fld_i64(p, 2, &n);
    emit announcementChanged(quint32(rev), int(n));
    if (loggedIn_) refreshAnnouncements();
}
void GameClient::onBannerPush(const QByteArray& p) {
    // BannerPush{1=banner_id 2=text 3=duration_ms 4=repeat 5=speed_px_s}
    // ★服务端定时下发的一次全局横幅；与 0x1020 公告列表互不影响。
    uint64_t id = 0; int64_t dur = 0; int64_t rep = 0; int64_t spd = 0;
    fld_u64(p, 1, &id);
    (void)id;   // banner_id 仅用于服务端去重，客户端以"收到即新通知"为准
    const QString text = fld_str(p, 2);
    fld_i64(p, 3, &dur); fld_i64(p, 4, &rep); fld_i64(p, 5, &spd);
    applyBannerPush(text, int(rep), int(spd), int(dur));
}
void GameClient::applyBannerPush(const QString& text, int repeat, int speed,
                                 int durationMs) {
    if (bannerClearTimer_) bannerClearTimer_->stop();
    bannerSeq_ += 1;
    bannerText_ = text;
    bannerRepeat_ = repeat;
    bannerSpeed_ = speed;
    // duration_ms 是"到点必须消失"的兜底：与滚动轮数取先到者
    if (!text.isEmpty() && durationMs > 0) bannerClearTimer_->start(durationMs);
    emit bannerChanged();
}
void GameClient::onLeaderboardRefreshedPush(const QByteArray& p) {
    // LeaderboardRefreshedPush{1=etag 2=board_name 3=entry_count 4=refreshed_at}
    uint64_t etag = 0; int64_t v = 0;
    QVariantMap m;
    fld_u64(p, 1, &etag);
    m[QStringLiteral("etag")] = QVariant::fromValue<qulonglong>(etag);
    m[QStringLiteral("board_name")] = fld_str(p, 2);
    if (fld_i64(p, 3, &v)) m[QStringLiteral("entry_count")] = int(v);
    if (fld_i64(p, 4, &v)) m[QStringLiteral("refreshed_at")] = static_cast<qlonglong>(v);
    emit leaderboardRefreshed(m);
}
void GameClient::onArenaEnqueueRsp(const QByteArray& p) {
    // ArenaEnqueueRsp{1=req_id 2=code 3=reason}
    int64_t code = 0;
    fld_i64(p, 2, &code);
    if (code != 0) {
        inMatch_ = false; matchWaitSec_ = 0;
        if (matchTimer_ != nullptr) matchTimer_->stop();
        emit matchStateChanged();
        emit errorOccurred(int(code), fld_str(p, 3));
    }
}
void GameClient::onArenaQueuePush(const QByteArray& p) {
    // ArenaQueuePush{1=queue_size 2=waited_sec 3=current_window}
    int64_t waited = 0;
    fld_i64(p, 2, &waited);
    if (inMatch_) matchWaitSec_ = int(waited);
    emit matchStateChanged();
}
void GameClient::onArenaMatchFoundPush(const QByteArray& p) {
    // ArenaMatchFoundPush{1=room_id 2=seat_count}
    int64_t rid = 0, seats = 0;
    fld_i64(p, 1, &rid); fld_i64(p, 2, &seats);
    inMatch_ = false; matchWaitSec_ = 0;
    if (matchTimer_ != nullptr) matchTimer_->stop();
    if (rid > 0) {
        roomId_ = quint64(rid);
        const bool wasInRoom = inRoom_;
        inRoom_ = true;
        if (seats > 0) {
            maxPlayers_ = int(seats);
            roomInfo_[QStringLiteral("seat_count")] = int(seats);
            roomInfo_[QStringLiteral("max_players")] = int(seats);
        }
        rebuildRoomInfoDefaults();
        emit roomInfoUpdated();
        if (!wasInRoom) emit roomStateChanged();
    }
    emit matchStateChanged();
}
void GameClient::onArenaNotifyPush(const QByteArray& p) {
    // ArenaNotifyPush{1=code 2=message}
    int64_t code = 0;
    fld_i64(p, 1, &code);
    const QString msg = fld_str(p, 2);
    // 1/2/3/4 = 框架 onMatchCanceled reason；10010+ = 业务拒绝码
    if (inMatch_ && (code <= 4 || code >= 10000)) {
        inMatch_ = false; matchWaitSec_ = 0;
        if (matchTimer_ != nullptr) matchTimer_->stop();
        emit matchStateChanged();
    }
    emit arenaNotify(int(code), msg);
}

// ============================================================
// ★G-07：本地规则数据加载（**两个 app 共用同一份实现**）
//
// 原状：load_hero_db / load_card_db 只在 apps/sgs_headless/main.cpp 里调用，
//   GUI 进程（sgs_qt）从不加载 → 界面里牌名、花色、武将中文名**全为空**。
//
// 查找顺序（首个命中生效）：
//   1) dataDir 参数（显式指定）
//   2) 每文件专用环境变量 SGS_CARD_DB / SGS_HERO_DB
//   3) 编译期源码树路径宏 SGS_CARD_DB_PATH / SGS_HERO_DB_PATH
//   4) 通用目录环境变量 SGS_DATA_DIR
//   5) 可执行文件周边（data/、../data/、../share/sanguosha/data/、../sgs_core/data/…）
//      ★安装根 = 运行时根、程序在 bin/ 下（总体方案书 2.6.5），
//        五个规则 JSON 落在 <安装根>/share/sanguosha/data/，
//        故 exeDir/../share/sanguosha/data/ 是**脱离源码树启动**的权威命中点。
//   6) 当前目录周边（含 CWD 为安装根时的 share/sanguosha/data/）
//
// ★sgs_core 零 I/O 红线不变：读文件仍在本层，sgs_core 只接收 JSON 文本。
// ============================================================
QString sgs_find_data_file(const QString& fileName, const QString& envPath,
                           const QString& compiledPath) {
    QStringList cands;
    if (!envPath.isEmpty()) cands << envPath;
    if (!compiledPath.isEmpty()) cands << compiledPath;
    const QString envDir = QString::fromUtf8(qgetenv("SGS_DATA_DIR"));
    if (!envDir.isEmpty()) cands << envDir + QLatin1Char('/') + fileName;
    const QString exeDir = QCoreApplication::applicationDirPath();
    const QString cur = QDir::currentPath();
    cands << exeDir + QStringLiteral("/data/") + fileName
          << exeDir + QStringLiteral("/../data/") + fileName
          << exeDir + QStringLiteral("/../share/sanguosha/data/") + fileName
          << exeDir + QStringLiteral("/../sgs_core/data/") + fileName
          << exeDir + QStringLiteral("/../../sgs_core/data/") + fileName
          << cur + QStringLiteral("/data/") + fileName
          << cur + QStringLiteral("/share/sanguosha/data/") + fileName
          << cur + QStringLiteral("/sgs_core/data/") + fileName
          << cur + QStringLiteral("/examples/sanguosha_client/sgs_core/data/") + fileName;
    for (const QString& c : cands) {
        if (!c.isEmpty() && QFileInfo::exists(c)) return QFileInfo(c).canonicalFilePath();
    }
    return QString();
}

namespace {
QString compiledCardDbPath() {
#ifdef SGS_CARD_DB_PATH
    return QString::fromUtf8(SGS_CARD_DB_PATH);
#else
    return QString();
#endif
}
QString compiledHeroDbPath() {
#ifdef SGS_HERO_DB_PATH
    return QString::fromUtf8(SGS_HERO_DB_PATH);
#else
    return QString();
#endif
}
bool readAllUtf8(const QString& path, QByteArray* out, QString* err) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("cannot open: ") + path;
        return false;
    }
    *out = f.readAll();
    return true;
}
}  // namespace

bool sgs_load_game_data(const QString& dataDir, QString* err, QString* heroPackOut) {
    // —— 卡牌库（硬依赖）——
    QString cardPath;
    if (!dataDir.isEmpty()) {
        const QString p = dataDir + QLatin1Char('/') + QStringLiteral("cards_standard.json");
        if (QFileInfo::exists(p)) cardPath = QFileInfo(p).canonicalFilePath();
    }
    if (cardPath.isEmpty()) {
        cardPath = sgs_find_data_file(QStringLiteral("cards_standard.json"),
                                      QString::fromUtf8(qgetenv("SGS_CARD_DB")),
                                      compiledCardDbPath());
    }
    if (cardPath.isEmpty()) {
        if (err) *err = QStringLiteral("cards_standard.json not found (set SGS_DATA_DIR or SGS_CARD_DB)");
        return false;
    }
    QByteArray craw;
    if (!readAllUtf8(cardPath, &craw, err)) return false;
    std::string serr;
    if (!sgs::load_card_db(std::string(craw.constData(), std::size_t(craw.size())), &serr)) {
        if (err) *err = QStringLiteral("load_card_db failed: ") + QString::fromStdString(serr);
        return false;
    }
    if (sgs::card_db_size() == 0) {
        if (err) *err = QStringLiteral("card db is empty: ") + cardPath;
        return false;
    }

    // —— 武将库（软依赖：缺失只告警）——
    QString heroPath;
    if (!dataDir.isEmpty()) {
        const QString p = dataDir + QLatin1Char('/') + QStringLiteral("heroes_standard.json");
        if (QFileInfo::exists(p)) heroPath = QFileInfo(p).canonicalFilePath();
    }
    if (heroPath.isEmpty()) {
        heroPath = sgs_find_data_file(QStringLiteral("heroes_standard.json"),
                                      QString::fromUtf8(qgetenv("SGS_HERO_DB")),
                                      compiledHeroDbPath());
    }
    std::string herr;
    if (!heroPath.isEmpty()) {
        QByteArray hraw;
        if (readAllUtf8(heroPath, &hraw, nullptr) &&
            !sgs::load_hero_db(std::string(hraw.constData(), std::size_t(hraw.size())), &herr)) {
            qWarning("[sgs] load_hero_db failed: %s", herr.c_str());
        }
        // 技能对账表（G-12 的 kind / G-11 的技能中文名来源于此）
        if (!hraw.isEmpty()) {
            std::string skerr;
            sgs::load_skill_db(std::string(hraw.constData(), std::size_t(hraw.size())), &skerr);
            // ★7.1.2：包清单要与「本地 pack 标识」取交集，标识就写在数据文件顶层。
            QJsonParseError jerr;
            const QJsonDocument doc = QJsonDocument::fromJson(hraw, &jerr);
            if (heroPackOut != nullptr && jerr.error == QJsonParseError::NoError && doc.isObject()) {
                const QString pk = doc.object().value(QStringLiteral("pack")).toString();
                if (!pk.isEmpty()) *heroPackOut = pk;
            }
        }
    } else {
        qWarning("[sgs] heroes_standard.json not found; hero names will be empty");
    }

    sgs::init_game_data();
    // 第 13 章 13.1：数据目录新增 heroes_<pack>.json / cards_<pack>.json 的客户端聚合。
    //   只读目录、只增不改：sgs_core 仍是 standard 的唯一权威，此处只补新包。
    {
        const QString heroDir = heroPath.isEmpty() ? QString() : QFileInfo(heroPath).absolutePath();
        const QString cardDir = QFileInfo(cardPath).absolutePath();
        sgs_extra::extra().load(heroDir, cardDir);
    }
    return true;
}

bool GameClient::loadGameData(const QString& dataDir, QString* err) {
    if (gameDataReady_) return true;
    if (!sgs_load_game_data(dataDir, err, &heroPackId_)) return false;

    // —— G-13：卡牌中文描述（软依赖）——
    QString descPath;
    if (!dataDir.isEmpty()) {
        const QString p = dataDir + QLatin1Char('/') + QStringLiteral("cards_desc_identity.json");
        if (QFileInfo::exists(p)) descPath = QFileInfo(p).canonicalFilePath();
    }
    if (descPath.isEmpty()) {
        descPath = sgs_find_data_file(QStringLiteral("cards_desc_identity.json"));
    }
    if (!descPath.isEmpty()) {
        QByteArray draw;
        if (readAllUtf8(descPath, &draw, nullptr)) {
            QJsonParseError jerr;
            const QJsonDocument doc = QJsonDocument::fromJson(draw, &jerr);
            if (jerr.error == QJsonParseError::NoError && doc.isObject()) {
                const QJsonObject cards = doc.object().value(QStringLiteral("cards")).toObject();
                for (auto it = cards.constBegin(); it != cards.constEnd(); ++it) {
                    const QJsonObject c = it.value().toObject();
                    QStringList lines;
                    const QJsonArray usages = c.value(QStringLiteral("usages")).toArray();
                    for (const QJsonValue& u : usages) {
                        const QString t = u.toObject().value(QStringLiteral("text")).toString().trimmed();
                        if (!t.isEmpty()) lines.push_back(t);
                    }
                    if (lines.isEmpty()) {
                        const QString t = c.value(QStringLiteral("text")).toString().trimmed();
                        if (!t.isEmpty()) lines.push_back(t);
                    }
                    if (!lines.isEmpty()) cardDescMap_.insert(it.key(), lines.join(QStringLiteral("\n")));
                }
            } else {
                qWarning("[sgs] cards_desc_identity.json parse failed");
            }
        }
    }

    gameDataReady_ = true;
    emit gameDataReadyChanged();
    return true;
}
