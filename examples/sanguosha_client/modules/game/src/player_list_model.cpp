// modules/game/src/player_list_model.cpp
#include "player_list_model.h"
#include "client_extra_data.h"
#include "sgs/hero_db.h"
#include "sgs/event.h"

namespace {

QString kingdom_name(uint32_t kingdom) {
    switch (static_cast<sgs::Kingdom>(kingdom)) {
    case sgs::Kingdom::SHU:   return QStringLiteral("蜀");
    case sgs::Kingdom::WU:    return QStringLiteral("吴");
    case sgs::Kingdom::WEI:   return QStringLiteral("魏");
    case sgs::Kingdom::QUN:   return QStringLiteral("群");
    case sgs::Kingdom::JIN:   return QStringLiteral("晋");
    case sgs::Kingdom::DEMON: return QStringLiteral("神");
    }
    return QStringLiteral("?");
}

QString role_name(uint32_t role) {
    switch (static_cast<sgs::RoleId>(role)) {
    case sgs::RoleId::LORD:   return QStringLiteral("主公");
    case sgs::RoleId::LOYAL:  return QStringLiteral("忠臣");
    case sgs::RoleId::REBEL:  return QStringLiteral("反贼");
    case sgs::RoleId::SPY:    return QStringLiteral("内奸");
    case sgs::RoleId::UNKNOWN: break;
    }
    return QString();
}

}  // namespace

PlayerListModel::PlayerListModel(QObject* parent) : QAbstractListModel(parent) {}

int PlayerListModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

QVariant PlayerListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size()) return QVariant();
    if (role == Qt::DisplayRole) {
        return rows_.at(index.row()).toMap().value(QStringLiteral("nickname"));
    }
    const QByteArray name = roleNames().value(role);
    if (name.isEmpty()) return QVariant();
    return rows_.at(index.row()).toMap().value(QString::fromUtf8(name));
}

QHash<int, QByteArray> PlayerListModel::roleNames() const {
    return {
        { SeatRole, QByteArrayLiteral("seat") },
        { PlayerIdRole, QByteArrayLiteral("playerId") },
        { NicknameRole, QByteArrayLiteral("nickname") },
        { HeroIdRole, QByteArrayLiteral("heroId") },
        { HeroNameRole, QByteArrayLiteral("heroName") },
        { KingdomRole, QByteArrayLiteral("kingdom") },
        { KingdomNameRole, QByteArrayLiteral("kingdomName") },
        { HpRole, QByteArrayLiteral("hp") },
        { MaxHpRole, QByteArrayLiteral("maxHp") },
        { HandCountRole, QByteArrayLiteral("handCount") },
        { RoleIdRole, QByteArrayLiteral("role") },
        { RoleNameRole, QByteArrayLiteral("roleName") },
        { RoleRevealedRole, QByteArrayLiteral("roleRevealed") },
        { AliveRole, QByteArrayLiteral("alive") },
        { FledRole, QByteArrayLiteral("fled") },
        { TrusteeRole, QByteArrayLiteral("trustee") },
        { OnlineRole, QByteArrayLiteral("online") },
        { ChainedRole, QByteArrayLiteral("chained") },
        { FlippedRole, QByteArrayLiteral("flipped") },
        { EquipsRole, QByteArrayLiteral("equips") },
        { IsSelfRole, QByteArrayLiteral("isSelf") },
        { IsOwnerRole, QByteArrayLiteral("isOwner") },
        { IsLordRole, QByteArrayLiteral("isLord") },
        { ReadyRole, QByteArrayLiteral("ready") },
        { ArmorRole, QByteArrayLiteral("armor") },
        { AiRole, QByteArrayLiteral("isAi") },
        { JudgeAreaRole, QByteArrayLiteral("judgeArea") },      // ★G-05
        { EquipSlotsRole, QByteArrayLiteral("equipSlots") },    // ★G-06
        // ★第 6 章 C-09 / C-12（契约只增不改；每个 role 只登记一次，重复键会被 Qt 丢弃）
        { SameIpWithRole, QByteArrayLiteral("sameIpWith") },
        { PrepareRemainingMsRole, QByteArrayLiteral("prepareRemainingMs") },
        { PrepareTotalMsRole, QByteArrayLiteral("prepareTotalMs") },
        // 兼容 SeatCard.qml 既有的 remainingMs/totalMs 读法（同一份数据两个别名）
        { RemainingMsAliasRole, QByteArrayLiteral("remainingMs") },
        { TotalMsAliasRole, QByteArrayLiteral("totalMs") }
    };
}

void PlayerListModel::normalize(QVariantMap* row) {
    if (row == nullptr) return;
    const QString heroId = row->value(QStringLiteral("heroId")).toString();
    const sgs::HeroDef* hero = heroId.isEmpty() ? nullptr : sgs::hero_def(heroId.toStdString());
    // ★第 13 章 EXP-02/EXP-04：新增包由客户端聚合层补位；界限突破按 base id 回退，
    //   保证无图时主视觉仍有中文名与势力（不写死任何武将 id）。
    QVariantMap extraHero;
    if (hero == nullptr && !heroId.isEmpty()) {
        extraHero = sgs_extra::extra().heroInfo(heroId);
        if (extraHero.isEmpty()) {
            hero = sgs::hero_def(sgs_extra::ExtraGameData::baseHeroId(heroId).toStdString());
        }
    }
    // ★命中权威表就**覆盖**：upsertPlayer 换 heroId 后，旧行的 heroName/kingdom 是上一个
    //   武将的，若只在“缺键”时补，界面会长期显示旧名字（EXP-04 实测踩到）。
    if (!extraHero.isEmpty()) {
        (*row)[QStringLiteral("heroName")] = extraHero.value(QStringLiteral("name"));
        (*row)[QStringLiteral("kingdom")] = extraHero.value(QStringLiteral("kingdom"));
    } else if (hero != nullptr) {
        (*row)[QStringLiteral("heroName")] = QString::fromStdString(hero->name);
        (*row)[QStringLiteral("kingdom")] = static_cast<int>(hero->kingdom);
    } else if (!heroId.isEmpty()) {
        // 未知 id：显示 id 本身 + 「?」势力（不沿用上一个武将，也不崩溃）
        (*row)[QStringLiteral("heroName")] = heroId;
        (*row)[QStringLiteral("kingdom")] = -1;
    }
    (*row)[QStringLiteral("kingdomName")] =
        kingdom_name(static_cast<uint32_t>(row->value(QStringLiteral("kingdom")).toUInt()));
    const uint32_t role = static_cast<uint32_t>(row->value(QStringLiteral("role")).toUInt());
    (*row)[QStringLiteral("roleName")] = role_name(role);
}

int PlayerListModel::indexOfSeat(int seat) const {
    for (int i = 0; i < rows_.size(); ++i) {
        if (rows_.at(i).toMap().value(QStringLiteral("seat")).toInt() == seat) return i;
    }
    return -1;
}

void PlayerListModel::setPlayers(const QVariantList& players) {
    beginResetModel();
    rows_.clear();
    for (const QVariant& v : players) {
        QVariantMap row = v.toMap();
        normalize(&row);
        rows_.push_back(row);
    }
    applyFlags();
    endResetModel();
}

void PlayerListModel::upsertPlayer(const QVariantMap& player) {
    QVariantMap row = player;
    normalize(&row);
    const int seat = row.value(QStringLiteral("seat")).toInt();
    const int at = indexOfSeat(seat);
    if (at < 0) {
        beginInsertRows(QModelIndex(), rows_.size(), rows_.size());
        rows_.push_back(row);
        applyFlags();
        endInsertRows();
        return;
    }
    QVariantMap merged = rows_.at(at).toMap();
    for (auto it = row.constBegin(); it != row.constEnd(); ++it) merged.insert(it.key(), it.value());
    rows_[at] = merged;
    applyFlags();
    emit dataChanged(index(at, 0), index(at, 0));
}

void PlayerListModel::patchSeat(int seat, const QVariantMap& patch) {
    // ★C-09 / C-12：RoomTimerPush / SameIpMark 可能先于完整座位表到达。
    //   只更新已有行，绝不插入——否则会把"等待玩家"空位误渲染成真人座位。
    const int at = indexOfSeat(seat);
    if (at < 0 || patch.isEmpty()) return;
    QVariantMap row = rows_.at(at).toMap();
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it)
        row.insert(it.key(), it.value());
    rows_[at] = row;
    emit dataChanged(index(at, 0), index(at, 0));
}

void PlayerListModel::clearSeatTimers() {
    // ★RoomDismiss(10) / setReady / PlayerLeave：清条，不残留任何旧秒数（方案书 6.3.2 ⑤）
    for (int i = 0; i < rows_.size(); ++i) {
        QVariantMap row = rows_.at(i).toMap();
        row[QStringLiteral("prepareRemainingMs")] = 0;
        row[QStringLiteral("prepareTotalMs")]     = 0;
        row[QStringLiteral("remainingMs")]        = 0;
        row[QStringLiteral("totalMs")]            = 0;
        // 种类也必须一起清：否则「重连中 N s」在秒数归零后仍会因为旧的
        // timerKind="offline" 而被判成「正在重连」（V8 系列要求零残留）。
        row[QStringLiteral("timerKind")]          = QString();
        rows_[i] = row;
    }
    if (!rows_.isEmpty())
        emit dataChanged(index(0, 0), index(rows_.size() - 1, 0));
}

void PlayerListModel::applyFlags() {
    for (int i = 0; i < rows_.size(); ++i) {
        QVariantMap row = rows_.at(i).toMap();
        const int seat = row.value(QStringLiteral("seat")).toInt();
        const qint64 pid = row.value(QStringLiteral("playerId")).toLongLong();
        row[QStringLiteral("isSelf")] =
            (selfPlayerId_ != 0 && pid == selfPlayerId_) ||
            (selfSeat_ >= 0 && seat == selfSeat_);
        row[QStringLiteral("isOwner")] = (ownerSeat_ >= 0 && seat == ownerSeat_);
        row[QStringLiteral("isLord")]  = (lordSeat_ >= 0 && seat == lordSeat_);
        rows_[i] = row;
    }
}

void PlayerListModel::removePlayer(int seat) {
    const int at = indexOfSeat(seat);
    if (at < 0) return;
    beginRemoveRows(QModelIndex(), at, at);
    rows_.removeAt(at);
    endRemoveRows();
}

void PlayerListModel::clear() {
    if (rows_.isEmpty()) return;
    beginResetModel();
    rows_.clear();
    endResetModel();
}

QVariantMap PlayerListModel::playerAt(int seat) const {
    const int at = indexOfSeat(seat);
    return at < 0 ? QVariantMap() : rows_.at(at).toMap();
}

void PlayerListModel::setSelfSeat(int seat) {
    if (selfSeat_ == seat) return;
    selfSeat_ = seat;
    applyFlags();
    if (!rows_.isEmpty()) emit dataChanged(index(0, 0), index(rows_.size() - 1, 0));
}

void PlayerListModel::setSelfPlayerId(qint64 playerId) {
    if (selfPlayerId_ == playerId) return;
    selfPlayerId_ = playerId;
    applyFlags();
    if (!rows_.isEmpty()) emit dataChanged(index(0, 0), index(rows_.size() - 1, 0));
}

void PlayerListModel::setOwnerSeat(int seat) {
    if (ownerSeat_ == seat) return;
    ownerSeat_ = seat;
    applyFlags();
    if (!rows_.isEmpty()) emit dataChanged(index(0, 0), index(rows_.size() - 1, 0));
}

void PlayerListModel::setLordSeat(int seat) {
    if (lordSeat_ == seat) return;
    lordSeat_ = seat;
    applyFlags();
    if (!rows_.isEmpty()) emit dataChanged(index(0, 0), index(rows_.size() - 1, 0));
}
