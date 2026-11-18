// gcsdk/service/room_service.h —— 框架房间消息 typed 封装（0x0020–0x002B）
//
// 方案书 12.2：service/ 层把框架消息号/字段号收敛为 typed API + 信号，
// 业务层（modules/game）只与 service 交互，不再手写 wire 字段。
// ★字段号权威：proto/framework/room.proto；编解码在 framework_pb。
#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>
#include <QVariantList>
#include <cstdint>

namespace gcsdk {

class GalaxySession;

class RoomService : public QObject {
    Q_OBJECT
public:
    explicit RoomService(GalaxySession* session, QObject* parent = nullptr);

    // CreateRoomRequest{1=category 2=max_players 3=encrypted 4=password
    //                   5=metadata 6=label 7=auto_start}
    void createRoom(const QString& category, int maxPlayers, bool encrypted,
                    const QString& password, const QByteArray& metadata,
                    const QString& label, bool autoStart = false);
    // JoinRoomRequest{1=room_id 2=password}
    void joinRoom(quint64 roomId, const QString& password = QString());
    // QuickJoinRequest{1=category}
    void quickJoin(const QString& category = QString());
    void leaveRoom();
    // SetReadyRequest{1=ready}
    void setReady(bool ready);
    // RoomListRequest{1=label 2=min_size 3=max_size 4=limit}
    void refreshRoomList(const QString& label = QString(), int minSize = 0,
                         int maxSize = 0, int limit = 0);

signals:
    void createRoomFinished(bool ok, quint64 roomId, int code, const QString& message);
    void joinRoomFinished(bool ok, int code, const QString& message);
    void quickJoinFinished(bool ok, quint64 roomId, int code, const QString& message);
    void leaveRoomFinished(bool ok, int code, const QString& message);
    void setReadyFinished(bool ok, int code, const QString& message);
    void roomListReceived(const QVariantList& rooms);
    void errorOccurred(int code, const QString& message);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);

    GalaxySession* session_ = nullptr;
};

}  // namespace gcsdk
