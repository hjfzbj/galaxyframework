// modules/game/include/room_flow_driver.h —— 房间流程驱动器（方案书 12.3）
#pragma once
#include <QObject>
#include <QString>
#include <QTimer>
#include <QList>
#include <QPair>
class GameClient;
class RoomFlowDriver : public QObject {
    Q_OBJECT
public:
    enum class Role { Host, Guest };
    enum class Mode { Normal, Pve };
    void start(GameClient* c, Role role, Mode mode, int expectPlayers,
               int roundsTarget, int roomTimeoutSec, quint64 joinRoomId = 0,
               const QString& roomIdOutputFile = QString());
    void setModeId(const QString& m)        { modeId_ = m; }
    void setRoomLabel(const QString& l)     { roomLabel_ = l; }
    void setPlayTimeSec(int s)              { playTimeSec_ = s; }
    // ★P-3：指定武将（房主在 PREPARING 期连发 0x120A，服务端 pending_debug_heroes_
    //   累积写入 map<seat,hero>，开局时整体注入 forced_heroes —— 协议零改动即可
    //   一次指定 8 个座位）。seat<0 用请求者自己的座位。
    void setForcedHeroes(const QList<QPair<int, QString>>& h) { forcedHeroes_ = h; }
    // ★P-4：服务端种子（0x120C）。与 --auto-play-seed（客户端本地 AI 应答种子）
    //   **完全无关**：这个管洗牌/判定牌，那个管本地怎么答。
    void setServerSeed(quint64 s) { serverSeed_ = s; serverSeedSet_ = true; }
    // ★P-6：周期主动快照（0x1206）。默认 0=关闭（保持既有行为）；
    //   >0 则对局中每 N 秒请求一次服务端快照，用于对拍客户端本地 fp 与服务端快照。
    void setSnapshotInterval(int sec) { snapshotIntervalSec_ = sec; }
    int  roundsDone() const { return roundsDone_; }
    QString lastError() const { return lastError_; }
signals:
    void finished(int exitCode);
    // ★进度可观测：驱动器的关键节点通过本信号外抛，由 main 统一加 "[s9] " 前缀打印。
    //   ★为什么必须：驱动器此前**全程静默**，一旦卡住只能看到看门狗 exit(3)，
    //     无法定位卡在"登录后 / 建房 / 等开局 / 等终局"哪一步。
    void progress(const QString& line);
private slots:
    void onLoggedIn(bool ok);
    void onRoomStateChanged();
    void onGameStarted();
    void onGameOver(const QVariant&);
    void onPlayersUpdated();
    void onPveSessionStarted();
    void onPveSessionEnded();
    void onRoomDismissed();
    // ★12.3：host 失主 / guest 得主都必须立即失败退出（不能默默换角色或傻等超时）
    void onOwnerChanged(int ownerSeat, bool isSelf);
    void onWaitTimeout();
    void onSnapshotTick();
private:
    void startWait(int stage);
    void fail(const QString& why);
    void writeRoomIdOnce();
    // ★普通场多局循环：回到 PREPARING 后重新上报就绪并进入 WaitStart（12.3 第 6 条）
    void resetReadyAndWaitForNext();
    // P-4：PVE 建会话时带上服务端种子与单武将（PVE 口径只有单组 dbg_hero+dbg_seat）
    void createPveWithDebug();
    GameClient* client_ = nullptr;
    Role role_ = Role::Host; Mode mode_ = Mode::Pve;
    int expectPlayers_ = 5, roundsTarget_ = 1, roundsDone_ = 0;
    int roomTimeoutSec_ = 120, waitStage_ = 0;
    int playTimeSec_ = 600;
    QString modeId_, roomLabel_, lastError_;
    quint64 joinRoomId_ = 0;
    QString roomIdOutputFile_;
    QTimer* waitTimer_ = nullptr;
    bool roomIdWritten_ = false;
    bool readySent_ = false;
    bool logInHandled_ = false;
    // P-3/P-4：调试通道状态（每局开局前注入一次即可，用 debugApplied_ 防重复）
    QList<QPair<int, QString>> forcedHeroes_;
    quint64 serverSeed_ = 0;
    bool    serverSeedSet_ = false;
    bool    debugApplied_ = false;
    // P-6：周期快照（0 = 关闭）
    int     snapshotIntervalSec_ = 0;
    QTimer* snapshotTimer_ = nullptr;
    // ★PVE 重建幂等：PveLeaveRsp 与 0x104C Dismiss 都会发 pveSessionEnded，
    //   不去重会连发两次 0x1050，第二次被服务端以 10022 拒绝。
    bool    pveCreating_ = false;
    bool    pveLive_ = false;
};
