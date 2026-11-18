// src/service/chat_service.cpp —— 聊天消息 typed 封装实现（字段号见 chat.proto）
#include "gcsdk/service/chat_service.h"
#include "gcsdk/session/galaxy_session.h"
#include "framework_pb.h"
#include "service_util.h"

namespace gcsdk {

using namespace framework_pb;

ChatService::ChatService(GalaxySession* session, QObject* parent)
    : QObject(parent), session_(session) {
    if (session_ != nullptr) {
        connect(session_, &GalaxySession::messageReceived, this, &ChatService::onMessage);
    }
}

void ChatService::joinChannel(const QString& channelId) {
    session_->sendGameMessage(kMsgJoinChannel,
        detail::qb(encode_join_channel(detail::sb(channelId.toUtf8()))));
}

void ChatService::leaveChannel(const QString& channelId) {
    session_->sendGameMessage(kMsgLeaveChannel,
        detail::qb(encode_leave_channel(detail::sb(channelId.toUtf8()))));
}

void ChatService::sendMessage(const QString& channelId, const QString& message) {
    session_->sendGameMessage(kMsgSendChannelMessage,
        detail::qb(encode_send_channel_message(detail::sb(channelId.toUtf8()),
                                               detail::sb(message.toUtf8()))));
}

void ChatService::fetchHistory(const QString& channelId, qint64 beforeTime, int count) {
    session_->sendGameMessage(kMsgGetChannelHistory,
        detail::qb(encode_get_channel_history(detail::sb(channelId.toUtf8()),
                                              beforeTime, count)));
}

void ChatService::onMessage(quint16 msgId, const QByteArray& payload) {
    const std::string body = detail::sb(payload);
    switch (msgId) {
    case kMsgJoinChannelRsp: {
        const ErrorResult r = parse_error_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit joinChannelFinished(r.error_code == 0, r.error_code,
                                 QString::fromStdString(r.message));
        break;
    }
    case kMsgLeaveChannelRsp: {
        const ErrorResult r = parse_error_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit leaveChannelFinished(r.error_code == 0, r.error_code,
                                  QString::fromStdString(r.message));
        break;
    }
    case kMsgSendChannelMessageRsp: {
        const SendChatResult r = parse_send_chat_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit sendMessageFinished(r.error_code == 0, r.error_code,
                                 QString::fromStdString(r.message),
                                 static_cast<qint64>(r.timestamp));
        break;
    }
    case kMsgGetChannelHistoryRsp: {
        const ChatHistoryResult r = parse_chat_history_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        QVariantList items;
        items.reserve(static_cast<int>(r.messages.size()));
        for (const ChatMessage& m : r.messages) items.push_back(detail::chat_entry(m));
        emit historyReceived(r.error_code == 0, r.error_code, items,
                             QString::fromStdString(r.message));
        break;
    }
    case kMsgChatMessagePush: {
        emit chatMessageReceived(detail::chat_entry(parse_chat_message_push(body)));
        break;
    }
    default:
        break;
    }
}

}  // namespace gcsdk
