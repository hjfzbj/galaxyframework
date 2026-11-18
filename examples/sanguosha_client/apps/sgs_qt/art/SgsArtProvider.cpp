#include "SgsArtProvider.h"

#include "theme/SgsThemeStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QStringList>
#include <QVariant>

namespace {
// 缺图占位必须与图框"同尺寸、同语义、同交互"（3.5 兜底纪律 ②）：
// provider 返回全透明 1×1，QML 底层 HeroSilhouette / CardFrame 透出。
constexpr int kPlaceholderSide = 1;

// 主题包彻底损坏时的最后兜底值（等同 default.json 的 ratio 段）。
// ★正常运行不可达：只要 store 里有 ratio.*，就一律以主题包为准。
constexpr qreal kFallbackHeroRatio = 0.75;                 // 3:4
constexpr qreal kFallbackCardRatio = 62.0 / 87.0;          // 62:87
constexpr qreal kFallbackFocusHero = 0.30;
constexpr qreal kFallbackFocusCard = 0.50;
}  // namespace

SgsArtProvider::SgsArtProvider(const SgsThemeStore* store)
    : QQuickImageProvider(QQuickImageProvider::Image), store_(store) {}

qreal SgsArtProvider::tokenNum(const char* key, qreal fallback) const {
    if (store_ == nullptr) return fallback;
    const QVariant v = store_->token(QString::fromLatin1(key));
    if (!v.isValid()) return fallback;
    bool ok = false;
    const qreal n = v.toDouble(&ok);
    return (ok && n > 0.0) ? n : fallback;
}

QImage SgsArtProvider::placeholder() {
    QImage img(kPlaceholderSide, kPlaceholderSide, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    return img;
}

QString SgsArtProvider::externalImagesRoot() {
    const QString root = qEnvironmentVariable("SGS_ART_DIR").trimmed();
    if (root.isEmpty()) return QString();
    return QDir(root).filePath(QStringLiteral("images"));
}

QString SgsArtProvider::installedImagesRoot() {
    // 安装布局（总体方案书 2.6.5）：<root>/bin/sgs_qt.exe + <root>/share/sanguosha/images/
    // 与 G-07 的 sgs_find_data_file() 查 exeDir/../share/sanguosha/data/ 同一约定。
    const QString exeDir = QCoreApplication::applicationDirPath();
    if (exeDir.isEmpty()) return QString();
    return QDir(exeDir).filePath(QStringLiteral("../share/sanguosha/images"));
}

QString SgsArtProvider::locate(const QString& rel) {
    if (rel.isEmpty()) return QString();

    const QString ext = externalImagesRoot();
    if (!ext.isEmpty()) {
        const QString p = QDir(ext).filePath(rel);
        if (QFileInfo::exists(p)) return p;
    }
    const QString inst = installedImagesRoot();
    if (!inst.isEmpty()) {
        const QString p = QDir(inst).filePath(rel);
        if (QFileInfo::exists(p)) return p;
    }
    const QString qrc = QStringLiteral(":/art/images/") + rel;
    if (QFileInfo::exists(qrc)) return qrc;
    return QString();
}

QImage SgsArtProvider::normalise(const QImage& src, qreal targetRatio, qreal focusY,
                                 const QSize& requestedSize) {
    if (src.isNull()) return placeholder();
    if (targetRatio <= 0.0) return src;

    const qreal ws = src.width();
    const qreal hs = src.height();
    int wc = 0;
    int hc = 0;
    int x0 = 0;
    int y0 = 0;

    if (ws / hs > targetRatio) {
        // 源图过宽 → 裁左右、保留全高
        hc = src.height();
        wc = qRound(hs * targetRatio);
        x0 = qRound((ws - wc) / 2.0);
        y0 = 0;
    } else {
        // 源图过高 → 裁上下、保留全宽；focusY 决定保留哪一段（武将 0.30 偏上保头）
        wc = src.width();
        hc = qRound(ws / targetRatio);
        x0 = 0;
        y0 = qRound((hs - hc) * qBound(0.0, focusY, 1.0));
    }

    wc = qBound(1, wc, src.width());
    hc = qBound(1, hc, src.height());
    x0 = qBound(0, x0, src.width() - wc);
    y0 = qBound(0, y0, src.height() - hc);

    QImage cropped = src.copy(x0, y0, wc, hc);

    if (requestedSize.isValid() && requestedSize.width() > 0) {
        // ★输出比例恒等于 targetRatio：高度由宽度与比例推出来，绝不跟随 QML 传入的框高
        const int tw = requestedSize.width();
        const int th = qMax(1, qRound(tw / targetRatio));
        cropped = cropped.scaled(tw, th, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return cropped;
}

QString SgsArtProvider::findHeroFile(const QString& heroId) {
    // hero_id 的 '@' 转义为 '__'：guanyu@standard → heroes/standard/guanyu__standard.png
    QString base = heroId;
    QString pack = QStringLiteral("standard");
    const int at = heroId.indexOf(QLatin1Char('@'));
    if (at >= 0) {
        base = heroId.left(at);
        pack = heroId.mid(at + 1);
        if (pack.isEmpty()) pack = QStringLiteral("standard");
    }
    if (base.isEmpty()) return QString();

    const QString rel = QStringLiteral("heroes/%1/%2__%3.png").arg(pack, base, pack);
    return locate(rel);
}

QString SgsArtProvider::findCardFile(const QString& code) {
    if (code.isEmpty()) return QString();

    const QString relName = code + QStringLiteral(".png");

    // card/<code> 不带 pack：先标准包，再按各来源实际存在的包逐个找
    QStringList packs;
    packs << QStringLiteral("standard");
    for (const QString& root : {externalImagesRoot(), installedImagesRoot()}) {
        if (root.isEmpty()) continue;
        const QDir cards(QDir(root).filePath(QStringLiteral("cards")));
        if (!cards.exists()) continue;
        const QStringList dirs = cards.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString& d : dirs) {
            if (!packs.contains(d)) packs << d;
        }
    }

    for (const QString& pack : packs) {
        const QString hit = locate(QStringLiteral("cards/%1/%2").arg(pack, relName));
        if (!hit.isEmpty()) return hit;
    }
    return QString();
}

QImage SgsArtProvider::requestImage(const QString& id, QSize* size, const QSize& requestedSize) {
    QString key = id;
    const int q = key.indexOf(QLatin1Char('?'));
    if (q >= 0) key = key.left(q);
    key = key.trimmed();

    QString file;
    qreal ratio = kFallbackHeroRatio;
    qreal focus = kFallbackFocusHero;

    if (key.startsWith(QLatin1String("hero/"))) {
        file = findHeroFile(key.mid(5));
        // 3.1 / 3.4：比例与裁剪焦点只存在于主题包 ratio.*，不在 C++ 里写死
        ratio = tokenNum("ratio.hero", kFallbackHeroRatio);
        focus = tokenNum("ratio.focusHero", kFallbackFocusHero);
    } else if (key.startsWith(QLatin1String("card/"))) {
        file = findCardFile(key.mid(5));
        ratio = tokenNum("ratio.card", kFallbackCardRatio);
        focus = tokenNum("ratio.focusCard", kFallbackFocusCard);
    }

    QImage out;
    if (file.isEmpty()) {
        out = placeholder();
    } else {
        QImageReader reader(file);
        reader.setAutoTransform(true);
        const QImage src = reader.read();
        out = src.isNull() ? placeholder() : normalise(src, ratio, focus, requestedSize);
    }

    if (size) *size = out.size();
    return out;
}
