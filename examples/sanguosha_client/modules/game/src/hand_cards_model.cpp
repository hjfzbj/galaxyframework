// modules/game/src/hand_cards_model.cpp
#include "hand_cards_model.h"
#include "sgs/card.h"
#include "sgs/card_db.h"

HandCardsModel::HandCardsModel(QObject* parent) : QAbstractListModel(parent) {}

int HandCardsModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

QVariant HandCardsModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size()) return QVariant();
    if (role == Qt::DisplayRole) {
        return rows_.at(index.row()).toMap().value(QStringLiteral("nameCn"));
    }
    const QByteArray name = roleNames().value(role);
    if (name.isEmpty()) return QVariant();
    return rows_.at(index.row()).toMap().value(QString::fromUtf8(name));
}

QHash<int, QByteArray> HandCardsModel::roleNames() const {
    return {
        { CardIdRole, QByteArrayLiteral("cardId") },
        { RawIdRole, QByteArrayLiteral("rawId") },
        { SuitRole, QByteArrayLiteral("suit") },
        { SuitNameRole, QByteArrayLiteral("suitName") },
        { RankRole, QByteArrayLiteral("rank") },
        { RankNameRole, QByteArrayLiteral("rankName") },
        { TypeRole, QByteArrayLiteral("type") },
        { TypeNameRole, QByteArrayLiteral("typeName") },
        { NameRole, QByteArrayLiteral("name") },
        { NameCnRole, QByteArrayLiteral("nameCn") },
        { CodeRole, QByteArrayLiteral("code") },
        { PlayableRole, QByteArrayLiteral("playable") },
        { GroupIdRole, QByteArrayLiteral("groupId") },
        { RangeRole, QByteArrayLiteral("range") }      // ★G-14
    };
}

QVariantMap HandCardsModel::normalize(const QVariantMap& card) {
    QVariantMap row = card;
    const int raw = row.value(QStringLiteral("id"),
                              row.value(QStringLiteral("rawId"))).toInt();
    row[QStringLiteral("rawId")]  = raw;
    row[QStringLiteral("cardId")] = raw;

    const sgs::CardSpec* spec = sgs::card_spec(sgs::CardId{ static_cast<uint32_t>(raw) });
    if (spec != nullptr) {
        row[QStringLiteral("suit")]     = static_cast<int>(spec->suit);
        row[QStringLiteral("rank")]     = static_cast<int>(spec->rank);
        row[QStringLiteral("type")]     = static_cast<int>(spec->type);
        row[QStringLiteral("name")]     = static_cast<int>(spec->name);
        row[QStringLiteral("nameCn")]   = QString::fromStdString(spec->name_cn);
        row[QStringLiteral("code")]     = QString::fromStdString(spec->code);
        // ★G-14：攻击范围（CardSpec::range，仅武器有效）。此前模型不填，
        //   导致装备区/手牌区显示不出"范围 N"。
        row[QStringLiteral("range")]    = spec->range;
    }
    if (!row.contains(QStringLiteral("range"))) row[QStringLiteral("range")] = 0;
    if (!row.contains(QStringLiteral("nameCn"))) {
        row[QStringLiteral("nameCn")] = row.value(QStringLiteral("name"));
    }
    const int suit = row.value(QStringLiteral("suit")).toInt();
    const int rank = row.value(QStringLiteral("rank")).toInt();
    const int type = row.value(QStringLiteral("type")).toInt();
    row[QStringLiteral("suitName")] =
        QString::fromUtf8(sgs::to_string(static_cast<sgs::Suit>(suit)));
    row[QStringLiteral("rankName")] =
        QString::fromUtf8(sgs::to_string(static_cast<sgs::Rank>(rank)));
    row[QStringLiteral("typeName")] =
        QString::fromUtf8(sgs::to_string(static_cast<sgs::CardType>(type)));
    if (!row.contains(QStringLiteral("playable"))) row[QStringLiteral("playable")] = false;
    return row;
}

void HandCardsModel::setCards(const QVariantList& cards) {
    beginResetModel();
    rows_.clear();
    for (const QVariant& v : cards) rows_.push_back(normalize(v.toMap()));
    endResetModel();
}

void HandCardsModel::setPlayableIds(const QVector<uint32_t>& rawIds) {
    if (rows_.isEmpty()) return;
    for (int i = 0; i < rows_.size(); ++i) {
        QVariantMap row = rows_.at(i).toMap();
        const uint32_t raw = static_cast<uint32_t>(row.value(QStringLiteral("rawId")).toUInt());
        row[QStringLiteral("playable")] = rawIds.contains(raw);
        rows_[i] = row;
    }
    emit dataChanged(index(0, 0), index(rows_.size() - 1, 0),
                     { PlayableRole });
}

void HandCardsModel::clear() {
    if (rows_.isEmpty()) return;
    beginResetModel();
    rows_.clear();
    endResetModel();
}

QVariantMap HandCardsModel::cardAt(int row) const {
    if (row < 0 || row >= rows_.size()) return QVariantMap();
    return rows_.at(row).toMap();
}
