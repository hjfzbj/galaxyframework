// modules/game/include/mock_game_client.h —— UI 团队独立开发用的假数据桩
//
// 方案书 12.9（S9a 交付物）：MockGameClient 桩交付 UI 团队，供 QML 预览器
// **不连服务端**独立调试大厅/房间/匹配/对局全界面。
//
// 假数据规范（12.9）：
//   ① 8 人假座位表（含昵称/身份/血量/装备位）
//   ② 假手牌（每人若干张）
//   ③ 每 3 秒一条假 EventPush（驱动界面对局流动）
//   ④ 预编排假 Ask 序列：出牌阶段 USE_CARD → 响应闪 → 濒死求桃 → 选将 HERO_PICK
//
// ★关键约束：与 GameClient 保持**同一套属性名/信号名/Q_INVOKABLE 签名**，
//   QML 侧可零改动切换（编译期换类型即可）。因此本类**不继承 GameClient**
//   （避免把网络栈拖进 UI 预览进程），而是逐项镜像其对外契约。
// ★仅依赖 QtCore + 本地模型：严禁 Gui/Quick/Widgets（红线 1）。
#pragma once

#include <QObject>
#include <QTimer>
#include <QVariant>
#include <QVariantMap>
#include <QVariantList>
#include <QString>
#include <QList>
#include <QSet>
#include <QPair>
#include <cstdint>

#include "player_list_model.h"
#include "hand_cards_model.h"
#include "chat_list_model.h"

class VariantListModel;

class MockGameClient : public QObject {
    Q_OBJECT
    // —— 连接/账号 ——
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(bool loggedIn  READ loggedIn  NOTIFY loggedInChanged)
    // 5.2 契约同步（V4-4）：Mock 无版本门禁，恒为 true
    Q_PROPERTY(bool versionOk READ versionOk NOTIFY versionOkChanged)
    Q_PROPERTY(QString myNickname READ myNickname NOTIFY selfInfoUpdated)
    Q_PROPERTY(int     myScore    READ myScore    NOTIFY selfInfoUpdated)
    // ★S10 昵称早判修复：与 GameClient 同名同义（Mock 默认已有昵称，恒 true）
    Q_PROPERTY(bool selfProfileLoaded READ selfProfileLoaded NOTIFY selfProfileLoadedChanged)
    // —— 大厅/房间 ——
    Q_PROPERTY(QAbstractListModel* roomList READ roomList NOTIFY roomListUpdated)
    Q_PROPERTY(quint64 roomId READ roomId NOTIFY roomInfoUpdated)
    Q_PROPERTY(quint64 sessionId READ sessionId NOTIFY pveSessionStarted)
    Q_PROPERTY(QVariantMap roomInfo READ roomInfo NOTIFY roomInfoUpdated)
    // ★第 6 章 C-12：与 GameClient 同口径（Mock 契约一致性脚本逐项比对）
    Q_PROPERTY(QVariantMap roomTimer READ roomTimer NOTIFY roomTimerUpdated)
    Q_PROPERTY(bool inRoom READ inRoom NOTIFY roomStateChanged)
    Q_PROPERTY(PlayerListModel* players READ players NOTIFY playersUpdated)
    Q_PROPERTY(bool allReady READ allReady NOTIFY playersUpdated)
    Q_PROPERTY(bool isOwner  READ isOwner  NOTIFY roomInfoUpdated)
    // —— 匹配（竞技场，方案书 11.3）——
    Q_PROPERTY(bool inMatch READ inMatch NOTIFY matchStateChanged)
    Q_PROPERTY(int  matchWaitSec READ matchWaitSec NOTIFY matchStateChanged)
    // —— 对局 ——
    Q_PROPERTY(bool inGame READ inGame NOTIFY gameStateChanged)
    // ★2026-11-24：与 GameClient 同签名（新选将流程）；Mock 默认已选完。
    Q_PROPERTY(bool heroPickDone READ heroPickDone NOTIFY heroPickDoneChanged)
    Q_PROPERTY(int  mySeat READ mySeat NOTIFY selfSeatUpdated)
    Q_PROPERTY(QVariantMap selfSeatInfo READ selfSeatInfo NOTIFY selfSeatUpdated)
    Q_PROPERTY(HandCardsModel* handCards READ handCards NOTIFY handCardsUpdated)
    Q_PROPERTY(QVariant currentAsk READ currentAsk NOTIFY askReceived)
    Q_PROPERTY(int turnSeat READ turnSeat NOTIFY turnChanged)
    Q_PROPERTY(int phaseId READ phaseId NOTIFY phaseChanged)
    // ★同步 GameClient（契约一致性脚本 V4-4/EXP-09 会比对两端签名）
    Q_PROPERTY(int lordSeat READ lordSeat NOTIFY gameStateChanged)
    Q_PROPERTY(bool gameDataReady READ gameDataReady NOTIFY gameDataReadyChanged)
    // ★C-04 / C-06：与 GameClient 同步（QML 零改动切换，契约集合零差异）
    Q_PROPERTY(quint32 askTimeMsDefault READ askTimeMsDefault NOTIFY gameStateChanged)
    Q_PROPERTY(QVariantMap askState READ askState NOTIFY askStateChanged)
    Q_PROPERTY(int pveResult READ pveResult NOTIFY pveSessionEnded)
    // ★第 13 章 EXP-09 / 13.3「契约只增不改」：第 12 章给 GameClient 增加了回放 API，
    //   Mock 必须同签名镜像，否则「用 Mock 开发的 UI 换真客户端就崩」。
    //   Mock 不实现回放 → 恒返回「不可用」（errorCode=1），QML 侧只做降级显示。
    Q_PROPERTY(bool replayActive READ replayActive NOTIFY replayStateChanged)
    Q_PROPERTY(QString replayFile READ replayFile NOTIFY replayStateChanged)
    Q_PROPERTY(int replayFrameCount READ replayFrameCount NOTIFY replayStateChanged)
    Q_PROPERTY(int replayFrameIndex READ replayFrameIndex NOTIFY replayFrameChanged)
    Q_PROPERTY(bool replayPlaying READ replayPlaying NOTIFY replayPlaybackChanged)
    Q_PROPERTY(double replaySpeed READ replaySpeed NOTIFY replayPlaybackChanged)
    Q_PROPERTY(bool replayFinished READ replayFinished NOTIFY replayPlaybackChanged)
    Q_PROPERTY(QString replayError READ replayError NOTIFY replayErrorChanged)
    Q_PROPERTY(int replayErrorCode READ replayErrorCode NOTIFY replayErrorChanged)
    Q_PROPERTY(QVariantList replayTurns READ replayTurns NOTIFY replayStateChanged)
    Q_PROPERTY(int replayMismatchCount READ replayMismatchCount NOTIFY replayFrameChanged)
    Q_PROPERTY(int replayFirstBadFrame READ replayFirstBadFrame NOTIFY replayFrameChanged)
    // ★S-16 / C-13：与 GameClient 同名同义（mock 直接回显请求值，供 UI 自检）
    Q_PROPERTY(QVariantMap pveEcho READ pveEcho NOTIFY pveConfigEchoed)
    // —— 排行榜/公告/聊天 ——
    Q_PROPERTY(QAbstractListModel* leaderboard READ leaderboard NOTIFY leaderboardUpdated)
    Q_PROPERTY(QVariantList announcements READ announcements NOTIFY announcementsUpdated)
    // ★0x1023：Mock 在启动后模拟一次服务端定时推送（与 0x1020 公告列表无关）
    Q_PROPERTY(QString bannerText READ bannerText NOTIFY bannerChanged)
    Q_PROPERTY(int bannerSeq READ bannerSeq NOTIFY bannerChanged)
    Q_PROPERTY(int bannerRepeat READ bannerRepeat NOTIFY bannerChanged)
    Q_PROPERTY(int bannerSpeed READ bannerSpeed NOTIFY bannerChanged)
    Q_PROPERTY(ChatListModel* chatMessages READ chatMessages NOTIFY chatReceived)
    Q_PROPERTY(bool recordEnabled READ recordEnabled WRITE setRecordEnabled NOTIFY recordEnabledChanged)
    // 兼容既有无头流程的属性（新增，不删）
    Q_PROPERTY(int playerCount READ playerCount NOTIFY playersUpdated)
public:
    explicit MockGameClient(QObject* parent = nullptr);
    ~MockGameClient() override = default;

    bool connected() const { return connected_; }
    bool loggedIn()  const { return loggedIn_; }
    bool versionOk() const { return true; }   // Mock 无版本门禁（5.2 契约同步）
    QString myNickname() const { return myNickname_; }
    int myScore() const { return myScore_; }
    bool selfProfileLoaded() const { return selfProfileLoaded_; }   // ★S10 昵称早判修复
    QAbstractListModel* roomList() const;
    quint64 roomId() const { return roomId_; }
    quint64 sessionId() const { return sessionId_; }
    QVariantMap roomInfo() const { return roomInfo_; }
    QVariantMap roomTimer() const { return roomTimer_; }
    bool inRoom()    const { return inRoom_; }
    PlayerListModel* players() const { return playersModel_; }
    bool allReady() const { return allReady_; }
    bool isOwner()  const { return isOwner_; }
    bool inMatch() const { return inMatch_; }
    int  matchWaitSec() const { return matchWaitSec_; }
    bool inGame()    const { return inGame_; }
    bool heroPickDone() const { return heroPickDone_; }
    int  mySeat()    const { return mySeat_; }
    QVariantMap selfSeatInfo() const { return selfSeatInfo_; }
    HandCardsModel* handCards() const { return handCardsModel_; }
    QVariant currentAsk() const { return currentAsk_; }
    int  turnSeat() const { return turnSeat_; }
    int  phaseId() const { return phaseId_; }
    int  lordSeat() const { return lordSeat_; }              // ★G-18 同步
    bool gameDataReady() const { return gameDataReady_; }     // ★G-07 同步
    quint32 askTimeMsDefault() const { return askTimeMsDefault_; }   // ★C-04 同步
    QVariantMap askState() const { return askState_; }               // ★C-06 同步
    int  pveResult() const { return lastPveResult_; }         // ★G-15 同步
    QAbstractListModel* leaderboard() const;
    QVariantList announcements() const { return announcements_; }
    QString bannerText() const { return bannerText_; }
    int bannerSeq() const { return bannerSeq_; }
    int bannerRepeat() const { return bannerRepeat_; }
    int bannerSpeed() const { return bannerSpeed_; }
    ChatListModel* chatMessages() const { return chatModel_; }
    bool recordEnabled() const { return recordEnabled_; }
    Q_INVOKABLE QString recordDir() const { return recordDir_; }   // 与 GameClient 同契约
    void setRecordEnabled(bool v);

    int  playerCount() const { return playerCount_; }
    int  playerId() const { return 1001; }
    QString lastAnswerCode() const { return lastAnswerCode_; }

    // ★EXP-09：与 GameClient 同名的回放只读契约（Mock 恒「不可用」，见属性段注释）
    bool replayActive() const { return false; }
    QString replayFile() const { return QString(); }
    int replayFrameCount() const { return 0; }
    int replayFrameIndex() const { return -1; }
    bool replayPlaying() const { return false; }
    double replaySpeed() const { return 1.0; }
    bool replayFinished() const { return false; }
    QString replayError() const { return QStringLiteral("Mock 构建不支持录像回放"); }
    int replayErrorCode() const { return 1; }
    QVariantList replayTurns() const { return QVariantList(); }
    int replayMismatchCount() const { return 0; }
    int replayFirstBadFrame() const { return -1; }
    Q_INVOKABLE bool openReplay(const QString& file);
    Q_INVOKABLE void closeReplay();
    Q_INVOKABLE void replayStep(int n = 1);
    Q_INVOKABLE void replaySeekFrame(int index);
    Q_INVOKABLE void replaySeekTurn(int turnIndex);
    Q_INVOKABLE void replayPlay();
    Q_INVOKABLE void replayPause();
    Q_INVOKABLE void replaySetSpeed(double speed);
    Q_INVOKABLE QString exportReplayJson(const QString& path) const;
    Q_INVOKABLE QString exportReplayJson() const;

    // —— 与 GameClient 同签名（全部本地假动作，不发网络包）——
    Q_INVOKABLE void connectToServer(const QString& host, quint16 port,
                                     const QString& wsHost = QString(),
                                     quint16 wsPort = 0,
                                     const QString& transport = QStringLiteral("tcp"));
    Q_INVOKABLE void login(const QString& user, const QString& pwd);
    Q_INVOKABLE void logout();
    // ★C-15：与 GameClient 同签名（契约一致性脚本会比对两端）
    Q_INVOKABLE void disconnectFromServer();
    // ★C-16：与 GameClient 同签名（契约一致性脚本会比对两端）
    Q_INVOKABLE void changePassword(const QString& oldPwd, const QString& newPwd);
    Q_INVOKABLE void loginOrRegister(const QString& user, const QString& pwd);
    Q_INVOKABLE void registerAccount(const QString& user, const QString& pwd);
    Q_INVOKABLE void refreshRoomList();
    Q_INVOKABLE void queryRoom(quint64 roomId);
    Q_INVOKABLE void createRoom(const QVariantMap& cfg);
    Q_INVOKABLE void joinRoom(quint64 roomId, const QString& pwd = QString());
    // ★C-08：与 GameClient 同口径，形参是框架 category，默认即 sanguosha_identity
    Q_INVOKABLE void quickJoin(const QString& category = QStringLiteral("sanguosha_identity"));
    Q_INVOKABLE void leaveRoom();
    Q_INVOKABLE void setReady(bool ready);
    Q_INVOKABLE void kickPlayer(int seat);
    Q_INVOKABLE void updateRoomConfig(const QVariantMap& patch);
    Q_INVOKABLE void startGame();
    Q_INVOKABLE void startMatch(const QVariantMap& crit);
    Q_INVOKABLE void cancelMatch();
    Q_INVOKABLE void refreshLeaderboard(int offset, int count,
                                        const QString& name = QStringLiteral("rank"));
    Q_INVOKABLE void refreshAnnouncements();
    Q_INVOKABLE void sendChat(const QString& channel, const QString& msg,
                              int64_t toPlayer = 0);
    Q_INVOKABLE void answerAsk(const QVariant& answer);
    Q_INVOKABLE void requestToggleTrustee(bool enter);
    Q_INVOKABLE QVariantList queryLegalCards();
    Q_INVOKABLE QVariantList queryLegalTargets(const QString& cardId);
    Q_INVOKABLE bool isCardPlayable(const QString& cardId);
    // ★同步 GameClient：G-16 / G-17 / G-12 / G-13
    Q_INVOKABLE int  distanceTo(int fromSeat, int toSeat);
    Q_INVOKABLE int  attackRangeOf(int seat);
    Q_INVOKABLE int  handLimitOf(int seat);
    Q_INVOKABLE QVariantMap  heroInfo(const QString& heroId);
    Q_INVOKABLE QVariantList heroSkills(const QString& heroId);
    Q_INVOKABLE QString cardDesc(const QString& code);
    // ★契约对等（V2-17a）：与 GameClient 同签名，只读查表接口，不为 Mock 开特例。
    Q_INVOKABLE QString cardName(quint32 raw);
    bool loadGameData(const QString& dataDir = QString(), QString* err = nullptr);

    // PVE / 调试（与 GameClient 同名，全部本地模拟）
    //   注：createPveSession / leavePveSession 已按 G-08 提升为 Q_INVOKABLE（见下方 P-9 段）
    void enableRecording(const QString& dir);
    void setJsonLogPath(const QString& path);
    void requestSnapshot();
    void requestDebugSeed(quint64 seed);
    void requestDebugHero(const QString& heroId, int seat);

    // 配置注入
    void setModeId(const QString& modeId)   { modeId_ = modeId; }
    void setRoomLabel(const QString& label) { roomLabel_ = label; }
    void setPlayTimeSec(int sec)            { playTimeSec_ = sec; }
    void setDebugTools(bool on)             { debugTools_ = on; }

    // ---- P-9：与 GameClient 同名请求（本地假完成信号）----
    // ★同步 GameClient：G-08（这些入口 QML 必须能调到）
    Q_INVOKABLE void listAnnouncements();
    Q_INVOKABLE void getModeInfo();
    Q_INVOKABLE void createPveSession(int seatCount, int playTimeSec, quint64 dbgSeed = 0,
                                      const QString& dbgHero = QString(), int dbgSeat = -1);
    Q_INVOKABLE void leavePveSession();
    // ★S-16 / 7.1.2：与 GameClient 同签名的 PVE 配置入口与本地目录查询
    Q_INVOKABLE void createPveSessionWithConfig(const QVariantMap& cfg);
    Q_INVOKABLE QVariantList heroCatalog();
    Q_INVOKABLE int cardCountOfPack(const QString& pack);
    Q_INVOKABLE QString heroPackId() const { return heroPackId_; }
    QVariantMap pveEcho() const { return pveEcho_; }
    Q_INVOKABLE void debugEndGame(int forcedResult);
    Q_INVOKABLE void devPing();
    Q_INVOKABLE void queryLeaderboard(quint64 etag = 0);
    Q_INVOKABLE void createNickname(const QString& nickname);
    Q_INVOKABLE void queryProfile(qint64 targetPlayerId = 0);
    Q_INVOKABLE void changeNickname(const QString& nickname);
    // ★编译修复：listAnnouncements / getModeInfo / debugEndGame / devPing /
    //   queryLeaderboard 已在上方 P-9 段声明为 Q_INVOKABLE，此处同名同签名的
    //   重复声会导致 C++ "cannot be overloaded" 编译错误，故删除。
    //   下面三个是**参数不同的重载**，保留。
    void updateRoomConfig(int seatCount, int playTimeSec,
                          int allowChat, int allowSpectate);
    void kickPlayer(qint64 targetPlayerId, int reason);
    void setTrustee(bool enter);

    void setForcedHeroes(const QList<QPair<int, QString>>& heroes) { forcedHeroes_ = heroes; }
    void setServerSeed(quint64 seed) { serverSeed_ = seed; serverSeedSet_ = true; }
    bool serverSeedSet() const { return serverSeedSet_; }
    void setEventLogPath(const QString& path) { eventLogPath_ = path; }

    static QByteArray makeRoomMetadata(const QString& modeId, int seatCount, int playTimeSec,
                                       bool allowChat = true, bool allowSpectate = false);

    // —— Mock 专有：驱动节奏 ——
    Q_INVOKABLE void setEventIntervalMs(int ms);   // 默认 3000（12.9 ③）
    Q_INVOKABLE void pauseMockEvents(bool paused);
    Q_INVOKABLE void resetMock();                  // 回到初始态并重排 Ask 序列

    // —— Mock 专有：第 8 章人工取证用「演示场景」（★仅 SGS_QT_USE_MOCK 开发期）——
    //   目的：把「满装备 + 判定区 + 五种状态标记 + N 张手牌」这类**真实对局极难凑齐**
    //   的画面做成可复现的本地假态，供 M8-2 / M8-4 / M8-5 / M8-9 / M8-12 逐项取证。
    //   ★红线：纯假数据，不发协议、不连服务端、不参与任何规则判定、不进录像。
    //   ★**不新增任何公共 API**：由环境变量 `SGS_MOCK_DEMO` / `SGS_MOCK_HAND` 驱动，
    //     保持 Mock 与 GameClient 的方法集严格对等（V2-17a / V4-4d）。

signals:
    // —— 与 GameClient 完全一致的信号集（QML 零改动切换）——
    void connectedChanged(bool);
    void versionOkChanged();   // 5.2 契约同步（Mock 恒 true，可不触发）
    void loggedInChanged(bool);
    void selfInfoUpdated();
    void selfProfileLoadedChanged();   // ★S10 昵称早判修复（Mock 默认即 true，不触发）
    void roomListUpdated();
    void roomInfoUpdated();
    void roomStateChanged();
    void playersUpdated();
    void roomEvent(int evt);
    void roomDismissed();
    // ★第 6 章 C-12 / C-14：与 GameClient 同口径的四条信号
    void roomTimerUpdated();
    void roomTimerReceived(QVariantMap timer);
    void askLeaveReceived(int seat, bool autoAction);
    void kickSuggestReceived(int seat, bool autoAction);
    void pveSessionStarted();
    void pveSessionEnded();
    void pveConfigEchoed();          // ★S-16：与 GameClient 同名信号
    void ownerChanged(int ownerSeat, bool isSelf);
    void matchStateChanged();
    void gameStateChanged();
    void heroPickDoneChanged();
    void selfSeatUpdated();
    void handCardsUpdated();
    void askReceived(QVariant ask);
    void askTimedOut(quint64 askSeq);        // ★G-03 同步（参数为 ask_seq）
    void gameDataReadyChanged();              // ★G-07 同步
    // ★C-06 / D-01：与 GameClient 同信号集（askState 展示态更新）
    void askStateChanged();
    void askStateReceived(QVariant state);
    void turnChanged(int seat);
    void phaseChanged(int phase);
    void eventPushed(QVariant evt);
    void gameOver(QVariant result);
    void leaderboardUpdated();
    void announcementsUpdated();
    void bannerChanged();            // ★0x1023：Mock 模拟服务端定时横幅
    void chatReceived(QVariant msg);
    void recordEnabledChanged();
    void errorOccurred(int code, QString msg);
    void versionMismatch(QString coreVer, QString protoVer, QString clientVerMin);
    void askConsistencyWarning(QString detail);
    void snapshotFpMismatched(quint64 localFp, quint64 remoteFp);
    void roomListReceived(QVariantList rooms);
    void skillTriggered(QString skillId);
    void arenaNotify(int code, QString message);
    // ★EXP-09：第 12 章回放信号同签名镜像（Mock 不会触发，但 QML 可安全连接）
    void replayStateChanged();
    void replayFrameChanged();
    void replayPlaybackChanged();
    void replayErrorChanged();

    // P-9 统一完成信号
    void nicknameCreated(bool ok, int code, QString nickname);
    void profileReceived(bool ok, int code, QVariantMap profile);
    void nicknameChanged(bool ok, int code, QString nickname);
    // ★C-16：与 GameClient 同签名
    void passwordChanged(bool ok, int code, QString message);
    void announcementListReceived(bool ok, int code, QVariantList items);
    void modeInfoReceived(bool ok, int code, QVariantList modes);
    void roomQueried(bool ok, int code, QVariantMap room);
    void roomConfigUpdated(bool ok, int code, QString reason);
    void playerKicked(bool ok, int code, QString reason);
    void debugGameEnded(bool ok, int code, QString reason);
    void devPongReceived(QString text);
    void trusteeChanged(bool ok, int code, bool trustee, QString reason);
    void leaderboardReceived(bool ok, int code, QVariantMap board);

    // P-10 推送
    void announcementChanged(quint32 revision, int enabledCount);
    void leaderboardRefreshed(QVariantMap info);
    void gameLogReceived(quint64 seq, QString text);

    // —— Mock 专有 ——
    void askResolved(int askSeq);
    void logLine(const QString&);
    void mockEventPushed(const QVariant&);   // 每 3 秒一条假 EventPush

private slots:
    void onMockTick();
    void onMatchTick();
    void onMockRoomTimerTick();     // ★C-12：Mock 也按 1s 递减推 roomTimer

private:
    void buildFakeSeats(int seatCount, bool ready);
    void buildFakeHandCards();
    // 第 8 章演示场景：给单个座位补满装备 / 判定区 / 状态标记（demoScene_ 生效时）
    void applyDemoSeat(QVariantMap& seat, int index);
    // 第 8 章演示场景：手牌张数 + 弃牌阶段 Ask（固定画面，不跑事件脚本）
    void applyDemoScene();
    void buildFakeRoomList();
    void fillLeaderboard(int offset, int count, const QString& name);
    void pushNextScriptedAsk();
    // ★第 9 章取证：`SGS_MOCK_ASK=<AskType>` 把 currentAsk_ 钉成该类型的一条假 Ask
    //   （0…18 / 0x40 / 99 未知类型），供面板工厂逐型截图与 V9-5 降级核对。
    //   只写私有成员、不发协议；**不新增任何公共 API**（V2-17a / V4-4d）。
    void seedDiagAsk(int askType);
    void pushOneFakeEvent();
    void updateAskState(const QVariantMap& s);   // ★C-06：设置假 askState 并 emit 两信号
    void updateSelfSeatInfo();
    // ★第 6 章 C-12 / S-14：Mock 同口径的四类倒计时（unready / grace / owner / offline）
    void startMockRoomTimer(int seat, const QString& kind = QStringLiteral("unready"));
    void stopMockRoomTimer();
    void pushMockRoomTimer(int remainingMs);

    PlayerListModel*  playersModel_ = nullptr;
    HandCardsModel*   handCardsModel_ = nullptr;
    ChatListModel*    chatModel_ = nullptr;
    VariantListModel* roomListModel_ = nullptr;
    VariantListModel* leaderboardModel_ = nullptr;

    bool connected_ = false;
    bool loggedIn_  = false;
    bool inRoom_    = false;
    bool inGame_    = false;
    bool heroPickDone_ = true;   // Mock：页面演示默认已过选将期
    bool inMatch_   = false;
    bool allReady_  = false;
    bool isOwner_   = false;
    bool selfReady_ = false;
    bool recordEnabled_ = false;
    int  mySeat_    = 0;
    int  playerCount_ = 0;
    int  maxPlayers_ = 8;
    int  myScore_ = 1200;
    int  matchWaitSec_ = 0;
    int  turnSeat_ = -1;
    int  phaseId_ = 0;
    int  lordSeat_ = -1;
    int  ownerSeat_ = -1;
    bool gameDataReady_ = true;      // Mock 无需真实数据，恒为已就绪
    int  lastPveResult_ = 0;
    QVariantMap pveEcho_;      // ★S-16：与 GameClient 同义
    QString heroPackId_ = QStringLiteral("standard");
    quint64 roomId_ = 0;
    quint64 sessionId_ = 0;
    QString myNickname_ = QStringLiteral("MockPlayer");
    bool selfProfileLoaded_ = true;   // ★S10 昵称早判修复：Mock 默认已有昵称，资料即视为已回执
    QVariantMap roomInfo_;
    QVariantMap roomTimer_;                 // ★C-12：与 GameClient 同口径
    QVariantMap pendingCreateApply_;        // ★C-11：建房待落地参数（Mock 同行为）
    QSet<int>   autoKickHandledSeats_;      // ★C-14：幂等位
    QVariantMap selfSeatInfo_;
    QVariant currentAsk_;
    QVariantMap askState_;                  // ★C-06：脱敏假展示态
    quint32 askTimeMsDefault_ = 15000;     // ★C-04：缺省 15000，与 GameClient 一致
    QVariantList announcements_;
    // ★0x1023：模拟服务端定时推送的横幅（与公告列表是两套机制）
    QString bannerText_;
    int bannerSeq_ = 0;
    int bannerRepeat_ = 3;
    int bannerSpeed_ = 90;
    QString lastAnswerCode_;

    QTimer tick_;
    QTimer matchTimer_;
    QTimer roomTimerTick_;                  // ★C-12：1s 递减（Mock 无服务端推送）
    int  mockJoinableRooms_ = 1;             // ★V6-23：0 → 快速加入走 2001
    int  mockTimerTotalMs_ = 120000;         // 与 sanguosha_rooms.json auto_kick_unready_sec 对齐
    int  mockTimerRemainingMs_ = 0;
    int  mockTimerSeat_ = -1;
    int  mockTimerSeq_ = 0;
    QString mockTimerKind_ = QStringLiteral("unready");
    int  eventIntervalMs_ = 3000;
    // ★第 10 章取证：`SGS_MOCK_EVT=<code>` 把每个假事件的 evt 钉成该码（默认 1..21 轮转），
    //   用于 V10-2「未知事件码（99）被忽略且不报错」。只被 Mock 读，不进任何公共 API。
    int  diagEvtCode_ = 0;
    bool paused_ = false;
    int  askScriptStep_ = 0;
    int  askSeq_ = 0;
    int  eventSeq_ = 0;

    QString modeId_ = QStringLiteral("identity_normal");
    QString roomLabel_;
    QString recordDir_;
    QString jsonLogPath_;
    QString eventLogPath_;
    int     playTimeSec_ = 600;
    bool    debugTools_ = false;
    QList<QPair<int, QString>> forcedHeroes_;
    quint64 serverSeed_ = 0;
    bool    serverSeedSet_ = false;

    // 第 8 章人工取证的演示场景（见 setDemoScene 注释；默认关闭 → 行为与旧版一致）
    QString demoScene_;
    int     demoHandCount_ = 5;
};
