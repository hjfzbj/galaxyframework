// src/service/notification_service.cpp —— 通知消息 typed 封装实现
#include "gcsdk/service/notification_service.h"
#include "gcsdk/session/galaxy_session.h"
#include "framework_pb.h"
#include "service_util.h"

namespace gcsdk {

using namespace framework_pb;

NotificationService::NotificationService(GalaxySession* session, QObject* parent)
    : QObject(parent), session_(session) {
    if (session_ != nullptr) {
        connect(session_, &GalaxySession::messageReceived, this,
                &NotificationService::onMessage);
    }
}

void NotificationService::fetch(qint64 cursor, int limit) {
    session_->sendGameMessage(kMsgGetNotifications,
        detail::qb(encode_get_notifications(cursor, limit)));
}

void NotificationService::markRead(const QVector<qint64>& ids) {
    std::vector<int64_t> raw;
    raw.reserve(static_cast<size_t>(ids.size()));
    for (qint64 id : ids) raw.push_back(static_cast<int64_t>(id));
    session_->sendGameMessage(kMsgMarkNotificationsRead,
        detail::qb(encode_mark_notifications_read(raw)));
}

void NotificationService::deleteBefore(qint64 beforeTime) {
    session_->sendGameMessage(kMsgDeleteNotifications,
        detail::qb(encode_delete_notifications(beforeTime)));
}

void NotificationService::onMessage(quint16 msgId, const QByteArray& payload) {
    const std::string body = detail::sb(payload);
    switch (msgId) {
    case kMsgGetNotificationsRsp: {
        const NotificationListResult r = parse_notification_list_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        QVariantList items;
        items.reserve(static_cast<int>(r.notifications.size()));
        for (const NotificationEntry& n : r.notifications) {
            items.push_back(detail::notification_entry(n));
        }
        emit listReceived(r.error_code == 0, r.error_code, items,
                          QString::fromStdString(r.message));
        break;
    }
    case kMsgMarkNotificationsReadRsp: {
        const ErrorResult r = parse_error_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit markReadFinished(r.error_code == 0, r.error_code,
                              QString::fromStdString(r.message));
        break;
    }
    case kMsgDeleteNotificationsRsp: {
        const ErrorResult r = parse_error_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit deleteFinished(r.error_code == 0, r.error_code,
                            QString::fromStdString(r.message));
        break;
    }
    case kMsgNotificationPush: {
        const NotificationPush n = parse_notification_push(body);
        QVariantMap m;
        m[QStringLiteral("code")]       = n.code;
        m[QStringLiteral("content")]    = QString::fromStdString(n.content);
        m[QStringLiteral("sender_id")]  = n.sender_id;
        m[QStringLiteral("created_at")] = static_cast<qlonglong>(n.created_at);
        m[QStringLiteral("persistent")] = n.persistent;
        emit notificationReceived(m);
        break;
    }
    default:
        break;
    }
}

}  // namespace gcsdk
