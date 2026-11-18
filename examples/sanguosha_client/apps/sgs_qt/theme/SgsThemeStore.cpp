#include "SgsThemeStore.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>

namespace {

const char* const kBaseName = "default";
const char* const kQrcThemeDir = ":/theme";
const char* const kBaseThemePath = ":/theme/default.json";

// 3.8.7「加载：读 JSON → **校验 version** → 合并」。
// 本程序能理解的最高主题包版本。高于它的包按"未知格式"处理：告警 + 整包忽略，
// 由基线 default.json 继续兜底 —— 这样用户拿未来版本的包来也不会把界面搞成无色。
constexpr int kSupportedVersion = 1;

// 这些键是"主题包元信息"，不进令牌表（否则会与 color.* 混在一起）
bool isMetaKey(const QString& k) {
    return k == QLatin1String("name") || k == QLatin1String("version");
}

// 返回 false 表示该包版本不被支持，调用方必须整包跳过（不是逐键跳过）
bool versionSupported(const QVariantMap& m, const QString& path) {
    if (!m.contains(QStringLiteral("version"))) return true;  // 缺省按当前版本处理
    bool ok = false;
    const int v = m.value(QStringLiteral("version")).toInt(&ok);
    if (!ok) {
        qWarning().noquote() << "[sgs_theme] 主题包 version 不是整数，已忽略：" << path;
        return false;
    }
    if (v > kSupportedVersion) {
        qWarning().noquote() << "[sgs_theme] 主题包 version" << v
                             << "高于本程序支持的" << kSupportedVersion
                             << "，已忽略并回落 default：" << path;
        return false;
    }
    return true;
}

}  // namespace

SgsThemeStore::SgsThemeStore(QObject* parent) : QObject(parent) {
    themeName_ = QString::fromLatin1(kBaseName);
    reload();
}

QString SgsThemeStore::externalDir() const {
    const QString root = qEnvironmentVariable("SGS_ART_DIR").trimmed();
    if (root.isEmpty()) return QString();
    return QDir(root).filePath(QStringLiteral("theme"));
}

QString SgsThemeStore::installedDir() const {
    // 安装布局（总体方案书 2.6.5）：<root>/bin/sgs_qt.exe 与 <root>/share/sanguosha/theme/
    // 因此主题目录 = exeDir/../share/sanguosha/theme。与 G-07 的 sgs_find_data_file()
    // 查 exeDir/../share/sanguosha/data/ 是同一条约定，不新增口径。
    const QString exeDir = QCoreApplication::applicationDirPath();
    if (exeDir.isEmpty()) return QString();
    return QDir(exeDir).filePath(QStringLiteral("../share/sanguosha/theme"));
}

QStringList SgsThemeStore::availableThemes() const {
    QSet<QString> names;

    const QDir qrcDir(QString::fromLatin1(kQrcThemeDir));
    const QStringList qrcFiles = qrcDir.entryList({QStringLiteral("*.json")}, QDir::Files);
    for (const QString& f : qrcFiles) names.insert(QFileInfo(f).completeBaseName());

    // 安装目录：cmake --install 把 resources/theme/*.json 落到 share/sanguosha/theme，
    // 必须参与枚举，否则用户新增的主题包在下拉里永远看不到（3.8.7）。
    const QString inst = installedDir();
    if (!inst.isEmpty()) {
        const QDir instDir(inst);
        const QStringList instFiles = instDir.entryList({QStringLiteral("*.json")}, QDir::Files);
        for (const QString& f : instFiles) names.insert(QFileInfo(f).completeBaseName());
    }

    const QString ext = externalDir();
    if (!ext.isEmpty()) {
        const QDir extDir(ext);
        const QStringList extFiles = extDir.entryList({QStringLiteral("*.json")}, QDir::Files);
        for (const QString& f : extFiles) names.insert(QFileInfo(f).completeBaseName());
    }

    QStringList out(names.begin(), names.end());
    out.sort(Qt::CaseInsensitive);
    // default 永远排第一，且永远存在（即使有人误删它也会被补回名字）
    out.removeAll(QString::fromLatin1(kBaseName));
    out.prepend(QString::fromLatin1(kBaseName));
    return out;
}

QVariant SgsThemeStore::token(const QString& key) const {
    return tokens_.value(key);
}

QVariantMap SgsThemeStore::readJson(const QString& path, bool* ok) {
    if (ok) *ok = false;
    QFile f(path);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) return {};
    const QByteArray raw = f.readAll();
    f.close();
    QJsonParseError perr{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &perr);
    if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
        // 主题包损坏属于"用户资源非法"，按 3.5 兜底纪律降级为告警而非崩溃
        qWarning().noquote() << "[sgs_theme] 主题包解析失败，已忽略：" << path
                             << "offset=" << perr.offset << perr.errorString();
        return {};
    }
    if (ok) *ok = true;
    return doc.object().toVariantMap();
}

void SgsThemeStore::mergeInto(QVariantMap* dst, const QVariantMap& src, const QString& prefix) {
    for (auto it = src.constBegin(); it != src.constEnd(); ++it) {
        const QString full = prefix.isEmpty() ? it.key() : (prefix + QLatin1Char('.') + it.key());
        // 嵌套对象（color / fx / font / size …）展开成扁平点分键，QML 侧好查
        if (it.value().type() == QVariant::Map) {
            mergeInto(dst, it.value().toMap(), full);
            continue;
        }
        if (isMetaKey(full)) continue;
        dst->insert(full, it.value());
    }
}

void SgsThemeStore::reload() {
    QVariantMap merged;

    // ① 基线：内嵌 default.json（程序自带，不属用户资源）
    bool ok = false;
    const QVariantMap base = readJson(QString::fromLatin1(kBaseThemePath), &ok);
    if (!ok) {
        // 这是构建期事故（qrc 少文件），不是运行期资源缺失；仍不崩溃，界面会退化为
        // 透明配色，日志给出明确指引。
        qCritical().noquote()
            << "[sgs_theme] 内嵌基线主题缺失：:/theme/default.json —— "
               "请检查 apps/sgs_qt/resources/resources.qrc 是否收录 resources/theme/default.json";
    }
    mergeInto(&merged, base, QString());

    // ② 基线覆盖层（低 → 高）：安装目录 default.json → SGS_ART_DIR/theme/default.json
    //    ★这一层不可省：CMakeLists.txt 的 install 规则把 resources/theme/*.json 装到
    //      share/sanguosha/theme，总体方案书 2.6.5 要求"主题包随安装只读落盘"。
    //      不读它，V3-25「只改源码树 default.json → 按 2.6.1 重新安装 + 重启即生效」
    //      就是假的（内嵌 qrc 只有在重新**编译**时才更新）。
    //      文件不存在时 readJson 静默返回，不产生告警。
    {
        QStringList layers;
        const QString inst = installedDir();
        if (!inst.isEmpty()) layers << QDir(inst).filePath(QStringLiteral("default.json"));
        const QString ext = externalDir();
        if (!ext.isEmpty()) layers << QDir(ext).filePath(QStringLiteral("default.json"));
        for (const QString& p : layers) {
            bool okLayer = false;
            const QVariantMap over = readJson(p, &okLayer);
            if (okLayer && versionSupported(over, p)) mergeInto(&merged, over, QString());
        }
    }

    // ③ 当前主题包：优先级 SGS_ART_DIR > 安装目录 > 内嵌 qrc（见头文件说明）
    if (themeName_ != QLatin1String(kBaseName)) {
        QString chosen;

        const QString ext = externalDir();
        if (!ext.isEmpty()) {
            const QString p = QDir(ext).filePath(themeName_ + QStringLiteral(".json"));
            if (QFileInfo::exists(p)) chosen = p;
        }
        if (chosen.isEmpty()) {
            const QString inst = installedDir();
            if (!inst.isEmpty()) {
                const QString p = QDir(inst).filePath(themeName_ + QStringLiteral(".json"));
                if (QFileInfo::exists(p)) chosen = p;
            }
        }
        if (chosen.isEmpty()) {
            const QString p = QStringLiteral(":/theme/%1.json").arg(themeName_);
            if (QFileInfo::exists(p)) chosen = p;
        }

        if (chosen.isEmpty()) {
            // 3.8.7：缺包回落 default.json，不整包丢弃
            qWarning().noquote() << "[sgs_theme] 主题包不存在，回落 default：" << themeName_;
            themeName_ = QString::fromLatin1(kBaseName);
        } else {
            bool ok2 = false;
            const QVariantMap over = readJson(chosen, &ok2);
            if (ok2 && versionSupported(over, chosen)) {
                mergeInto(&merged, over, QString());
            } else if (ok2) {
                // 版本不支持：不静默半合并，整包忽略并回落 default（3.8.7 校验 version）
                themeName_ = QString::fromLatin1(kBaseName);
            }
        }
    }

    tokens_ = merged;
    ++revision_;
    emit changed();
}

bool SgsThemeStore::loadTheme(const QString& name) {
    const QString want = name.trimmed().isEmpty() ? QString::fromLatin1(kBaseName) : name.trimmed();
    if (want != themeName_) themeName_ = want;
    reload();
    return themeName_ == want;
}
