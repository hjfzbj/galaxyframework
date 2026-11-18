// src/service/account_service.cpp —— 账号消息 typed 封装实现（字段号见 account.proto）
#include "gcsdk/service/account_service.h"
#include "gcsdk/session/galaxy_session.h"
#include "framework_pb.h"
#include "service_util.h"

namespace gcsdk {

using namespace framework_pb;

AccountService::AccountService(GalaxySession* session, QObject* parent)
    : QObject(parent), session_(session) {
    if (session_ == nullptr) return;
    connect(session_, &GalaxySession::loggedIn, this, &AccountService::loggedIn);
    connect(session_, &GalaxySession::registerFinished, this,
            &AccountService::registerFinished);
    connect(session_, &GalaxySession::reconnectFinished, this,
            &AccountService::reconnectFinished);
    connect(session_, &GalaxySession::refreshFinished, this,
            &AccountService::refreshFinished);
    connect(session_, &GalaxySession::messageReceived, this, &AccountService::onMessage);
}

void AccountService::login(const QString& user, const QString& password) {
    session_->login(user, password);
}
void AccountService::registerAccount(const QString& user, const QString& password) {
    session_->registerAccount(user, password);
}
void AccountService::registerThenLogin(const QString& user, const QString& password) {
    session_->registerThenLogin(user, password);
}
void AccountService::logout() { session_->logout(); }
void AccountService::reconnectWithToken() { session_->reconnectWithToken(); }
void AccountService::refreshToken() { session_->refreshToken(); }

void AccountService::deviceAuth(const QString& deviceId) {
    session_->sendGameMessage(kMsgDeviceAuth,
        detail::qb(encode_device_auth(detail::sb(deviceId.toUtf8()))));
}

void AccountService::customAuth(const QString& customId) {
    session_->sendGameMessage(kMsgCustomAuth,
        detail::qb(encode_custom_auth(detail::sb(customId.toUtf8()))));
}

void AccountService::changePassword(const QString& oldPassword,
                                    const QString& newPassword) {
    session_->sendGameMessage(kMsgChangePassword,
        detail::qb(encode_change_password(detail::sb(oldPassword.toUtf8()),
                                          detail::sb(newPassword.toUtf8()))));
}

void AccountService::onMessage(quint16 msgId, const QByteArray& payload) {
    switch (msgId) {
    case kMsgDeviceAuth:
    case kMsgCustomAuth: {
        const LoginResult r = parse_login_response(detail::sb(payload));
        if (r.error_code != 0) emit errorOccurred(r.error_code, QString::fromStdString(r.message));
        emit authFinished(r.error_code == 0, r.error_code,
                          QString::fromStdString(r.message),
                          QString::fromStdString(r.access_token),
                          QString::fromStdString(r.refresh_token), r.player_id);
        break;
    }
    case kMsgChangePassword: {
        int32_t code = 0;
        const std::string msg = parse_change_password_response(detail::sb(payload), &code);
        if (code != 0) emit errorOccurred(code, QString::fromStdString(msg));
        emit changePasswordFinished(code == 0, code, QString::fromStdString(msg));
        break;
    }
    default:
        break;
    }
}

}  // namespace gcsdk
