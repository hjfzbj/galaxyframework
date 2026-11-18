// apps/sgs_qt/clock/SgsMonotonicClock.cpp —— 见头文件注释（8.7 单调钟）
#include "SgsMonotonicClock.h"

SgsMonotonicClock::SgsMonotonicClock(QObject* parent) : QObject(parent) {
    // QElapsedTimer 在多数平台上用单调计数器（Windows: QueryPerformanceCounter）。
    timer_.start();
}

qint64 SgsMonotonicClock::nowMs() const {
    return timer_.isValid() ? timer_.elapsed() : 0;
}
