// modules/game/include/auto_play_driver.h —— 本地自动走子（方案书 12.3）
// ★严禁 include/链接服务端 src/ai（AI 是服务端专属能力，红线）
#pragma once
#include <QObject>
#include <QVariant>
#include <QString>
#include <cstdint>
#include <random>
class GameClient;
class AutoPlayDriver : public QObject {
    Q_OBJECT
public:
    explicit AutoPlayDriver(GameClient* c, QObject* parent = nullptr);
    void start(quint64 seed = 0);     // 注入 std::mt19937
    void setMaxRounds(int n) { maxRounds_ = n; }
    int  roundCount() const { return roundCount_; }
    bool exceededMaxRounds() const { return maxRounds_ > 0 && roundCount_ >= maxRounds_; }
    QString lastAskTypeName() const { return lastAskTypeName_; }
public slots:
    void onAsk(const QVariant& ask);
    void onGameOver(const QVariant&);
    // ★B20「回合数」的唯一计数入口：直接取服务端权威的 round_no
    //   （EventPush / MessageEvt{msg_id="round_start", args=round_no}）。
    //   口径与计数点说明见 auto_play_driver.cpp。
    void onEventPushed(const QVariant& evt);
signals:
    void maxRoundsExceeded(int rounds);
    void askConsistency(QString detail);   // ★B-16：软 WARN，不阻断
private:
    GameClient* client_ = nullptr;
    int  maxRounds_ = 200;      // 单位=轮（服务端 round_no 同口径），非 Ask/回合条数
    int  roundCount_ = 0;       // 当前轮次（首轮 = 1，与 engine 的 d.round_no 对齐）
    quint64 seed_ = 0;
    std::mt19937 rng_;
    QString lastAskTypeName_;
};
