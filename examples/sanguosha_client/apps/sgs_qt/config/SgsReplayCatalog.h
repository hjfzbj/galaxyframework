// apps/sgs_qt/config/SgsReplayCatalog.h —— 录像列表（UI 方案书 4.5.7「先选录像再进回放」）
//
// ★本章只做「可见的录像文件清单 + 元信息」，**不解码录像帧**（逐帧推进属 12.1，
//   不在第 1~7 章范围）。选中文件后由 QML 写入 AppUi.selectedReplay 再进 ReplayPage。
// ★只读扫描，不创建目录、不写任何文件；目录不存在时返回空列表，由页面显示空态引导。
#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

class SgsReplayCatalog : public QObject {
    Q_OBJECT
public:
    explicit SgsReplayCatalog(QObject* parent = nullptr);

    // 每项 { name, path, size, modified, mode }，按修改时间倒序。
    Q_INVOKABLE QVariantList entries();

    // 允许 QML 把运行时录像目录（gameClient.recordDir()）灌进来；空串 = 用默认候选目录。
    Q_INVOKABLE void setReplayDir(const QString& dir);

    Q_INVOKABLE QString replayDir() const { return dir_; }
    Q_INVOKABLE QString defaultDir() const;

private:
    QString dir_;
};
