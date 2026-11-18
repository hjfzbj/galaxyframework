// modules/game/src/chat_list_model.cpp
#include "chat_list_model.h"
#include <QDateTime>

ChatListModel::ChatListModel(QObject* parent) : QAbstractListModel(parent) {}

int ChatListModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

QVariant ChatListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size()) return QVariant();
    if (role == Qt::DisplayRole) {
        return rows_.at(index.row()).toMap().value(QStringLiteral("message"));
    }
    const QByteArray name = roleNames().value(role);
    if (name.isEmpty()) return QVariant();
    return rows_.at(index.row()).toMap().value(QString::fromUtf8(name));
}

QHash<int, QByteArray> ChatListModel::roleNames() const {
    return {
        { ChannelRole, QByteArrayLiteral("channel") },
        { SenderIdRole, QByteArrayLiteral("senderId") },
        { SenderNameRole, QByteArrayLiteral("senderName") },
        { MessageRole, QByteArrayLiteral("message") },
        { TimestampRole, QByteArrayLiteral("timestamp") },
        { TimeTextRole, QByteArrayLiteral("timeText") },
        { KindRole, QByteArrayLiteral("kind") },
        { SystemRole, QByteArrayLiteral("system") }
    };
}

QVariantMap ChatListModel::normalize(QVariantMap message) {
    if (!message.contains(QStringLiteral("kind"))) {
        message[QStringLiteral("kind")] = Chat;
    }
    const int kind = message.value(QStringLiteral("kind")).toInt();
    message[QStringLiteral("system")] = (kind != Chat);
    const qint64 ts = message.value(QStringLiteral("timestamp")).toLongLong();
    if (ts > 0) {
        message[QStringLiteral("timeText")] =
            QDateTime::fromMSecsSinceEpoch(ts).toString(QStringLiteral("HH:mm:ss"));
    } else if (!message.contains(QStringLiteral("timeText"))) {
        message[QStringLiteral("timeText")] =
            QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
    }
    return message;
}

void ChatListModel::appendMessage(const QVariantMap& message) {
    if (rows_.size() >= kMaxRows) {
        beginRemoveRows(QModelIndex(), 0, 0);
        rows_.removeFirst();
        endRemoveRows();
    }
    beginInsertRows(QModelIndex(), rows_.size(), rows_.size());
    rows_.push_back(normalize(message));
    endInsertRows();
}

void ChatListModel::appendSystem(const QString& text) {
    QVariantMap m;
    m[QStringLiteral("message")] = text;
    m[QStringLiteral("kind")]    = System;
    appendMessage(m);
}

void ChatListModel::appendBattleLog(const QString& text) {
    QVariantMap m;
    m[QStringLiteral("message")] = text;
    m[QStringLiteral("kind")]    = BattleLog;
    appendMessage(m);
}

void ChatListModel::clear() {
    if (rows_.isEmpty()) return;
    beginResetModel();
    rows_.clear();
    endResetModel();
}
