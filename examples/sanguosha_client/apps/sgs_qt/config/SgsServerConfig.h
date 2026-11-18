// apps/sgs_qt/config/SgsServerConfig.h —— 服务器列表（UI 方案书 1.4 / 4.5.1 / 5.1）
//
// ★唯一例外：服务器列表是**唯一**可以"不写回源码目录、不写安装目录"的配置文件。
//   · 出厂基线：安装根 config/servers.json（只读部署副本，来自源码 resources/config/）
//   · 用户态  ：AppConfigLocation/servers.json（或 SGS_CONFIG_DIR），增改删只写这里
//   ★两条通道都不得写安装根 config/，否则下次安装会被覆盖、且违反 2.6.4 / 2.6.5。
// ★字段校验全部在 C++ 做（4.5.1「校验失败在表单内逐项红字提示，不写文件」），
//   QML 只负责显示返回的错误串，不自造规则。
// ★QtCore only（红线 1）；QML 侧单例名 SgsServerConfig。
#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QJsonObject>
#include <QList>

class VariantListModel;

class SgsServerConfig : public QObject {
    Q_OBJECT
    // 列表：model.item.id / .name / .host …
    Q_PROPERTY(QAbstractListModel* servers READ servers NOTIFY serversChanged)
    Q_PROPERTY(QString currentId   READ currentId   NOTIFY currentChanged)
    Q_PROPERTY(QString currentName READ currentName NOTIFY currentChanged)
    Q_PROPERTY(QString userPath    READ userPath    CONSTANT)
    Q_PROPERTY(QString factoryPath READ factoryPath CONSTANT)
    // ★4.5.1「当前配置路径的小字」要显示**实际命中的文件**，不是写回目标：
    //   四级读取回落到第 2/3 级时，userPath_ 指向的文件可能根本不存在。
    Q_PROPERTY(QString activePath  READ activePath  NOTIFY serversChanged)
    Q_PROPERTY(int     version     READ version     NOTIFY serversChanged)
public:
    explicit SgsServerConfig(QObject* parent = nullptr);

    // ★定义放 .cpp：VariantListModel 在本文件里只有前向声明，
    //   内联返回 QAbstractListModel* 会因"不完整类型无法转换"编译失败。
    QAbstractListModel* servers() const;
    QString currentId() const { return currentId_; }
    QString currentName() const { return currentName_; }
    QString userPath() const { return userPath_; }
    QString factoryPath() const { return factoryPath_; }
    QString activePath() const { return activePath_; }
    int version() const { return version_; }

    // "" 表示成功，否则为可直接显示的中文错误
    Q_INVOKABLE QString reload();
    Q_INVOKABLE QString upsertServer(const QVariantMap& entry);
    Q_INVOKABLE QString removeServer(const QString& id);
    Q_INVOKABLE QVariantMap entry(const QString& id) const;
    Q_INVOKABLE void markUsed(const QString& id);
    Q_INVOKABLE void markReachable(const QString& id, bool ok);
    Q_INVOKABLE QString lastUsedId() const;

    // —— 纯函数校验（静态判据 V4-25 会扫本文件的方法名）——
    static bool validHost(const QString& host);
    static bool validPort(int port, bool allowZero);
    static bool validTransport(const QString& t);

signals:
    void serversChanged();
    void currentChanged();

private:
    void load();
    bool writeUserFile(QString* err);
    int indexOf(const QString& id) const;
    QVariantMap toJsonEntry(const QVariantMap& e) const;
    // VariantListModel::setItems 收 QVariantList，而内部行是 QList<QVariantMap> → 统一转换
    QVariantList toVariantList() const;

    VariantListModel* model_ = nullptr;
    QList<QVariantMap> rows_;
    QString userPath_;        // 唯一写回目标（SGS_CONFIG_DIR 优先，否则 AppConfigLocation）
    QString readFallbackPath_; // ★1.4 第 2 级：AppConfigLocation/servers.json 只读候选
    QString factoryPath_;
    QString activePath_;      // ★本次 load 实际命中的文件路径（4.5.1 页头小字）
    QString lastLoadIssue_;   // ★1.4：解析失败 / 非法条目的中文提示，reload() 回给 QML 弹 Toast
    QString currentId_;
    QString currentName_;
    int version_ = 1;
};
