// apps/sgs_qt/config/SgsReplayCatalog.cpp —— 见头文件注释（UI 方案书 4.5.7）
#include "config/SgsReplayCatalog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFileInfoList>
#include <QStandardPaths>
#include <algorithm>

namespace {
// mode_YYYYMMDD_HHMMSS_<id>_rXX.sgsr（12.4 命名约定）；取不到就显示「未知模式」。
QString modeOf(const QString& fileName) {
    const int tail = fileName.lastIndexOf(QStringLiteral("_r"));
    const int first = fileName.indexOf(QLatin1Char('_'));
    if (first <= 0) return QStringLiteral("未知模式");
    return fileName.left(first);
}
}  // namespace

SgsReplayCatalog::SgsReplayCatalog(QObject* parent) : QObject(parent) {
    dir_ = defaultDir();
}

QString SgsReplayCatalog::defaultDir() const {
    // 与 7.1.2 / 5.1 同一套位置策略：SGS_CONFIG_DIR 优先，其次用户态，最后运行时目录。
    const QString envDir = qEnvironmentVariable("SGS_CONFIG_DIR");
    if (!envDir.isEmpty()) return QDir(envDir).absoluteFilePath(QStringLiteral("replays"));
    const QString user = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (!user.isEmpty() && QDir(user + QStringLiteral("/replays")).exists())
        return QDir(user).absoluteFilePath(QStringLiteral("replays"));
    return QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("replays"));
}

void SgsReplayCatalog::setReplayDir(const QString& dir) {
    if (dir.isEmpty() || dir == dir_) return;
    dir_ = dir;
}

QVariantList SgsReplayCatalog::entries() {
    QVariantList out;
    QDir d(dir_);
    if (!d.exists()) return out;

    const QFileInfoList files = d.entryInfoList(QStringList() << QStringLiteral("*.sgsr"),
                                                QDir::Files | QDir::Readable, QDir::Time);
    for (const QFileInfo& fi : files) {
        QVariantMap row;
        row[QStringLiteral("name")]     = fi.fileName();
        row[QStringLiteral("path")]     = fi.absoluteFilePath();
        row[QStringLiteral("size")]     = static_cast<qint64>(fi.size());
        row[QStringLiteral("modified")] = fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        row[QStringLiteral("mode")]     = modeOf(fi.fileName());
        out.push_back(row);
    }
    return out;
}
