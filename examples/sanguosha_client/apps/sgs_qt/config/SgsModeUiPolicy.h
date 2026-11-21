// apps/sgs_qt/config/SgsModeUiPolicy.h —— 场次级「用户可设参数白名单」策略（UI 方案书 6.1.0）
//
// ★唯一职责：把「哪个 mode_id 允许暴露哪些参数、默认值与取值范围」从 QML 里抽出来，
//   由安装根 config/mode_ui.json（随安装分发的**只读副本**）驱动。QML 一律用
//   SgsModeUiPolicy.exposes(modeId, key) 决定控件显隐，禁止堆叠 if (mode_id === ...) 分支。
// ★源码树 apps/sgs_qt/resources/config/mode_ui.json 是**唯一核心源**；
//   运行期只读安装根副本，程序绝不写入安装目录（总体方案书 2.6.5）。
// ★文件缺失 / JSON 非法 / 字段非法 → 回落代码内默认白名单（与出厂基线同内容），
//   不崩溃、不编造参数。新增 mode_id 未配置时回落到 "default" 节点。
// ★ModeInfo（0x1040）的 min_seats/max_seats 由 setModeInfo() 注入后覆盖配置范围，
//   实现 V6-1「服务端改配置，人数下拉随之变化，UI 代码零改动」。
#pragma once

#include <QObject>
#include <QVariantList>
#include <QVariantMap>
#include <QString>

class SgsModeUiPolicy : public QObject {
    Q_OBJECT
public:
    explicit SgsModeUiPolicy(QObject* parent = nullptr);

    // 6.1.0：白名单与默认值（QML 直接当 JS 对象读 .exposed / .defaults / .title ...）
    Q_INVOKABLE QVariantMap policy(const QString& modeId) const;
    Q_INVOKABLE bool exposes(const QString& modeId, const QString& key) const;
    Q_INVOKABLE QVariantList seatOptions(const QString& modeId) const;
    Q_INVOKABLE QVariantList timeOptions(const QString& modeId) const;
    // 6.3.1「模式 / 人数」段：优先取 0x1040 ModeInfo.display_name（服务端权威中文名），
    // 配置未注入/缺字段时回落 mode_ui.json 的 title，绝不把 mode_id 直接透出给玩家。
    Q_INVOKABLE QString displayName(const QString& modeId) const;

    // ★信息架构修订（2026-11-12，首页右侧大按钮 + 大厅三页签）：
    //   category = 大类归属（首页大按钮分组名，如「身份局」）；空 = 未分组，
    //   该模式在首页自成一枚大按钮（label 用 displayName），新玩法零配置自动多一钮。
    //   shortName = 大厅页签短名（如「普通场」）；空回落 displayName。
    //   categories() = 首页大按钮组 [{name, modeIds[]}]，按 0x1040 首见序；
    //   modesOfCategory(cat) = 该大类下的 mode_id 列表（页签顺序）。
    Q_INVOKABLE QString categoryOf(const QString& modeId) const;
    Q_INVOKABLE QString shortNameOf(const QString& modeId) const;
    Q_INVOKABLE QVariantList categories() const;
    Q_INVOKABLE QVariantList modesOfCategory(const QString& category) const;

    // ★第 13 章 EXP-08：建房/快速加入用的服务端 category（C-08 协议参数）改为配置驱动，
    //   QML 不再写死 "sanguosha_identity" 字面量。未配置返回空 → QML 禁用入口并提示。
    Q_INVOKABLE QString roomCategoryOf(const QString& modeId) const;
    // ★第 13 章 EXP-08：PVE 模式 id 由白名单推导（exposed 含 roomName 的是房间场，
    //   排除 placeholder），QML 不再写死 "identity_pve"。
    Q_INVOKABLE QString defaultPveModeId() const;

    // 0x1040 ModeInfo 注入（main.cpp 连接 GameClient::modeInfoReceived）
    Q_INVOKABLE void setModeInfo(const QVariantList& modes);

    // 诊断：配置实际命中路径（L1 静态 / L2 运行时门禁与人工排查用）
    QString sourcePath() const { return sourcePath_; }
    bool usingFallback() const { return usingFallback_; }

signals:
    void modeInfoChanged();

private:
    QVariantMap builtinPolicy() const;
    QVariantMap loadFromFile() const;

    QVariantMap root_;
    QVariantList modeInfo_;
    QString sourcePath_;
    bool usingFallback_ = true;
};
