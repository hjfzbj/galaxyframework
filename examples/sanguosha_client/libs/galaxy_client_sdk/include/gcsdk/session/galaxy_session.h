// gcsdk/session/galaxy_session.h —— 客户端通信会话（transport/session 层，方案书 12.2）
//
// 职责：TCP/WS 双传输、两阶段握手（VersionCheck 0x0002 → 登录 0x0010）、
//       心跳、断线指数退避重连、消息路由（msgId → 回调）。
//
// ★分层：transport（帧/连接）在此类内部；session（握手/认证/心跳）由本类承担；
//       框架 0x0000–0x0FFF 的 typed 封装在 service/（方案书 12.2）；
//       游戏消息（0x1000+）**不在本 SDK**，由 modules/game 处理。
//
// ★心跳源码语义（方案书 12.2，必须按此实现）：
//   ① 服务端对 0x0001 Heartbeat **不回任何响应** → 不得用"心跳有无回包"判活；
//   ② 服务端判活看"任意合法消息"（touch() 刷新 last_active_time）；
//   ③ heartbeat_interval_sec(5s) 源码未用于定时发送 → 客户端取 30s 完全可行；
//   ④ 客户端心跳超时必须 ≥ 服务端 heartbeat_timeout_sec(默认 120s)；
//   ⑤ 相位错开：心跳与 Ask 超时定时器互相独立；重连后立即补发一次；
//   ⑥ 0x0002 响应不含 heartbeat_timeout_sec → 默认值写 client_config（30s/120s）。
#pragma once

#include <QObject>
#include <QByteArray>
#include <QString>
#include <QTimer>
#include <QTcpSocket>
#include <QWebSocket>
#include <cstdint>
#include <functional>
#include <vector>

namespace gcsdk {

class GalaxySession : public QObject {
    Q_OBJECT
public:
    explicit GalaxySession(QObject* parent = nullptr);
    ~GalaxySession() override;

    // 传输类型
    enum class Transport { Tcp, WebSocket };

    // —— 连接 ——
    // ★异步：connected() 信号后才算连上；禁止 connect 后立即 login
    void connectToServer(const QString& host, quint16 port,
                         const QString& wsHost = {}, quint16 wsPort = 0,
                         Transport t = Transport::Tcp);
    void disconnectFromServer();
    bool isConnected() const { return connected_; }

    // —— 两阶段握手 ——
    void sendVersionCheck(const QString& clientVersion);   // 0x0002
    void login(const QString& user, const QString& pwd);   // 0x0010
    void logout();                                         // 0x0004（★0x0011 是 Register）
    // ★A-3/A-14：0x0011=Register、0x0012=Reconnect、0x0013=RefreshToken
    void registerAccount(const QString& user, const QString& pwd);   // 0x0011
    void reconnectWithToken();                                       // 0x0012
    void refreshToken();                                             // 0x0013
    bool registerThenLogin(const QString& user, const QString& pwd); // 0x0011 → 0x0010

    int  playerId() const { return playerId_; }
    QByteArray refreshTokenValue() const { return refreshToken_; }
    QString lastError() const { return lastError_; }

    // —— 通用收发 ——
    // ★payload 为**未加帧头**的业务负载；本类负责 build_frame（出站恒不压缩）
    void sendGameMessage(quint16 msgId, const QByteArray& payload);
    void sendHeartbeat();                                  // 0x0001

    // —— 消息路由 ——
    // 注册回调：msgId → handler(payload)
    void setMessageHandler(quint16 msgId,
                           std::function<void(const QByteArray&)> handler);
    // 兜底：未注册的 msgId（用于把 0x1000+ 转交 modules/game）
    void setFallbackHandler(std::function<void(quint16, const QByteArray&)> handler);

    // —— 心跳配置（写入 client_config.json，禁止 CLI 覆盖）——
    void setHeartbeatIntervalSec(int sec);   // 默认 30
    void setHeartbeatTimeoutSec(int sec);    // 默认 120（必须 ≥ 服务端值）

    // —— token（access/refresh 轮换，0x0012 重连重绑）——
    void setToken(const QByteArray& access, const QByteArray& refresh);
    QByteArray accessToken() const { return accessToken_; }

signals:
    void connected();
    void disconnected();
    void versionChecked(bool ok, int code, const QString& msg);
    void loggedIn(bool ok, int code, const QString& msg);
    void registerFinished(bool ok, int code, const QString& msg);
    void reconnectFinished(bool ok, int code, const QString& msg);
    void refreshFinished(bool ok, int code, const QString& msg);
    // ★派发**解压后**的 payload（调用方无需关心 gzip/TCP/WS）
    void messageReceived(quint16 msgId, const QByteArray& payload);
    void errorOccurred(int code, const QString& msg);

private slots:
    void onTcpConnected();
    void onTcpReadyRead();
    void onWsConnected();
    void onWsBinaryMessageReceived(const QByteArray& msg);
    void onSocketError();
    void onHeartbeatTimer();
    void onReconnectTimer();

private:
    void pumpIncoming(const QByteArray& bytes);
    void routeFrame(quint16 msgId, const QByteArray& payload);
    void scheduleReconnect();
    void startHeartbeat();
    QByteArray packSimple(quint16 msgId, const std::vector<std::pair<int, QByteArray>>&) const;

    Transport    transport_ = Transport::Tcp;
    QTcpSocket*  tcp_   = nullptr;
    QWebSocket*  ws_    = nullptr;
    QString      host_;  quint16 port_ = 0;
    QString      wsHost_; quint16 wsPort_ = 0;
    bool         connected_ = false;

    QByteArray rxBuf_;                 // 入站累积缓冲（处理半包/粘包）
    QByteArray accessToken_;
    QByteArray refreshToken_;
    int        playerId_ = 0;          // ★A-4：LoginResponse.field4
    QString    lastError_;             // 最近一次失败原因（供 CLI/测试定位）
    QString    user_, pwd_;            // ★B-5：--auto-register 需要保留凭据

    QTimer*    hbTimer_  = nullptr;    // 心跳（默认 30s，与 Ask 超时定时器独立）
    QTimer*    rcTimer_  = nullptr;    // 断线指数退避重连
    int        hbIntervalSec_ = 30;
    int        hbTimeoutSec_  = 120;
    int        rcAttempt_     = 0;
    bool       handshakeDone_ = false;

    std::vector<std::function<void(const QByteArray&)>> handlers_;   // 下标 = msgId
    std::function<void(quint16, const QByteArray&)>     fallback_;
};

}  // namespace gcsdk
