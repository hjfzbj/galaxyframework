// modules/game/include/player_list_model.h —— 座位/玩家列表（方案书 12.4.1 冻结契约）
//
// ★QtCore only（QAbstractListModel），严禁 Gui/Quick/Widgets。
// 行数据统一存 QVariantMap，role 名与 map 键一致，QML 可直接 model.nickname 访问。
#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include <QVariantMap>

class PlayerListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        SeatRole = Qt::UserRole + 1, PlayerIdRole, NicknameRole, HeroIdRole, HeroNameRole,
        KingdomRole, KingdomNameRole, HpRole, MaxHpRole, HandCountRole, RoleIdRole,
        RoleNameRole, RoleRevealedRole, AliveRole, FledRole, TrusteeRole, OnlineRole,
        ChainedRole, FlippedRole, EquipsRole, IsSelfRole, IsOwnerRole, IsLordRole,
        ReadyRole, ArmorRole, AiRole,
        // ★G-05 判定区 / ★G-06 装备槽位（5 槽结构化）
        JudgeAreaRole, EquipSlotsRole,
        // ★第 6 章 C-09 / C-12：同 IP 逐座位角标 + 防占座倒计时（只增不改）
        SameIpWithRole, PrepareRemainingMsRole, PrepareTotalMsRole,
        // SeatCard.qml 既有读法 remainingMs/totalMs 的正式别名（同一份数据）
        RemainingMsAliasRole, TotalMsAliasRole
    };

    explicit PlayerListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setPlayers(const QVariantList& players);
    void upsertPlayer(const QVariantMap& player);
    // ★C-09 / C-12：只更新**已存在**座位的展示字段（同 IP 角标 / 倒计时）。
    //   绝不插入新行——倒计时广播可能先于座位表到达，插入会造成空位误占位。
    void patchSeat(int seat, const QVariantMap& patch);
    // ★RoomDismiss / 离房：清掉所有座位的倒计时条，不残留旧秒数。
    void clearSeatTimers();
    void removePlayer(int seat);
    void clear();
    Q_INVOKABLE int count() const { return rows_.size(); }
    Q_INVOKABLE QVariantMap playerAt(int seat) const;
    QVariantList players() const { return rows_; }

    void setSelfSeat(int seat);
    void setSelfPlayerId(qint64 playerId);
    void setOwnerSeat(int seat);
    void setLordSeat(int seat);
    int  selfSeat() const { return selfSeat_; }

private:
    static void normalize(QVariantMap* row);
    void applyFlags();
    int indexOfSeat(int seat) const;

    QVariantList rows_;
    int selfSeat_  = -1;
    qint64 selfPlayerId_ = 0;
    int ownerSeat_ = -1;
    int lordSeat_  = -1;
};
