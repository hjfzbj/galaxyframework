// apps/sgs_qt/config/SgsModeUiPolicy.cpp —— 6.1.0 白名单策略实现
#include "SgsModeUiPolicy.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMap>
#include <QPair>
#include <QVector>
#include <QtDebug>
#include <algorithm>

namespace {
constexpr int kFallbackSeatMin = 3;
constexpr int kFallbackSeatMax = 8;
constexpr int kFallbackTimeMin = 15;
constexpr int kFallbackTimeMax = 90;

int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
}  // namespace

SgsModeUiPolicy::SgsModeUiPolicy(QObject* parent) : QObject(parent) {
    const QDir exeDir(QCoreApplication::applicationDirPath());
    sourcePath_ = QDir::cleanPath(
        exeDir.absoluteFilePath(QStringLiteral("../config/mode_ui.json")));
    root_ = loadFromFile();
    if (root_.isEmpty()) {
        root_ = builtinPolicy();
        usingFallback_ = true;
        qWarning().noquote()
            << QStringLiteral("[sgs_qt] mode_ui.json 缺失或非法，已回落到代码内默认白名单：")
            << sourcePath_;
    } else {
        usingFallback_ = false;
    }
}

QVariantMap SgsModeUiPolicy::builtinPolicy() const {
    // 与 resources/config/mode_ui.json 出厂基线**同内容**（6.1.0「回落不编造参数」）。
    QVariantMap normal;
    normal[QStringLiteral("title")] = QStringLiteral("身份局");
    normal[QStringLiteral("category")] = QStringLiteral("身份局");
    normal[QStringLiteral("shortName")] = QStringLiteral("普通场");
    normal[QStringLiteral("placeholder")] = false;
    // 第 13 章 EXP-08：服务端 category（C-08 建房/快速加入参数）由配置声明，
    //   pve/arena/default 继承此值；QML 不再出现 "sanguosha_identity" 字面量。
    normal[QStringLiteral("roomCategory")] = QStringLiteral("sanguosha_identity");
    normal[QStringLiteral("exposed")] = QVariantList{
        QStringLiteral("roomName"), QStringLiteral("maxPlayers"),
        QStringLiteral("playTimeSec"), QStringLiteral("allowChat"),
        QStringLiteral("allowSpectate"), QStringLiteral("encrypted"),
        QStringLiteral("password")};
    QVariantMap nd;
    nd[QStringLiteral("maxPlayers")] = 5;
    nd[QStringLiteral("playTimeSec")] = 30;
    nd[QStringLiteral("allowChat")] = true;
    nd[QStringLiteral("allowSpectate")] = false;
    nd[QStringLiteral("encrypted")] = false;
    normal[QStringLiteral("defaults")] = nd;
    normal[QStringLiteral("seatMin")] = kFallbackSeatMin;
    normal[QStringLiteral("seatMax")] = kFallbackSeatMax;
    normal[QStringLiteral("timeMin")] = kFallbackTimeMin;
    normal[QStringLiteral("timeMax")] = kFallbackTimeMax;

    QVariantMap pve = normal;
    pve[QStringLiteral("title")] = QStringLiteral("人机对战");
    pve[QStringLiteral("shortName")] = QStringLiteral("人机对战");
    // ★6.1.0 红线 3：PVE 是单机会话，包类 / 点将 / 禁将**必须**有用户入口；
    //   完整实现属第 7 章，本期 PveSetupDialog 按 exposes() 渲染占位文字。
    pve[QStringLiteral("exposed")] = QVariantList{
        QStringLiteral("seatCount"), QStringLiteral("playTimeSec"),
        QStringLiteral("heroPacks"), QStringLiteral("cardPacks"),
        QStringLiteral("pickHero"), QStringLiteral("banHero")};

    QVariantMap arena = normal;
    arena[QStringLiteral("title")] = QStringLiteral("竞技场");
    arena[QStringLiteral("shortName")] = QStringLiteral("竞技场");
    arena[QStringLiteral("placeholder")] = true;   // 「敬请期待」，不进匹配流程
    arena[QStringLiteral("exposed")] = QVariantList();
    QVariantMap ad;
    ad[QStringLiteral("maxPlayers")] = 5;
    ad[QStringLiteral("playTimeSec")] = 20;
    ad[QStringLiteral("allowChat")] = false;
    ad[QStringLiteral("allowSpectate")] = false;
    ad[QStringLiteral("encrypted")] = false;
    arena[QStringLiteral("defaults")] = ad;

    QVariantMap modes;
    modes[QStringLiteral("identity_normal")] = normal;
    modes[QStringLiteral("identity_pve")] = pve;
    modes[QStringLiteral("identity_arena")] = arena;
    // default 节点 = 未配置 mode_id 的回落：category/shortName 留空
    //   （空 category = 独立大按钮、空 shortName = 回落 displayName，不编造归属）。
    QVariantMap dflt = normal;
    dflt[QStringLiteral("category")] = QString();
    dflt[QStringLiteral("shortName")] = QString();
    QVariantMap root;
    root[QStringLiteral("version")] = 2;
    root[QStringLiteral("modes")] = modes;
    root[QStringLiteral("default")] = dflt;
    return root;
}

QVariantMap SgsModeUiPolicy::loadFromFile() const {
    QFile f(sourcePath_);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) return QVariantMap();
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return QVariantMap();
    const QVariantMap root = doc.object().toVariantMap();
    // 逐项校验：modes 必须是对象、default 必须存在；非法即回落，不让坏配置毁掉首页。
    if (!root.value(QStringLiteral("modes")).toMap().contains(QStringLiteral("identity_normal"))
        || !root.contains(QStringLiteral("default"))) {
        return QVariantMap();
    }
    return root;
}

QVariantMap SgsModeUiPolicy::policy(const QString& modeId) const {
    const QVariantMap modes = root_.value(QStringLiteral("modes")).toMap();
    QVariantMap p = modes.value(modeId).toMap();
    if (p.isEmpty()) p = root_.value(QStringLiteral("default")).toMap();
    // 兜底：配置节点缺字段时补出厂默认值，保证 QML 读 .defaults / .exposed 不崩。
    if (!p.contains(QStringLiteral("defaults")) || !p.contains(QStringLiteral("exposed"))
        || !p.contains(QStringLiteral("title"))) {
        QVariantMap base = builtinPolicy().value(QStringLiteral("default")).toMap();
        for (auto it = p.constBegin(); it != p.constEnd(); ++it) base.insert(it.key(), it.value());
        p = base;
    }
    return p;
}

bool SgsModeUiPolicy::exposes(const QString& modeId, const QString& key) const {
    return policy(modeId).value(QStringLiteral("exposed")).toList().contains(key);
}

QVariantList SgsModeUiPolicy::seatOptions(const QString& modeId) const {
    const QVariantMap p = policy(modeId);
    int lo = p.value(QStringLiteral("seatMin"), kFallbackSeatMin).toInt();
    int hi = p.value(QStringLiteral("seatMax"), kFallbackSeatMax).toInt();
    // ★V6-1：ModeInfo 的 min_seats/max_seats 优先，服务端改配置 UI 零改动。
    for (const QVariant& v : modeInfo_) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("mode_id")).toString() != modeId) continue;
        const int mn = m.value(QStringLiteral("min_seats"), 0).toInt();
        const int mx = m.value(QStringLiteral("max_seats"), 0).toInt();
        if (mn > 0) lo = mn;
        if (mx > 0) hi = mx;
        break;
    }
    if (lo <= 0) lo = kFallbackSeatMin;
    if (hi < lo) hi = lo;
    lo = clampInt(lo, 2, 8);
    hi = clampInt(hi, 2, 8);
    QVariantList out;
    for (int n = lo; n <= hi; ++n) out.push_back(n);
    return out;
}

QVariantList SgsModeUiPolicy::timeOptions(const QString& modeId) const {
    const QVariantMap p = policy(modeId);
    int lo = p.value(QStringLiteral("timeMin"), kFallbackTimeMin).toInt();
    int hi = p.value(QStringLiteral("timeMax"), kFallbackTimeMax).toInt();
    if (lo <= 0) lo = kFallbackTimeMin;
    if (hi < lo) hi = lo;
    const int def = p.value(QStringLiteral("defaults")).toMap()
                        .value(QStringLiteral("playTimeSec"), kFallbackTimeMin).toInt();
    // 15–90 秒按 15 秒一档；保证默认值一定在列表里（不编造越界档位）。
    QVariantList out;
    for (int t = lo; t <= hi; t += 15) out.push_back(t);
    if (def >= lo && def <= hi && !out.contains(def)) {
        out.push_back(def);
    }
    if (out.isEmpty()) out.push_back(lo);
    std::sort(out.begin(), out.end(), [](const QVariant& a, const QVariant& b) {
        return a.toInt() < b.toInt();
    });
    return out;
}

QString SgsModeUiPolicy::displayName(const QString& modeId) const {
    for (const QVariant& v : modeInfo_) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("mode_id")).toString() != modeId) continue;
        const QString n = m.value(QStringLiteral("display_name")).toString();
        if (!n.isEmpty()) return n;
        break;
    }
    return policy(modeId).value(QStringLiteral("title")).toString();
}

void SgsModeUiPolicy::setModeInfo(const QVariantList& modes) {
    modeInfo_ = modes;
    emit modeInfoChanged();
}

// ★信息架构修订（2026-11-12）：首页大按钮按大类分组、大厅页签按大类展开。
//   category/shortName 只认 mode_ui.json **modes[mode_id] 自己的字段**，
//   不吃 default 合并——未配置的 mode_id 必须保持"未分组"，才能自成一枚大按钮。

QString SgsModeUiPolicy::categoryOf(const QString& modeId) const {
    return root_.value(QStringLiteral("modes")).toMap()
        .value(modeId).toMap().value(QStringLiteral("category")).toString();
}

QString SgsModeUiPolicy::shortNameOf(const QString& modeId) const {
    const QString s = root_.value(QStringLiteral("modes")).toMap()
        .value(modeId).toMap().value(QStringLiteral("shortName")).toString();
    return s.isEmpty() ? displayName(modeId) : s;
}

QVariantList SgsModeUiPolicy::categories() const {
    // 按 0x1040 首见序分组：category 非空 → 同名合并；空 → 该模式独立成钮。
    QVariantList out;
    QMap<QString, int> indexOf;
    for (const QVariant& v : modeInfo_) {
        const QString mid = v.toMap().value(QStringLiteral("mode_id")).toString();
        if (mid.isEmpty()) continue;
        const QString cat = categoryOf(mid);
        const QString key = cat.isEmpty() ? (QStringLiteral("\u0001") + mid) : cat;
        const QString name = cat.isEmpty() ? displayName(mid) : cat;
        if (!indexOf.contains(key)) {
            QVariantMap g;
            g[QStringLiteral("name")] = name;
            g[QStringLiteral("modeIds")] = QVariantList();
            indexOf.insert(key, out.size());
            out.push_back(g);
        }
        QVariantMap g = out.at(indexOf.value(key)).toMap();
        QVariantList ids = g.value(QStringLiteral("modeIds")).toList();
        ids.push_back(mid);
        g[QStringLiteral("modeIds")] = ids;
        out[indexOf.value(key)] = g;
    }
    // ★诊断回落：modeInfo_ 为空（离线/--page 取证据）时，从 mode_ui.json 的 modes 表
    //   按 category 字段分组——保证首页大按钮在无服务端时也能渲染。
    if (out.isEmpty()) {
        const QVariantMap modes = root_.value(QStringLiteral("modes")).toMap();
        for (auto it = modes.begin(); it != modes.end(); ++it) {
            const QString mid = it.key();
            const QString cat = categoryOf(mid);
            const QString key = cat.isEmpty() ? (QStringLiteral("\u0001") + mid) : cat;
            const QString name = cat.isEmpty() ? displayName(mid) : cat;
            if (!indexOf.contains(key)) {
                QVariantMap g;
                g[QStringLiteral("name")] = name;
                g[QStringLiteral("modeIds")] = QVariantList();
                indexOf.insert(key, out.size());
                out.push_back(g);
            }
            QVariantMap g = out.at(indexOf.value(key)).toMap();
            QVariantList ids = g.value(QStringLiteral("modeIds")).toList();
            ids.push_back(mid);
            g[QStringLiteral("modeIds")] = ids;
            out[indexOf.value(key)] = g;
        }
    }
    return out;
}

QVariantList SgsModeUiPolicy::modesOfCategory(const QString& category) const {
    QVariantList out;
    if (category.isEmpty()) return out;
    const QVariantMap cfgModes = root_.value(QStringLiteral("modes")).toMap();
    // ★页签顺序唯一判据 = mode_ui.json 的 order（方案书 4.5.3 B）。
    //   旧版在线分支直接按 0x1040 首见序返回，服务端下发顺序一变页签就乱成
    //   「竞技场 / 人机对战 / 普通场」，与旧首页三张卡的固定顺序不等价；
    //   离线回落分支反而按 order 排——两条分支口径不一致（2026-11-12 审查发现）。
    auto orderOf = [&cfgModes](const QString& mid) {
        const QVariant ov = cfgModes.value(mid).toMap().value(QStringLiteral("order"));
        return ov.isValid() ? ov.toInt() : 99;
    };
    QVector<QPair<int, QString>> ordered;
    // ① 线上：0x1040 下发的场次，按 order 重排（未配置的新场次排末尾，不编造位置）
    for (const QVariant& v : modeInfo_) {
        const QString mid = v.toMap().value(QStringLiteral("mode_id")).toString();
        if (!mid.isEmpty() && categoryOf(mid) == category)
            ordered.push_back(qMakePair(orderOf(mid), mid));
    }
    // ② 诊断回落：modeInfo_ 为空（离线 / --page 取证据）时，从 mode_ui.json 反查
    if (ordered.isEmpty()) {
        for (auto it = cfgModes.begin(); it != cfgModes.end(); ++it) {
            if (it.value().toMap().value(QStringLiteral("category")).toString() == category)
                ordered.push_back(qMakePair(orderOf(it.key()), it.key()));
        }
    }
    std::sort(ordered.begin(), ordered.end(),
              [](const QPair<int, QString>& a, const QPair<int, QString>& b) {
                  return a.first != b.first ? a.first < b.first : a.second < b.second;
              });
    for (const auto& p : ordered) out.push_back(p.second);
    return out;
}

// ★第 13 章 EXP-08：C-08 建房/快速加入的 category 唯一来源 = mode_ui.json。
//   未配置返回空（QML 据此禁用入口并提示），不编造默认值。
QString SgsModeUiPolicy::roomCategoryOf(const QString& modeId) const {
    return root_.value(QStringLiteral("modes")).toMap()
        .value(modeId).toMap().value(QStringLiteral("roomCategory")).toString();
}

QString SgsModeUiPolicy::defaultPveModeId() const {
    // 结构判据：非 placeholder 且白名单未暴露 roomName（房间名属多人房间场，
    //   单机 PVE 不需要）→ 即 PVE 场。QML 因此不必出现 "identity_pve" 字面量。
    auto isPve = [this](const QString& mid) {
        const QVariantMap p = root_.value(QStringLiteral("modes")).toMap()
                                  .value(mid).toMap();
        if (p.isEmpty() || p.value(QStringLiteral("placeholder")).toBool()) return false;
        if (!p.contains(QStringLiteral("exposed"))) return false;
        return !exposes(mid, QStringLiteral("roomName"));
    };
    // ① 线上：按 0x1040 首见序
    for (const QVariant& v : modeInfo_) {
        const QString mid = v.toMap().value(QStringLiteral("mode_id")).toString();
        if (!mid.isEmpty() && isPve(mid)) return mid;
    }
    // ② 诊断回落：modeInfo_ 为空时按配置 order 取第一个
    const QVariantMap modes = root_.value(QStringLiteral("modes")).toMap();
    QVector<QPair<int, QString>> ordered;
    for (auto it = modes.begin(); it != modes.end(); ++it) {
        if (!isPve(it.key())) continue;
        const QVariant ov = it.value().toMap().value(QStringLiteral("order"));
        ordered.push_back(qMakePair(ov.isValid() ? ov.toInt() : 99, it.key()));
    }
    std::sort(ordered.begin(), ordered.end(),
              [](const QPair<int, QString>& a, const QPair<int, QString>& b) {
                  return a.first != b.first ? a.first < b.first : a.second < b.second;
              });
    return ordered.isEmpty() ? QString() : ordered.first().second;
}
