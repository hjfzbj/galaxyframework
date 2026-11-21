#include "client_extra_data.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace sgs_extra {
namespace {

QString readText(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QString();
    return QString::fromUtf8(f.readAll());
}

int kingdomFromName(const QString& name) {
    const QString k = name.trimmed().toUpper();
    if (k == QLatin1String("SHU")) return 0;
    if (k == QLatin1String("WU")) return 1;
    if (k == QLatin1String("WEI")) return 2;
    if (k == QLatin1String("QUN")) return 3;
    if (k == QLatin1String("JIN")) return 4;
    if (k == QLatin1String("DEMON")) return 5;
    return -1;
}

QString kingdomDisplay(int kingdom) {
    switch (kingdom) {
    case 0: return QStringLiteral("蜀");
    case 1: return QStringLiteral("吴");
    case 2: return QStringLiteral("魏");
    case 3: return QStringLiteral("群");
    case 4: return QStringLiteral("晋");
    case 5: return QStringLiteral("神");
    default: return QStringLiteral("?");
    }
}

QString skillKind(const QString& cls, bool locked, bool lord) {
    if (locked) return QStringLiteral("locked");
    if (lord || cls.compare(QLatin1String("lord"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("zhugong");
    if (cls.compare(QLatin1String("active"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("active");
    return QStringLiteral("triggered");
}

}  // namespace

QString ExtraGameData::baseHeroId(const QString& id) {
    const int at = id.indexOf(QLatin1Char('@'));
    return at > 0 ? id.left(at) : id;
}

void ExtraGameData::reset() {
    heroes_.clear();
    cards_.clear();
    heroOrder_.clear();
}

void ExtraGameData::load(const QString& heroDir, const QString& cardDir) {
    reset();
    if (!heroDir.isEmpty()) {
        const QDir d(heroDir);
        const QStringList files =
            d.entryList(QStringList() << QStringLiteral("heroes_*.json"), QDir::Files, QDir::Name);
        for (const QString& f : files) {
            if (f == QLatin1String("heroes_standard.json")) continue;
            loadHeroFile(d.absoluteFilePath(f));
        }
    }
    if (!cardDir.isEmpty()) {
        const QDir d(cardDir);
        const QStringList cardFiles =
            d.entryList(QStringList() << QStringLiteral("cards_*.json"), QDir::Files, QDir::Name);
        for (const QString& f : cardFiles) {
            if (f == QLatin1String("cards_standard.json")) continue;
            if (f.startsWith(QLatin1String("cards_desc_"))) continue;
            loadCardFile(d.absoluteFilePath(f));
        }
        const QStringList descFiles =
            d.entryList(QStringList() << QStringLiteral("cards_desc_*.json"), QDir::Files, QDir::Name);
        for (const QString& f : descFiles) {
            if (f == QLatin1String("cards_desc_identity.json")) continue;  // 已由正式链路加载
            loadCardDescFile(d.absoluteFilePath(f));
        }
    }
}

void ExtraGameData::loadHeroFile(const QString& path) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(readText(path).toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QJsonObject root = doc.object();
    const QString pack = root.value(QStringLiteral("pack")).toString();
    const QJsonObject heroes = root.value(QStringLiteral("heroes")).toObject();
    for (auto it = heroes.constBegin(); it != heroes.constEnd(); ++it) {
        if (heroes_.contains(it.key())) continue;  // standard 先入者优先
        const QJsonObject h = it.value().toObject();
        Hero hero;
        hero.id = it.key();
        hero.name = h.value(QStringLiteral("name")).toString();
        if (hero.name.isEmpty()) hero.name = hero.id;
        hero.kingdom = kingdomFromName(h.value(QStringLiteral("kingdom")).toString());
        hero.kingdomName = kingdomDisplay(hero.kingdom);
        hero.pack = h.value(QStringLiteral("pack")).toString();
        if (hero.pack.isEmpty()) hero.pack = pack;
        hero.maxHp = h.value(QStringLiteral("max_hp")).toInt(4);
        hero.male = h.value(QStringLiteral("gender")).toString() != QLatin1String("female");
        hero.lord = h.value(QStringLiteral("lord")).toBool(false);
        const QJsonArray defs = h.value(QStringLiteral("skill_defs")).toArray();
        for (const QJsonValue& dv : defs) {
            const QJsonObject s = dv.toObject();
            QVariantMap sk;
            sk[QStringLiteral("id")] = s.value(QStringLiteral("id")).toString();
            sk[QStringLiteral("name")] = s.value(QStringLiteral("name")).toString();
            const bool locked = s.value(QStringLiteral("locked")).toBool(false);
            const bool lord = hero.lord && s.value(QStringLiteral("class")).toString()
                                                  == QLatin1String("lord");
            sk[QStringLiteral("locked")] = locked;
            sk[QStringLiteral("lord")] = lord;
            sk[QStringLiteral("desc")] = s.value(QStringLiteral("desc")).toString();
            sk[QStringLiteral("kind")] =
                skillKind(s.value(QStringLiteral("class")).toString(), locked, lord);
            hero.skills.push_back(sk);
        }
        heroes_.insert(hero.id, hero);
        heroOrder_.push_back(hero.id);
    }
}

void ExtraGameData::loadCardFile(const QString& path) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(readText(path).toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QString pack = doc.object().value(QStringLiteral("pack")).toString();
    for (const QJsonValue& cv : doc.object().value(QStringLiteral("cards")).toArray()) {
        const QJsonObject c = cv.toObject();
        Card card;
        card.code = c.value(QStringLiteral("code")).toString();
        if (card.code.isEmpty() || cards_.contains(card.code)) continue;
        card.name = c.value(QStringLiteral("name")).toString();
        card.type = c.value(QStringLiteral("type")).toString();
        card.pack = c.value(QStringLiteral("pack")).toString();
        if (card.pack.isEmpty()) card.pack = pack;
        card.range = c.value(QStringLiteral("range")).toInt(0);
        cards_.insert(card.code, card);
    }
}

void ExtraGameData::loadCardDescFile(const QString& path) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(readText(path).toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QJsonObject cards = doc.object().value(QStringLiteral("cards")).toObject();
    for (auto it = cards.constBegin(); it != cards.constEnd(); ++it) {
        const QJsonObject c = it.value().toObject();
        QStringList lines;
        for (const QJsonValue& uv : c.value(QStringLiteral("usages")).toArray()) {
            const QString t = uv.toObject().value(QStringLiteral("text")).toString().trimmed();
            if (!t.isEmpty()) lines.push_back(t);
        }
        if (lines.isEmpty()) {
            const QString t = c.value(QStringLiteral("text")).toString().trimmed();
            if (!t.isEmpty()) lines.push_back(t);
        }
        if (lines.isEmpty()) continue;
        if (!cards_.contains(it.key())) {
            Card card;
            card.code = it.key();
            cards_.insert(card.code, card);
        }
        cards_[it.key()].desc = lines.join(QStringLiteral("\n"));
    }
}

bool ExtraGameData::hasHero(const QString& id) const {
    return heroes_.contains(id) || heroes_.contains(baseHeroId(id));
}

QVariantMap ExtraGameData::heroInfo(const QString& id) const {
    QVariantMap out;
    if (id.isEmpty()) return out;
    auto it = heroes_.constFind(id);
    if (it == heroes_.constEnd()) it = heroes_.constFind(baseHeroId(id));
    if (it == heroes_.constEnd()) return out;
    const Hero& h = it.value();
    out[QStringLiteral("id")] = h.id;
    out[QStringLiteral("name")] = h.name;
    out[QStringLiteral("kingdom")] = h.kingdom;
    out[QStringLiteral("kingdomName")] = h.kingdomName;
    out[QStringLiteral("male")] = h.male;
    out[QStringLiteral("maxHp")] = h.maxHp;
    out[QStringLiteral("lord")] = h.lord;
    return out;
}

QVariantList ExtraGameData::heroSkills(const QString& id) const {
    QVariantList out;
    if (id.isEmpty()) return out;
    auto it = heroes_.constFind(id);
    if (it == heroes_.constEnd()) it = heroes_.constFind(baseHeroId(id));
    if (it == heroes_.constEnd()) return out;
    return it.value().skills;
}

QVariantList ExtraGameData::catalog() const {
    QVariantList out;
    for (const QString& id : heroOrder_) {
        const Hero& h = heroes_[id];
        QVariantMap m;
        m[QStringLiteral("id")] = h.id;
        m[QStringLiteral("name")] = h.name;
        m[QStringLiteral("kingdom")] = h.kingdom;
        m[QStringLiteral("kingdomName")] = h.kingdomName;
        m[QStringLiteral("maxHp")] = h.maxHp;
        m[QStringLiteral("lord")] = h.lord;
        m[QStringLiteral("pack")] = h.pack;
        out.push_back(m);
    }
    return out;
}

int ExtraGameData::cardCountOfPack(const QString& pack) const {
    if (pack.isEmpty()) return 0;
    int n = 0;
    for (auto it = cards_.constBegin(); it != cards_.constEnd(); ++it) {
        if (it.value().pack == pack) ++n;
    }
    return n;
}

bool ExtraGameData::cardDesc(const QString& code, QString* out) const {
    const auto it = cards_.constFind(code);
    if (it == cards_.constEnd() || it.value().desc.isEmpty()) return false;
    if (out != nullptr) *out = it.value().desc;
    return true;
}

QVariantMap ExtraGameData::card(const QString& code) const {
    QVariantMap out;
    const auto it = cards_.constFind(code);
    if (it == cards_.constEnd()) return out;
    out[QStringLiteral("code")] = it.value().code;
    out[QStringLiteral("name")] = it.value().name;
    out[QStringLiteral("type")] = it.value().type;
    out[QStringLiteral("pack")] = it.value().pack;
    out[QStringLiteral("range")] = it.value().range;
    out[QStringLiteral("desc")] = it.value().desc;
    return out;
}

QVariantList ExtraGameData::cards() const {
    QVariantList out;
    for (auto it = cards_.constBegin(); it != cards_.constEnd(); ++it) {
        QVariantMap m;
        m[QStringLiteral("code")] = it.value().code;
        m[QStringLiteral("name")] = it.value().name;
        m[QStringLiteral("type")] = it.value().type;
        m[QStringLiteral("pack")] = it.value().pack;
        m[QStringLiteral("range")] = it.value().range;
        m[QStringLiteral("desc")] = it.value().desc;
        out.push_back(m);
    }
    return out;
}

ExtraGameData& extra() {
    static ExtraGameData s;
    return s;
}

}  // namespace sgs_extra
