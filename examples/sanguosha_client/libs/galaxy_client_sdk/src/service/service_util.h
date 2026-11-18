// src/service/service_util.h —— service 层内部工具（不对外导出）
#pragma once

#include <QByteArray>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <string>
#include "framework_pb.h"

namespace gcsdk {
namespace detail {

inline QByteArray qb(const std::string& s) {
    return QByteArray(s.data(), static_cast<int>(s.size()));
}
inline std::string sb(const QByteArray& b) {
    return std::string(b.constData(), static_cast<size_t>(b.size()));
}

inline QVariantMap room_entry(const framework_pb::RoomListEntry& e) {
    QVariantMap m;
    m[QStringLiteral("room_id")]         = e.room_id;
    m[QStringLiteral("category")]        = QString::fromStdString(e.category);
    m[QStringLiteral("current_players")] = e.current_players;
    m[QStringLiteral("max_players")]     = e.max_players;
    m[QStringLiteral("state")]           = e.state;
    m[QStringLiteral("encrypted")]       = e.encrypted;
    m[QStringLiteral("locked")]          = e.locked;
    m[QStringLiteral("label")]           = QString::fromStdString(e.label);
    return m;
}

inline QVariantMap chat_entry(const framework_pb::ChatMessage& c) {
    QVariantMap m;
    m[QStringLiteral("id")]         = static_cast<qlonglong>(c.id);
    m[QStringLiteral("channel")]    = QString::fromStdString(c.channel_id);
    m[QStringLiteral("sender_id")]  = c.sender_id;
    m[QStringLiteral("message")]    = QString::fromStdString(c.message);
    m[QStringLiteral("timestamp")]  = static_cast<qlonglong>(c.timestamp);
    return m;
}

inline QVariantMap notification_entry(const framework_pb::NotificationEntry& n) {
    QVariantMap m;
    m[QStringLiteral("id")]         = static_cast<qlonglong>(n.id);
    m[QStringLiteral("code")]       = n.code;
    m[QStringLiteral("content")]    = QString::fromStdString(n.content);
    m[QStringLiteral("sender_id")]  = n.sender_id;
    m[QStringLiteral("created_at")] = static_cast<qlonglong>(n.created_at);
    m[QStringLiteral("read")]       = n.read;
    return m;
}

inline QVariantMap tournament_entry(const framework_pb::TournamentEntry& t) {
    QVariantMap m;
    m[QStringLiteral("tournament_id")]   = QString::fromStdString(t.tournament_id);
    m[QStringLiteral("name")]            = QString::fromStdString(t.name);
    m[QStringLiteral("status")]          = t.status;
    m[QStringLiteral("sort_order")]      = QString::fromStdString(t.sort_order);
    m[QStringLiteral("start_time")]      = static_cast<qlonglong>(t.start_time);
    m[QStringLiteral("duration")]        = t.duration;
    m[QStringLiteral("max_attempts")]    = t.max_attempts;
    m[QStringLiteral("join_required")]   = t.join_required;
    m[QStringLiteral("max_players")]     = t.max_players;
    m[QStringLiteral("current_players")] = t.current_players;
    return m;
}

}  // namespace detail
}  // namespace gcsdk
