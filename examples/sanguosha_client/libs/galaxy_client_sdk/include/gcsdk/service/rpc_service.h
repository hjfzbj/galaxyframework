// gcsdk/service/rpc_service.h —— 框架 RPC 统一入口 typed 封装（0x0F00）
//
// wire：请求 [1B rpcId 长度 N][N 字节 rpcId][payload]；响应同号回显 rpcId。
// 权威实现：服务端 src/service/galaxy_service.cpp::dispatch_rpc。
#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>
#include <QSet>

namespace gcsdk {

class GalaxySession;

class RpcService : public QObject {
    Q_OBJECT
public:
    explicit RpcService(GalaxySession* session, QObject* parent = nullptr);

    // rpcId 为 ASCII 且长度 ∈ [1,255]；payload 为业务自定义二进制。
    void call(const QString& rpcId, const QByteArray& payload = QByteArray());
    bool isInFlight(const QString& rpcId) const { return pending_.contains(rpcId); }

signals:
    // 收到同 rpcId 的响应；payload 可能为空（业务自定义）
    void responseReceived(const QString& rpcId, const QByteArray& payload);
    void errorOccurred(int code, const QString& message);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);

    GalaxySession* session_ = nullptr;
    QSet<QString> pending_;
};

}  // namespace gcsdk
