// apps/sgs_qt/theme/SgsThemeStore.h —— 主题包加载与令牌合并（UI 方案书 3.1 / 3.8.7）
//
// ★职责单一：把 resources/theme/<name>.json 读成扁平点分令牌表，供 QML 单例
//   `SgsTheme.qml` 做**只读映射**。QML 侧因此不碰任何文件系统 / qrc 路径
//   （V3-4 红线：QML 禁止拼 qrc:/art、qrc:/audio、file://）。
//
// ★合并纪律（3.8.7「逐令牌回落，不是整包丢弃」）：
//   ① 先读内嵌 `:/theme/default.json` 建立基线；
//   ② 再依次叠加安装目录与外部目录的 default.json（见下）；
//   ③ 再读 `SGS_ART_DIR/theme/<name>.json`（最高优先）> 安装目录 > `:/theme/<name>.json`；
//   ④ 只覆盖该包**实际出现**的键，其余键保持基线值。
//   因此删掉主题包里任意若干键、甚至删掉整个 <name>.json，界面仍完整可读。
//
// ★为什么必须读安装目录（`<exe>/../share/sanguosha/theme`）：
//   CMakeLists.txt 有 `install(DIRECTORY resources/theme/ DESTINATION share/sanguosha/theme)`，
//   总体方案书 2.6.5 规定"主题包随安装只读落盘"。若运行期只认 `:/theme` 与 `SGS_ART_DIR`，
//   那么 `cmake --install` 装进去的主题包**永远不会被读到** —— 验收项 V3-25
//   （"只改源码树 default.json，按 2.6.1 重新安装 + 重启即生效"）就名不副实，
//   用户按 3.8.7 新增 `<name>.json` 后也扫不出来。故本类显式扫描安装目录。
//
// ★优先级（高 → 低）：`SGS_ART_DIR/theme` > 安装目录 `share/sanguosha/theme` > 内嵌 `:/theme`。
//   `SGS_ART_DIR` 是运行期临时覆盖（调试 / 便携包），安装目录是随程序分发的正式基线，
//   内嵌 qrc 是"连安装目录都没了"的最后兜底（3.5 兜底纪律 ①：全部在 provider 内完成）。
//
// ★唯一例外：主题 JSON 本身允许出现 #RRGGBB 字面量（3.8.7 末条）；QML 与
//   C++ 其它任何地方都不得写色值。
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantMap>

class SgsThemeStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap tokens READ tokens NOTIFY changed)
    Q_PROPERTY(int revision READ revision NOTIFY changed)
    Q_PROPERTY(QString themeName READ themeName NOTIFY changed)
    Q_PROPERTY(QStringList availableThemes READ availableThemes NOTIFY changed)
    Q_PROPERTY(QString externalDir READ externalDir CONSTANT)
    Q_PROPERTY(QString installedDir READ installedDir CONSTANT)

public:
    explicit SgsThemeStore(QObject* parent = nullptr);

    QVariantMap tokens() const { return tokens_; }
    int revision() const { return revision_; }
    QString themeName() const { return themeName_; }
    QStringList availableThemes() const;
    QString externalDir() const;
    // <exe>/../share/sanguosha/theme —— 与 G-07 的 sgs_find_data_file() 同一条安装布局约定
    QString installedDir() const;

    // QML：token("color.bg.base")；键不存在返回无效 QVariant（由 QML 侧 decide 兜底）
    Q_INVOKABLE QVariant token(const QString& key) const;

    // 3.8.7「切换」：即时生效，不重启、不重建对局、不重发协议
    Q_INVOKABLE bool loadTheme(const QString& name);

signals:
    void changed();

private:
    void reload();
    static QVariantMap readJson(const QString& path, bool* ok);
    static void mergeInto(QVariantMap* dst, const QVariantMap& src, const QString& prefix);

    QVariantMap tokens_;    // 扁平点分键 → 值
    QString themeName_;
    int revision_ = 0;
};
