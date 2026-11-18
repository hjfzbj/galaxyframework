// apps/sgs_qt/config/SgsLoginPrefs.cpp —— 见头文件注释（UI 方案书 4.5.2 A / 5.1）
#include "config/SgsLoginPrefs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace {
const char kObfuscationKey[] = "SgsLoginPrefs/2026-11";   // 轮转 XOR，非加密

QByteArray obfuscateBytes(const QByteArray& in) {
    QByteArray out = in;
    const int klen = static_cast<int>(sizeof(kObfuscationKey) - 1);
    for (int i = 0; i < out.size(); ++i)
        out[i] = out[i] ^ kObfuscationKey[i % klen];
    return out;
}
}  // namespace

SgsLoginPrefs::SgsLoginPrefs(QObject* parent) : QObject(parent) {
    const QString envDir = qEnvironmentVariable("SGS_CONFIG_DIR");
    const QString base = envDir.isEmpty()
                             ? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                             : envDir;
    // ★方案书 5.1 / 4.5.2 A 与 S10_ch5 验收文档写的都是 `login.json`：
    //   旧实现落 `login_prefs.json`，用户按文档去找文件会扑空（M-17 判据）。
    //   文件名跟随权威文档，类名 / 诊断键 `login_prefs.*` 保持不变。
    path_ = QDir(base).absoluteFilePath(QStringLiteral("login.json"));
}

QByteArray SgsLoginPrefs::obfuscate(const QString& plain) {
    // 十六进制编码，避免 JSON 里出现不可打印字节。
    return obfuscateBytes(plain.toUtf8()).toHex();
}

QString SgsLoginPrefs::deobfuscate(const QString& stored) {
    return QString::fromUtf8(obfuscateBytes(QByteArray::fromHex(stored.toUtf8())));
}

QVariantMap SgsLoginPrefs::load() {
    QVariantMap out;
    out[QStringLiteral("remember")] = false;
    out[QStringLiteral("account")]  = QString();
    out[QStringLiteral("password")] = QString();

    QFile f(path_);
    if (!f.open(QIODevice::ReadOnly)) return out;
    const QByteArray raw = f.readAll();
    f.close();

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return out;

    const QJsonObject o = doc.object();
    const bool remember = o.value(QStringLiteral("remember")).toBool(false);
    if (!remember) return out;              // 不记住时即使残留字段也不回填
    out[QStringLiteral("remember")] = true;
    out[QStringLiteral("account")]  = o.value(QStringLiteral("account")).toString();
    out[QStringLiteral("password")] = deobfuscate(o.value(QStringLiteral("password")).toString());
    return out;
}

bool SgsLoginPrefs::save(const QVariantMap& cfg) {
    const bool remember = cfg.value(QStringLiteral("remember")).toBool();
    if (!remember) { clear(); return true; }

    const QDir dir = QFileInfo(path_).absoluteDir();
    if (!dir.exists() && !QDir().mkpath(dir.absolutePath())) return false;

    QJsonObject o;
    o[QStringLiteral("version")]  = 1;
    o[QStringLiteral("remember")] = true;
    o[QStringLiteral("account")]  = cfg.value(QStringLiteral("account")).toString();
    o[QStringLiteral("password")] = QString::fromLatin1(
        obfuscate(cfg.value(QStringLiteral("password")).toString()));

    QSaveFile f(path_);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    return f.commit();
}

void SgsLoginPrefs::clear() {
    QFile::remove(path_);
}

bool SgsLoginPrefs::roundtripSelfTest() {
    // 纯离线往返：save → load → clear，验证「记住密码」真的会回填。
    const QVariantMap before = load();
    QVariantMap probe;
    probe[QStringLiteral("remember")] = true;
    probe[QStringLiteral("account")]  = QStringLiteral("selftest_user");
    probe[QStringLiteral("password")] = QStringLiteral("selftest_pwd_中文");
    if (!save(probe)) return false;
    const QVariantMap got = load();
    const bool ok = got.value(QStringLiteral("remember")).toBool()
                 && got.value(QStringLiteral("account")).toString() == QStringLiteral("selftest_user")
                 && got.value(QStringLiteral("password")).toString() == QStringLiteral("selftest_pwd_中文");
    // 恢复现场：原文件存在则原样写回，否则清掉。
    if (before.value(QStringLiteral("remember")).toBool()) save(before);
    else clear();
    return ok;
}
