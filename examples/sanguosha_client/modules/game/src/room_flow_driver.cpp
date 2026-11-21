// modules/game/src/room_flow_driver.cpp —— 房间流程驱动器（方案书 12.3）
//
// ★普通场与 PVE 是**两条独立分支**，绝不复用循环：
//   PVE 不建框架房间，终局由插件推 0x104C Dismiss 并销毁容器、不回 PREPARING；
//   按普通场流程实现会永久挂死。
#include "room_flow_driver.h"
#include "game_client.h"
#include <QFile>

void RoomFlowDriver::start(GameClient* c, Role role, Mode mode, int expectPlayers,
                           int roundsTarget, int roomTimeoutSec, quint64 joinRoomId,
                           const QString& roomIdOutputFile) {
    client_ = c; role_ = role; mode_ = mode; expectPlayers_ = expectPlayers;
    roundsTarget_ = roundsTarget; roomTimeoutSec_ = roomTimeoutSec;
    joinRoomId_ = joinRoomId; roomIdOutputFile_ = roomIdOutputFile;
    waitTimer_ = new QTimer(this); waitTimer_->setSingleShot(true);
    connect(waitTimer_, &QTimer::timeout, this, &RoomFlowDriver::onWaitTimeout);

    connect(client_, &GameClient::loggedInChanged, this, &RoomFlowDriver::onLoggedIn);
    connect(client_, &GameClient::roomStateChanged, this, &RoomFlowDriver::onRoomStateChanged);
    connect(client_, &GameClient::gameStateChanged, this, &RoomFlowDriver::onGameStarted);
    connect(client_, &GameClient::gameOver, this, &RoomFlowDriver::onGameOver);
    connect(client_, &GameClient::playersUpdated, this, &RoomFlowDriver::onPlayersUpdated);
    connect(client_, &GameClient::pveSessionStarted, this, &RoomFlowDriver::onPveSessionStarted);
    connect(client_, &GameClient::pveSessionEnded, this, &RoomFlowDriver::onPveSessionEnded);
    connect(client_, &GameClient::roomDismissed, this, &RoomFlowDriver::onRoomDismissed);
    connect(client_, &GameClient::ownerChanged, this, &RoomFlowDriver::onOwnerChanged);

    // ★E2E 挂死根因修复：调用方（main）此前是在 loggedInChanged **发射过程中**
    //   才调 start() 完成这堆 connect —— Qt 在信号发射期间新挂上的槽
    //   **不会**被本次发射调用，于是 onLoggedIn 永不触发：不建房、不开局，
    //   连 waitTimer_ 都没启动（证据：未在 roomTimeout 处 exit(1)，
    //   而是一路挂到 watchdog exit(3)）。
    //   ★兜底：若此刻已经登录成功，立即补一次驱动，与"发射前已接线"等价。
    if (c != nullptr && c->loggedIn()) onLoggedIn(true);
}

void RoomFlowDriver::startWait(int stage) {
    waitStage_ = stage;
    emit progress(QStringLiteral("wait stage=%1 (%2s)")
                      .arg(stage).arg(roomTimeoutSec_));
    waitTimer_->start(roomTimeoutSec_ * 1000);
}
void RoomFlowDriver::fail(const QString& why) {
    lastError_ = why;
    emit progress(QStringLiteral("fail: %1").arg(why));
    emit finished(1);
}
void RoomFlowDriver::writeRoomIdOnce() {
    if (roomIdWritten_ || roomIdOutputFile_.isEmpty() || !client_) return;
    QFile f(roomIdOutputFile_);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QByteArray::number(client_->roomId()));   // 纯数字，供 CI 读取
        f.close();
    }
    roomIdWritten_ = true;   // ★仅首局写一次
}

void RoomFlowDriver::createPveWithDebug() {
    // ★P-4：dbgSeed 必须实际下发。此前调用方只传 2 个参数 → 恒为 0 →
    //   服务端 plugin_main.cpp:1716 走 now_ms_steady() 时钟派生，对局不可复现。
    if (pveCreating_) return;
    pveCreating_ = true;
    const quint64 seed = serverSeedSet_ ? serverSeed_ : 0;
    QString hero; int seat = -1;
    if (forcedHeroes_.size() == 1) {
        hero = forcedHeroes_.first().second;
        seat = forcedHeroes_.first().first;
    } else if (forcedHeroes_.size() > 1) {
        // PVE 只支持单组（源码 :1711），多武将请用普通场 8 人局
        emit progress(QStringLiteral("warn: pve supports only 1 forced hero, got %1")
                          .arg(forcedHeroes_.size()));
    }
    client_->createPveSession(expectPlayers_, playTimeSec_, seed, hero, seat);
}

void RoomFlowDriver::onLoggedIn(bool ok) {
    if (!ok) return;
    if (logInHandled_) return;      // ★只驱动一次（防 start() 兜底与信号回调双触发）
    logInHandled_ = true;
    if (mode_ == Mode::Pve) {
        // ★PVE：不建框架房间，直发 0x1050；创建即开局
        emit progress(QStringLiteral("login ok -> pve_create seats=%1 play_time=%2")
                          .arg(expectPlayers_).arg(playTimeSec_));
        createPveWithDebug();
        startWait(2);   // WaitStart
        return;
    }
    if (role_ == Role::Host) {
        QVariantMap cfg;
        cfg[QStringLiteral("category")] = QStringLiteral("sanguosha_identity");
        cfg[QStringLiteral("maxPlayers")] = expectPlayers_;
        cfg[QStringLiteral("mode_id")] = modeId_;
        cfg[QStringLiteral("play_time_sec")] = playTimeSec_;
        if (!roomLabel_.isEmpty()) cfg[QStringLiteral("label")] = roomLabel_;
        emit progress(QStringLiteral("login ok -> create_room max=%1 expect=%2")
                          .arg(expectPlayers_).arg(expectPlayers_));
        client_->createRoom(cfg);
        startWait(1);   // WaitJoin
    } else if (joinRoomId_ != 0) {
        emit progress(QStringLiteral("login ok -> join_room id=%1")
                          .arg(qlonglong(joinRoomId_)));
        client_->joinRoom(joinRoomId_);
        startWait(1);
    } else {
        fail(QStringLiteral("guest requires --room-id"));
    }
}
void RoomFlowDriver::onRoomStateChanged() {
    if (!client_) return;
    // ★PVE 不建框架房间：GameStartPush 也会置 inRoom_=true，但此时发 0x0028
    //   只会收到框架 2006(NotInRoom)。PVE 分支只关心开局停表。
    if (mode_ == Mode::Pve) {
        if (client_->inGame()) waitTimer_->stop();
        return;
    }
    if (client_->inRoom()) {
        writeRoomIdOnce();
        // ★进房后必须上报准备（0x0028），否则 allReady 恒假、房主永不开局
        if (!readySent_) { client_->setReady(true); readySent_ = true; }
    }
    if (client_->inGame()) { waitTimer_->stop(); }
}
void RoomFlowDriver::onPveSessionStarted() {
    pveCreating_ = false;
    pveLive_ = true;
    waitTimer_->stop();
}
void RoomFlowDriver::onPlayersUpdated() {
    // ★S10 第 2 章三真人客户端实测修复：playersUpdated 在对局中被 SeatStatePush
    //   反复触发（单局数百次），原实现每次都重发 startGame()，服务端逐条回 2009
    //   "startGame rejected"（实测单局 208 条 ERROR 噪声）。startGame 只属于
    //   PREPARING 阶段：已开局 / PVE 分支一律不再发。
    //   ★只加阶段守卫、不加"已发送"闩锁：PREPARING 期的重试能力必须保留，
    //     否则首包被服务端拒绝后再无 playersUpdated 就会永久挂死。
    if (role_ != Role::Host || mode_ == Mode::Pve || !client_) return;
    if (client_->inGame()) return;
    // host：齐人且 allReady → 先注入调试通道（种子/指定武将），再 startGame
    if (client_->allReady() && readySent_ &&
        client_->playerCount() >= expectPlayers_) {
        // ★P-4：服务端种子必须在开局前注入（0x120C 要求"未开局 + 房主"）。
        //   不注入则服务端走 now_ms_steady() 时钟派生 → 每局不可复现，
        //   确定性对拍（同 seed 两次跑，事件序列必须一致）无从谈起。
        if (serverSeedSet_ && !debugApplied_) {
            emit progress(QStringLiteral("debug_set_seed %1").arg(qlonglong(serverSeed_)));
            client_->requestDebugSeed(serverSeed_);
        }
        // ★P-3：指定武将。服务端 pending_debug_heroes_ 是 map<seat,hero> 累积写入，
        //   连发 N 次即可指定 N 个座位 —— 这正是"一批 8 个武将同时上场"的实现方式，
        //   不需要扩展协议（源码 plugin_main.cpp:3340 / room_ctx.h:66 / :2824）。
        //   ★仅 PREPARING 期有效、仅房主可发，故必须放在 startGame 之前。
        if (!forcedHeroes_.isEmpty() && !debugApplied_) {
            for (const QPair<int, QString>& h : forcedHeroes_) {
                emit progress(QStringLiteral("debug_set_hero seat=%1 hero=%2")
                                  .arg(h.first).arg(h.second));
                client_->requestDebugHero(h.second, h.first);
            }
        }
        debugApplied_ = true;
        client_->startGame();
    }
}
void RoomFlowDriver::onGameStarted() {
    if (!client_) return;
    if (!client_->inGame()) {
        // ★普通场多局循环的"回到 PREPARING"完成点（12.3 host/guest 流程第 6 条）。
        //   inGame 的 NOTIFY 是 gameStateChanged，roomStateChanged 只在 inRoom 变化时发，
        //   故本判断必须挂在这里；漏掉它 WaitBackPreparing 永远等满 --room-timeout。
        if (mode_ != Mode::Pve && waitStage_ == 3) resetReadyAndWaitForNext();
        return;
    }
    waitTimer_->stop();
    // ★P-6：对局开始后按间隔周期请求服务端快照（0x1206），用于 fp 对拍。
    //   默认 0=关闭，行为与既有完全一致。
    if (snapshotIntervalSec_ > 0 && client_) {
        if (!snapshotTimer_) {
            snapshotTimer_ = new QTimer(this);
            connect(snapshotTimer_, &QTimer::timeout, this, &RoomFlowDriver::onSnapshotTick);
        }
        // ★只在首次进入对局时启动：gameStateChanged 单局会发射数百次（每条事件一次），
        //   无条件 start() 会把倒计时反复重置为满值 —— interval 永远走不完，
        //   实测 `--snapshot-interval 1` 整局 0 次 tick、录像里 0 条 0x110A。
        if (!snapshotTimer_->isActive())
            snapshotTimer_->start(snapshotIntervalSec_ * 1000);
    }
}
void RoomFlowDriver::onSnapshotTick() {
    if (client_ && client_->inGame()) {
        emit progress(QStringLiteral("snapshot_request"));
        client_->requestSnapshot();     // 0x1206
    }
}
void RoomFlowDriver::onGameOver(const QVariant&) {
    ++roundsDone_;
    pveLive_ = false;
    pveCreating_ = false;
    waitTimer_->stop();
    if (snapshotTimer_) snapshotTimer_->stop();
    debugApplied_ = false;   // ★下一局需重新注入（服务端 pending_debug_heroes_ 一次性清空）
    if (roundsDone_ >= roundsTarget_) {
        // ★12.3 第 6 条：普通场达标后先 leaveRoom 再以 0 退出；
        //   PVE 无框架房间（会话由插件在 settle_delay_ms 后自行销毁），不得调 leaveRoom。
        if (mode_ != Mode::Pve && client_) client_->leaveRoom();
        emit finished(0);
        return;
    }
    if (mode_ == Mode::Pve) {
        // ★先显式离开会话（0x1052），否则下一局 0x1050 建不起来
        client_->leavePveSession();
        startWait(4);      // WaitRecreate：等 0x104C Dismiss
    } else {
        startWait(3);      // WaitBackPreparing
    }
}
void RoomFlowDriver::resetReadyAndWaitForNext() {
    // 框架 Room::end_game 已把全员 is_ready 复位（7.3.1 第 11 条），
    // 故无需 cancelReady，直接 setReady(true) 必然触发一次就绪变更广播。
    readySent_ = false;
    if (client_->inRoom()) {
        client_->setReady(true);
        readySent_ = true;
        emit progress(QStringLiteral("back to preparing -> set_ready"));
    }
    // host：等 allReady 后由 onPlayersUpdated 发 startGame；guest：等房主开局。
    // 两侧都进 WaitStart（inGame=true 即完成）。
    startWait(2);
}
void RoomFlowDriver::onPveSessionEnded() {
    if (mode_ != Mode::Pve) return;
    if (roundsDone_ >= roundsTarget_) { emit finished(0); return; }
    // ★幂等：PveLeaveRsp 与 0x104C Dismiss 是对同一次结束的两条通知，
    //   两者都会 emit pveSessionEnded。不去重会在每次局间连发两次 0x1050，
    //   第二次被服务端判 10022 "already in a pve session"（实测每局必现）。
    if (pveCreating_ || pveLive_) return;
    createPveWithDebug();   // 重建会话（不复用容器）
    startWait(2);
}
void RoomFlowDriver::onRoomDismissed() {
    if (mode_ == Mode::Pve) return;
    if (roundsDone_ >= roundsTarget_) { emit finished(0); return; }
    // ★12.3 guest/host 流程：非预期解散（host 超时退出→服务端兜底 dismiss）必须
    //   立即失败退出，不能改等 WaitBackPreparing 傻等满 --room-timeout。
    fail(QStringLiteral("room dismissed before reaching rounds target"));
}
void RoomFlowDriver::onOwnerChanged(int ownerSeat, bool isSelf) {
    if (mode_ == Mode::Pve) return;                 // PVE 无框架房间，无房主语义
    if (roundsDone_ >= roundsTarget_) return;       // 收尾阶段的变更不再判失败
    // host 失主：自己被 auto_kick_owner_sec 踢出，没人会再发 startGame，房间永停 PREPARING；
    // guest 得主：原 host 已退出，框架按入座顺序把自己推为房主，本组编排已失败。
    if ((role_ == Role::Host && !isSelf) || (role_ == Role::Guest && isSelf)) {
        fail(QStringLiteral("owner changed to seat %1 (isSelf=%2) -> abort")
                 .arg(ownerSeat).arg(int(isSelf)));
    }
}
void RoomFlowDriver::onWaitTimeout() {
    fail(QStringLiteral("wait stage %1 timeout").arg(waitStage_));
}
