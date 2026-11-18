// apps/sgs_qt/config/SgsPvePrefs.cpp —— 见头文件注释（UI 方案书 7.1.2）
#include "config/SgsPvePrefs.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>

namespace {

QStringList toStrList(const QVariant& v) {
    QStringList out;
    for (const QVariant& item : v.toList()) {
        const QString s = item.toString().trimmed();
        if (s.isEmpty() || out.contains(s)) continue;   // 去空串、去重（顺序保持）
        out.push_back(s);
    }
    return out;
}

QVariantList toVariantList(const QStringList& l) {
    QVariantList out;
    out.reserve(l.size());
    for (const QString& s : l) out.push_back(s);
    return out;
}

}  // namespace

SgsPvePrefs::SgsPvePrefs(QObject* parent) : QObject(parent) {
    // 用户态：SGS_CONFIG_DIR 优先（测试与绿色部署），否则 AppConfigLocation。
    // ★与 SgsServerConfig 完全同源 —— 一个环境变量就能把整套用户态数据搬到临时目录。
    const QString envDir = qEnvironmentVariable("SGS_CONFIG_DIR");
    const QString base = envDir.isEmpty()
                             ? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                             : envDir;
    path_ = QDir(base).absoluteFilePath(QStringLiteral("pve.json"));
}

QVariantMap SgsPvePrefs::defaults() {
    QVariantMap d;
    d[QStringLiteral("seatCount")]    = 5;
    d[QStringLiteral("playTimeSec")]  = 30;
    // ★包清单默认留空：可用包由服务端 0x1040 下发，QML 拿 default_cfg 填；
    //   在这里写死 ["standard"] 就等于把系统边界复制进客户端，部署变更时会不一致。
    d[QStringLiteral("heroPacks")]    = QVariantList();
    d[QStringLiteral("cardPacks")]    = QVariantList();
    d[QStringLiteral("bannedHeroes")] = QVariantList();
    d[QStringLiteral("preferredHero")] = QString();
    return d;
}

QVariantMap SgsPvePrefs::sanitize(const QVariantMap& in) {
    const QVariantMap def = defaults();
    QVariantMap out;

    // 人数：3–8（方案书 7.1.2「人数下拉 3–8」；更窄的范围由 0x1040 的 min/max 决定，
    //   那是 QML 侧的控件约束，这里只做最后一道钳制）
    int seats = in.value(QStringLiteral("seatCount"), def.value(QStringLiteral("seatCount"))).toInt();
    if (seats < 3) seats = 3;
    if (seats > 8) seats = 8;
    out[QStringLiteral("seatCount")] = seats;

    // 单局时长：15–90（7.1.2 明文；≠ Ask 超时）
    int secs = in.value(QStringLiteral("playTimeSec"), def.value(QStringLiteral("playTimeSec"))).toInt();
    if (secs < 15) secs = 15;
    if (secs > 90) secs = 90;
    out[QStringLiteral("playTimeSec")] = secs;

    out[QStringLiteral("heroPacks")]    = toVariantList(toStrList(in.value(QStringLiteral("heroPacks"))));
    out[QStringLiteral("cardPacks")]    = toVariantList(toStrList(in.value(QStringLiteral("cardPacks"))));
    // 禁将上限 8（7.1.2）；超出的尾部丢弃（顺序即用户勾选顺序，稳定可复现）
    QStringList banned = toStrList(in.value(QStringLiteral("bannedHeroes")));
    while (banned.size() > 8) banned.removeLast();
    out[QStringLiteral("bannedHeroes")] = toVariantList(banned);

    QString pref = in.value(QStringLiteral("preferredHero")).toString().trimmed();
    if (!pref.isEmpty() && banned.contains(pref)) pref.clear();   // 点将不能同时被禁
    out[QStringLiteral("preferredHero")] = pref;
    return out;
}

QVariantMap SgsPvePrefs::load() {
    QFile f(path_);
    if (!f.open(QIODevice::ReadOnly)) return defaults();
    const QByteArray raw = f.readAll();
    f.close();
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return defaults();
    // 逐字段回落：某个字段缺失/类型错不该让整份配置失效
    QVariantMap merged = defaults();
    const QJsonObject o = doc.object();
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
        merged[it.key()] = it.value().toVariant();
    }
    return sanitize(merged);
}

bool SgsPvePrefs::save(const QVariantMap& cfg) {
    const QVariantMap clean = sanitize(cfg);
    const QDir dir = QFileInfo(path_).absoluteDir();
    if (!dir.exists() && !QDir().mkpath(dir.absolutePath())) return false;

    QJsonObject o;
    for (auto it = clean.constBegin(); it != clean.constEnd(); ++it) {
        o[it.key()] = QJsonValue::fromVariant(it.value());
    }
    // ★QSaveFile：写到同目录临时文件再原子 rename，进程崩溃不会留下半截 JSON。
    //   ★绝不写安装根 —— path_ 只来自用户态目录（见构造函数）。
    QSaveFile f(path_);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    return f.commit();
}

void SgsPvePrefs::reset() {
    QFile::remove(path_);
}
