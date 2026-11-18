// modules/game/src/variant_list_model.cpp
#include "variant_list_model.h"

VariantListModel::VariantListModel(QObject* parent) : QAbstractListModel(parent) {}

int VariantListModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : items_.size();
}

QVariant VariantListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= items_.size()) return QVariant();
    if (role == ItemRole) return items_.at(index.row());
    return QVariant();
}

QHash<int, QByteArray> VariantListModel::roleNames() const {
    return { { ItemRole, QByteArrayLiteral("item") } };
}

void VariantListModel::setItems(const QVariantList& items) {
    beginResetModel();
    items_ = items;
    endResetModel();
}

void VariantListModel::appendItem(const QVariantMap& item) {
    beginInsertRows(QModelIndex(), items_.size(), items_.size());
    items_.push_back(item);
    endInsertRows();
}

void VariantListModel::clear() {
    if (items_.isEmpty()) return;
    beginResetModel();
    items_.clear();
    endResetModel();
}
