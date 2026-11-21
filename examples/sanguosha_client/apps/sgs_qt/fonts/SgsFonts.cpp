#include "SgsFonts.h"

#include <QCoreApplication>
#include <QDir>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QStringList>

namespace {

QStringList candidateDirs() {
    QStringList out;
    const QString ext = qEnvironmentVariable("SGS_ART_DIR").trimmed();
    if (!ext.isEmpty()) out << QDir(ext).filePath(QStringLiteral("fonts"));
    const QString exeDir = QCoreApplication::applicationDirPath();
    if (!exeDir.isEmpty()) out << QDir(exeDir).filePath(QStringLiteral("../share/sanguosha/fonts"));
    out << QStringLiteral(":/fonts");
    return out;
}

bool supportsSimplifiedChinese(const QString& family) {
    const QFontDatabase db;
    return db.writingSystems(family).contains(QFontDatabase::SimplifiedChinese);
}

}  // namespace

namespace SgsFonts {

Report install(QGuiApplication* app) {
    Report r;
    r.dirs = candidateDirs();

    QStringList loaded;
    for (const QString& dirPath : r.dirs) {
        const QDir dir(dirPath);
        if (!dir.exists()) continue;
        const QStringList files = dir.entryList(
            {QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
             QStringLiteral("*.TTF"), QStringLiteral("*.OTF")},
            QDir::Files);
        for (const QString& file : files) {
            const int id = QFontDatabase::addApplicationFont(dir.filePath(file));
            if (id < 0) continue;
            ++r.files;
            const QStringList fams = QFontDatabase::applicationFontFamilies(id);
            for (const QString& fam : fams) {
                if (!fam.isEmpty() && !loaded.contains(fam)) loaded << fam;
            }
        }
    }
    r.loadedFamilies = loaded;

    // 候选顺序：内嵌 / 外部字体优先；其后是 Windows / Linux / macOS 常见中文字体。
    // ★这些名字只用于「字体库中是否存在」的探测，不是硬编码资源路径。
    QStringList prefs = loaded;
    const QStringList systemCandidates = {
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Microsoft YaHei"),
        QStringLiteral("Noto Sans CJK SC"),
        QStringLiteral("Source Han Sans SC"),
        QStringLiteral("SimHei"),
        QStringLiteral("SimSun"),
        QStringLiteral("WenQuanYi Micro Hei"),
        QStringLiteral("PingFang SC")
    };
    for (const QString& name : systemCandidates) {
        if (!prefs.contains(name)) prefs << name;
    }

    const QFontDatabase db;
    const QStringList installed = db.families();
    QStringList usable;
    for (const QString& name : prefs) {
        if (installed.contains(name) && !usable.contains(name)) usable << name;
    }

    // 首选：第一个能写简体中文的家族（内嵌字体若不含中文字形则自然落到系统字体）。
    for (const QString& name : usable) {
        if (supportsSimplifiedChinese(name)) {
            r.chosenFamily = name;
            r.cjk = true;
            break;
        }
    }
    if (r.chosenFamily.isEmpty() && !usable.isEmpty()) r.chosenFamily = usable.first();

    // Qt 5.13+ 支持 setFamilies：首选 + 回落链一次性交给 Qt 的字体匹配器。
    if (app != nullptr && !usable.isEmpty()) {
        QFont f = QGuiApplication::font();
        f.setFamilies(usable);
        app->setFont(f);
    }
    return r;
}

}  // namespace SgsFonts
