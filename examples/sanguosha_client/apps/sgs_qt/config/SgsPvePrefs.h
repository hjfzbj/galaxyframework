// apps/sgs_qt/config/SgsPvePrefs.h —— 人机对战（PVE）用户设置的用户态持久化（UI 方案书 7.1.2）
//
// ★为什么单独一个类：7.1.2 要求「保存落**用户态运行数据**（QSettings / AppConfigLocation /
//   SGS_CONFIG_DIR），不在安装根内、不属 2.6.5 安装落盘清单，不写源码树、不写安装目录、
//   重装不覆盖」。QML 单例（AppUi）拿不到 QStandardPaths，故把落盘职责放到 C++，
//   QML 只调 load() / save()。
// ★与 SgsServerConfig 同一套位置策略（用户态目录 + SGS_CONFIG_DIR 覆盖），
//   保证测试能用一个临时目录把用户态与安装根彻底隔离。
// ★只做**类型与范围**的防御（seat 3–8 / time 15–90）："包清单 ⊆ 服务器可用包"这种
//   系统边界校验必须在服务端（S-16 handler）与 QML（有 0x1040 数据）两侧做，
//   本类不知道部署了哪些包，绝不自己编造。
#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class SgsPvePrefs : public QObject {
    Q_OBJECT
public:
    explicit SgsPvePrefs(QObject* parent = nullptr);

    // 读用户态配置。文件缺失 / JSON 非法 / 字段非法 → 逐字段回落内置默认，不抛错、不崩溃。
    Q_INVOKABLE QVariantMap load();

    // 写用户态配置（原子替换：先写 .tmp 再 rename，避免半截文件）。
    // 返回 false 只表示"没写成功"，调用方应保留界面上的值并提示，不要静默丢弃。
    Q_INVOKABLE bool save(const QVariantMap& cfg);

    // 删除用户态文件（「恢复默认」与 L2 门禁用例的起点）
    Q_INVOKABLE void reset();

    // 诊断：实际读写路径（L2 门禁断言"不在源码树/安装根内"用）
    Q_INVOKABLE QString configPath() const { return path_; }

private:
    static QVariantMap defaults();
    static QVariantMap sanitize(const QVariantMap& in);

    QString path_;
};
