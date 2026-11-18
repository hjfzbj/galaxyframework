// gcsdk/service/notification_service.h —— 框架通知消息 typed 封装（0x0080–0x0086）
//
// 字段号权威：proto/framework/notification.proto。
#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <cstdint>

namespace gcsdk {

class GalaxySession;

class NotificationService : public QObject {
    Q_OBJECT
public:
    explicit NotificationService(GalaxySession* session, QObject* parent = nullptr);

    // GetNotificationsRequest{1=cursor 2=limit}
    void fetch(qint64 cursor = 0, int limit = 20);
    // MarkNotificationsReadRequest{1=repeated int64 notification_ids}（packed）
    void markRead(const QVector<qint64>& ids);
    // DeleteNotificationsRequest{1=before_time}
    void deleteBefore(qint64 beforeTime);

signals:
    void listReceived(bool ok, int code, const QVariantList& items,
                      const QString& message);
    void markReadFinished(bool ok, int code, const QString& message);
    void deleteFinished(bool ok, int code, const QString& message);
    // NotificationPush{code, content, sender_id, created_at, persistent}
    void notificationReceived(const QVariantMap& notification);
    void errorOccurred(int code, const QString& message);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);

    GalaxySession* session_ = nullptr;
};

}  // namespace gcsdk
