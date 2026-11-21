#ifndef SGS_CLIENT_EXTRA_DATA_H
#define SGS_CLIENT_EXTRA_DATA_H

// 第 13 章 13.1：客户端侧「数据目录新增包文件」聚合层。
//
// 背景：sgs_core 是只读同步副本，其 load_hero_db / load_card_db 只认
// heroes_standard.json / cards_standard.json，且每次加载都会清空旧表。
// 本章要求在数据目录新增 heroes_<pack>.json / cards_<pack>.json 后，
// 选将候选、技能区、卡牌名/描述、包张数统计都能看到新数据（EXP-02/EXP-03）。
//
// 因此这里在 modules/game 内部做一次**只增不改**的聚合：
//   · sgs_core 能查到的（standard）永远优先，行为不变；
//   · 查不到时回落到本聚合层（新增包）；
//   · 本类不是公共契约（无 Q_OBJECT / 无 Q_INVOKABLE），GameClient 与
//     MockGameClient 共用同一份实现，满足 13.3「单一实现」。
//
// 数据格式与 sgs_core/data 下现有文件一致：
//   heroes_*.json  { "pack": "...", "heroes": { "<id>": { name, kingdom,
//                    gender, max_hp, lord, skill_defs:[{id,name,class,
//                    locked,desc}] } } }
//   cards_*.json   { "cards": [ { name, code, type, suit, rank, pack, range } ] }
//   cards_desc_*.json { "cards": { "<code>": { "usages":[{text}], "text" } } }

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

namespace sgs_extra {

struct HeroSkill {
    QString id;
    QString name;
    QString desc;
    QString kind;
    bool locked = false;
    bool lord = false;
};

struct Hero {
    QString id;
    QString name;
    QString kingdomName;
    QString pack;
    int kingdom = -1;
    int maxHp = 4;
    bool male = true;
    bool lord = false;
    QVariantList skills;
};

struct Card {
    QString code;
    QString name;
    QString type;
    QString pack;
    QString desc;
    int range = 0;
};

class ExtraGameData {
public:
    void reset();

    // heroDir / cardDir 为已解析出的 standard 文件所在目录；不存在则忽略。
    void load(const QString& heroDir, const QString& cardDir);

    bool empty() const { return heroes_.isEmpty() && cards_.isEmpty(); }

    bool hasHero(const QString& id) const;
    QVariantMap heroInfo(const QString& id) const;   // {} = 未命中
    QVariantList heroSkills(const QString& id) const; // [] = 未命中
    QVariantList catalog() const;                    // 追加到 heroCatalog()

    int cardCountOfPack(const QString& pack) const;
    bool cardDesc(const QString& code, QString* out) const;
    QVariantMap card(const QString& code) const;     // {} = 未命中
    QVariantList cards() const;

    // EXP-04：guanyu@jxts → guanyu（无 @ 时原样返回）
    static QString baseHeroId(const QString& id);

private:
    void loadHeroFile(const QString& path);
    void loadCardFile(const QString& path);
    void loadCardDescFile(const QString& path);

    QHash<QString, Hero> heroes_;
    QHash<QString, Card> cards_;
    QStringList heroOrder_;
};

ExtraGameData& extra();

}  // namespace sgs_extra

#endif  // SGS_CLIENT_EXTRA_DATA_H
