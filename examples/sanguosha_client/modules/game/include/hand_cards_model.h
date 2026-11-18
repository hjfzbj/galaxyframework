// modules/game/include/hand_cards_model.h —— 手牌列表（方案书 12.4.1 冻结契约）
//
// ★QtCore only。行数据来自服务端 CardInfo（id/suit/rank/type/name）或
//   本地状态镜像的 CardId；展示字段由 card_db 补全。
#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <cstdint>

class HandCardsModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        CardIdRole = Qt::UserRole + 1, RawIdRole, SuitRole, SuitNameRole, RankRole,
        RankNameRole, TypeRole, TypeNameRole, NameRole, NameCnRole, CodeRole,
        PlayableRole, GroupIdRole,
        RangeRole   // ★G-14：武器攻击范围（非武器恒 0，UI 只在武器槽显示）
    };

    explicit HandCardsModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setCards(const QVariantList& cards);
    void setPlayableIds(const QVector<uint32_t>& rawIds);
    void clear();
    Q_INVOKABLE int count() const { return rows_.size(); }
    Q_INVOKABLE QVariantMap cardAt(int row) const;
    QVariantList cards() const { return rows_; }

private:
    static QVariantMap normalize(const QVariantMap& card);

    QVariantList rows_;
};
