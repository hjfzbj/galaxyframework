// modules/game/include/chat_list_model.h —— 聊天/战报列表（方案书 12.4.1 冻结契约）
//
// ★QtCore only。既承载 ChatPush（0x0048），也承载本地系统/战报行。
#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>

class ChatListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        ChannelRole = Qt::UserRole + 1, SenderIdRole, SenderNameRole, MessageRole,
        TimestampRole, TimeTextRole, KindRole, SystemRole
    };
    enum Kind { Chat = 0, System = 1, BattleLog = 2 };

    explicit ChatListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void appendMessage(const QVariantMap& message);
    void appendSystem(const QString& text);
    // ★契约扩项③（2026-11-16）：Q_INVOKABLE 让 QML 也能写一行战报。
    //   背景：服务端 0x1112 GameLogPush 的发送点 `GameSession::send_game_log_push`
    //   至今**零调用**（只有编码器），出牌记录框在真机上恒为「暂无战报」；而
    //   10.2 方案 B 本来就允许「EventFxLayer 本地生成战报行」。开放本入口后，
    //   客户端只对**事件里确实存在的权威字段**（如 reason="punish"）生成文本，
    //   文案仍然只在 i18n.js 一处维护（V2-15/V2-18 的分表纪律不破）。
    Q_INVOKABLE void appendBattleLog(const QString& text);
    void clear();
    Q_INVOKABLE int count() const { return rows_.size(); }
    QVariantList messages() const { return rows_; }

    static constexpr int kMaxRows = 500;

private:
    static QVariantMap normalize(QVariantMap message);

    QVariantList rows_;
};
