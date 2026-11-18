// gcsdk/service/chat_service.h —— 框架聊天消息 typed 封装（0x0040–0x0048）
//
// 字段号权威：proto/framework/chat.proto。
// 0x0048 ChatMessagePush 由服务端单向推送，本服务转成 chatMessageReceived 信号。
#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>
#include <QVariantList>
#include <QVariantMap>
#include <cstdint>

namespace gcsdk {

class GalaxySession;

class ChatService : public QObject {
    Q_OBJECT
public:
    explicit ChatService(GalaxySession* session, QObject* parent = nullptr);

    void joinChannel(const QString& channelId);
    void leaveChannel(const QString& channelId);
    // SendChannelMessageRequest{1=channel_id 2=message}
    void sendMessage(const QString& channelId, const QString& message);
    // GetChannelHistoryRequest{1=channel_id 2=before_time 3=count}
    void fetchHistory(const QString& channelId, qint64 beforeTime = 0, int count = 50);

signals:
    void joinChannelFinished(bool ok, int code, const QString& message);
    void leaveChannelFinished(bool ok, int code, const QString& message);
    void sendMessageFinished(bool ok, int code, const QString& message, qint64 timestamp);
    void historyReceived(bool ok, int code, const QVariantList& messages,
                         const QString& message);
    // {id, channel, sender_id, message, timestamp}
    void chatMessageReceived(const QVariantMap& message);
    void errorOccurred(int code, const QString& message);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);

    GalaxySession* session_ = nullptr;
};

}  // namespace gcsdk
