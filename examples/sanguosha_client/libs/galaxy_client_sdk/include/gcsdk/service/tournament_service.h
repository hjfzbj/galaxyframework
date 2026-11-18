// gcsdk/service/tournament_service.h —— 框架锦标赛消息 typed 封装（0x00A0–0x00AB）
//
// 字段号权威：proto/framework/tournament.proto。
#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>
#include <QVariantList>
#include <QVariantMap>
#include <cstdint>

namespace gcsdk {

class GalaxySession;

class TournamentService : public QObject {
    Q_OBJECT
public:
    explicit TournamentService(GalaxySession* session, QObject* parent = nullptr);

    void create(const QString& name, const QString& sortOrder, qint64 startTime,
                int duration, int maxAttempts, bool joinRequired, int maxPlayers,
                const QString& resetSchedule = QString());
    void cancel(const QString& tournamentId);
    void join(const QString& tournamentId);
    void submitScore(const QString& tournamentId, qint64 score,
                     const QByteArray& metadata = QByteArray());
    void fetchInfo(const QString& tournamentId);
    void fetchList(int status = -1);

signals:
    void createFinished(bool ok, int code, const QString& message,
                        const QString& tournamentId);
    void cancelFinished(bool ok, int code, const QString& message);
    void joinFinished(bool ok, int code, const QString& message);
    void submitScoreFinished(bool ok, int code, const QString& message);
    void infoReceived(bool ok, int code, const QVariantMap& info,
                      const QString& message);
    void listReceived(bool ok, int code, const QVariantList& tournaments,
                      const QString& message);
    void errorOccurred(int code, const QString& message);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);

    GalaxySession* session_ = nullptr;
};

}  // namespace gcsdk
