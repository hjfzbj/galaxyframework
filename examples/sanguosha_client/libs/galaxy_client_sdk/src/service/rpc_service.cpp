// src/service/rpc_service.cpp —— RPC 统一入口实现
#include "gcsdk/service/rpc_service.h"
#include "gcsdk/session/galaxy_session.h"
#include "framework_pb.h"
#include "service_util.h"

namespace gcsdk {

RpcService::RpcService(GalaxySession* session, QObject* parent)
    : QObject(parent), session_(session) {
    if (session_ != nullptr) {
        connect(session_, &GalaxySession::messageReceived, this, &RpcService::onMessage);
    }
}

void RpcService::call(const QString& rpcId, const QByteArray& payload) {
    const QByteArray rawRpcId = rpcId.toUtf8();
    if (rawRpcId.isEmpty() || rawRpcId.size() > 255) {
        emit errorOccurred(-1, QStringLiteral("rpcId must be 1..255 bytes"));
        return;
    }
    pending_.insert(rpcId);
    session_->sendGameMessage(framework_pb::kMsgRpcRequest,
        detail::qb(framework_pb::encode_rpc_request(detail::sb(rawRpcId),
                                                    detail::sb(payload))));
}

void RpcService::onMessage(quint16 msgId, const QByteArray& payload) {
    if (msgId != framework_pb::kMsgRpcRequest) return;
    const framework_pb::RpcResponse r = framework_pb::parse_rpc_response(detail::sb(payload));
    if (!r.ok) {
        emit errorOccurred(-1, QStringLiteral("malformed rpc response"));
        return;
    }
    const QString rpcId = QString::fromStdString(r.rpc_id);
    pending_.remove(rpcId);
    emit responseReceived(rpcId, detail::qb(r.payload));
}

}  // namespace gcsdk
