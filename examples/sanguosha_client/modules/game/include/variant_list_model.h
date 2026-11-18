// modules/game/include/variant_list_model.h —— 通用 QVariantList 模型（QtCore only）
//
// 大厅房间列表 / 排行榜等结构不固定的列表统一用它承载：
// QML delegate 通过 `model.item.xxx` 读取字段。
// ★QStandardItemModel 属 QtGui，违反红线 1，故不得使用。
#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>

class VariantListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles { ItemRole = Qt::UserRole + 1 };

    explicit VariantListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setItems(const QVariantList& items);
    void appendItem(const QVariantMap& item);
    void clear();
    Q_INVOKABLE int count() const { return items_.size(); }
    QVariantList items() const { return items_; }

private:
    QVariantList items_;
};
