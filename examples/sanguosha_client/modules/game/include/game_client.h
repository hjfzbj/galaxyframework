// modules/game/include/game_client.h —— 业务层唯一对外契约（方案书 12.4.1）
//
// ★只依赖 QtCore/Network/WebSockets：严禁 Gui/Quick/Widgets（红线 1）
// ★无头与 GUI 共用；QML 只通过属性/信号/Q_INVOKABLE 访问本类
//
// ★所有字段号/消息号均以权威契约为唯一依据，禁止在此处"另行约定"：
//   框架消息  proto/framework/{framework,account,room}.proto
//   游戏消息  sgs_core/src/proto/{sgs_game,sgs_room}.proto
#pragma once
#include <QObject>
#include <QVariant>
#include <QVariantMap>
#include <QVariantList>
#include <QPair>
#include <QList>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QString>
#include <QByteArray>
#include <QElapsedTimer>
#include <QVector>
#include <cstdint>
#include <vector>
#include <memory>

#include "sgs/game_state.h"
#include "player_list_model.h"
#include "hand_cards_model.h"
#include "chat_list_model.h"

namespace sgs { namespace replay { class SgsrWriter; } }
namespace gcsdk { class GalaxySession; class RoomService; class ChatService; }
class AutoPlayDriver;
class VariantListModel;
class QTimer;

// —— 独立工具：EventPush(0x110E) 整帧 payload → sgs::GameEvent ——
//   供 --replay 逐帧重放与线上状态镜像**共用同一份解码**，避免两条实现分叉。
bool sgs_decode_event_push(const QByteArray& eventPushPayload, sgs::GameEvent* out);

// —— 独立工具：SeatStatePush(0x1108) 整帧 payload → repeated PlayerPublicInfo ——
//   ★为什么必须共用：SeatStatePush 会改动镜像态（fled/trustee/online/血量/装备），
//     但**不是事件**——回放若只重放 EventPush 帧，遇到座状态变更就会 fp 漂移。
//     录制侧把它一并入帧、回放侧用同一份解码重放，才能保证逐帧对拍成立。
bool sgs_decode_seat_state_push(const QByteArray& seatStatePayload,
                                std::vector<sgs::PlayerPublicInfo>* out);

// —— 独立工具：GameStartPush(0x1104) / SnapshotPush(0x110A) → 镜像态 ——
//   ★录像回放必须与线上走**同一份** GameStart/Snapshot 应用逻辑：
//     线上在 GameStart 时初始化了座位/本人手牌/身份，回放若只 apply_start
//     空座位就会与录制时的 state_fp 从第一帧起全漂移。
//   selfSeat/selfHand 可为 nullptr；非空时返回本人座位与手牌。
bool sgs_apply_game_start(const QByteArray& gameStartPayload, sgs::GameState* st,
                          sgs::GameStartInfo* info, int* selfSeat,
                          std::vector<sgs::CardId>* selfHand);
bool sgs_apply_snapshot(const QByteArray& snapshotPayload, sgs::GameState* st,
                        sgs::SnapshotInfo* snap, int* selfSeat,
                        std::vector<sgs::CardId>* selfHand);

// —— ★G-07：本地规则数据加载（QtCore only，两个 app 共用同一份实现）——
//   dataDir 显式目录优先；其次环境变量 → 编译期路径 → 可执行文件周边 → 当前目录。
//   卡牌库为硬依赖（缺失返回 false 并填 err）；武将库与技能库缺失只告警不阻断。
//   可重复调用（幂等）。
QString sgs_find_data_file(const QString& fileName, const QString& envPath = QString(),
                           const QString& compiledPath = QString());
bool    sgs_load_game_data(const QString& dataDir, QString* err = nullptr,
                          QString* heroPackOut = nullptr);   // ★7.1.2：回传武将包标识

class GameClient : public QObject {
    Q_OBJECT
    // —— 连接/账号 ——
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(bool loggedIn  READ loggedIn  NOTIFY loggedInChanged)
    // 5.2：L1 版本校验（0x0002）是否已通过——校验未完成时登录按钮禁用
    Q_PROPERTY(bool versionOk READ versionOk NOTIFY versionOkChanged)
    Q_PROPERTY(QString myNickname READ myNickname NOTIFY selfInfoUpdated)
    Q_PROPERTY(int     myScore    READ myScore    NOTIFY selfInfoUpdated)
    // ★S10 修：本人资料（0x1002）是否已回执。登录链先 emit loggedInChanged 再发
    //   queryProfile(0)，首页早判 myNickname 必为空 → 强制昵称框误弹。
    //   无昵称强制流程（4.5.2 流程 1）必须等本标志为 true 后再判定。
    Q_PROPERTY(bool selfProfileLoaded READ selfProfileLoaded NOTIFY selfProfileLoadedChanged)
    // —— 大厅/房间 ——
    Q_PROPERTY(QAbstractListModel* roomList READ roomList NOTIFY roomListUpdated)
    Q_PROPERTY(quint64 roomId READ roomId NOTIFY roomInfoUpdated)
    Q_PROPERTY(quint64 sessionId READ sessionId NOTIFY pveSessionStarted)
    Q_PROPERTY(QVariantMap roomInfo READ roomInfo NOTIFY roomInfoUpdated)
    // ★第 6 章 C-12 / S-14：防占座倒计时广播（RoomTimerPush，0x1048 evt=11）。
    //   内容为相对剩余毫秒，QML 用本地单调钟续算，禁止编造秒数。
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
    // ★2026-11-24 官方选将流程：全员选将完成（GameStart 事件到达）。
    //   选将浮层/「等待其他玩家选将」条据此收口；开局身份提示也延后到此刻。
    Q_PROPERTY(bool heroPickDone READ heroPickDone NOTIFY heroPickDoneChanged)
    Q_PROPERTY(int  mySeat READ mySeat NOTIFY selfSeatUpdated)
    Q_PROPERTY(QVariantMap selfSeatInfo READ selfSeatInfo NOTIFY selfSeatUpdated)
    Q_PROPERTY(HandCardsModel* handCards READ handCards NOTIFY handCardsUpdated)
    Q_PROPERTY(QVariant currentAsk READ currentAsk NOTIFY askReceived)
    Q_PROPERTY(int turnSeat READ turnSeat NOTIFY turnChanged)
    Q_PROPERTY(int phaseId READ phaseId NOTIFY phaseChanged)
    // ★G-18：主公座位号（原仅模型内推导，QML 拿不到座位号）
    Q_PROPERTY(int lordSeat READ lordSeat NOTIFY gameStateChanged)
    // ★G-15：PVE 会话结束结果（SessionEndEvt.result）
    Q_PROPERTY(int pveResult READ pveResult NOTIFY pveSessionEnded)
    // ★S-16 / C-13：PVE 创建请求的**实际生效配置**回显（PveCreateRsp field 6–9）。
    //   UI 用它校正本地态：用户改了但服务端回落默认时，界面必须显示"真正生效"的值。
    Q_PROPERTY(QVariantMap pveEcho READ pveEcho NOTIFY pveConfigEchoed)
    // ★G-07：规则数据（卡牌库/武将库/卡牌描述）是否已加载（GUI 进程自检入口）
    Q_PROPERTY(bool gameDataReady READ gameDataReady NOTIFY gameDataReadyChanged)
    // ★C-04：默认 Ask 时长（GameStartPush field8/field11，缺省 15000）。
    //   复用既有 gameStateChanged 作 NOTIFY，不新增信号（契约只增不改）。
    Q_PROPERTY(quint32 askTimeMsDefault READ askTimeMsDefault NOTIFY gameStateChanged)
    // ★C-06 / D-01：他人 Ask 状态广播，脱敏后的纯展示态。
    //   绝不写 state_、不参与 fingerprint、不入录像；NOTIFY 用新增零参信号。
    Q_PROPERTY(QVariantMap askState READ askState NOTIFY askStateChanged)
    // —— 排行榜/公告/聊天 ——
    Q_PROPERTY(QAbstractListModel* leaderboard READ leaderboard NOTIFY leaderboardUpdated)
    Q_PROPERTY(QVariantList announcements READ announcements NOTIFY announcementsUpdated)
    // ★0x1023：服务端主动推送的横幅（与 0x1020 公告列表是两套机制）
    Q_PROPERTY(QString bannerText READ bannerText NOTIFY bannerChanged)
    Q_PROPERTY(int bannerSeq READ bannerSeq NOTIFY bannerChanged)
    Q_PROPERTY(int bannerRepeat READ bannerRepeat NOTIFY bannerChanged)
    Q_PROPERTY(int bannerSpeed READ bannerSpeed NOTIFY bannerChanged)
    Q_PROPERTY(ChatListModel* chatMessages READ chatMessages NOTIFY chatReceived)
    Q_PROPERTY(bool recordEnabled READ recordEnabled WRITE setRecordEnabled NOTIFY recordEnabledChanged)
    // —— 第 12 章 F-49：录像回放（纯本地，不联网、不重新结算）——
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
    // 兼容既有无头流程的属性（新增，不删）
    Q_PROPERTY(int playerCount READ playerCount NOTIFY playersUpdated)
public:
    explicit GameClient(QObject* parent = nullptr);
    ~GameClient() override;

    bool connected() const { return connected_; }
    bool loggedIn()  const { return loggedIn_; }
    // ★只读诊断：是否还缓存着上次登录凭据（--dump-logout 自检用，不发协议）。
    //   退出登录后必须为 false，否则自动重连会被 versionChecked 拿去自动重登。
    bool hasCachedCredentials() const { return !user_.isEmpty(); }
    bool versionOk() const { return versionCheckDone_; }   // 5.2 L1 版本门禁
    QString myNickname() const { return myNickname_; }
    int myScore() const { return myScore_; }
    bool selfProfileLoaded() const { return selfProfileLoaded_; }   // ★S10 昵称早判修复
    QAbstractListModel* roomList() const;
    quint64 roomId() const { return roomId_; }
    quint64 sessionId() const { return sessionId_; }
    QVariantMap roomInfo() const { return roomInfo_; }
    QVariantMap roomTimer() const { return roomTimer_; }   // ★C-12 Q_PROPERTY READ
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
    int  lordSeat() const { return lordSeat_; }              // G-18
    int  pveResult() const { return lastPveResult_; }        // G-15
    bool gameDataReady() const { return gameDataReady_; }     // G-07
    quint32 askTimeMsDefault() const { return askTimeMsDefault_; }   // C-04
    QVariantMap askState() const { return askState_; }               // C-06
    QAbstractListModel* leaderboard() const;
    QVariantList announcements() const { return announcements_; }
    // ★0x1023 横幅推送态；空串 = 当前没有横幅（不显示、不占位）
    QString bannerText() const { return bannerText_; }
    int bannerSeq() const { return bannerSeq_; }
    int bannerRepeat() const { return bannerRepeat_; }
    int bannerSpeed() const { return bannerSpeed_; }
    ChatListModel* chatMessages() const { return chatModel_; }
    bool recordEnabled() const { return recordEnabled_; }
    void setRecordEnabled(bool v);
    // ★4.5.7「先选录像再进回放」：录像列表页需要知道运行时落盘目录（只读）。
    //   Mock 侧同签名，保证 QML 在两种构建下零改动。
    Q_INVOKABLE QString recordDir() const { return recordDir_; }

    // —— 第 12 章 F-49：录像回放 ——
    // ★所有入口只驱动本地 state_/模型，不调用 sendGame、不开录制。
    //   openReplay 的判定顺序固定为：打开 → 三版本门禁 → CRC → 读帧 → 0 帧判失败。
    //   （版本不符时负载语义已不可信，先报"请升级客户端"比报 CRC 可诊断。）
    bool replayActive() const { return replayActive_; }
    QString replayFile() const { return replayFile_; }
    int replayFrameCount() const { return replayFrameCount_; }
    int replayFrameIndex() const { return replayFrameIndex_; }
    bool replayPlaying() const { return replayPlaying_; }
    double replaySpeed() const { return replaySpeed_; }
    bool replayFinished() const { return replayFinished_; }
    QString replayError() const { return replayError_; }
    int replayErrorCode() const { return replayErrorCode_; }
    QVariantList replayTurns() const { return replayTurns_; }
    int replayMismatchCount() const { return replayMismatchCount_; }
    int replayFirstBadFrame() const { return replayFirstBadFrame_; }

    Q_INVOKABLE bool openReplay(const QString& path);
    Q_INVOKABLE void closeReplay();
    Q_INVOKABLE void replayStep(int n = 1);
    Q_INVOKABLE void replaySeekFrame(int index);
    Q_INVOKABLE void replaySeekTurn(int turnIndex);
    Q_INVOKABLE void replayPlay();
    Q_INVOKABLE void replayPause();
    Q_INVOKABLE void replaySetSpeed(double speed);
    // outPath 为空 → 写到录像同目录同名 .json；返回实际路径（失败返回空串）。
    Q_INVOKABLE QString exportReplayJson(const QString& outPath = QString());

    int  playerCount() const { return playerCount_; }
    int  playerId() const;                 // ★A-4：登录响应 field4
    quint64 lastStateFp() const { return lastStateFp_; }
    QString lastAnswerCode() const { return lastAnswerCode_; }

    // ★方案书 12.4.1 冻结签名：wsHost 为空时回落 host；transport = "tcp"|"ws"
    Q_INVOKABLE void connectToServer(const QString& host, quint16 port,
                                     const QString& wsHost = QString(),
                                     quint16 wsPort = 0,
                                     const QString& transport = QStringLiteral("tcp"));
    Q_INVOKABLE void login(const QString& user, const QString& pwd);
    Q_INVOKABLE void logout();
    // ★C-15（第 4 章新增，只增不改）：切换服务器必须**真正断开连接**才能回 ServerSelectPage。
    //   原契约只有 logout()（4.3「退出登录只清本地态，保留当前连接」），
    //   没有断开入口 → 4.5.2「切换服务器」无法落地、4.3 状态机永远进不了 !connected 分支。
    Q_INVOKABLE void disconnectFromServer();
    // ★C-16（第 4 章新增，只增不改）：F-06 改密（框架 0x0016）。
    //   F-06 要求「改密成功后吊销 token，必须重登」，而原契约没有任何改密入口 →
    //   4.5 个人中心（偏离②「改密/改昵称入口在 ModeSelectPage 个人中心」）与 V4-28
    //   「无服务端已实现能力缺 UI 入口」都无法满足。仅透传，不判断密码规则。
    Q_INVOKABLE void changePassword(const QString& oldPwd, const QString& newPwd);
    // ★B-5：账号不存在时先 0x0011 注册再 0x0010 登录
    Q_INVOKABLE void loginOrRegister(const QString& user, const QString& pwd);
    // ★批量测试专用：账号必然不存在时直接 0x0011 注册。
    Q_INVOKABLE void registerAccount(const QString& user, const QString& pwd);
    // —— 大厅/房间（方案书 12.4.1）——
    Q_INVOKABLE void refreshRoomList();
    Q_INVOKABLE void queryRoom(quint64 roomId);                // 插件 0x1042 精确查询
    Q_INVOKABLE void createRoom(const QVariantMap& cfg);
    Q_INVOKABLE void joinRoom(quint64 roomId, const QString& pwd = QString());
    // ★C-08（第 6 章）：形参语义是**框架 category**，不是 label、不是空串。
    //   RoomEngine::quick_join 按 category 精确匹配；默认值即插件 kCategoryIdentity。
    Q_INVOKABLE void quickJoin(const QString& category = QStringLiteral("sanguosha_identity"));
    Q_INVOKABLE void leaveRoom();
    Q_INVOKABLE void setReady(bool ready);
    Q_INVOKABLE void kickPlayer(int seat);                     // 按游戏座位踢人
    Q_INVOKABLE void updateRoomConfig(const QVariantMap& patch);
    Q_INVOKABLE void startGame();
    // —— 竞技场（0x1082 / 0x1084 / 0x1086 / 0x1088）——
    Q_INVOKABLE void startMatch(const QVariantMap& crit);
    Q_INVOKABLE void cancelMatch();
    // —— 排行榜/公告/聊天 ——
    Q_INVOKABLE void refreshLeaderboard(int offset, int count,
                                        const QString& name = QStringLiteral("rank"));
    Q_INVOKABLE void refreshAnnouncements();
    Q_INVOKABLE void sendChat(const QString& channel, const QString& msg,
                              int64_t toPlayer = 0);
    // —— 对局应答/托管/只读合法性（QML 禁止自写规则，统一透传 sgs_core::Query）——
    Q_INVOKABLE void answerAsk(const QVariant& answer);
    Q_INVOKABLE void requestToggleTrustee(bool enter);
    Q_INVOKABLE QVariantList queryLegalCards();
    Q_INVOKABLE QVariantList queryLegalTargets(const QString& cardId);
    Q_INVOKABLE bool isCardPlayable(const QString& cardId);

    // ---- ★G-16/G-17：只读查询（一律薄封装 sgs::Query，禁止客户端自写规则）----
    //   座位距离（环座最小步数 + 有向坐骑修正）
    Q_INVOKABLE int  distanceTo(int fromSeat, int toSeat);
    //   攻击范围（默认 1；装备武器时取武器 range）
    Q_INVOKABLE int  attackRangeOf(int seat);
    //   手牌上限（弃牌阶段权威值优先取当前 Ask 反推，否则按 hp）
    Q_INVOKABLE int  handLimitOf(int seat);

    // ---- ★G-12：武将/技能查询（数据来自 hero_db，纯查表）----
    Q_INVOKABLE QVariantMap  heroInfo(const QString& heroId);
    Q_INVOKABLE QVariantList heroSkills(const QString& heroId);
    // ---- ★G-13：卡牌中文描述（数据来自 cards_desc_*.json）----
    Q_INVOKABLE QString cardDesc(const QString& code);
    // ---- ★契约扩项①（2026-11-16）：raw CardId → 卡牌中文名（纯查表 card_spec）----
    //   背景：EVT_CARD_USE 一直带 card raw（em["card"] = e.card.raw），但客户端只有
    //   「手牌里有这张牌时」才拿得到名字（resolveStageCard 只扫 handCards），群体锦囊
    //   结算条因此硬编码「群体锦囊」四个字。补此只读查表接口后，UI 一律按 id 取名。
    //   查不到（未部署该牌包 / 非法 id）返回空串，调用方**必须**自行回落通用文案，
    //   不得编造具体牌名（8.11.9）。
    Q_INVOKABLE QString cardName(quint32 raw);

    // PVE
    // ★G-08：改为 Q_INVOKABLE，否则 QML 根本调不到（人机房/竞技场入口全阻塞）
    Q_INVOKABLE void createPveSession(int seatCount, int playTimeSec, quint64 dbgSeed = 0,
                          const QString& dbgHero = QString(), int dbgSeat = -1);
    Q_INVOKABLE void leavePveSession();
    // ★S-16 / C-13：带用户配置创建 PVE 会话（包类 / 禁将 / 点将）。
    //   cfg 键：seatCount / playTimeSec / heroPacks[] / cardPacks[] /
    //           bannedHeroes[] / preferredHero；缺键或空数组 = 不指定（服务端按配置默认）。
    //   ★旧 6 字段签名 createPveSession() 保留不动：S-16 未部署时仍可开局。
    Q_INVOKABLE void createPveSessionWithConfig(const QVariantMap& cfg);
    // ★7.1.2：本地武将目录（点将/禁将候选），字段同 heroInfo() + pack 标识。
    Q_INVOKABLE QVariantList heroCatalog();
    // ★7.1.2：某个卡牌包实际张数（0 = 本地未部署该包，UI 不显示它）
    Q_INVOKABLE int cardCountOfPack(const QString& pack);
    // ★7.1.2：本地已加载武将包的标识（来自 heroes_standard.json 顶层 "pack"）
    Q_INVOKABLE QString heroPackId() const { return heroPackId_; }
    QVariantMap pveEcho() const { return pveEcho_; }
    // 内部：供 AutoPlayDriver / RoomFlowDriver 使用
    sgs::GameState* state() { return state_; }
    void sendGame(quint16 msgId, const QByteArray& payload);

    // —— 配置注入（CLI → 业务层）——
    void setModeId(const QString& modeId)       { modeId_ = modeId; }
    void setRoomLabel(const QString& label)     { roomLabel_ = label; }
    void setPlayTimeSec(int sec)                { playTimeSec_ = sec; }
    void setDebugTools(bool on)                 { debugTools_ = on; }
    void enableRecording(const QString& dir);        // ★B-10
    void setJsonLogPath(const QString& path);        // ★B-11
    void requestSnapshot();                          // 0x1206（debug_tools）
    void requestDebugSeed(quint64 seed);             // 0x120C（普通场确定性）
    void requestDebugHero(const QString& heroId, int seat);  // 0x120A

    // ---- P-9：补齐服务端 kHandlerTable 中缺失的 12 项请求 ----
    Q_INVOKABLE void createNickname(const QString& nickname);  // 0x1000
    Q_INVOKABLE void queryProfile(qint64 targetPlayerId = 0);  // 0x1002（0=查自己）
    Q_INVOKABLE void changeNickname(const QString& nickname);  // 0x1004
    Q_INVOKABLE void listAnnouncements();                      // 0x1020（G-08）
    Q_INVOKABLE void getModeInfo();                            // 0x1040（G-08）
    void updateRoomConfig(int seatCount, int playTimeSec,
                          int allowChat, int allowSpectate);   // 0x1046（0/-1=不改）
    void kickPlayer(qint64 targetPlayerId, int reason);        // 0x104E（按 player_id）
    Q_INVOKABLE void debugEndGame(int forcedResult);           // 0x104A（G-08）
    Q_INVOKABLE void devPing();                                // 0x14FF（G-08）
    void setTrustee(bool enter);                               // 0x1204
    Q_INVOKABLE void queryLeaderboard(quint64 etag = 0);       // 0x1060（G-08）

    // ---- P-2/P-3：指定武将（普通场 8 人局，连发 0x120A）----
    void setForcedHeroes(const QList<QPair<int, QString>>& heroes) { forcedHeroes_ = heroes; }
    const QList<QPair<int, QString>>& forcedHeroes() const { return forcedHeroes_; }
    // P-4：服务端种子（0x120C / PveCreateReq.dbg_seed=4）
    void setServerSeed(quint64 seed) { serverSeed_ = seed; serverSeedSet_ = true; }
    bool serverSeedSet() const { return serverSeedSet_; }

    // ---- P-7：结构化事件日志（JSONL）——判定脚本的唯一数据源 ----
    void setEventLogPath(const QString& path) { eventLogPath_ = path; }
    QString eventLogPath() const { return eventLogPath_; }

    // ★A-6：metadata 必带 mode_id / seat_count / play_time_sec。
    //   ★S-13（第 6 章）：另带 allow_chat / allow_spectate，插件 on_room_created
    //   解析后写 rc->cfg_，使建房参数一次生效；缺键回落配置默认。
    static QByteArray makeRoomMetadata(const QString& modeId, int seatCount, int playTimeSec,
                                       bool allowChat = true, bool allowSpectate = false);

    // ★G-07：加载本地规则数据（卡牌库 + 武将库 + 卡牌描述）。
    //   dataDir 为空时按 SGS_DATA_DIR → 可执行文件旁 data/ → 工程默认位置依次查找。
    //   卡牌库是硬依赖（缺失返回 false）；武将库与卡牌描述缺失只告警不阻断。
    //   可重复调用；已加载时直接返回 true。
    bool loadGameData(const QString& dataDir = QString(), QString* err = nullptr);

signals:
    void connectedChanged(bool);
    void versionOkChanged();
    void loggedInChanged(bool);
    void selfInfoUpdated();
    void selfProfileLoadedChanged();   // ★S10 昵称早判修复：本人资料回执到位
    void roomListUpdated();
    void roomInfoUpdated();
    void roomStateChanged();
    void playersUpdated();
    void roomEvent(int evt);
    void roomDismissed();
    // ★第 6 章 C-12 / C-14 / S-14：防占座倒计时与三段式降级（0x1048 evt=8/9/11）
    void roomTimerUpdated();
    void roomTimerReceived(QVariantMap timer);
    void askLeaveReceived(int seat, bool autoAction);       // evt=8：auto=true 客户端自动 leaveRoom()
    void kickSuggestReceived(int seat, bool autoAction);    // evt=9：auto=true 房主自动 kickPlayer(seat)
    void pveSessionStarted();
    void pveSessionEnded();
    // ★S-16：PVE 生效配置回显到达（与 pveSessionStarted 同时序）
    void pveConfigEchoed();
    void ownerChanged(int ownerSeat, bool isSelf);
    void matchStateChanged();
    void gameStateChanged();
    void heroPickDoneChanged();
    void selfSeatUpdated();
    void handCardsUpdated();
    void askReceived(QVariant ask);
    // ★G-03：Ask 超时（0x1110）。UI 必须据此禁用面板，否则玩家继续点击会回 10021。
    //   参数为 **ask_seq**（AskTimeoutPush field2），非对局 seq（field1）。
    void askTimedOut(quint64 askSeq);
    void gameDataReadyChanged();                               // G-07
    // ★C-06 / D-01：AskStatePush(0x1114) 展示态更新（零参 NOTIFY + 携带数据的信号）
    void askStateChanged();
    void askStateReceived(QVariant state);
    void turnChanged(int seat);
    void phaseChanged(int phase);
    void eventPushed(QVariant evt);
    void gameOver(QVariant result);
    void leaderboardUpdated();
    void announcementsUpdated();
    void bannerChanged();            // 0x1023：横幅开始/结束（text 空串=结束）
    void chatReceived(QVariant msg);
    void recordEnabledChanged();
    // —— 第 12 章 F-49：回放态 ——
    void replayStateChanged();       // 打开/关闭/总帧数/回合索引
    void replayFrameChanged();       // 当前帧/对拍统计
    void replayPlaybackChanged();    // 播放/暂停/倍速/播完
    void replayErrorChanged();       // 错误文本与错误码
    void errorOccurred(int code, QString msg);
    void versionMismatch(QString coreVer, QString protoVer, QString clientVerMin);
    // ★B-16：AskPush.options 与本地 Query 一致性
    void askConsistencyWarning(QString detail);
    void snapshotFpMismatched(quint64 localFp, quint64 remoteFp);
    // 兼容既有调用方（新增信号，不删）
    void roomListReceived(QVariantList rooms);
    void skillTriggered(QString skillId);
    void arenaNotify(int code, QString message);

    // ---- P-9：12 项请求的统一完成信号（ok, code, msg）----
    void nicknameCreated(bool ok, int code, QString nickname);
    void profileReceived(bool ok, int code, QVariantMap profile);
    void nicknameChanged(bool ok, int code, QString nickname);
    // ★C-16：改密回执（0x0016 ChangePasswordResponse{1=error_code 2=message}）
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

    // ---- P-10：3 项推送 ----
    void announcementChanged(quint32 revision, int enabledCount);   // 0x1022
    void leaderboardRefreshed(QVariantMap info);                    // 0x1062
    void gameLogReceived(quint64 seq, QString text);                // 0x1112

protected:
    // ★0x1023 横幅推送的应用入口：线上解码与 Mock 模拟共用同一份逻辑。
    //   text 为空串 = 清除横幅；durationMs>0 时到点自动清除（防横幅永不消失）。
    void applyBannerPush(const QString& text, int repeat, int speed, int durationMs);

private:
    void onMessage(quint16 msgId, const QByteArray& payload);
    void applyStart(const QByteArray& p);
    void applyEvent(const QByteArray& p);
    void applySnapshot(const QByteArray& p);
    void applySeatState(const QByteArray& p);
    void onAsk(const QByteArray& p);
    void onAskTimeout(const QByteArray& p);                    // G-03
    void onAskStatePush(const QByteArray& p);                   // ★C-06 / D-01：0x1114 私有处理
    void clearAskState();                                       // ★C-06：超时/应答/回合切换同步清条
    void clearCurrentAsk();                                     // ★10023：对局结束/离场作废待应答询问（清 currentAsk_+广播空 ask）
    void assertOptionsConsistent(int askType, int seat, const QVariantList& opts);
    // ★12.6 B2 软告警通道：本地推不出的 Ask 类型/他人座位只 WARN，不 assert、
    //   也不写 ask_options_mismatch（那个键被 judge.py 记作 illegal）。
    void softWarnUnverifiable(int askType, int seat);
    void onGameOverPush(const QByteArray& p);
    void onRoomEventPush(const QByteArray& p);
    void onRoomTimerPush(const QByteArray& payload);          // ★C-12：0x1048 evt=11
    // ★6.3.2 刷新纪律④/⑤：全房所有倒计时条只读**同一个**单调钟锚点，
    //   广播丢失/重连窗口按 elapsed 续算，收到新推送或 remaining_ms=0 即校正；
    //   QML 侧不起任何 Timer，也不编造秒数。
    void startRoomTimerClock(int seat, qint64 remainingMs, int totalMs, const QString& kind);
    void stopRoomTimerClock();
    void onRoomTimerClockTick();
    void maybeApplyCreateConfig();                            // ★C-11：建房参数进房后落地
    void onPveEventPush(const QByteArray& p);
    void onAnswerRsp(const QByteArray& p);
    void onPveCreateRsp(const QByteArray& p);
    void onCreateNicknameRsp(const QByteArray& p);      // 0x1000
    void onQueryProfileRsp(const QByteArray& p);        // 0x1002
    void onChangeNicknameRsp(const QByteArray& p);      // 0x1004
    void onAnnouncementListRsp(const QByteArray& p);    // 0x1020
    void onAnnouncementChangedPush(const QByteArray& p);// 0x1022
    void onBannerPush(const QByteArray& p);              // 0x1023 服务端定时横幅
    void onGetModeInfoRsp(const QByteArray& p);         // 0x1040
    void onQueryRoomRsp(const QByteArray& p);           // 0x1042
    void onStartGameRsp(const QByteArray& p);           // 0x1044
    void onUpdateConfigRsp(const QByteArray& p);        // 0x1046
    void onDebugEndGameRsp(const QByteArray& p);        // 0x104A
    void onKickPlayerRsp(const QByteArray& p);          // 0x104E
    void onPveLeaveRsp(const QByteArray& p);            // 0x1052
    void onLeaderboardQueryRsp(const QByteArray& p);    // 0x1060
    void onLeaderboardRefreshedPush(const QByteArray& p);// 0x1062
    void onSetTrusteeRsp(const QByteArray& p);          // 0x1204
    void onRequestSnapshotRsp(const QByteArray& p);     // 0x1206
    void onDebugSetHeroRsp(const QByteArray& p);        // 0x120A
    void onDebugSetSeedRsp(const QByteArray& p);        // 0x120C
    void onDevPingRsp(const QByteArray& p);             // 0x14FF
    void onGameLogPush(const QByteArray& p);            // 0x1112
    void onArenaEnqueueRsp(const QByteArray& p);        // 0x1082
    void onArenaQueuePush(const QByteArray& p);         // 0x1084
    void onArenaMatchFoundPush(const QByteArray& p);    // 0x1086
    void onArenaNotifyPush(const QByteArray& p);        // 0x1088

    // —— 模型/状态同步辅助 ——
    void setSelfHand(const std::vector<sgs::CardId>& hand);
    void refreshPlayersFromState();
    void refreshSelfSeatInfo();
    void rebuildRoomInfoDefaults();
    void resetRoomState();
    bool recomputeAllReady();
    void syncChatPush(const QVariantMap& msg);
    bool resolveCardId(const QString& cardId, uint32_t* raw) const;

    void recordFrame(quint16 msgId, const QByteArray& payload);
    void jsonLog(const QString& kind, const QVariantMap& fields);
    void openRecorder();
    void closeRecorder(int winnerSide, const QList<QVariantMap>& results);

    // —— 第 12 章 F-49：回放内部实现（game_client_replay.cpp）——
    struct ReplaySession;
    bool replayApplyFrame(int index, bool silent);
    void replayApplyRange(int from, int to, bool silent);
    void replayResetState();
    void replayAdvanceByTimer();
    void replaySetError(int code, const QString& msg);
    void replayEmitStateBurst();

    gcsdk::GalaxySession* sdk_ = nullptr;
    gcsdk::RoomService*   roomService_ = nullptr;
    gcsdk::ChatService*   chatService_ = nullptr;
    sgs::GameState* state_ = nullptr;
    sgs::replay::SgsrWriter* recorder_ = nullptr;
    PlayerListModel* playersModel_ = nullptr;
    HandCardsModel*  handCardsModel_ = nullptr;
    ChatListModel*   chatModel_ = nullptr;
    VariantListModel* roomListModel_ = nullptr;
    VariantListModel* leaderboardModel_ = nullptr;
    QTimer* matchTimer_ = nullptr;

    bool connected_=false, loggedIn_=false, inRoom_=false, inGame_=false;
    bool heroPickDone_ = false;
    bool allReady_=false, isOwner_=false;
    bool selfReady_=false, pendingReady_=false;
    // ★2026-11-16 用户实测缺陷：等待房点「离开」弹「您不在房间中」。
    //   根因链：房间创建后 5 分钟 PREPARING 超时被**框架**自然解散，而框架不发
    //   任何 dismissal 推送（插件 onRoomDestroyed 的 broadcast 也因房间已移除而 no-op）
    //   → 客户端仍停在 RoomPage；此时点离开，框架 leave_room 已找不到房间，回 2006。
    //   leavePending_：离房请求在途标志（幂等，双击只发一次）；
    //   NotInRoom(2006) 视为「已经不在房间」→ 清本地房间态并按解散处理。
    bool leavePending_=false;
    bool inMatch_=false;
    bool recordEnabled_=false;
    // —— 第 12 章 F-49：回放态（纯本地）——
    std::unique_ptr<ReplaySession> replay_;   // 帧缓存/Reader/回合索引（cpp 内定义）
    QTimer* replayTimer_ = nullptr;
    bool replayActive_ = false;
    bool replaySilent_ = false;               // true：静默应用（seek/批量），抑制特效信号
    bool replayPlaying_ = false;
    bool replayFinished_ = false;
    int  replayFrameCount_ = 0;
    int  replayFrameIndex_ = -1;
    double replaySpeed_ = 1.0;
    int  replayBatch_ = 1;                    // ★每 tick 推进帧数（高倍速批量播放，V12-2）
    int  replayMismatchCount_ = 0;
    int  replayFirstBadFrame_ = -1;
    int  replayErrorCode_ = 0;
    QString replayFile_;
    QString replayError_;
    QVariantList replayTurns_;
    bool gameDataReady_=false;                                 // G-07
    int  lastPveResult_ = 0;                                   // G-15
    bool pveEndNotified_ = false;   // ★#191：pveSessionEnded 单发去重（Dismiss 先于 PveLeaveRsp，
                                    //   同一次结束的两条通知各 emit 一次会双 Toast / 误清 matching）
    QVariantMap pveEcho_;                                      // S-16：生效配置回显
    QString heroPackId_;                                       // 7.1.2：本地武将包标识
    bool autoRegister_=false, registerTried_=false;
    bool registerFirst_=false;
    bool versionCheckDone_=false;   // 连接后立即发版本校验（握手超时修复）
    bool versionCheckInFlight_=false; // ★单飞防重：VersionCheck 在途标志（防双重登录）
    // ★2026-11-12 实测缺陷：服务端收到 0x0004 Logout 后按 kLogout 主动关连接，
    //   SDK 自动重连 → versionChecked 拿缓存的 user_/pwd_ 又自动登录 → 「退出登录」
    //   瞬间弹回首页（用户实测「服务器选择页→登录页→首页」三段跳）。
    //   logoutPending_ 标记「这次断连是预期内的」：短窗口内不发 connectedChanged(false)，
    //   UI 稳定停在 LoginPage；看门狗 6s 内没重连上才回 ServerSelectPage。
    bool logoutPending_ = false;
    QTimer* logoutWatchdog_ = nullptr;
    bool passwordChangeInFlight_=false; // ★5.1.1「断开即成功」：改密请求在途标志
    QTimer* passwordChangeTimer_ = nullptr; // ★5.1.1：3s 无响应兜底（视为改密成功）
    int  mySeat_=-1, playerCount_=0, maxPlayers_=0;
    int  lordSeat_=-1;
    int  playTimeSec_ = 600;
    bool debugTools_ = false;
    int  myScore_ = 0;
    bool selfProfileLoaded_ = false;   // ★S10 昵称早判修复：0x1002 本人回执已到
    int  matchWaitSec_ = 0;
    int  turnSeat_ = -1;
    int  phaseId_ = 0;
    int  leaderboardOffset_ = 0;
    int  leaderboardCount_ = 0;
    int  recordSeq_ = 0;
    quint64 recordSeqKey_ = 0;
    quint64 roomId_=0, sessionId_=0, lastStateFp_=0;
    quint64 pendingJoinRoomId_ = 0;
    quint32 reqIdSeq_ = 0;
    quint64 lastAskSeq_ = 0;
    int     lastAskType_ = -1;
    quint64 gameStartMs_ = 0;
    quint64 recordedFrames_ = 0;
    QVariant currentAsk_;
    QVariantMap askState_;                                     // ★C-06：脱敏展示态，绝不写 state_
    quint32 askTimeMsDefault_ = 15000;                         // ★C-04：缺省 15000
    QVariantMap roomInfo_;
    QVariantMap selfSeatInfo_;
    QVariantList announcements_;
    // ★0x1023 横幅推送态（服务端定时下发；与公告列表无关）
    QString bannerText_;
    int bannerSeq_ = 0;
    int bannerRepeat_ = 0;      // 0 = 用客户端主题缺省
    int bannerSpeed_ = 0;       // 0 = 用客户端主题缺省
    QTimer* bannerClearTimer_ = nullptr;
    QString myNickname_;
    QString user_, pwd_, mode_, modeId_, roomLabel_;
    QString recordDir_, jsonLogPath_, recordPath_;
    QString lastAnswerCode_;
    QByteArray lastGameStartPush_;
    QVariantMap pendingCreateCfg_;
    // ★C-11（第 6 章）：建房待落地参数，独立于 pendingCreateCfg_（后者在
    //   createRoomFinished 里会被清空）。三项只有经 0x1046 且服务端回执后
    //   才算生效；绝不用客户端乐观值冒充已生效（方案书 2168）。
    QVariantMap pendingCreateApply_;
    bool createConfigApplied_ = false;
    // ★C-12：最近一次 RoomTimerPush 的展示态（kind/seat/playerId/remainingMs/...）
    QVariantMap roomTimer_;
    // ★6.3.2：唯一单调钟锚点（共享给 PrepareDeadlineBar / PendingReadyBanner / GraceBar）
    QTimer* roomTimerTick_ = nullptr;
    QElapsedTimer roomTimerClock_;
    qint64 roomTimerAnchorMs_ = 0;
    int    roomTimerAnchorSeat_ = -1;
    int    roomTimerAnchorTotalMs_ = 0;
    QString roomTimerAnchorKind_;
    // ★C-14：KickSuggest(auto=true) 幂等去重，重复广播只踢一次
    QSet<int> autoKickHandledSeats_;
    // ★C-09（M6-9 真机抓到）：同 IP 关系表 seat -> "对端座位,对端座位"。
    //   0x1042 全量快照的 SeatBrief **不带 same_ip_with**，而快照会整表重建
    //   playersModel_，于是「同 IP」朱砂条在每次 queryRoom 后被抹掉——后入房者尤其
    //   明显（它的对端行在事件到达时还没建出来，patch 直接落空，只有先入房的一端
    //   看得到角标）。同 IP 是**增量事件**获得的事实，必须由客户端自己记住并在
    //   每次快照后重新贴上；换人/离房时按座位清理，不留错标。
    QHash<int, QString> sameIpMarks_;
    std::vector<sgs::CardId> selfHand_;
    // ★12.6 B2 软 WARN 限频位图：bit(ask_type) 置位表示本局已就该类型告警过。
    quint32 unverifiableWarned_ = 0;
    QList<QPair<int, QString>> forcedHeroes_;
    quint64 serverSeed_ = 0;
    bool    serverSeedSet_ = false;
    QString eventLogPath_;
    // ★G-13：卡牌中文描述（code → 全文），由 loadGameData 从 cards_desc_identity.json 载入
    QMap<QString, QString> cardDescMap_;
};
