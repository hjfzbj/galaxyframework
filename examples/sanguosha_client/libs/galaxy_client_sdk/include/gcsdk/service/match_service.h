// gcsdk/service/match_service.h —— 框架匹配消息 typed 封装（0x0060–0x0063）
//
// 字段号权威：proto/framework/match.proto。
// ★匹配结果由框架通过通知系统下发（onMatchSuccess/onMatchCanceled），
//   本服务只负责入队/取消的请求-响应；游戏侧竞技场协议（0x1080 区）
//   属业务消息，不在 SDK 内。
#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>

namespace gcsdk {

class GalaxySession;

class MatchService : public QObject {
    Q_OBJECT
public:
    explicit MatchService(GalaxySession* session, QObject* parent = nullptr);

    // MatchEnqueueRequest{1=required_players 2=match_criteria 3=user_match_data}
    void enqueue(int requiredPlayers, const QString& matchCriteria = QString(),
                 const QByteArray& userMatchData = QByteArray());
    void cancel();

signals:
    void enqueueFinished(bool ok, int code, const QString& message);
    void cancelFinished(bool ok, int code, const QString& message);
    void errorOccurred(int code, const QString& message);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);

    GalaxySession* session_ = nullptr;
};

}  // namespace gcsdk
