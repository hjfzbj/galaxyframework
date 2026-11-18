// src/service/tournament_service.cpp —— 锦标赛消息 typed 封装实现
#include "gcsdk/service/tournament_service.h"
#include "gcsdk/session/galaxy_session.h"
#include "framework_pb.h"
#include "service_util.h"

namespace gcsdk {

using namespace framework_pb;

TournamentService::TournamentService(GalaxySession* session, QObject* parent)
    : QObject(parent), session_(session) {
    if (session_ != nullptr) {
        connect(session_, &GalaxySession::messageReceived, this,
                &TournamentService::onMessage);
    }
}

void TournamentService::create(const QString& name, const QString& sortOrder,
                               qint64 startTime, int duration, int maxAttempts,
                               bool joinRequired, int maxPlayers,
                               const QString& resetSchedule) {
    session_->sendGameMessage(kMsgCreateTournament,
        detail::qb(encode_create_tournament(
            detail::sb(name.toUtf8()), detail::sb(sortOrder.toUtf8()),
            static_cast<int64_t>(startTime), duration, maxAttempts, joinRequired,
            maxPlayers, detail::sb(resetSchedule.toUtf8()))));
}
void TournamentService::cancel(const QString& tournamentId) {
    session_->sendGameMessage(kMsgCancelTournament,
        detail::qb(encode_cancel_tournament(detail::sb(tournamentId.toUtf8()))));
}
void TournamentService::join(const QString& tournamentId) {
    session_->sendGameMessage(kMsgJoinTournament,
        detail::qb(encode_join_tournament(detail::sb(tournamentId.toUtf8()))));
}
void TournamentService::submitScore(const QString& tournamentId, qint64 score,
                                    const QByteArray& metadata) {
    session_->sendGameMessage(kMsgSubmitTournamentScore,
        detail::qb(encode_submit_tournament_score(
            detail::sb(tournamentId.toUtf8()), static_cast<int64_t>(score),
            detail::sb(metadata))));
}
void TournamentService::fetchInfo(const QString& tournamentId) {
    session_->sendGameMessage(kMsgGetTournamentInfo,
        detail::qb(encode_get_tournament_info(detail::sb(tournamentId.toUtf8()))));
}
void TournamentService::fetchList(int status) {
    session_->sendGameMessage(kMsgGetTournamentList,
        detail::qb(encode_get_tournament_list(status)));
}

void TournamentService::onMessage(quint16 msgId, const QByteArray& payload) {
    const std::string body = detail::sb(payload);
    switch (msgId) {
    case kMsgCreateTournamentRsp: {
        const TournamentCreateResult r = parse_create_tournament_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit createFinished(r.error_code == 0, r.error_code,
                            QString::fromStdString(r.message),
                            QString::fromStdString(r.tournament_id));
        break;
    }
    case kMsgCancelTournamentRsp:
    case kMsgJoinTournamentRsp:
    case kMsgSubmitTournamentScoreRsp: {
        const ErrorResult r = parse_error_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        const bool ok = r.error_code == 0;
        const QString msg = QString::fromStdString(r.message);
        if (msgId == kMsgCancelTournamentRsp)      emit cancelFinished(ok, r.error_code, msg);
        else if (msgId == kMsgJoinTournamentRsp)   emit joinFinished(ok, r.error_code, msg);
        else                                       emit submitScoreFinished(ok, r.error_code, msg);
        break;
    }
    case kMsgGetTournamentInfoRsp: {
        const TournamentInfoResult r = parse_tournament_info_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit infoReceived(r.error_code == 0, r.error_code,
                          r.has_info ? detail::tournament_entry(r.info) : QVariantMap(),
                          QString::fromStdString(r.message));
        break;
    }
    case kMsgGetTournamentListRsp: {
        const TournamentListResult r = parse_tournament_list_response(body);
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        QVariantList items;
        items.reserve(static_cast<int>(r.tournaments.size()));
        for (const TournamentEntry& t : r.tournaments) {
            items.push_back(detail::tournament_entry(t));
        }
        emit listReceived(r.error_code == 0, r.error_code, items,
                          QString::fromStdString(r.message));
        break;
    }
    default:
        break;
    }
}

}  // namespace gcsdk
