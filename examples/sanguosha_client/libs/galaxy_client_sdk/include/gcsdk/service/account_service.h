// gcsdk/service/account_service.h —— 框架账号消息 typed 封装（0x0010–0x0016）
//
// login/register/reconnect/refresh 由 GalaxySession 内置处理（token 持久化在
// session 层，方案书 12.2），本服务只做信号转发；device/custom/change_password
// 由本服务编解码。字段号权威：proto/framework/account.proto。
#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>

namespace gcsdk {

class GalaxySession;

class AccountService : public QObject {
    Q_OBJECT
public:
    explicit AccountService(GalaxySession* session, QObject* parent = nullptr);

    // 转发到 GalaxySession（统一调用入口，业务层无需同时持有两者）
    void login(const QString& user, const QString& password);
    void registerAccount(const QString& user, const QString& password);
    void registerThenLogin(const QString& user, const QString& password);
    void logout();
    void reconnectWithToken();
    void refreshToken();

    // DeviceAuthRequest{1=device_id} / CustomAuthRequest{1=custom_id}
    void deviceAuth(const QString& deviceId);
    void customAuth(const QString& customId);
    // ChangePasswordRequest{1=old_password 2=new_password}
    void changePassword(const QString& oldPassword, const QString& newPassword);

signals:
    // 与 GalaxySession 同名语义的转发信号（业务层可只依赖本服务）
    void loggedIn(bool ok, int code, const QString& message);
    void registerFinished(bool ok, int code, const QString& message);
    void reconnectFinished(bool ok, int code, const QString& message);
    void refreshFinished(bool ok, int code, const QString& message);
    // 0x0014/0x0015：响应体与 LoginResponse 同形（token + player_id）
    void authFinished(bool ok, int code, const QString& message,
                      const QString& accessToken, const QString& refreshToken,
                      int playerId);
    void changePasswordFinished(bool ok, int code, const QString& message);
    void errorOccurred(int code, const QString& message);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);

    GalaxySession* session_ = nullptr;
};

}  // namespace gcsdk
