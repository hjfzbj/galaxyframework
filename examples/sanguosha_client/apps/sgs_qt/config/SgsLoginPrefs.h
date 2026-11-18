// apps/sgs_qt/config/SgsLoginPrefs.h —— 登录页「记住密码」用户态持久化（UI 方案书 4.5.2 A / 5.1）
//
// ★语义边界（必须与 5.1 / 5.3 一起读）：本类**只持久化登录页表单的预填值**，
//   不是登录凭据缓存、不触发自动登录、不参与 SDK 的 setToken / login。
//   退出登录时 GameClient::logout() 仍按红线清 user_/pwd_ 并本地吊销 token，
//   因此「记住密码」与「退出登录后不得自动重登」不冲突。
// ★落盘位置与 SgsPvePrefs / SgsServerConfig 同源：SGS_CONFIG_DIR 优先，
//   否则 QStandardPaths::AppConfigLocation；QSaveFile 原子写；不写源码树与安装根。
// ★安全口径（方案书 4.5.2 A 已登记）：密码字段做**可逆混淆**（非加密），
//   只用于避免配置文件里明文可见，不提供任何安全保证；公共/共享机器请勿勾选。
//   用户取消勾选「记住密码」时 QML 调 clear() 立即删除整个文件。
#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class SgsLoginPrefs : public QObject {
    Q_OBJECT
public:
    explicit SgsLoginPrefs(QObject* parent = nullptr);

    // 返回 { remember:bool, account:QString, password:QString(已解码) }。
    // 文件缺失 / JSON 非法 → 全部回落空值，不抛错。
    Q_INVOKABLE QVariantMap load();

    // 写入表单预填值。remember=false 时等价于 clear()。
    Q_INVOKABLE bool save(const QVariantMap& cfg);

    // 删除用户态文件（取消勾选 / 「退出登录并清除记住的账号」）
    Q_INVOKABLE void clear();

    // 诊断：实际读写路径（L2 门禁断言「不在源码树 / 安装根」用）
    Q_INVOKABLE QString configPath() const { return path_; }

    // 离线自检（--dump-login-prefs 打印，不落盘、不输出密码明文）
    Q_INVOKABLE bool roundtripSelfTest();

private:
    static QByteArray obfuscate(const QString& plain);
    static QString deobfuscate(const QString& stored);

    QString path_;
};
