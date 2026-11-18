// gcsdk/session/galaxy_session.cpp —— 通信会话实现
#include "gcsdk/session/galaxy_session.h"

#include "gcsdk/transport/frame_codec.h"
#include "framework_pb.h"   // ★B-2：框架消息号/编解码单一权威来源

#include <QAbstractSocket>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <cstring>

namespace gcsdk {

namespace {
// 框架内置消息号（方案书 2.4.1 / 12.6）
// ★A-3 / A-14：消息号以 proto/framework/*.proto 为唯一权威。
//   0x0004 Logout（framework.proto:9）   —— 旧代码误用 0x0011
//   0x0011 Register（account.proto:13）  —— 旧代码把它当 Logout
//   0x0012 Reconnect（account.proto:15）
//   0x0013 RefreshToken（account.proto:16）
// ★B-2：常量统一由 3rdparty/framework_pb 提供（单一权威来源），此处不再重复定义，
//   避免"两处各写一份、改一处漏一处"。
using namespace framework_pb;

// protozero 风格的最小 varint / 字段写入（框架内置消息用 protobuf wire）
void put_varint(QByteArray& o, uint64_t v) {
    while (v >= 0x80) { o.append(static_cast<char>((v & 0x7F) | 0x80)); v >>= 7; }
    o.append(static_cast<char>(v));
}
void put_tag(QByteArray& o, int field, int wire) { put_varint(o, (uint64_t(field) << 3) | uint64_t(wire)); }
void put_len_field(QByteArray& o, int field, const QByteArray& v) {
    put_tag(o, field, 2);
    put_varint(o, uint64_t(v.size()));
    o.append(v);
}
void put_int_field(QByteArray& o, int field, uint64_t v) { put_tag(o, field, 0); put_varint(o, v); }

// 读取 varint
bool read_varint(const QByteArray& b, int& pos, uint64_t* out) {
    uint64_t v = 0; int shift = 0;
    for (;;) {
        if (pos >= b.size()) return false;
        uint8_t c = static_cast<uint8_t>(b[pos++]);
        v |= uint64_t(c & 0x7F) << shift;
        if ((c & 0x80) == 0) break;
        shift += 7;
        if (shift > 63) return false;
    }
    *out = v;
    return true;
}
// 取指定字段（wire type 2 = bytes / 0 = varint）的首个值
bool field_bytes(const QByteArray& b, int want, QByteArray* out) {
    int pos = 0;
    while (pos < b.size()) {
        uint64_t key = 0;
        if (!read_varint(b, pos, &key)) return false;
        const int fld = int(key >> 3), wt = int(key & 7);
        if (wt == 2) {
            uint64_t len = 0;
            if (!read_varint(b, pos, &len)) return false;
            if (fld == want) { *out = b.mid(pos, int(len)); return true; }
            pos += int(len);
        } else if (wt == 0) {
            uint64_t v = 0;
            if (!read_varint(b, pos, &v)) return false;
            if (fld == want) { out->clear(); put_varint(*out, v); return true; }
        } else if (wt == 5) {
            pos += 4;
        } else if (wt == 1) {
            pos += 8;
        } else {
            return false;
        }
    }
    return false;
}
bool field_int(const QByteArray& b, int want, int64_t* out) {
    QByteArray raw;
    if (!field_bytes(b, want, &raw)) return false;
    int pos = 0; uint64_t v = 0;
    if (!read_varint(raw, pos, &v)) return false;
    *out = int64_t(v);
    return true;
}
}  // namespace

GalaxySession::GalaxySession(QObject* parent)
    : QObject(parent), handlers_(0x1000, nullptr) {
    hbTimer_ = new QTimer(this);
    connect(hbTimer_, &QTimer::timeout, this, &GalaxySession::onHeartbeatTimer);
    rcTimer_ = new QTimer(this);
    rcTimer_->setSingleShot(true);
    connect(rcTimer_, &QTimer::timeout, this, &GalaxySession::onReconnectTimer);
}

GalaxySession::~GalaxySession() { disconnectFromServer(); }

void GalaxySession::setHeartbeatIntervalSec(int sec) {
    hbIntervalSec_ = sec;
    if (hbTimer_->isActive()) startHeartbeat();
}
void GalaxySession::setHeartbeatTimeoutSec(int sec) { hbTimeoutSec_ = sec; }
void GalaxySession::setToken(const QByteArray& a, const QByteArray& r) {
    accessToken_ = a; refreshToken_ = r;
}

void GalaxySession::setMessageHandler(quint16 msgId,
                                      std::function<void(const QByteArray&)> h) {
    if (handlers_.size() <= size_t(msgId)) handlers_.resize(size_t(msgId) + 1, nullptr);
    handlers_[msgId] = std::move(h);
}
void GalaxySession::setFallbackHandler(std::function<void(quint16, const QByteArray&)> h) {
    fallback_ = std::move(h);
}

void GalaxySession::connectToServer(const QString& host, quint16 port,
                                    const QString& wsHost, quint16 wsPort, Transport t) {
    host_ = host; port_ = port; wsHost_ = wsHost; wsPort_ = wsPort; transport_ = t;
    rxBuf_.clear();
    if (transport_ == Transport::Tcp) {
        tcp_ = new QTcpSocket(this);
        connect(tcp_, &QTcpSocket::connected, this, &GalaxySession::onTcpConnected);
        connect(tcp_, &QTcpSocket::readyRead, this, &GalaxySession::onTcpReadyRead);
        connect(tcp_, &QTcpSocket::errorOccurred, this,
                [this](QAbstractSocket::SocketError) { onSocketError(); });
        tcp_->connectToHost(host, port);
    } else {
        ws_ = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
        connect(ws_, &QWebSocket::connected, this, &GalaxySession::onWsConnected);
        connect(ws_, &QWebSocket::binaryMessageReceived, this,
                &GalaxySession::onWsBinaryMessageReceived);
        // ★Qt 5.15 只有 error(QAbstractSocket::SocketError)；errorOccurred 是 Qt 6.5 才引入的。
        //   且 QWebSocket 存在同名 getter `QAbstractSocket::SocketError error() const`，
        //   与信号构成重载，函数指针语法必须用 QOverload 消歧，否则编译报 ambiguous。
        connect(ws_, QOverload<QAbstractSocket::SocketError>::of(&QWebSocket::error), this,
                [this](QAbstractSocket::SocketError) { onSocketError(); });
        // ★WS 只发二进制帧、不分片（服务端收到 text 帧立即断开，见方案书 12.2）
        const QUrl u(QString("ws://%1:%2").arg(wsHost_).arg(wsPort_));
        ws_->open(u);
    }
}

void GalaxySession::disconnectFromServer() {
    hbTimer_->stop();
    rcTimer_->stop();
    if (tcp_) { tcp_->disconnectFromHost(); tcp_->deleteLater(); tcp_ = nullptr; }
    if (ws_)  { ws_->close(); ws_->deleteLater(); ws_ = nullptr; }
    connected_ = false;
    handshakeDone_ = false;
}

void GalaxySession::onTcpConnected() {
    connected_ = true;
    rcAttempt_ = 0;
    startHeartbeat();
    emit connected();
}
void GalaxySession::onWsConnected() {
    connected_ = true;
    rcAttempt_ = 0;
    startHeartbeat();
    emit connected();
}

void GalaxySession::onTcpReadyRead() {
    if (!tcp_) return;
    rxBuf_.append(tcp_->readAll());
    pumpIncoming(rxBuf_);
}
void GalaxySession::onWsBinaryMessageReceived(const QByteArray& msg) {
    // ★WS 帧的 payload 就是完整二进制帧（含 4B 长度头）
    rxBuf_.append(msg);
    pumpIncoming(rxBuf_);
}

void GalaxySession::pumpIncoming(const QByteArray& bytes) {
    // 转 std::vector 交给 Qt-free 的 frame_codec 解帧（★含 gzip 解压）
    std::vector<uint8_t> buf(bytes.begin(), bytes.end());
    std::size_t off = 0;
    for (;;) {
        std::vector<uint8_t> rest(buf.begin() + off, buf.end());
        transport::Frame f;
        std::size_t used = 0;
        const int rc = transport::parse_frame(rest, &f, &used);
        if (rc == 1) break;                 // 数据不足，等下一批
        if (rc == -1) {                     // 非法帧 → 按协议错误断开
            emit errorOccurred(-1, QStringLiteral("illegal frame, closing"));
            disconnectFromServer();
            return;
        }
        off += used;
        routeFrame(f.msg_id, QByteArray(reinterpret_cast<const char*>(f.payload.data()),
                                        int(f.payload.size())));
        if (off >= buf.size()) break;
    }
    if (off > 0) rxBuf_ = rxBuf_.mid(int(off));
}

void GalaxySession::routeFrame(quint16 msgId, const QByteArray& payload) {
    if (msgId < handlers_.size() && handlers_[msgId]) {
        handlers_[msgId](payload);
        return;
    }
    // 内置消息的默认处理
    if (msgId == kMsgVersionCheck) {
        int64_t code = 0;
        QByteArray msg;
        field_int(payload, 2, &code);
        field_bytes(payload, 3, &msg);
        emit versionChecked(code == 0, int(code), QString::fromUtf8(msg));
        return;
    }
    if (msgId == kMsgLogin || msgId == kMsgRegister) {
        // ★A-4：LoginResponse/RegisterResponse 字段号完全一致
        //   1=error_code 2=access_token 3=refresh_token 4=player_id 5=message
        int64_t code = 0, pid = 0;
        QByteArray at, rt, msg;
        field_int(payload, 1, &code);
        field_bytes(payload, 2, &at);
        field_bytes(payload, 3, &rt);
        field_int(payload, 4, &pid);
        field_bytes(payload, 5, &msg);
        if (code == 0) {
            accessToken_ = at; refreshToken_ = rt; playerId_ = int(pid);
            lastError_.clear();
        } else {
            lastError_ = QString::fromUtf8(msg);
        }
        if (msgId == kMsgRegister) {
            emit registerFinished(code == 0, int(code), QString::fromUtf8(msg));
            if (code == 0) login(user_, pwd_);   // 注册成功后自动登录
            return;
        }
        emit loggedIn(code == 0, int(code), QString::fromUtf8(msg));
        return;
    }
    if (msgId == kMsgReconnect) {
        int64_t code = 0, pid = 0;
        QByteArray msg;
        field_int(payload, 1, &code);
        field_int(payload, 2, &pid);
        field_bytes(payload, 3, &msg);
        if (code == 0) playerId_ = int(pid);
        emit reconnectFinished(code == 0, int(code), QString::fromUtf8(msg));
        return;
    }
    if (msgId == kMsgRefreshToken) {
        int64_t code = 0;
        QByteArray at, rt, msg;
        field_int(payload, 1, &code);
        field_bytes(payload, 2, &at);
        field_bytes(payload, 3, &rt);
        field_bytes(payload, 5, &msg);
        if (code == 0) { accessToken_ = at; refreshToken_ = rt; }   // ★轮换
        emit refreshFinished(code == 0, int(code), QString::fromUtf8(msg));
        return;
    }
    if (fallback_) fallback_(msgId, payload);
    emit messageReceived(msgId, payload);
}

void GalaxySession::sendGameMessage(quint16 msgId, const QByteArray& payload) {
    if (!connected_) return;
    std::vector<uint8_t> body(payload.begin(), payload.end());
    auto frame = transport::build_frame(msgId, body);   // ★出站恒不压缩（flags=0）
    QByteArray out(reinterpret_cast<const char*>(frame.data()), int(frame.size()));
    if (transport_ == Transport::Tcp) {
        if (tcp_) tcp_->write(out);
    } else {
        if (ws_) ws_->sendBinaryMessage(out);   // ★只发二进制、不分片
    }
}

QByteArray GalaxySession::packSimple(quint16, const std::vector<std::pair<int, QByteArray>>&) const {
    return {};
}

void GalaxySession::sendVersionCheck(const QString& clientVersion) {
    QByteArray body;
    put_len_field(body, 1, clientVersion.toUtf8());
    sendGameMessage(kMsgVersionCheck, body);
}
void GalaxySession::login(const QString& user, const QString& pwd) {
    user_ = user; pwd_ = pwd;
    QByteArray body;
    put_len_field(body, 1, user.toUtf8());
    put_len_field(body, 2, pwd.toUtf8());
    sendGameMessage(kMsgLogin, body);
}
// ★A-3：0x0004 Logout{int32 reason=1}（framework.proto:38-40）
void GalaxySession::logout() {
    QByteArray body;
    put_int_field(body, 1, 1);          // reason = 1（客户端主动退出）
    sendGameMessage(kMsgLogout, body);
}
void GalaxySession::registerAccount(const QString& user, const QString& pwd) {
    user_ = user; pwd_ = pwd;
    QByteArray body;
    put_len_field(body, 1, user.toUtf8());
    put_len_field(body, 2, pwd.toUtf8());
    sendGameMessage(kMsgRegister, body);
}
bool GalaxySession::registerThenLogin(const QString& user, const QString& pwd) {
    registerAccount(user, pwd);         // 成功后在 routeFrame 内自动 login
    return true;
}
// ★A-14：0x0012 Reconnect{string access_token=1}
void GalaxySession::reconnectWithToken() {
    if (accessToken_.isEmpty()) return;
    QByteArray body;
    put_len_field(body, 1, accessToken_);
    sendGameMessage(kMsgReconnect, body);
}
// ★A-14：0x0013 RefreshToken{string refresh_token=1}
void GalaxySession::refreshToken() {
    if (refreshToken_.isEmpty()) return;
    QByteArray body;
    put_len_field(body, 1, refreshToken_);
    sendGameMessage(kMsgRefreshToken, body);
}
void GalaxySession::sendHeartbeat() { sendGameMessage(kMsgHeartbeat, QByteArray()); }

void GalaxySession::startHeartbeat() {
    // ★间隔 30s（< 服务端 120s 超时，留 4 倍余量）；与 Ask 超时定时器互相独立
    hbTimer_->start(hbIntervalSec_ * 1000);
}
void GalaxySession::onHeartbeatTimer() {
    if (!connected_) return;
    // ★服务端对心跳**不回响应**（源码事实），故只发、不等回包
    sendHeartbeat();
}

void GalaxySession::onSocketError() {
    connected_ = false;
    hbTimer_->stop();
    emit disconnected();
    scheduleReconnect();
}
void GalaxySession::scheduleReconnect() {
    // 指数退避：1s→2s→4s→…→30s 封顶
    const int delay = std::min(30, 1 << std::min(rcAttempt_, 5)) * 1000;
    ++rcAttempt_;
    rcTimer_->start(delay);
}
void GalaxySession::onReconnectTimer() {
    const Transport t = transport_;
    const QString h = host_; const quint16 p = port_;
    const QString wh = wsHost_; const quint16 wp = wsPort_;
    disconnectFromServer();
    connectToServer(h, p, wh, wp, t);
    // ★⑤ 相位错开：重连成功后立即补发一次心跳校准（在 connected 槽里 startHeartbeat 已覆盖）
}

}  // namespace gcsdk
