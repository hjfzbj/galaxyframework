// src/service/room_service.cpp —— 房间消息 typed 封装实现（字段号见 room.proto）
#include "gcsdk/service/room_service.h"
#include "gcsdk/session/galaxy_session.h"
#include "framework_pb.h"
#include "service_util.h"

namespace gcsdk {

using namespace framework_pb;

RoomService::RoomService(GalaxySession* session, QObject* parent)
    : QObject(parent), session_(session) {
    if (session_ != nullptr) {
        connect(session_, &GalaxySession::messageReceived, this, &RoomService::onMessage);
    }
}

void RoomService::createRoom(const QString& category, int maxPlayers, bool encrypted,
                             const QString& password, const QByteArray& metadata,
                             const QString& label, bool autoStart) {
    const std::string body = encode_create_room(
        detail::sb(category.toUtf8()), maxPlayers, encrypted,
        detail::sb(password.toUtf8()), detail::sb(metadata),
        detail::sb(label.toUtf8()), autoStart);
    session_->sendGameMessage(kMsgCreateRoom, detail::qb(body));
}

void RoomService::joinRoom(quint64 roomId, const QString& password) {
    const std::string body = encode_join_room(
        static_cast<int32_t>(roomId), detail::sb(password.toUtf8()));
    session_->sendGameMessage(kMsgJoinRoom, detail::qb(body));
}

void RoomService::quickJoin(const QString& category) {
    const std::string body = encode_quick_join(detail::sb(category.toUtf8()));
    session_->sendGameMessage(kMsgQuickJoin, detail::qb(body));
}

void RoomService::leaveRoom() {
    session_->sendGameMessage(kMsgLeaveRoom, QByteArray());
}

void RoomService::setReady(bool ready) {
    session_->sendGameMessage(kMsgSetReady, detail::qb(encode_set_ready(ready)));
}

void RoomService::refreshRoomList(const QString& label, int minSize,
                                  int maxSize, int limit) {
    session_->sendGameMessage(kMsgRoomList,
        detail::qb(encode_room_list(detail::sb(label.toUtf8()), minSize, maxSize, limit)));
}

void RoomService::onMessage(quint16 msgId, const QByteArray& payload) {
    const std::string body = detail::sb(payload);
    switch (msgId) {
    case kMsgCreateRoomRsp: {
        const RoomResult r = parse_create_room_response(body);
        if (r.error_code != 0) {
            // ★一次失败只上报一次：失败结果统一由 *Finished(ok=false, code, msg)
            //   交给业务层（GameClient）转成中文提示。此处若再 emit errorOccurred，
            //   GameClient 会把同一条失败播两次（GUI 叠两个 Toast），且重复信号会
            //   落到下一个请求刚建立的连接上，把后续请求的正确回执顶掉
            //   （实测：34 字节密码的 2014 被上一条 2004 的重复信号吞掉）。
            emit createRoomFinished(false, 0, r.error_code, QString::fromStdString(r.message));
            return;
        }
        emit createRoomFinished(true, quint64(r.room_id), 0,
                                QString::fromStdString(r.message));
        break;
    }
    case kMsgJoinRoomRsp: {
        const RoomResult r = parse_join_room_response(body);
        if (r.error_code != 0) {
            // 只经 *Finished 上报一次（见 CreateRoomRsp 处说明）
            emit joinRoomFinished(false, r.error_code, QString::fromStdString(r.message));
            return;
        }
        emit joinRoomFinished(true, 0, QString::fromStdString(r.message));
        break;
    }
    case kMsgQuickJoinRsp: {
        const RoomResult r = parse_quick_join_response(body);
        if (r.error_code != 0) {
            // 只经 *Finished 上报一次（见 CreateRoomRsp 处说明）
            emit quickJoinFinished(false, 0, r.error_code,
                                   QString::fromStdString(r.message));
            return;
        }
        emit quickJoinFinished(true, quint64(r.room_id), 0,
                               QString::fromStdString(r.message));
        break;
    }
    case kMsgLeaveRoomRsp: {
        const ErrorResult r = parse_error_response(body);
        if (r.error_code != 0) {
            // 只经 *Finished 上报一次（见 CreateRoomRsp 处说明）
            emit leaveRoomFinished(false, r.error_code, QString::fromStdString(r.message));
            return;
        }
        emit leaveRoomFinished(true, 0, QString::fromStdString(r.message));
        break;
    }
    case kMsgSetReadyRsp: {
        const ErrorResult r = parse_error_response(body);
        if (r.error_code != 0) {
            // 只经 *Finished 上报一次（见 CreateRoomRsp 处说明）
            emit setReadyFinished(false, r.error_code, QString::fromStdString(r.message));
            return;
        }
        emit setReadyFinished(true, 0, QString::fromStdString(r.message));
        break;
    }
    case kMsgRoomListRsp: {
        const RoomListResult r = parse_room_list_response(body);
        if (r.error_code != 0) {
            emit errorOccurred(r.error_code, QString::fromStdString(r.message));
            emit roomListReceived(QVariantList());
            return;
        }
        QVariantList rooms;
        rooms.reserve(static_cast<int>(r.rooms.size()));
        for (const RoomListEntry& e : r.rooms) rooms.push_back(detail::room_entry(e));
        emit roomListReceived(rooms);
        break;
    }
    default:
        break;
    }
}

}  // namespace gcsdk
