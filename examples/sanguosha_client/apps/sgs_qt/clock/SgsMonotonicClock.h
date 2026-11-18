// apps/sgs_qt/clock/SgsMonotonicClock.h —— 全页唯一的单调时钟读数（UI 方案书 8.7）
//
// ★为什么必须是 C++ 单例而不是 QML 里算：QML 只有 `Date.now()`（wall clock），
//   NTP 校时 / 用户改系统时间会让它**跳变甚至倒退**，倒计时条随即乱跳；
//   方案书 8.7 / 2.5 第 6 条明确「超时判定禁 wall clock」，要求 `QElapsedTimer`。
//   QML 侧没有任何单调时间源，故由本类用 `QElapsedTimer` 提供。
//
// ★纪律（8.7「同源不重复计时」）：
//   - 本类**只提供读数**，不含任何倒计时状态、不发协议、不知道 Ask/Turn；
//   - QML 侧所有计时条（PromptStrip CountdownBar / PlayTimerBar / SeatTimerBar）
//     必须读同一个 `nowMs()`，再各自减去自己记下的起始读数，**不得各自起 Timer**；
//   - 进程启动即开始计时，读数单调不减，跨 suspend/resume 亦不回退（QElapsedTimer 语义）。
//
// ★为什么不加进 GameClient：MockGameClient 必须与 GameClient 的 Q_PROPERTY /
//   Q_INVOKABLE / signal 集合严格一致（V2-17a / V4-4d），加一个 Q_INVOKABLE 就要
//   同步加进 Mock，等于为了「读数」污染游戏客户端接口。故独立成 Sgs.Core 单例。
#pragma once

#include <QElapsedTimer>
#include <QObject>

class SgsMonotonicClock : public QObject {
    Q_OBJECT
public:
    explicit SgsMonotonicClock(QObject* parent = nullptr);

    // 自本对象构造（≈进程启动）以来的单调毫秒数；恒 >= 0 且单调不减。
    Q_INVOKABLE qint64 nowMs() const;

private:
    QElapsedTimer timer_;
};
