// src/service/match_service.cpp —— 匹配消息 typed 封装实现（字段号见 match.proto）
#include "gcsdk/service/match_service.h"
#include "gcsdk/session/galaxy_session.h"
#include "framework_pb.h"
#include "service_util.h"

namespace gcsdk {

using namespace framework_pb;

MatchService::MatchService(GalaxySession* session, QObject* parent)
    : QObject(parent), session_(session) {
    if (session_ != nullptr) {
        connect(session_, &GalaxySession::messageReceived, this, &MatchService::onMessage);
    }
}

void MatchService::enqueue(int requiredPlayers, const QString& matchCriteria,
                           const QByteArray& userMatchData) {
    session_->sendGameMessage(kMsgMatchEnqueue,
        detail::qb(encode_match_enqueue(requiredPlayers,
                                        detail::sb(matchCriteria.toUtf8()),
                                        detail::sb(userMatchData))));
}

void MatchService::cancel() {
    session_->sendGameMessage(kMsgMatchCancel, detail::qb(encode_match_cancel()));
}

void MatchService::onMessage(quint16 msgId, const QByteArray& payload) {
    if (msgId != kMsgMatchEnqueueRsp && msgId != kMsgMatchCancelRsp) return;
    const ErrorResult r = parse_error_response(detail::sb(payload));
    if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
    if (msgId == kMsgMatchEnqueueRsp) {
        emit enqueueFinished(r.error_code == 0, r.error_code,
                             QString::fromStdString(r.message));
    } else {
        emit cancelFinished(r.error_code == 0, r.error_code,
                            QString::fromStdString(r.message));
    }
}

}  // namespace gcsdk
