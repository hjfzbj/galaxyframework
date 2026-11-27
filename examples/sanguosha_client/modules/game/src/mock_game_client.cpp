// modules/game/src/mock_game_client.cpp —— MockGameClient 实现（纯假数据，零网络）
//
// ★本文件**不连接服务端、不引用 gcsdk**：UI 团队可在没有服务端、没有网络栈
//   的环境里用 QML 预览器独立调试全界面。
#include "mock_game_client.h"
#include "client_extra_data.h"
#include "variant_list_model.h"
// ★#192：沿用 G-07 共享的数据加载入口（sgs_load_game_data 声明在 game_client.h，
//   实现同库内，Mock 构建也能链接）。不发网络，只为「武将目录/技能说明」填真数据位。
#include "game_client.h"
// ★7.1.2：mock 的 PVE 候选池 / 卡牌包张数走权威 sgs_core（与 PlayerListModel 同源）
#include "sgs/card_db.h"
#include "sgs/hero_db.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QVector>
#include <algorithm>
#include <cstdlib>

namespace {
// 12.9 ④：预编排假 Ask 序列（出牌阶段 → 响应闪 → 濒死求桃 → 选将）
//   AskType 取值以 sgs_core/include/sgs/ask.h 为权威：
//     USE_CARD=13  RESPOND_SHAN=6  RESPOND_TAO_OTHER=10  HERO_PICK=17
// ★第 2 章：补 timeout_ms（G-01 倒计时源）、actor（G-02 发起者座位），
//   以及 options[].option_label（G-09）/ skill_id（G-10）的脚本素材；
//   保留一条 type=17 HERO_PICK 供 V2-17「选将 → 开局」链路使用。
struct ScriptedAsk {
    int         ask_type;
    const char* name;
    const char* prompt;
    int         timeout_ms;
    int         actor;          // 发起者座位（G-02）
    const char* option_label;   // 选项可读名英文 key（G-09，i18n 映射为中文）
    const char* skill_id;       // 选项技能 id（G-10，空 = 无）
};
constexpr ScriptedAsk kAskScript[] = {
    {13, "USE_CARD",         "出牌阶段：请选择要使用的牌",     15000, 0, "use",     ""},
    {6,  "RESPOND_SHAN",     "响应【杀】：是否出【闪】",       15000, 1, "respond", ""},
    {10, "RESPOND_TAO_OTHER","濒死求桃：是否出【桃】救助队友", 15000, 2, "recover", ""},
    {17, "HERO_PICK",        "选将：请选择你的武将",           15000, 0, "pick",    ""},
};
constexpr int kAskScriptLen = int(sizeof(kAskScript) / sizeof(kAskScript[0]));

// 12.9 ①：8 人假座位表的静态素材
const char* const kFakeNick[8] = {
    "主公-刘备", "忠臣-关羽", "反贼-曹操", "内奸-司马懿",
    "忠臣-赵云", "反贼-孙权", "反贼-吕布", "内奸-貂蝉"
};
const int kFakeRole[8] = {0, 1, 2, 3, 1, 2, 2, 3};   // 0主 1忠 2反 3内
const char* const kRoleName[4] = {"主公", "忠臣", "反贼", "内奸"};
const char* const kFakeHero[8] = {
    "liubei", "guanyu", "caocao", "simayi", "zhaoyun", "sunquan", "lvbu", "diaochan"
};
const char* const kFakeHandNames[5] = {"杀", "闪", "桃", "过河拆桥", "无中生有"};

// ★第 13 章 EXP-03：把数据文件里的 CardType 名映射为 sgs::CardType 枚举值。
//   未知类型回落到 BASIC（UI 仍按名字占位显示，不崩、不猜类型）。
int cardTypeFromName(const QString& name) {
    const QString t = name.trimmed().toUpper();
    if (t == QLatin1String("TRICK_DELAYED"))    return 1;
    if (t == QLatin1String("TRICK_INSTANT"))    return 2;
    if (t == QLatin1String("EQUIP_WEAPON"))     return 3;
    if (t == QLatin1String("EQUIP_ARMOR"))      return 4;
    if (t == QLatin1String("EQUIP_HORSE_MINUS")) return 5;
    if (t == QLatin1String("EQUIP_HORSE_PLUS")) return 6;
    if (t == QLatin1String("EQUIP_TREASURE"))   return 7;
    return 0;
}

// ★EXP-04：与 GameClient 同口径的势力中文名（未知名显示「?」，不编造）。
QString kingdomDisplayName(int kingdom) {
    switch (kingdom) {
    case 0: return QStringLiteral("蜀");
    case 1: return QStringLiteral("吴");
    case 2: return QStringLiteral("魏");
    case 3: return QStringLiteral("群");
    case 4: return QStringLiteral("晋");
    case 5: return QStringLiteral("神");
    }
    return QStringLiteral("?");
}

// 装备槽位（EquipSlotView：0 武器 / 1 防具 / 2 −1 马 / 3 +1 马 / 4 宝物）
int equipSlotOfType(int type) {
    switch (type) {
    case 3: return 0;
    case 4: return 1;
    case 5: return 2;
    case 6: return 3;
    case 7: return 4;
    default: return -1;
    }
}
}

MockGameClient::MockGameClient(QObject* parent)
    : QObject(parent),
      playersModel_(new PlayerListModel(this)),
      handCardsModel_(new HandCardsModel(this)),
      chatModel_(new ChatListModel(this)),
      roomListModel_(new VariantListModel(this)),
      leaderboardModel_(new VariantListModel(this)) {
    tick_.setInterval(eventIntervalMs_);
    connect(&tick_, &QTimer::timeout, this, &MockGameClient::onMockTick);
    matchTimer_.setInterval(1000);
    connect(&matchTimer_, &QTimer::timeout, this, &MockGameClient::onMatchTick);
    // ★第 6 章 C-12：Mock 无服务端推送，用本地 1s 递减复现 RoomTimerPush 的四类倒计时，
    //   让 QML 的 PendingReadyBanner / PrepareDeadlineBar / GraceBar 能在预览器里被驱动。
    roomTimerTick_.setInterval(1000);
    connect(&roomTimerTick_, &QTimer::timeout, this, &MockGameClient::onMockRoomTimerTick);
    // ★V6-23：SGS_MOCK_NO_ROOM=1 时快速加入走 2001 分支（手工验证「无房不自动建房」）。
    mockJoinableRooms_ = qEnvironmentVariableIsSet("SGS_MOCK_NO_ROOM") ? 0 : 1;
    // ★M6-6 取证开关 `SGS_MOCK_SEATS=N`（2…8）：把房间座位数钉到 N，用于 3 / 5 / 8 人
    //   在四档视口下的布局取证（4.5.4 cols = 2(≤4) / 3(5–6) / 4(7–8)）。
    //   只写私有成员与 roomInfo_，**不新增任何公共 API**（V2-17a / V4-4d）。
    int mockSeats = 8;
    if (!qEnvironmentVariable("SGS_MOCK_SEATS").isEmpty()) {
        mockSeats = qBound(2, qEnvironmentVariableIntValue("SGS_MOCK_SEATS"), 8);
        maxPlayers_  = mockSeats;
        roomId_      = 900001;
        modeId_      = QStringLiteral("identity_normal");
        roomLabel_   = QStringLiteral("M6 取证房;mode=identity_normal");
        playTimeSec_ = 30;
        roomInfo_[QStringLiteral("room_id")]        = roomId_;
        roomInfo_[QStringLiteral("category")]       = QStringLiteral("sanguosha_identity");
        roomInfo_[QStringLiteral("mode_id")]        = modeId_;
        roomInfo_[QStringLiteral("label")]          = roomLabel_;
        roomInfo_[QStringLiteral("seat_count")]     = mockSeats;
        roomInfo_[QStringLiteral("max_players")]    = mockSeats;
        roomInfo_[QStringLiteral("play_time_sec")]  = playTimeSec_;
        roomInfo_[QStringLiteral("owner_seat")]     = 0;
        roomInfo_[QStringLiteral("locked")]         = false;
        roomInfo_[QStringLiteral("is_same_ip")]     = false;
        roomInfo_[QStringLiteral("allow_chat")]     = true;
        roomInfo_[QStringLiteral("allow_spectate")] = false;
    }
    // ★第 5 章 M-6 取证开关 `SGS_MOCK_NO_CHAT=1`：把房间 allow_chat 钉成 false，
    //   用于「本房已关闭聊天」只读态截图（房间 tab 输入行隐藏 + 提示独占一行）。
    //   配合 SGS_MOCK_SEATS=N 拿到有效 roomId；只改私有 roomInfo_，不新增公共 API。
    if (qEnvironmentVariableIsSet("SGS_MOCK_NO_CHAT"))
        roomInfo_[QStringLiteral("allow_chat")] = false;
    // ★第 5 章 §6.1 待复核项取证开关 `SGS_MOCK_NO_NICKNAME=1`：把本人昵称钉成空，
    //   用于验证 4.5.2「无昵称强制弹创建昵称框（不可跳过）」；默认仍为 MockPlayer，
    //   对应「已有昵称不弹框」。selfProfileLoaded_ 恒为 true，与真实端回执到位后同态。
    //   只改私有成员，**不新增任何公共 API**（V2-17a / V4-4d）。
    if (qEnvironmentVariableIsSet("SGS_MOCK_NO_NICKNAME"))
        myNickname_.clear();
    // ★第 4 章 M-10 / V4-22/23/24 取证开关 `SGS_MOCK_ASK=17`：把 currentAsk_ 钉成
    //   一条 HERO_PICK(type=17) 假 Ask（5 个 hero_candidates），用于「普通场 vs PVE」
    //   选将页逐像素对照。只写私有成员、不发协议；**不新增任何公共 API**
    //   （V2-17a / V4-4d）。普通场没有 PVE 会话，这是唯一能拿到候选卡的途径。
    // ★第 9 章：`SGS_MOCK_ASK=<AskType>` 的逐型取证在 buildFakeHandCards() 之后执行
    //   （面板需要真实手牌做选牌类素材），见下方 seedDiagAsk 调用。
    buildFakeSeats(mockSeats, false);
    buildFakeHandCards();
    if (qEnvironmentVariableIsSet("SGS_MOCK_ASK"))
        seedDiagAsk(qEnvironmentVariableIntValue("SGS_MOCK_ASK"));
    updateSelfSeatInfo();
    chatModel_->appendSystem(QStringLiteral("欢迎来到三国杀（Mock 数据）"));
    // ★0x1023：Mock 没有真实服务端，用 800ms 后的一次本地"推送"模拟
    //   服务端定时下发的横幅（真实端由插件 cron 定时 broadcastGlobal）。
    QTimer::singleShot(800, this, [this]() {
        bannerText_ = QStringLiteral(
            "服务器公告：本周六 20:00 开启身份局双倍积分活动，"
            "活动期间完成三局对局可领取限定头像框。");
        bannerSeq_ += 1;
        emit bannerChanged();
    });
}

QAbstractListModel* MockGameClient::roomList() const { return roomListModel_; }
QAbstractListModel* MockGameClient::leaderboard() const { return leaderboardModel_; }

void MockGameClient::setRecordEnabled(bool v) {
    if (recordEnabled_ == v) return;
    recordEnabled_ = v;
    emit recordEnabledChanged();
}

// ---------------------------------------------------------------------------
// ① 8 人假座位表
// ---------------------------------------------------------------------------
namespace {
// ★13.1「新增装备类型/槽位」：槽位徽标唯一来源（与 sgs::EquipSlot 同序）。
const char* const kEquipSlotLabels[5] = {"武", "防", "−", "+", "宝"};
QString equipSlotLabel(int i) {
    return (i >= 0 && i < 5) ? QString::fromUtf8(kEquipSlotLabels[i]) : QString();
}
// 非 demo 与真实客户端一致：始终给出 5 个带 slotLabel 的空槽，UI 才不会整列消失。
QVariantList makeEmptyEquipSlots() {
    QVariantList out;
    for (int k = 0; k < 5; ++k) {
        QVariantMap m;
        m[QStringLiteral("slotLabel")] = equipSlotLabel(k);
        out << m;
    }
    return out;
}
}  // namespace

void MockGameClient::buildFakeSeats(int seatCount, bool ready) {
    if (seatCount < 2) seatCount = 2;
    if (seatCount > 8) seatCount = 8;
    const bool demo = (demoScene_ == QStringLiteral("full"));
    QVariantList list;
    for (int i = 0; i < seatCount; ++i) {
        QVariantMap s;
        s[QStringLiteral("seat")]      = i;
        s[QStringLiteral("playerId")]  = 1001 + i;
        s[QStringLiteral("nickname")]  =
            (i == 0) ? QStringLiteral("我(Mock)") : QString::fromUtf8(kFakeNick[i]);
        s[QStringLiteral("role")]      = kFakeRole[i];
        s[QStringLiteral("roleName")]  = QString::fromUtf8(kRoleName[kFakeRole[i]]);
        s[QStringLiteral("heroId")]    = QString::fromUtf8(kFakeHero[i]);
        s[QStringLiteral("hp")]        = (kFakeRole[i] == 0) ? 5 : 4;
        s[QStringLiteral("maxHp")]     = (kFakeRole[i] == 0) ? 5 : 4;
        s[QStringLiteral("handCount")] = 4;
        s[QStringLiteral("armor")]     = 0;
        s[QStringLiteral("ready")]     = ready;
        s[QStringLiteral("alive")]     = true;
        s[QStringLiteral("online")]    = true;
        s[QStringLiteral("equips")]    = QVariantList{};
        s[QStringLiteral("equipSlots")] = makeEmptyEquipSlots();
        if (demo) applyDemoSeat(s, i);
        list.append(s);
    }
    playerCount_ = list.size();
    if (lordSeat_ < 0 || lordSeat_ >= playerCount_) lordSeat_ = 0;
    if (ownerSeat_ < 0 || ownerSeat_ >= playerCount_) ownerSeat_ = 0;
    playersModel_->setPlayers(list);
    playersModel_->setSelfSeat(mySeat_);
    playersModel_->setSelfPlayerId(1001);
    playersModel_->setOwnerSeat(ownerSeat_);
    playersModel_->setLordSeat(lordSeat_);
    playerCount_ = playersModel_->count();
}

// ---------------------------------------------------------------------------
// ② 假手牌
// ---------------------------------------------------------------------------
void MockGameClient::buildFakeHandCards() {
    // 第 8 章演示场景：按 demoHandCount_ 造 N 张（0…20），用于 8.5.1 溢出分级目视取证
    const int n = (demoScene_ == QStringLiteral("full"))
                      ? std::max(0, std::min(20, demoHandCount_)) : 5;
    QVariantList cards;
    // ★第 13 章 EXP-03：`SGS_MOCK_HAND_CARDS=A,B` 用真实卡牌库（含数据目录新增卡）
    //   钉住手牌，用于验证「新 code 无图占位 + 名称/类型映射」。只改假数据，不发协议。
    const QString handEnv = qEnvironmentVariable("SGS_MOCK_HAND_CARDS").trimmed();
    if (!handEnv.isEmpty()) {
        const QStringList codes = handEnv.split(QLatin1Char(','), Qt::SkipEmptyParts);
        int i = 0;
        for (QString code : codes) {
            code = code.trimmed();
            const QVariantMap info = sgs_extra::extra().card(code);
            QVariantMap c;
            c[QStringLiteral("id")]       = 1000 + i;
            c[QStringLiteral("code")]     = code;
            c[QStringLiteral("nameCn")]   =
                info.value(QStringLiteral("name")).toString().isEmpty()
                    ? code : info.value(QStringLiteral("name")).toString();
            c[QStringLiteral("name")]     = c[QStringLiteral("nameCn")];
            c[QStringLiteral("type")]     =
                cardTypeFromName(info.value(QStringLiteral("type")).toString());
            c[QStringLiteral("cardType")] = c[QStringLiteral("type")];
            c[QStringLiteral("suit")]     = i % 4;
            c[QStringLiteral("rank")]     = 1 + (i % 13);
            cards.append(c);
            ++i;
        }
        handCardsModel_->setCards(cards);
        handCardsModel_->setPlayableIds(QVector<uint32_t>{1000u});
        return;
    }
    for (int i = 0; i < n; ++i) {
        QVariantMap c;
        c[QStringLiteral("id")]   = 1000 + i;
        c[QStringLiteral("name")] = QString::fromUtf8(kFakeHandNames[i % 5]);
        c[QStringLiteral("nameCn")] = QString::fromUtf8(kFakeHandNames[i % 5]);
        c[QStringLiteral("suit")] = i % 4;          // 0黑桃1红桃2梅花3方块
        c[QStringLiteral("rank")] = 1 + (i % 13);
        cards.append(c);
    }
    handCardsModel_->setCards(cards);
    handCardsModel_->setPlayableIds(QVector<uint32_t>{1000u, 1004u});
}

// ---------------------------------------------------------------------------
// ★第 8 章人工取证：演示场景（纯假数据；仅 SGS_QT_USE_MOCK 构建可见）
//   为什么需要：M8-2 / M8-4 / M8-9 / M8-12 要求「满装备 + 判定区 3 张 + 五种状态标记
//   + 超出上限的手牌」同时出现，真实对局几乎不可能凑齐；用本地假态把画面钉住，
//   才能逐像素核对叠层归位。**不发协议、不连服务端、不参与任何规则判定**。
// ---------------------------------------------------------------------------
void MockGameClient::applyDemoSeat(QVariantMap& s, int index) {
    // ① 体力梯度：5/5、3/3、4/4、2/4（受伤）、4/4、1/4（濒死前）、4/4、3/3
    static const int kHp[8]    = {5, 3, 4, 2, 4, 1, 4, 3};
    static const int kMaxHp[8] = {5, 3, 4, 4, 4, 4, 4, 3};
    s[QStringLiteral("hp")]    = kHp[index];
    s[QStringLiteral("maxHp")] = kMaxHp[index];
    // ② 身份可见性（M8-3）：本人恒显；2 号位已亮明；其余「?」
    s[QStringLiteral("roleRevealed")] = (index == 0 || index == 2);
    // ③ 手牌张数（他人只显张数）：0/7/3/5/1/2/6/4
    static const int kHand[8] = {0, 7, 3, 5, 1, 2, 6, 4};
    s[QStringLiteral("handCount")] = kHand[index];
    // ④ 状态标记（M8-9）：横置 / 翻面 / 托管 / 离线 / 逃跑 各落一个座位
    s[QStringLiteral("chained")] = (index == 1);
    s[QStringLiteral("flipped")] = (index == 2);
    s[QStringLiteral("trustee")] = (index == 3);
    s[QStringLiteral("online")]  = (index != 4);
    s[QStringLiteral("fled")]    = (index == 6);
    // ⑤ 装备槽（M8-4）：1 号位满配、2 号位两件、其余空槽。
    //   ★13.1「新增装备类型/槽位」：槽位徽标由 Mock 随每槽下发（与 sgs::EquipSlot 同序），
    //     QML 侧不内置字表；空槽也带 slotLabel，保证空槽占位不丢徽标。
    auto emptySlot = [](int i) {
        QVariantMap m;
        m[QStringLiteral("slotLabel")] = equipSlotLabel(i);
        return m;
    };
    auto slot = [](int slotIndex, const char* nameCn, int type, int range,
                   const char* suitName, const char* rankName, int raw) {
        QVariantMap m;
        m[QStringLiteral("slotLabel")] = equipSlotLabel(slotIndex);
        m[QStringLiteral("rawId")]    = raw;
        m[QStringLiteral("code")]     = QString::fromUtf8("MOCK");
        m[QStringLiteral("nameCn")]   = QString::fromUtf8(nameCn);
        m[QStringLiteral("type")]     = type;         // sgs::CardType
        m[QStringLiteral("cardType")] = type;         // EquipSlotView 契约键
        m[QStringLiteral("range")]    = range;
        m[QStringLiteral("suitName")] = QString::fromUtf8(suitName);
        m[QStringLiteral("rankName")] = QString::fromUtf8(rankName);
        return m;
    };
    QVariantList equips;
    if (index == 1) {
        equips << slot(0, "青龙偃月刀", 3, 3, "黑桃", "5", 5001)
               << slot(1, "八卦阵",     4, 0, "梅花", "2", 5002)
               << slot(2, "赤兔",       5, 0, "红桃", "5", 5003)
               << slot(3, "的卢",       6, 0, "梅花", "5", 5004)
               << slot(4, "白银狮子",   7, 0, "方块", "A", 5005);
    } else if (index == 2) {
        equips << slot(0, "诸葛连弩", 3, 1, "方块", "A", 5006)
               << emptySlot(1)
               << slot(2, "大宛",     5, 0, "黑桃", "K", 5007)
               << emptySlot(3) << emptySlot(4);
    } else {
        for (int k = 0; k < 5; ++k) equips << emptySlot(k);
    }
    // ★第 13 章 EXP-03：`SGS_MOCK_EQUIPS=CODE,...` 给本人座位按类型归位装备槽，
    //   用于验证「数据目录新增卡 → 装备区正确落槽」。只改假数据。
    if (index == 0) {
        const QString eqEnv = qEnvironmentVariable("SGS_MOCK_EQUIPS").trimmed();
        if (!eqEnv.isEmpty()) {
            equips.clear();
            for (int k = 0; k < 5; ++k) equips << emptySlot(k);
            int raw = 6000;
            for (QString code : eqEnv.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                code = code.trimmed();
                const QVariantMap info = sgs_extra::extra().card(code);
                const int type = cardTypeFromName(info.value(QStringLiteral("type")).toString());
                const int slotIdx = equipSlotOfType(type);
                if (slotIdx < 0) continue;
                QVariantMap m;
                m[QStringLiteral("slotLabel")] = equipSlotLabel(slotIdx);
                m[QStringLiteral("rawId")]    = raw++;
                m[QStringLiteral("code")]     = code;
                m[QStringLiteral("nameCn")]   =
                    info.value(QStringLiteral("name")).toString().isEmpty()
                        ? code : info.value(QStringLiteral("name")).toString();
                m[QStringLiteral("type")]     = type;
                m[QStringLiteral("cardType")] = type;
                m[QStringLiteral("range")]    = info.value(QStringLiteral("range")).toInt();
                m[QStringLiteral("suitName")] = QStringLiteral("黑桃");
                m[QStringLiteral("rankName")] = QStringLiteral("A");
                equips[slotIdx] = m;
            }
        }
    }
    // ★13.1 演练：SGS_MOCK_EQUIP_SLOTS=<n>（n>5）追加扩展槽，
    //   仅用于证明 QML「按 equipSlots 数组长度渲染」，不改任何 QML。
    bool slotsOk = false;
    const int slotsWanted = qEnvironmentVariable("SGS_MOCK_EQUIP_SLOTS").toInt(&slotsOk);
    if (slotsOk && slotsWanted > equips.size()) {
        for (int k = equips.size(); k < slotsWanted; ++k) {
            QVariantMap m;
            m[QStringLiteral("slotLabel")] = QStringLiteral("扩展%1").arg(k - 4);
            equips << m;
        }
    }
    s[QStringLiteral("equipSlots")] = equips;
    // ⑥ 判定区（M8-4）：1 号位两张、2 号位一张
    QVariantList judge;
    auto jm = [](const char* nameCn, int type) {
        QVariantMap m;
        m[QStringLiteral("nameCn")] = QString::fromUtf8(nameCn);
        m[QStringLiteral("code")]   = QString::fromUtf8("MOCK_JUDGE");
        m[QStringLiteral("type")]   = type;          // TRICK_DELAYED = 1
        return m;
    };
    if (index == 1)      judge << jm("乐不思蜀", 1) << jm("闪电", 1);
    else if (index == 2) judge << jm("兵粮寸断", 1);
    // ★第 13 章 EXP-03：`SGS_MOCK_JUDGES=CODE,...` 给本人判定区放数据目录新增卡。
    if (index == 0) {
        const QString jdEnv = qEnvironmentVariable("SGS_MOCK_JUDGES").trimmed();
        if (!jdEnv.isEmpty()) {
            judge.clear();
            for (QString code : jdEnv.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                code = code.trimmed();
                const QVariantMap info = sgs_extra::extra().card(code);
                const QString nm = info.value(QStringLiteral("name")).toString();
                QVariantMap m;
                m[QStringLiteral("nameCn")] = nm.isEmpty() ? code : nm;
                m[QStringLiteral("code")]   = code;
                m[QStringLiteral("type")]   =
                    cardTypeFromName(info.value(QStringLiteral("type")).toString());
                judge << m;
            }
        }
    }
    s[QStringLiteral("judgeArea")] = judge;
}

void MockGameClient::applyDemoScene() {
    buildFakeHandCards();
    // 8.11.4 弃牌阶段：phaseId = 4（弃牌）+ 一条 min_choose > 0 的 ASK_DISCARD，
    //   使 PromptStrip 顶部「手牌上限 N · 需弃 M 张（已选 k/M）」与 Ask 倒计时可取证。
    phaseId_ = 4;
    QVariantMap ask;
    ask[QStringLiteral("type")]       = 5;          // ASK_DISCARD
    ask[QStringLiteral("name")]       = QStringLiteral("DISCARD");
    ask[QStringLiteral("prompt")]     = QStringLiteral("discard");
    ask[QStringLiteral("seat")]       = mySeat_;
    ask[QStringLiteral("actor")]      = mySeat_;
    ask[QStringLiteral("min_choose")] = std::max(0, demoHandCount_ - 5);
    ask[QStringLiteral("max_choose")] = std::max(0, demoHandCount_ - 5);
    ask[QStringLiteral("timeout_ms")] = 15000;
    ask[QStringLiteral("options")]    = QVariantList{};
    currentAsk_ = ask;
    updateSelfSeatInfo();
    emit selfSeatUpdated();
    emit playersUpdated();
    emit handCardsUpdated();
    emit phaseChanged(phaseId_);
    emit askReceived(currentAsk_);
    emit askStateChanged();
}

void MockGameClient::updateSelfSeatInfo() {
    const QVariantMap row = playersModel_->playerAt(mySeat_);
    selfSeatInfo_ = row;
    selfSeatInfo_[QStringLiteral("handCount")] = handCardsModel_->count();
    selfSeatInfo_[QStringLiteral("selfRole")]  = row.value(QStringLiteral("role"));
    if (!selfSeatInfo_.contains(QStringLiteral("marks")))
        selfSeatInfo_[QStringLiteral("marks")] = QVariantList{};
    if (!selfSeatInfo_.contains(QStringLiteral("skills")))
        selfSeatInfo_[QStringLiteral("skills")] = QVariantList{};
    // ★第 4 章 M-4 / V4-15 取证开关 `SGS_MOCK_DEAD=1`：把本人钉成已阵亡，
    //   用于取「离开本局（阵亡离场，不判逃跑）」二次确认分支的画面证据。
    //   放在 updateSelfSeatInfo() 末尾，确保后续任何一次座位刷新都不会把它冲掉；
    //   只改私有成员，**不新增公共 API**（V2-17a / V4-4d）。
    if (qEnvironmentVariableIsSet("SGS_MOCK_DEAD"))
        selfSeatInfo_[QStringLiteral("alive")] = false;
    emit selfSeatUpdated();
}

// ---------------------------------------------------------------------------
// 生命周期动作（全部本地假动作）
// ---------------------------------------------------------------------------
void MockGameClient::connectToServer(const QString& host, quint16 port,
                                     const QString& wsHost, quint16 wsPort,
                                     const QString& transport) {
    const QString wh = wsHost.isEmpty() ? host : wsHost;
    const quint16 wp = wsPort != 0 ? wsPort : quint16(7778);
    emit logLine(QStringLiteral("mock connect %1:%2 (%3, ws=%4:%5)")
                     .arg(host).arg(port).arg(transport).arg(wh).arg(wp));
    if (connected_) return;
    connected_ = true;
    emit connectedChanged(true);
}

void MockGameClient::login(const QString& user, const QString& pwd) {
    emit logLine(QStringLiteral("mock login user=%1 (pwd len=%2)").arg(user).arg(pwd.length()));
    loggedIn_ = true;
    emit loggedInChanged(true);
    emit selfInfoUpdated();
}

void MockGameClient::loginOrRegister(const QString& user, const QString& pwd) {
    login(user, pwd);
    emit nicknameCreated(true, 0, myNickname_);
}

void MockGameClient::registerAccount(const QString& user, const QString& pwd) {
    emit logLine(QStringLiteral("mock register user=%1").arg(user));
    Q_UNUSED(pwd);
}

void MockGameClient::logout() {
    leaveRoom();
    if (!loggedIn_) return;
    loggedIn_ = false;
    emit loggedInChanged(false);
}

// ★C-15 同步：Mock 断开也把 connected 置 false（QML 零改动切换）
void MockGameClient::disconnectFromServer() {
    leaveRoom();
    if (loggedIn_) {
        loggedIn_ = false;
        emit loggedInChanged(false);
    }
    if (!connected_) return;
    connected_ = false;
    emit connectedChanged(false);
}

// ★C-16：Mock 不做真校验，仅回执成功，供 UI 走完"改密即掉线"的提示链路。
void MockGameClient::changePassword(const QString& oldPwd, const QString& newPwd) {
    if (oldPwd.isEmpty() || newPwd.isEmpty()) {
        emit passwordChanged(false, 10001, QStringLiteral("密码不能为空"));
        return;
    }
    emit passwordChanged(true, 0, QString());
}

void MockGameClient::createRoom(const QVariantMap& cfg) {
    roomId_ = 100001;
    sessionId_ = 0;
    inRoom_ = true;
    inGame_ = false;
    isOwner_ = true;
    ownerSeat_ = 0;
    mySeat_ = 0;
    selfReady_ = false;
    allReady_ = false;
    maxPlayers_ = cfg.value(QStringLiteral("maxPlayers"), 8).toInt();
    if (maxPlayers_ < 2) maxPlayers_ = 2;
    if (maxPlayers_ > 8) maxPlayers_ = 8;
    // ★第 6 章：QML 传 snake_case 契约键；兼容旧 camelCase 预览调用。
    modeId_ = cfg.value(QStringLiteral("mode_id"),
                        cfg.value(QStringLiteral("modeId"), modeId_)).toString();
    playTimeSec_ = cfg.value(QStringLiteral("play_time_sec"),
                             cfg.value(QStringLiteral("playTimeSec"), playTimeSec_)).toInt();
    const bool allowChat = cfg.value(QStringLiteral("allow_chat"), true).toBool();
    const bool allowSpec = cfg.value(QStringLiteral("allow_spectate"), false).toBool();
    const bool encrypted = cfg.value(QStringLiteral("encrypted"), false).toBool();
    // ★C-07：密码只进本次请求与内存，绝不进 label / metadata / 日志 / 列表文案。
    const QString password = cfg.value(QStringLiteral("password")).toString();
    const QString label = cfg.value(QStringLiteral("label"), roomLabel_).toString();
    roomInfo_.clear();
    // ★roomInfo 键契约（总体方案书 5682「最小集」）：snake_case，与真实 GameClient 同名
    roomInfo_[QStringLiteral("room_id")]     = roomId_;
    roomInfo_[QStringLiteral("category")]   = QStringLiteral("identity_normal");
    roomInfo_[QStringLiteral("mode_id")]     = modeId_;
    roomInfo_[QStringLiteral("max_players")] = maxPlayers_;
    roomInfo_[QStringLiteral("seat_count")]  = maxPlayers_;
    roomInfo_[QStringLiteral("play_time_sec")] = playTimeSec_;
    roomInfo_[QStringLiteral("label")]      = label;
    roomInfo_[QStringLiteral("owner_seat")]  = 0;
    roomInfo_[QStringLiteral("state")]      = 0;
    roomInfo_[QStringLiteral("inGame")]     = false;
    roomInfo_[QStringLiteral("selfReady")]  = false;
    roomInfo_[QStringLiteral("allow_chat")]     = allowChat;
    roomInfo_[QStringLiteral("allow_spectate")] = allowSpec;
    roomInfo_[QStringLiteral("encrypted")]      = encrypted;
    // ★S-12 / C-10：Mock 用本地规则基线包清单，供 RoomInfoBar / PackPanel 预览。
    roomInfo_[QStringLiteral("hero_packs")] = QVariantList{QStringLiteral("standard")};
    roomInfo_[QStringLiteral("card_packs")] = QVariantList{QStringLiteral("standard"),
                                                           QStringLiteral("standard_ex")};
    Q_UNUSED(password);
    emit logLine(QStringLiteral("mock createRoom label=%1 max=%2 encrypted=%3")
                 .arg(label).arg(maxPlayers_).arg(encrypted ? 1 : 0));
    buildFakeSeats(maxPlayers_, false);
    // ★C-12：进房即起一条 kind=unready 的假倒计时（座位 1 未准备），
    //   与真实端 RoomTimerPush 同一组字段，QML 零分支。
    startMockRoomTimer(1);
    emit roomStateChanged();
    emit roomInfoUpdated();
    emit playersUpdated();
    // ★C-11：与真实端同行为——建房成功后补发一次 0x1046（seat_count=0 不改），
    //   再以「服务端真实值」刷新展示；Mock 无网络，直接在本地落态并回执。
    pendingCreateApply_.clear();
    QVariantMap patch;
    patch[QStringLiteral("seat_count")]     = 0;
    patch[QStringLiteral("play_time_sec")]  = playTimeSec_;
    patch[QStringLiteral("allow_chat")]     = allowChat;
    patch[QStringLiteral("allow_spectate")] = allowSpec;
    updateRoomConfig(patch);
    emit roomQueried(true, 0, roomInfo_);
}

void MockGameClient::joinRoom(quint64 roomId, const QString& pwd) {
    Q_UNUSED(pwd);
    roomId_ = roomId;
    sessionId_ = 0;
    inRoom_ = true;
    inGame_ = false;
    isOwner_ = false;
    ownerSeat_ = 1;
    mySeat_ = 0;
    selfReady_ = false;
    allReady_ = false;
    maxPlayers_ = 8;
    roomInfo_.clear();
    // ★roomInfo 键契约（总体方案书 5682「最小集」）：snake_case，与真实 GameClient 同名
    roomInfo_[QStringLiteral("room_id")]     = roomId_;
    roomInfo_[QStringLiteral("category")]   = QStringLiteral("identity_normal");
    roomInfo_[QStringLiteral("mode_id")]     = modeId_;
    roomInfo_[QStringLiteral("max_players")] = maxPlayers_;
    roomInfo_[QStringLiteral("seat_count")]  = maxPlayers_;
    roomInfo_[QStringLiteral("play_time_sec")] = playTimeSec_;
    roomInfo_[QStringLiteral("label")]      = roomLabel_;
    roomInfo_[QStringLiteral("owner_seat")]  = 1;
    roomInfo_[QStringLiteral("state")]      = 0;
    roomInfo_[QStringLiteral("inGame")]     = false;
    roomInfo_[QStringLiteral("selfReady")]  = false;
    emit logLine(QStringLiteral("mock joinRoom id=%1").arg(roomId_));
    buildFakeSeats(maxPlayers_, false);
    startMockRoomTimer(1);          // ★C-12：入房即起 kind=unready 假倒计时
    emit roomStateChanged();
    emit roomInfoUpdated();
    emit playersUpdated();
}

void MockGameClient::quickJoin(const QString& category) {
    // ★C-08：与真实端同语义，形参是框架 category（不是 label，不为空串）
    emit logLine(QStringLiteral("mock quickJoin category=%1").arg(category));
    // ★V6-23：真实端无匹配房回 RoomNotFound=2001 且**不自动建房**。
    //   Mock 用环境变量 SGS_MOCK_NO_ROOM=1 复现同一分支（不新增 Q_INVOKABLE，
    //   保持与 GameClient 的方法集完全一致），UI 走同一条 onErrorOccurred 提示链路。
    if (mockJoinableRooms_ <= 0) {
        emit logLine(QStringLiteral("mock quickJoin -> RoomNotFound(2001)，不自动建房"));
        emit errorOccurred(2001, QStringLiteral("RoomNotFound"));
        return;
    }
    joinRoom(100001, QString());
}

void MockGameClient::queryRoom(quint64 roomId) {
    const bool ok = inRoom_ && roomId == roomId_;
    emit roomQueried(ok, ok ? 0 : 10001, ok ? roomInfo_ : QVariantMap());
}

void MockGameClient::setReady(bool ready) {
    if (!inRoom_) return;
    selfReady_ = ready;
    // Mock：一键全员就绪，便于 UI 预览 allReady/开局按钮态（真实流程由服务端广播）
    allReady_ = ready;
    roomInfo_[QStringLiteral("selfReady")] = ready;
    buildFakeSeats(maxPlayers_, ready);
    // ★C-12 刷新纪律①：setReady(true) 立即清该座位条；取消准备则重建一条。
    if (ready) stopMockRoomTimer(); else startMockRoomTimer(1);
    updateSelfSeatInfo();
    emit playersUpdated();
    emit roomInfoUpdated();
}

void MockGameClient::kickPlayer(int seat) {
    if (playersModel_->playerAt(seat).isEmpty()) return;
    playersModel_->removePlayer(seat);
    playerCount_ = playersModel_->count();
    emit playersUpdated();
    emit playerKicked(true, 0, QStringLiteral("mock kick"));
}

void MockGameClient::updateRoomConfig(const QVariantMap& patch) {
    // ★6.3 F-16 / C-11：数值字段 0=不改、三态字段 -1=不改，
    //   与真实端 UpdateConfigReq 语义一致（避免把 roomInfo 写成 0）。
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
        const QString k = it.key();
        if ((k == QStringLiteral("seat_count") || k == QStringLiteral("play_time_sec"))
            && it.value().toInt() == 0) continue;
        if ((k == QStringLiteral("allow_chat") || k == QStringLiteral("allow_spectate"))
            && it.value().toInt() < 0) continue;
        roomInfo_.insert(k, it.value());
    }
    if (patch.contains(QStringLiteral("max_players")))
        maxPlayers_ = patch.value(QStringLiteral("max_players")).toInt();
    else if (patch.contains(QStringLiteral("maxPlayers")))
        maxPlayers_ = patch.value(QStringLiteral("maxPlayers")).toInt();
    emit roomInfoUpdated();
    emit roomConfigUpdated(true, 0, QString());
}

void MockGameClient::startGame() {
    if (inGame_) return;
    inGame_ = true;
    selfReady_ = false;
    allReady_ = false;
    askScriptStep_ = 0;
    eventSeq_ = 0;
    turnSeat_ = 0;
    phaseId_ = 1;
    lordSeat_ = 0;
    currentAsk_ = QVariant();
    buildFakeSeats(maxPlayers_, false);
    stopMockRoomTimer();            // ★C-12：进入对局，倒计时条作废
    updateSelfSeatInfo();
    emit gameStateChanged();
    emit playersUpdated();
    emit turnChanged(turnSeat_);
    emit phaseChanged(phaseId_);
    emit logLine(QStringLiteral("mock game started"));
    tick_.start();
    pushNextScriptedAsk();
}

void MockGameClient::leaveRoom() {
    stopMockRoomTimer();            // ★C-12：离房清条，不残留旧秒数
    tick_.stop();
    matchTimer_.stop();
    inMatch_ = false;
    inGame_ = false;
    inRoom_ = false;
    allReady_ = false;
    isOwner_ = false;
    currentAsk_ = QVariant();
    askState_ = QVariantMap();             // ★C-06：离房清展示态
    roomId_ = 0;
    sessionId_ = 0;
    playerCount_ = 0;
    mySeat_ = 0;
    lordSeat_ = -1;
    ownerSeat_ = -1;
    roomInfo_.clear();
    selfSeatInfo_.clear();
    playersModel_->clear();
    handCardsModel_->clear();
    emit gameStateChanged();
    emit roomStateChanged();
    emit roomInfoUpdated();
    emit playersUpdated();
    emit handCardsUpdated();
    emit selfSeatUpdated();
}

void MockGameClient::answerAsk(const QVariant& answer) {
    // ★10023 陈旧应答竞态守卫（与 GameClient::answerAsk 同口径，V4-4）：
    //   无待应答询问（已应答 / 已清位）时不消费、不推进脚本——防重复应答跳过预编排 Ask。
    if (!currentAsk_.isValid() || currentAsk_.isNull()) return;
    emit logLine(QStringLiteral("mock answerAsk %1").arg(answer.toString()));
    lastAnswerCode_ = QStringLiteral("0");
    currentAsk_ = QVariant();
    updateAskState(QVariantMap());          // ★C-06：应答同步清条
    emit askResolved(askSeq_);
    // ★4.5.5 红线 2（与 GameClient::answerAsk 同口径）：清空后必须广播一次空 ask，
    //   否则 QML 的 currentAsk 绑定（NOTIFY askReceived）不刷新、浮层不自动消失。
    emit askReceived(currentAsk_);
    // 推进到下一条预编排 Ask
    pushNextScriptedAsk();
}

// ---------------------------------------------------------------------------
// 匹配（假等待计时，不连服务端）
// ---------------------------------------------------------------------------
void MockGameClient::startMatch(const QVariantMap& crit) {
    Q_UNUSED(crit);
    inMatch_ = true;
    matchWaitSec_ = 0;
    emit matchStateChanged();
    matchTimer_.start();
}

void MockGameClient::cancelMatch() {
    if (!inMatch_) return;
    inMatch_ = false;
    matchTimer_.stop();
    emit matchStateChanged();
}

void MockGameClient::onMatchTick() {
    if (!inMatch_) return;
    ++matchWaitSec_;
    emit matchStateChanged();
}

// ---------------------------------------------------------------------------
// 大厅/排行榜/公告/聊天
// ---------------------------------------------------------------------------
void MockGameClient::buildFakeRoomList() {
    // ★roomList 行键契约（gcsdk detail::room_entry）：room_id / category /
    //   current_players / max_players / state / encrypted / locked / label
    //   —— 与真实 RoomService.roomListReceived 同名。
    QVariantList rooms;
    // ★第 13 章 EXP-07：`SGS_MOCK_ALLOW_SPECTATE=1` 让房间行带 allow_spectate=true，
    //   验证「房间允许旁观才显示旁观入口」；默认 false（真实服务端基线）。
    const bool allowSpectate =
        qEnvironmentVariableIsSet("SGS_MOCK_ALLOW_SPECTATE")
        && qEnvironmentVariableIntValue("SGS_MOCK_ALLOW_SPECTATE") != 0;
    for (int i = 0; i < 3; ++i) {
        QVariantMap r;
        r[QStringLiteral("room_id")]         = 100001 + i;
        // ★2026-11-15 第 3 章页面级取证修正：`category` 是**框架大类**
        //   （真实 RoomService 下发 `sanguosha_identity`），不是 mode_id；
        //   `;mode=` 是 label 里的内部契约子串，缺了它大厅「模式」列解不出中文。
        r[QStringLiteral("category")]        = QStringLiteral("sanguosha_identity");
        r[QStringLiteral("current_players")] = 3 + i;
        r[QStringLiteral("max_players")]     = 8;
        r[QStringLiteral("state")]           = 0;
        r[QStringLiteral("encrypted")]       = false;
        r[QStringLiteral("locked")]          = false;
        r[QStringLiteral("allow_spectate")]  = allowSpectate;
        r[QStringLiteral("label")]           = QStringLiteral("Mock 房间 %1;mode=identity_normal").arg(i + 1);
        rooms.append(r);
    }
    roomListModel_->setItems(rooms);
}

void MockGameClient::refreshRoomList() {
    buildFakeRoomList();
    emit roomListUpdated();
    emit roomListReceived(roomListModel_->items());
}

void MockGameClient::fillLeaderboard(int offset, int count, const QString& name) {
    Q_UNUSED(name);
    if (offset < 0) offset = 0;
    if (count <= 0) count = 20;
    QVariantList rows;
    for (int i = 0; i < count; ++i) {
        QVariantMap r;
        // ★行键与 GameClient::onLeaderboardQueryRsp 的 parseEntry 完全一致：
        //   rank / player_id / nickname / score。旧实现写的是 `playerId`（驼峰）
        //   ＋多一个 `board` 键，与真实解析后的行键不同，属 Mock 契约不对等。
        r[QStringLiteral("rank")]      = offset + i + 1;
        r[QStringLiteral("player_id")] = static_cast<qlonglong>(2000 + offset + i);
        r[QStringLiteral("nickname")]  = QStringLiteral("玩家%1").arg(offset + i + 1);
        r[QStringLiteral("score")]     = static_cast<qlonglong>(2500 - (offset + i) * 37);
        rows.append(r);
    }
    leaderboardModel_->setItems(rows);
}

void MockGameClient::refreshLeaderboard(int offset, int count, const QString& name) {
    fillLeaderboard(offset, count, name);
    const QVariantList top = leaderboardModel_->items();
    // ★0x1060 契约（LeaderboardQueryRsp{1=req_id 2=code 3=etag 4=top 5=self 6=surrounding}）：
    //   board 里必须是 top / self / surrounding 三个键，**不是 items**。
    //   旧实现给的是 {name, offset, count, items}，RankPage 的「我的名次」与
    //   「附近名次」两处因此恒落在兜底分支上——这两个功能在 Mock 下从来没被真正跑到过。
    QVariantMap board;
    board[QStringLiteral("etag")] = QVariant::fromValue<qulonglong>(0);
    board[QStringLiteral("top")]  = top;
    if (!top.isEmpty()) {
        // self 取榜内第 6 名（1 基），±5 附近名次因此有完整上下沿可看
        const int selfIdx = qMin(5, top.size() - 1);
        board[QStringLiteral("self")] = top.at(selfIdx);
        QVariantList around;
        for (int i = qMax(0, selfIdx - 5); i < qMin(top.size(), selfIdx + 6); ++i)
            around.append(top.at(i));
        board[QStringLiteral("surrounding")] = around;
    } else {
        QVariantMap none;   // 0x1060：不在榜时 self 恒返回，rank / score 给 0
        none[QStringLiteral("rank")]  = 0;
        none[QStringLiteral("score")] = 0;
        board[QStringLiteral("self")]        = none;
        board[QStringLiteral("surrounding")] = QVariantList();
    }
    emit leaderboardUpdated();
    emit leaderboardReceived(true, 0, board);
}

void MockGameClient::queryLeaderboard(quint64 etag) {
    Q_UNUSED(etag);
    refreshLeaderboard(0, 20, QStringLiteral("rank"));
}

void MockGameClient::refreshAnnouncements() {
    announcements_.clear();
    QVariantList items;
    for (int i = 0; i < 2; ++i) {
        QVariantMap a;
        a[QStringLiteral("id")]        = i + 1;
        a[QStringLiteral("title")]     = QStringLiteral("Mock 公告 %1").arg(i + 1);
        // ★2026-11-22：演示公告改为**真实长度**，让 UI 预览能覆盖横幅滚动路径
        //   （过短的假文案永远装得下，无法验证滚动 / 有限次收起）。
        a[QStringLiteral("content")]   = QStringLiteral(
            "这是一条用于 UI 预览的假公告：本周六 20:00 开启身份局双倍积分活动，"
            "活动期间完成三局对局可领取限定头像框；服务器维护时间为周日 02:00–04:00，"
            "维护期间请勿登录，给您带来不便敬请谅解。");
        a[QStringLiteral("createdAt")] = QDateTime::currentMSecsSinceEpoch();
        items.append(a);
    }
    announcements_ = items;
    emit announcementsUpdated();
    emit announcementListReceived(true, 0, items);
}

void MockGameClient::listAnnouncements() {
    refreshAnnouncements();
}

void MockGameClient::getModeInfo() {
    // ★ModeInfo 键契约（总体方案书 1187 / 0x1040 解码）：mode_id / display_name /
    //   min_seats / max_seats —— 与真实 GameClient.onGetModeInfoRsp 同名；
    //   是否 PVE / 竞技场由 UI 按 mode_id 路由，服务端不下发 pve 布尔。
    QVariantList modes;
    QVariantMap normal;
    normal[QStringLiteral("mode_id")]       = QStringLiteral("identity_normal");
    normal[QStringLiteral("display_name")]  = QStringLiteral("身份场");
    normal[QStringLiteral("min_seats")]     = 5;
    normal[QStringLiteral("max_seats")]     = 8;
    modes.append(normal);
    QVariantMap pve;
    pve[QStringLiteral("mode_id")]       = QStringLiteral("identity_pve");
    pve[QStringLiteral("display_name")]  = QStringLiteral("人机场");
    pve[QStringLiteral("min_seats")]     = 2;
    pve[QStringLiteral("max_seats")]     = 8;
    modes.append(pve);
    // ★7.2：占位场。真实服务端 `ModeRegistry` 里 identity_arena **已注册**（故 0x1040 一定
    //   返回它），Mock 必须同构，否则"竞技场模式卡 + comingSoon 态"在离线自测里永远不可达。
    //   `mode_ui.json` 里它的 placeholder=true、5/5 人 —— 三处保持一致。
    QVariantMap arena;
    arena[QStringLiteral("mode_id")]      = QStringLiteral("identity_arena");
    arena[QStringLiteral("display_name")] = QStringLiteral("竞技场");
    arena[QStringLiteral("min_seats")]    = 5;
    arena[QStringLiteral("max_seats")]    = 5;
    modes.append(arena);
    // ★第 13 章 EXP-01：`SGS_MOCK_MODES` 注入自定义模式（JSON 数组，字段同 0x1040），
    //   用于演练「数据目录/服务端新增模式 → 大厅自动出现入口、人数下拉跟随 min/max」。
    //   只影响 Mock 回执，不改任何公共 API，也不改 UI。
    // ★QString 直取（qEnvironmentVariable）而非 fromUtf8(qgetenv)：
    //   Windows 环境块是 UTF-16，qgetenv 会转成本地 8 位（GBK），中文 display_name 会花屏。
    const QString modeEnv = qEnvironmentVariable("SGS_MOCK_MODES").trimmed();
    if (!modeEnv.isEmpty()) {
        QJsonParseError perr;
        const QJsonDocument doc = QJsonDocument::fromJson(modeEnv.toUtf8(), &perr);
        if (perr.error == QJsonParseError::NoError && doc.isArray()) {
            for (const QJsonValue& v : doc.array()) {
                const QJsonObject o = v.toObject();
                const QString id = o.value(QStringLiteral("mode_id")).toString();
                if (id.isEmpty()) continue;
                QVariantMap m;
                m[QStringLiteral("mode_id")]      = id;
                m[QStringLiteral("display_name")] =
                    o.value(QStringLiteral("display_name")).toString(id);
                m[QStringLiteral("min_seats")] =
                    o.value(QStringLiteral("min_seats")).toInt(2);
                m[QStringLiteral("max_seats")] =
                    o.value(QStringLiteral("max_seats")).toInt(8);
                modes.append(m);
            }
        }
    }
    emit modeInfoReceived(true, 0, modes);
}

void MockGameClient::sendChat(const QString& channel, const QString& msg,
                              int64_t toPlayer) {
    // ★C-01 同口径（UI 方案书 5.5.3）：空 channel 回落 __world__ / dm:<lo>:<hi>（升序），
    //   与 GameClient::sendChat 权威频道串保持一致（V4-4 契约）。
    QString ch = channel;
    if (ch.isEmpty()) {
        if (toPlayer != 0) {
            const qlonglong a = static_cast<qlonglong>(playerId());
            const qlonglong b = static_cast<qlonglong>(toPlayer);
            ch = (a <= b) ? QStringLiteral("dm:%1:%2").arg(a).arg(b)
                          : QStringLiteral("dm:%1:%2").arg(b).arg(a);
        } else {
            ch = QStringLiteral("__world__");
        }
    }
    QVariantMap m;
    m[QStringLiteral("channel")]    = ch;
    m[QStringLiteral("senderId")]   = playerId();
    m[QStringLiteral("senderName")] = myNickname_;
    m[QStringLiteral("message")]    = msg;
    m[QStringLiteral("timestamp")]  = QDateTime::currentMSecsSinceEpoch();
    m[QStringLiteral("kind")]       = ChatListModel::Chat;
    if (toPlayer != 0) m[QStringLiteral("toPlayer")] = qint64(toPlayer);
    chatModel_->appendMessage(m);
    emit chatReceived(m);
}

// ---------------------------------------------------------------------------
// 只读合法性（Mock 返回假候选，真实规则由 GameClient+sgs_core::Query 提供）
// ---------------------------------------------------------------------------
// ============================================================
// ★与 GameClient 同签名的只读查询（G-16 / G-17 / G-12 / G-13 / G-07）
//   Mock 不实现规则：距离/范围按"座位环最小步数""默认 1（装备武器时取武器 range）"
//   给出**足以让界面跑起来**的值，语义与 sgs::Query 保持一致。
// ============================================================
int MockGameClient::distanceTo(int fromSeat, int toSeat) {
    if (fromSeat < 0 || toSeat < 0 || fromSeat == toSeat) return 0;
    const int n = playersModel_->count();
    if (n <= 1) return 1;
    // 环座最小步数
    int d = std::abs(toSeat - fromSeat);
    d = std::min(d, n - d);
    return d;
}

int MockGameClient::attackRangeOf(int seat) {
    if (seat < 0) return -1;
    // 找该座位的武器槽（槽位 0），有 range 则取之，否则默认 1
    const QVariantMap row = playersModel_->playerAt(seat);
    // ★编译修复 + 契约修复：变量名不能用 Qt 的 `slots` 宏；且 G-06 的
    //   equipSlots 是「对象数组」，槽 0 是 QVariantMap{rawId,code,nameCn,type,range}，
    //   不是 QVariantList。原先按列表遍历导致武器 range 永远读不到、恒返回 1，
    //   与 GameClient::attackRangeOf（sgs::Query::attack_range）结果分叉。
    const QVariantList equipSlotRows = row.value(QStringLiteral("equipSlots")).toList();
    if (!equipSlotRows.isEmpty()) {
        const QVariantMap weapon = equipSlotRows.at(0).toMap();
        const int r = weapon.value(QStringLiteral("range")).toInt();
        if (r > 0) return r;
    }
    return 1;
}

int MockGameClient::handLimitOf(int seat) {
    const QVariantMap row = playersModel_->playerAt(seat);
    if (row.isEmpty()) return -1;
    const QVariantMap ask = currentAsk_.toMap();
    // ★与 GameClient::handLimitOf 同口径：只在 ASK_DISCARD(5) 且是我自己的 Ask 时反推。
    //   AskType 数值以 sgs_core/include/sgs/ask.h 为权威；Mock 不引入 sgs 依赖故用常量。
    constexpr int kAskTypeDiscard = 5;
    if (!ask.isEmpty() &&
        ask.value(QStringLiteral("type")).toInt() == kAskTypeDiscard &&
        seat == mySeat_ &&
        ask.value(QStringLiteral("seat")).toInt() == seat &&
        ask.value(QStringLiteral("min_choose")).toInt() > 0) {
        const int hand = row.value(QStringLiteral("handCount")).toInt();
        const int limit = hand - ask.value(QStringLiteral("min_choose")).toInt();
        if (limit >= 0) return limit;
    }
    return row.value(QStringLiteral("hp")).toInt();
}

QVariantMap MockGameClient::heroInfo(const QString& heroId) {
    QVariantMap out;
    if (heroId.isEmpty()) return out;
    const sgs::HeroDef* h = sgs::hero_def(heroId.toStdString());
    if (h == nullptr) {
        const QVariantMap ex = sgs_extra::extra().heroInfo(heroId);
        if (!ex.isEmpty()) return ex;
        const sgs::HeroDef* base =
            sgs::hero_def(sgs_extra::ExtraGameData::baseHeroId(heroId).toStdString());
        if (base == nullptr) {
            out[QStringLiteral("id")] = heroId;
            out[QStringLiteral("name")] = heroId;   // 未知武将：以 id 占位
            return out;
        }
        out[QStringLiteral("id")] = heroId;
        out[QStringLiteral("name")] = QString::fromStdString(base->name);
        out[QStringLiteral("kingdom")] = int(base->kingdom);
        out[QStringLiteral("kingdomName")] = kingdomDisplayName(int(base->kingdom));
        out[QStringLiteral("male")] = base->male;
        out[QStringLiteral("maxHp")] = base->max_hp;
        out[QStringLiteral("lord")] = base->lord;
        return out;
    }
    out[QStringLiteral("id")] = QString::fromStdString(h->id);
    out[QStringLiteral("name")] = QString::fromStdString(h->name);
    out[QStringLiteral("kingdom")] = int(h->kingdom);
    out[QStringLiteral("kingdomName")] = kingdomDisplayName(int(h->kingdom));
    out[QStringLiteral("male")] = h->male;
    out[QStringLiteral("maxHp")] = h->max_hp;
    out[QStringLiteral("lord")] = h->lord;
    return out;
}

QVariantList MockGameClient::heroSkills(const QString& heroId) {
    QVariantList out;
    if (heroId.isEmpty()) return out;
    const sgs::HeroDef* h = sgs::hero_def(heroId.toStdString());
    if (h == nullptr) {
        const QVariantList ex = sgs_extra::extra().heroSkills(heroId);
        if (!ex.isEmpty()) return ex;
        h = sgs::hero_def(sgs_extra::ExtraGameData::baseHeroId(heroId).toStdString());
        if (h == nullptr) {
            QVariantMap m;
            m[QStringLiteral("id")]     = heroId;
            m[QStringLiteral("name")]   = heroId;
            m[QStringLiteral("locked")] = false;
            m[QStringLiteral("lord")]   = false;
            m[QStringLiteral("desc")]   = QStringLiteral("（Mock）技能描述占位");
            out.push_back(m);
            return out;
        }
    }
    for (const sgs::HeroSkillDef& sk : h->skills) {
        QVariantMap m;
        m[QStringLiteral("id")]     = QString::fromStdString(sk.id);
        m[QStringLiteral("name")]   = QString::fromStdString(sk.name);
        m[QStringLiteral("locked")] = sk.locked;
        m[QStringLiteral("lord")]   = sk.lord;
        m[QStringLiteral("desc")]   = QString::fromStdString(sk.desc);
        // ★2026-11-22：主动技判定与真实技能库同口径（desc 以「出牌阶段」开头）。
        //   服务端 SkillRow 无 kind 字段，Mock 若一律给 triggered，
        //   GamePage 的「主动技不弹模态框」永远走不到，无法取证。
        const QString skDesc = QString::fromStdString(sk.desc);
        m[QStringLiteral("kind")]   = sk.lord ? QStringLiteral("zhugong")
                                              : (sk.locked ? QStringLiteral("locked")
                                                 : (skDesc.startsWith(QStringLiteral("出牌阶段"))
                                                        ? QStringLiteral("active")
                                                        : QStringLiteral("triggered")));
        out.push_back(m);
    }
    return out;
}

QString MockGameClient::cardDesc(const QString& code) {
    if (code.isEmpty()) return QString();
    QString ex;
    if (sgs_extra::extra().cardDesc(code, &ex)) return ex;
    return QStringLiteral("（Mock）") + code + QStringLiteral(" 描述占位");
}

// ★契约对等：形状与 GameClient::cardName 一致。Mock 不加载规则库，故一律返回空串，
//   让调用方走「查不到 → 回落通用文案」这条与正式环境完全相同的分支（不额外造牌名）。
QString MockGameClient::cardName(quint32 raw) {
    Q_UNUSED(raw);
    return QString();
}

bool MockGameClient::loadGameData(const QString& dataDir, QString* err) {
    // ★#192：Mock 原先只置位不加载，导致 heroCatalog()/heroSkills() 恒空 ——
    //   「点将 / 禁将」弹窗按包分组、技能 hover 这些形态在假态下**全不可见**，
    //   截出来的图是空列表，等于假绿。这里走与真实客户端**同一个** G-07 入口
    //   （纯本地文件加载，不建连接、不发协议），只为把数据位填满。
    //   失败不阻断：离线预览仍然可用，只是列表为空（与真实客户端同口径）。
    sgs_load_game_data(dataDir, err, &heroPackId_);
    gameDataReady_ = true;
    emit gameDataReadyChanged();
    return true;
}

QVariantList MockGameClient::queryLegalCards() {
    QVariantList out;
    for (const QVariant& v : handCardsModel_->cards()) out.append(v);
    return out;
}

QVariantList MockGameClient::queryLegalTargets(const QString& cardId) {
    Q_UNUSED(cardId);
    QVariantList out;
    for (const QVariant& v : playersModel_->players()) {
        const QVariantMap row = v.toMap();
        if (row.value(QStringLiteral("playerId")).toLongLong() == playerId()) continue;
        QVariantMap t;
        t[QStringLiteral("seat")]     = row.value(QStringLiteral("seat"));
        t[QStringLiteral("nickname")] = row.value(QStringLiteral("nickname"));
        out.append(t);
    }
    return out;
}

bool MockGameClient::isCardPlayable(const QString& cardId) {
    for (const QVariant& v : handCardsModel_->cards()) {
        const QVariantMap row = v.toMap();
        if (row.value(QStringLiteral("cardId")).toString() == cardId ||
            row.value(QStringLiteral("rawId")).toString() == cardId ||
            row.value(QStringLiteral("code")).toString() == cardId ||
            row.value(QStringLiteral("nameCn")).toString() == cardId) {
            return row.value(QStringLiteral("playable")).toBool();
        }
    }
    return false;
}

void MockGameClient::requestToggleTrustee(bool enter) {
    emit trusteeChanged(true, 0, enter, QStringLiteral("mock trustee"));
}

void MockGameClient::setTrustee(bool enter) {
    requestToggleTrustee(enter);
}

// ---------------------------------------------------------------------------
// PVE / 调试 / 配置
// ---------------------------------------------------------------------------
void MockGameClient::createPveSession(int seatCount, int playTimeSec, quint64 dbgSeed,
                                      const QString& dbgHero, int dbgSeat) {
    // ★第 8 章人工取证：演示场景由**环境变量**驱动（不新增公共 API，Mock 契约与
    //   GameClient 严格对等，见 V2-17a / V4-4d）：
    //     SGS_MOCK_DEMO=full   → 满装备 / 判定区 / 五种状态标记 / 弃牌阶段 Ask
    //     SGS_MOCK_HAND=N      → 本人手牌张数 0…20（8.5.1 溢出分级目视取证）
    demoScene_ = qEnvironmentVariable("SGS_MOCK_DEMO");
    if (!qEnvironmentVariable("SGS_MOCK_HAND").isEmpty())
        demoHandCount_ = qBound(0, qEnvironmentVariableIntValue("SGS_MOCK_HAND"), 20);
    // ★第 10 章取证开关（**仅 Mock**，只写私有成员、不发协议、不加公共 API）：
    //   SGS_MOCK_EVENT_MS=N → 把假事件节拍压到 N 毫秒（默认 3000），一屏内跑完 1..21；
    //   SGS_MOCK_EVT=99     → 把每个假事件的 evt 钉成 99（V10-2 未知码被忽略且不报错）。
    if (!qEnvironmentVariable("SGS_MOCK_EVENT_MS").isEmpty())
        setEventIntervalMs(qBound(50, qEnvironmentVariableIntValue("SGS_MOCK_EVENT_MS"), 60000));
    if (!qEnvironmentVariable("SGS_MOCK_EVT").isEmpty())
        diagEvtCode_ = qEnvironmentVariableIntValue("SGS_MOCK_EVT");
    sessionId_ = 900001;
    roomId_ = 0;
    inRoom_ = false;
    inGame_ = true;
    mySeat_ = 0;
    ownerSeat_ = 0;
    lordSeat_ = 0;
    maxPlayers_ = seatCount;
    if (playTimeSec > 0) playTimeSec_ = playTimeSec;
    serverSeed_ = dbgSeed;
    serverSeedSet_ = dbgSeed != 0;
    askScriptStep_ = 0;
    eventSeq_ = 0;
    turnSeat_ = 0;
    phaseId_ = 1;
    currentAsk_ = QVariant();
    buildFakeSeats(seatCount, false);
    if (!dbgHero.isEmpty()) {
        QVariantMap row = playersModel_->playerAt(dbgSeat >= 0 ? dbgSeat : 0);
        if (!row.isEmpty()) {
            row[QStringLiteral("heroId")] = dbgHero;
            playersModel_->upsertPlayer(row);
        }
    }
    emit pveSessionStarted();
    emit gameStateChanged();
    emit playersUpdated();
    emit turnChanged(turnSeat_);
    emit phaseChanged(phaseId_);
    // ★10.4 / F-43 取证：`SGS_MOCK_SOFTWARN=1` 注入两条软告警，验证「仅日志 + 调试提示、
    //   不阻断对局」。两条都是 GameClient 已有的信号，Mock 不发协议、不改状态。
    //   ★必须**延后**发：createPveSession() 发生在 QML 建树之前（main.cpp 里
    //     `--mock-pve` 分支在 engine.load 之前），立即 emit 时页面还没接 Connections，
    //     软告警会被整条丢掉 —— 开关看着"接了"，实际零证据（本轮实测踩到）。
    if (qEnvironmentVariableIsSet("SGS_MOCK_SOFTWARN")) {
        QTimer::singleShot(1500, this, [this]() {
            emit askConsistencyWarning(QStringLiteral("mock: ask 与快照不一致"));
            emit snapshotFpMismatched(0x1234ULL, 0x5678ULL);
        });
    }
    if (demoScene_ == QStringLiteral("full")) {
        // ★演示场景：把画面钉死（不跑事件脚本、不自动推进 Ask），供人工取证
        applyDemoScene();
        return;
    }
    // ★第 4 章 M-10：`SGS_MOCK_ASK=17` 时跳到脚本里的 HERO_PICK 那条并钉住，
    //   否则脚本首条是 USE_CARD(13)，`createPveSession()` 会把构造期钉好的
    //   type=17 覆盖掉，PVE 选将页就取不到候选卡证据。
    if (qEnvironmentVariableIntValue("SGS_MOCK_ASK") == 17) {
        askScriptStep_ = kAskScriptLen - 1;
        pushNextScriptedAsk();
        tick_.stop();
        return;
    }
    tick_.start();
    pushNextScriptedAsk();
    // ★第 13 章 EXP-05：`SGS_MOCK_ASK=<type>` 需覆盖脚本首条，否则
    //   createPveSession 用 USE_CARD(13) 把构造期钉好的未知 Ask(0x40) 冲掉，
    //   验收就只能在“没有对局”的页面上做假证。17 的专路径见上。
    if (qEnvironmentVariableIsSet("SGS_MOCK_ASK")
        && qEnvironmentVariableIntValue("SGS_MOCK_ASK") != 17)
        seedDiagAsk(qEnvironmentVariableIntValue("SGS_MOCK_ASK"));
}

// ★S-16 / C-13：mock 侧不做真实请求，直接把请求配置当作"生效值"回显，
//   使 UI 在 --mock 构建下也能跑完「保存 → 开局 → 回显」这条链路。
void MockGameClient::createPveSessionWithConfig(const QVariantMap& cfg) {
    QVariantMap echo;
    echo[QStringLiteral("heroPacks")]    = cfg.value(QStringLiteral("heroPacks"));
    echo[QStringLiteral("cardPacks")]    = cfg.value(QStringLiteral("cardPacks"));
    echo[QStringLiteral("bannedHeroes")] = cfg.value(QStringLiteral("bannedHeroes"));
    echo[QStringLiteral("preferredHero")] = cfg.value(QStringLiteral("preferredHero"));
    echo[QStringLiteral("echoed")] = true;
    pveEcho_ = echo;
    emit pveConfigEchoed();
    createPveSession(cfg.value(QStringLiteral("seatCount"), 5).toInt(),
                     cfg.value(QStringLiteral("playTimeSec"), 30).toInt());
}

// ★7.1.2：mock 也走权威 hero_db（game 目标已链 sgs_core），保证 --mock 下候选池非空
QVariantList MockGameClient::heroCatalog() {
    QVariantList out;
    for (const std::string& id : sgs::all_hero_ids()) {
        const sgs::HeroDef* h = sgs::hero_def(id);
        if (h == nullptr) continue;
        QVariantMap m;
        m[QStringLiteral("id")]   = QString::fromStdString(h->id);
        m[QStringLiteral("name")] = QString::fromStdString(h->name);
        QString kn = QStringLiteral("?");
        switch (h->kingdom) {
        case sgs::Kingdom::SHU:   kn = QStringLiteral("蜀"); break;
        case sgs::Kingdom::WU:    kn = QStringLiteral("吴"); break;
        case sgs::Kingdom::WEI:   kn = QStringLiteral("魏"); break;
        case sgs::Kingdom::QUN:   kn = QStringLiteral("群"); break;
        case sgs::Kingdom::JIN:   kn = QStringLiteral("晋"); break;
        case sgs::Kingdom::DEMON: kn = QStringLiteral("神"); break;
        }
        m[QStringLiteral("kingdomName")] = kn;
        m[QStringLiteral("maxHp")] = h->max_hp;
        m[QStringLiteral("lord")]  = h->lord;
        m[QStringLiteral("pack")]  = heroPackId_;
        out.push_back(m);
    }
    // 第 13 章 EXP-02：与 GameClient 同一聚合层，保证 Mock 下候选池与新包一致。
    for (const QVariant& v : sgs_extra::extra().catalog()) {
        const QVariantMap m = v.toMap();
        if (sgs::hero_def(m.value(QStringLiteral("id")).toString().toStdString()) != nullptr)
            continue;
        out.push_back(m);
    }
    return out;
}

int MockGameClient::cardCountOfPack(const QString& pack) {
    if (pack.isEmpty()) return 0;
    return int(sgs::build_deck(std::vector<std::string>{pack.toStdString()}).size()) +
           sgs_extra::extra().cardCountOfPack(pack);
}

void MockGameClient::leavePveSession() {
    if (sessionId_ == 0) return;
    leaveRoom();
    emit pveSessionEnded();
}

void MockGameClient::enableRecording(const QString& dir) {
    recordDir_ = dir;
    if (!recordEnabled_) {
        recordEnabled_ = true;
        emit recordEnabledChanged();
    }
}

void MockGameClient::setJsonLogPath(const QString& path) { jsonLogPath_ = path; }

void MockGameClient::requestSnapshot() {
    emit logLine(QStringLiteral("mock snapshot requested"));
}

void MockGameClient::requestDebugSeed(quint64 seed) {
    serverSeed_ = seed;
    serverSeedSet_ = true;
    emit logLine(QStringLiteral("mock debug seed=%1").arg(seed));
}

void MockGameClient::requestDebugHero(const QString& heroId, int seat) {
    QVariantMap row = playersModel_->playerAt(seat);
    if (row.isEmpty()) return;
    row[QStringLiteral("heroId")] = heroId;
    playersModel_->upsertPlayer(row);
    emit playersUpdated();
}

// ---------------------------------------------------------------------------
// P-9：本地假完成
// ---------------------------------------------------------------------------
// ★4.5.2 流程 2 / V4-2：Mock 按插件同一套昵称规则模拟五类失败码，
//   使 M-6（10003–10007 中文提示）无需真实服务端即可验收：
//     10003 违规（非「纯中文 2–4 字」，**不回显原词**）
//     10004 已占用（kFakeTakenNames）      10005 冷却中（改名后 60s，msg=剩余秒）
//     10006 已有昵称（create 时）           10007 尚无昵称（change 时）
//   ★失败回执的 msg 口径与 GameClient::nicknameFailMsg 一致：10003/10004/10006/10007
//   留空由 QML 按码给固定中文；只有 10005 带剩余秒数。
namespace {
const QStringList& fakeTakenNames() {
    static const QStringList s{QStringLiteral("测试"), QStringLiteral("管理员"),
                               QStringLiteral("主公")};
    return s;
}
bool fakeValidNickname(const QString& n) {
    // 纯中文 2–4 字（此处只按 BMP 汉字近似，服务端才是权威校验）
    if (n.size() < 2 || n.size() > 4) return false;
    for (const QChar& c : n) {
        const ushort u = c.unicode();
        const bool cjk = (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF);
        if (!cjk) return false;
    }
    return true;
}
qint64 g_fakeLastChangeMs = 0;      // 改名冷却模拟（60s）
constexpr qint64 kFakeCooldownMs = 60 * 1000;
} // namespace

void MockGameClient::createNickname(const QString& nickname) {
    if (!fakeValidNickname(nickname) || fakeTakenNames().contains(nickname)) {
        const bool taken = fakeTakenNames().contains(nickname);
        emit nicknameCreated(false, taken ? 10004 : 10003, QString());
        return;
    }
    if (!myNickname_.isEmpty()) {
        emit nicknameCreated(false, 10006, QString());
        return;
    }
    myNickname_ = nickname;
    QVariantMap row = playersModel_->playerAt(mySeat_);
    if (!row.isEmpty()) {
        row[QStringLiteral("nickname")] = nickname;
        playersModel_->upsertPlayer(row);
        emit playersUpdated();
    }
    emit selfInfoUpdated();
    emit nicknameCreated(true, 0, nickname);
}

void MockGameClient::queryProfile(qint64 targetPlayerId) {
    QVariantMap p;
    p[QStringLiteral("player_id")] = targetPlayerId != 0 ? targetPlayerId : qint64(playerId());
    p[QStringLiteral("nickname")]  = myNickname_;
    p[QStringLiteral("score")]     = myScore_;
    emit profileReceived(true, 0, p);
}

void MockGameClient::changeNickname(const QString& nickname) {
    if (myNickname_.isEmpty()) {
        emit nicknameChanged(false, 10007, QString());
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (g_fakeLastChangeMs != 0 && now - g_fakeLastChangeMs < kFakeCooldownMs) {
        const qint64 remain = (kFakeCooldownMs - (now - g_fakeLastChangeMs) + 999) / 1000;
        emit nicknameChanged(false, 10005, QString::number(remain > 0 ? remain : 0));
        return;
    }
    if (!fakeValidNickname(nickname)) {
        emit nicknameChanged(false, 10003, QString());
        return;
    }
    if (fakeTakenNames().contains(nickname)) {
        emit nicknameChanged(false, 10004, QString());
        return;
    }
    g_fakeLastChangeMs = now;
    myNickname_ = nickname;
    emit selfInfoUpdated();
    emit nicknameChanged(true, 0, nickname);
}

void MockGameClient::updateRoomConfig(int seatCount, int playTimeSec,
                                      int allowChat, int allowSpectate) {
    // ★键名走 roomInfo 最小集 snake_case（总体方案书 5682），与真实 GameClient 同名
    if (seatCount > 0) {
        roomInfo_[QStringLiteral("seat_count")] = seatCount;
        roomInfo_[QStringLiteral("max_players")] = seatCount;
        maxPlayers_ = seatCount;
    }
    if (playTimeSec > 0) {
        roomInfo_[QStringLiteral("play_time_sec")] = playTimeSec;
        playTimeSec_ = playTimeSec;
    }
    if (allowChat >= 0)     roomInfo_[QStringLiteral("allow_chat")] = allowChat != 0;
    if (allowSpectate >= 0) roomInfo_[QStringLiteral("allow_spectate")] = allowSpectate != 0;
    emit roomInfoUpdated();
    emit roomConfigUpdated(true, 0, QString());
}

void MockGameClient::kickPlayer(qint64 targetPlayerId, int reason) {
    Q_UNUSED(reason);
    for (const QVariant& v : playersModel_->players()) {
        const QVariantMap row = v.toMap();
        if (row.value(QStringLiteral("playerId")).toLongLong() == targetPlayerId) {
            playersModel_->removePlayer(row.value(QStringLiteral("seat")).toInt());
            playerCount_ = playersModel_->count();
            emit playersUpdated();
            emit playerKicked(true, 0, QStringLiteral("mock kick"));
            return;
        }
    }
    emit playerKicked(false, 10002, QStringLiteral("player not found"));
}

void MockGameClient::debugEndGame(int forcedResult) {
    tick_.stop();
    if (!inGame_) return;
    inGame_ = false;
    QVariantMap over;
    over[QStringLiteral("winner_side")] = forcedResult;
    over[QStringLiteral("reason")]      = QStringLiteral("mock debug end");
    emit gameStateChanged();
    emit gameOver(over);
    emit debugGameEnded(true, 0, QString());
}

void MockGameClient::devPing() {
    emit devPongReceived(QStringLiteral("pong"));
}

QByteArray MockGameClient::makeRoomMetadata(const QString& modeId, int seatCount,
                                            int playTimeSec, bool allowChat,
                                            bool allowSpectate) {
    // ★S-13：与真实 GameClient 同五键（Mock 用 key=val 串，仅用于日志/预览）
    return QStringLiteral("mode_id=%1;seat_count=%2;play_time_sec=%3;allow_chat=%4;allow_spectate=%5")
        .arg(modeId).arg(seatCount).arg(playTimeSec)
        .arg(allowChat ? 1 : 0).arg(allowSpectate ? 1 : 0).toUtf8();
}

// ---------------------------------------------------------------------------
// Mock 节奏控制
// ---------------------------------------------------------------------------
void MockGameClient::setEventIntervalMs(int ms) {
    if (ms <= 0) return;
    eventIntervalMs_ = ms;
    tick_.setInterval(eventIntervalMs_);
}

void MockGameClient::pauseMockEvents(bool paused) {
    paused_ = paused;
    if (paused) tick_.stop();
    else if (inGame_) tick_.start();
}

// ---------------------------------------------------------------------------
// ★第 6 章 C-12 / S-14：Mock 侧四类倒计时（与 GameClient::onRoomTimerPush 同字段）
//   kind=unready 120s / grace 15s / owner 180s / offline 120s，1s 递减。
//   真实端由 200ms ticker 节流后广播；Mock 无网络，本地直接推同一结构。
// ---------------------------------------------------------------------------
void MockGameClient::startMockRoomTimer(int seat, const QString& kind) {
    if (!inRoom_ || seat < 0) return;
    mockTimerKind_ = kind;
    mockTimerSeat_ = seat;
    mockTimerTotalMs_ = (kind == QLatin1String("grace")) ? 15000
                       : (kind == QLatin1String("owner")) ? 180000
                                                         : 120000;
    mockTimerRemainingMs_ = mockTimerTotalMs_;
    pushMockRoomTimer(mockTimerRemainingMs_);
    roomTimerTick_.start();
}

void MockGameClient::stopMockRoomTimer() {
    roomTimerTick_.stop();
    mockTimerRemainingMs_ = 0;
    mockTimerSeat_ = -1;
    roomTimer_.clear();
    playersModel_->clearSeatTimers();
    emit roomTimerUpdated();
    emit playersUpdated();
}

void MockGameClient::pushMockRoomTimer(int remainingMs) {
    QVariantMap t;
    t[QStringLiteral("kind")]        = mockTimerKind_;
    t[QStringLiteral("seat")]        = mockTimerSeat_;
    t[QStringLiteral("remainingMs")] = remainingMs;
    t[QStringLiteral("totalMs")]     = mockTimerTotalMs_;
    t[QStringLiteral("action")]      = (remainingMs == 0)
                                       ? QStringLiteral("auto_kick") : QString();
    t[QStringLiteral("seq")]         = QVariant::fromValue<qulonglong>(++mockTimerSeq_);
    roomTimer_ = t;

    if (mockTimerSeat_ >= 0) {
        QVariantMap patch;
        patch[QStringLiteral("prepareRemainingMs")] = remainingMs;
        patch[QStringLiteral("prepareTotalMs")]     = mockTimerTotalMs_;
        patch[QStringLiteral("remainingMs")]        = remainingMs;
        patch[QStringLiteral("totalMs")]            = mockTimerTotalMs_;
        // ★只更新已有座位，绝不插入新行（空位不能被倒计时误占位）
        playersModel_->patchSeat(mockTimerSeat_, patch);
    }
    if (remainingMs == 0) playersModel_->clearSeatTimers();
    emit roomTimerUpdated();
    emit roomTimerReceived(t);
    emit playersUpdated();
}

void MockGameClient::onMockRoomTimerTick() {
    if (!inRoom_ || mockTimerSeat_ < 0) {
        roomTimerTick_.stop();
        return;
    }
    mockTimerRemainingMs_ -= 1000;
    if (mockTimerRemainingMs_ <= 0) {
        mockTimerRemainingMs_ = 0;
        pushMockRoomTimer(0);
        roomTimerTick_.stop();
        emit logLine(QStringLiteral("mock roomTimer expired kind=%1 seat=%2")
                     .arg(mockTimerKind_).arg(mockTimerSeat_));
        return;
    }
    pushMockRoomTimer(mockTimerRemainingMs_);
}

void MockGameClient::resetMock() {
    tick_.stop();
    matchTimer_.stop();
    roomTimerTick_.stop();
    mockTimerRemainingMs_ = 0;
    mockTimerSeat_ = -1;
    mockJoinableRooms_ = 1;
    roomTimer_.clear();
    connected_ = loggedIn_ = inRoom_ = inGame_ = inMatch_ = false;
    allReady_ = isOwner_ = selfReady_ = false;
    playerCount_ = askScriptStep_ = askSeq_ = eventSeq_ = 0;
    matchWaitSec_ = 0;
    roomId_ = sessionId_ = 0;
    mySeat_ = 0;
    lordSeat_ = 0;
    ownerSeat_ = 0;
    maxPlayers_ = 8;
    currentAsk_ = QVariant();
    askState_ = QVariantMap();             // ★C-06：复位清展示态
    askTimeMsDefault_ = 15000;            // ★C-04：复位为缺省值
    roomInfo_.clear();
    chatModel_->clear();
    chatModel_->appendSystem(QStringLiteral("欢迎来到三国杀（Mock 数据）"));
    buildFakeSeats(8, false);
    buildFakeHandCards();
    updateSelfSeatInfo();
    emit connectedChanged(false);
    emit loggedInChanged(false);
    emit roomStateChanged();
    emit gameStateChanged();
    emit roomInfoUpdated();
    emit playersUpdated();
    emit handCardsUpdated();
    emit chatReceived(QVariant());
}

// ---------------------------------------------------------------------------
// ④ 预编排假 Ask 序列
// ---------------------------------------------------------------------------
// ★第 9 章取证 `SGS_MOCK_ASK=<AskType>`：把 currentAsk_ 钉成指定类型的一条假 Ask。
//   用途：① 面板工厂逐型截图（V9-1 的渲染侧证据）；② V9-5 未知类型降级（99 / 0x40）；
//   ③ V9-3 多牌分组 / V9-8 目标上限的可视核对。
//   ★只写私有成员 currentAsk_，不发协议、不改任何公共 API 与契约（V2-17a / V4-4d）。
void MockGameClient::seedDiagAsk(int askType) {
    const int t = askType;
    QVariantMap ask;
    ask[QStringLiteral("seq")]        = ++askSeq_;
    ask[QStringLiteral("type")]       = t;
    ask[QStringLiteral("seat")]       = mySeat_;
    ask[QStringLiteral("actor")]      = (playerCount_ > 1)
                                        ? int((mySeat_ + 1) % playerCount_) : mySeat_;
    ask[QStringLiteral("timeout_ms")] = qlonglong(15000);
    ask[QStringLiteral("depth")]      = 0;
    ask[QStringLiteral("ask_seq")]    = askSeq_;
    ask[QStringLiteral("ask_type")]   = t;

    QString prompt = QStringLiteral("respond");
    int mn = 1, mx = 1, tmn = 0, tmx = 0;
    QVariantList opts;
    QVariantList heroes;
    const QVariantList hand = handCardsModel_->cards();

    auto pushCard = [&opts, &hand](int i) {
        QVariantMap o;
        if (i < hand.size()) o[QStringLiteral("card")] = hand.at(i);
        o[QStringLiteral("option_id")] = i;
        opts.append(o);
    };
    auto pushTarget = [&opts](int seat) {
        QVariantMap o;
        o[QStringLiteral("target_seat")] = seat;
        o[QStringLiteral("option_id")]   = seat;
        opts.append(o);
    };

    switch (t) {
    case 0:                                  // YES_NO
        // ★2026-11-22 取证开关 `SGS_MOCK_SKILL_ASK=1`：把 YES_NO 的 prompt 钉成
        //   主动技 id（仁德），用于验证「主动技不弹模态框、改为非模态提示条 +
        //   技能按钮高亮」。默认仍是 respond，既有取证不受影响。
        prompt = qEnvironmentVariableIsSet("SGS_MOCK_SKILL_ASK")
                     ? QStringLiteral("rende") : QStringLiteral("respond");
        mn = 0; mx = 0; break;
    case 1:                                  // CHOOSE_CARD（过河拆桥：选一张牌）
        prompt = QStringLiteral("guohe");
        for (int i = 0; i < qMin(3, hand.size()); ++i) pushCard(i);
        break;
    case 2:                                  // CHOOSE_TARGET（借刀杀人：选目标）
        prompt = QStringLiteral("jiedao"); mn = 0; mx = 0; tmn = 1; tmx = 1;
        for (int s = 1; s < playerCount_ && s <= 3; ++s) pushTarget(s);
        break;
    case 3:                                  // CHOOSE_CARD_AND_TARGET（流离）
        prompt = QStringLiteral("liuli"); tmn = 1; tmx = 1;
        for (int i = 0; i < qMin(2, hand.size()); ++i) pushCard(i);
        for (int s = 1; s < playerCount_ && s <= 2; ++s) pushTarget(s);
        break;
    case 4: {                                // CHOOSE_OPTIONS（刚烈：二选一）
        prompt = QStringLiteral("ganglie");
        const char* labels[2] = { "discard2", "damage1" };
        for (int i = 0; i < 2; ++i) {
            QVariantMap o;
            o[QStringLiteral("option_id")]    = i;
            o[QStringLiteral("option_label")] = QString::fromUtf8(labels[i]);
            opts.append(o);
        }
        break;
    }
    case 5:                                  // DISCARD（弃牌阶段：需弃 2 张）
        prompt = QStringLiteral("discard_phase"); mn = 2; mx = 2; break;
    case 6:                                  // RESPOND_SHAN（含转化技项）
        prompt = QStringLiteral("respond");
        for (int i = 0; i < qMin(2, hand.size()); ++i) {
            pushCard(i);
            if (i == 0) {
                QVariantMap o = opts.last().toMap();
                o[QStringLiteral("viewas_skill")] = QStringLiteral("qingguo");
                opts.last() = o;
            }
        }
        break;
    case 7:                                  // RESPOND_SHAN_DUAL（需两张闪）
        prompt = QStringLiteral("respond"); mn = 2; mx = 2;
        for (int i = 0; i < qMin(2, hand.size()); ++i) pushCard(i);
        break;
    case 8:                                  // RESPOND_SHA_FOR_DUEL（决斗出杀）
        prompt = QStringLiteral("duel");
        for (int i = 0; i < qMin(2, hand.size()); ++i) pushCard(i);
        break;
    case 9:                                  // RESPOND_TAO_SELF（濒死自救）
        prompt = QStringLiteral("dying_peach");
        // ★D9-14：假手牌前两张是【杀】【闪】，与「求桃」语义不符 → 截图看着通过、
        //   实际证明不了「面板列的是桃」。假手牌第 3 张是【桃】，按语义取。
        pushCard(hand.size() > 2 ? 2 : 0);
        break;
    case 10:                                 // RESPOND_TAO_OTHER（救他人）
        prompt = QStringLiteral("dying_peach");   // 与真实链路同 key（engine.cpp:978）
        pushCard(hand.size() > 2 ? 2 : 0);        // 同上：必须是【桃】
        break;
    case 11:                                 // RESPOND_WUXIE（无懈可击）
        prompt = QStringLiteral("wuxie");
        for (int i = 0; i < qMin(2, hand.size()); ++i) pushCard(i);
        break;
    case 12:                                 // RESPOND_GIVE（给牌 + 目标）
        prompt = QStringLiteral("rende"); tmn = 1; tmx = 1;
        for (int i = 0; i < qMin(2, hand.size()); ++i) pushCard(i);
        for (int s = 1; s < playerCount_ && s <= 2; ++s) pushTarget(s);
        break;
    case 13:                                 // USE_CARD（出牌阶段）
        prompt = QStringLiteral("play_phase");
        for (int i = 0; i < hand.size(); ++i) pushCard(i);
        break;
    case 14: {                               // USE_SKILL（主动技列表，G-10）
        prompt = QStringLiteral("zhiheng"); mn = 1; mx = 1;
        const char* skills[2] = { "zhiheng", "rende" };
        for (int i = 0; i < 2; ++i) {
            QVariantMap o;
            o[QStringLiteral("option_id")] = i;
            o[QStringLiteral("skill_id")]  = QString::fromUtf8(skills[i]);
            opts.append(o);
        }
        break;
    }
    case 15:                                 // PLAY_CARD_PINDIAN（拼点：选一张牌）
        prompt = QStringLiteral("cixiong");
        for (int i = 0; i < qMin(3, hand.size()); ++i) pushCard(i);
        break;
    case 16:                                 // JUDGE_REPLACE（鬼才改判）
        prompt = QStringLiteral("guicai");
        for (int i = 0; i < qMin(3, hand.size()); ++i) pushCard(i);
        break;
    case 17: {                               // HERO_PICK（对局页内选将对话框承载）
        prompt = QStringLiteral("pick_hero"); mn = 1; mx = 1;
        // ★第 13 章 EXP-02：候选池必须来自权威 heroCatalog（含数据目录新增包）。
        //   有新增包时优先列出（保证「加包即出现在选将候选」可被取证）；
        //   没有新增包时保持第 4/9 章截图基线（固定 5 人），不制造无谓差异。
        QStringList ids;
        const QVariantList cat = heroCatalog();
        for (const QVariant& v : cat) {
            const QVariantMap h = v.toMap();
            if (h.value(QStringLiteral("pack")).toString() == QLatin1String("standard"))
                continue;
            const QString id = h.value(QStringLiteral("id")).toString();
            if (!id.isEmpty()) ids << id;
        }
        if (ids.isEmpty())
            for (int i = 0; i < 5; ++i) ids << QString::fromUtf8(kFakeHero[i]);
        for (int i = 0; i < ids.size() && i < 5; ++i) heroes.append(ids.at(i));
        // ★2026-11-24 官方选将流程：对话框需要身份 / 主公已选武将。
        //   `SGS_MOCK_ROLE=2` 可钉成反贼（取非主公双列布局证据）；缺省按本人假座位身份。
        const int mockRole = qEnvironmentVariableIsSet("SGS_MOCK_ROLE")
                                 ? qEnvironmentVariableIntValue("SGS_MOCK_ROLE")
                                 : kFakeRole[0];
        const int lordSeat = (mockRole == 0) ? mySeat_
                                             : int((mySeat_ + 1) % qMax(2, playerCount_));
        ask[QStringLiteral("self_role")]      = mockRole;
        ask[QStringLiteral("lord_seat")]      = lordSeat;
        ask[QStringLiteral("lord_hero_id")]   =
            (mockRole == 0) ? QString()
                            : QString::fromUtf8(kFakeHero[lordSeat % 8]);
        ask[QStringLiteral("hero_pick_phase")] = (mockRole == 0) ? 1 : 2;
        break;
    }
    case 18:                                 // TRUSTEE_CONFIRM（托管确认）
        prompt = QStringLiteral("respond"); mn = 0; mx = 0; break;
    case 0x40:                               // MOUYI（S10 预留 → 通用面板）
        prompt = QStringLiteral("respond"); mn = 1; mx = 1;
        for (int i = 0; i < 2; ++i) {
            QVariantMap o;
            o[QStringLiteral("option_id")]    = i;
            o[QStringLiteral("option_label")] = (i == 0) ? QStringLiteral("recover")
                                                         : QStringLiteral("draw");
            opts.append(o);
        }
        break;
    default:                                 // 未知类型（V9-5：Mock 构造 type=99）
        prompt = QStringLiteral("respond"); mn = 1; mx = 1;
        for (int i = 0; i < 3; ++i) {
            QVariantMap o;
            o[QStringLiteral("option_id")]    = i;
            o[QStringLiteral("option_label")] = (i == 0) ? QStringLiteral("recover")
                                                         : QStringLiteral("draw");
            opts.append(o);
        }
        break;
    }

    ask[QStringLiteral("prompt")]          = prompt;
    ask[QStringLiteral("min_choose")]      = mn;
    ask[QStringLiteral("max_choose")]      = mx;
    ask[QStringLiteral("target_min")]      = tmn;
    ask[QStringLiteral("target_max")]      = tmx;
    ask[QStringLiteral("options")]         = opts;
    ask[QStringLiteral("hero_candidates")] = heroes;
    // Mock 预览器兼容键（2.4 只增不改）
    ask[QStringLiteral("min")] = mn;
    ask[QStringLiteral("max")] = mx;
    ask[QStringLiteral("ask_name")] = QStringLiteral("DIAG");
    currentAsk_ = ask;
}

void MockGameClient::pushNextScriptedAsk() {
    if (!inGame_ || askScriptStep_ >= kAskScriptLen) {
        // 序列走完 → 模拟对局结束，再重置
        if (inGame_) {
            inGame_ = false;
            tick_.stop();
            updateAskState(QVariantMap());          // ★C-06：对局结束清条
            QVariantMap over;
            over[QStringLiteral("winner_side")] = 0;
            over[QStringLiteral("reason")]      = QStringLiteral("mock script finished");
            emit gameStateChanged();
            emit gameOver(over);
        }
        return;
    }
    const ScriptedAsk& a = kAskScript[askScriptStep_++];
    const qlonglong seq = ++askSeq_;
    QVariantMap ask;
    // ★与真实 GameClient::onAsk 的 currentAsk 键集对齐（G-20 / V2-17 / V2-19）：
    //   QML 用 currentAsk.type === 17 切选将页、用 seq 作应答序号，
    //   Mock 若只给 ask_seq/ask_type 会让"QML 零改动切换"失效。
    //   旧键 ask_seq/ask_type/ask_name/min/max 保留给 Mock 预览器展示（2.4 只增不改）。
    ask[QStringLiteral("seq")]         = seq;
    ask[QStringLiteral("type")]        = a.ask_type;
    ask[QStringLiteral("seat")]        = mySeat_;
    ask[QStringLiteral("actor")]       = a.actor;             // ★G-02 同步
    ask[QStringLiteral("prompt")]      = QString::fromUtf8(a.prompt);
    ask[QStringLiteral("timeout_ms")]  = static_cast<qlonglong>(a.timeout_ms);  // ★G-01 同步
    ask[QStringLiteral("min_choose")]  = 1;
    ask[QStringLiteral("max_choose")]  = 1;
    ask[QStringLiteral("target_min")]  = 0;
    ask[QStringLiteral("target_max")]  = 0;
    ask[QStringLiteral("depth")]       = 0;
    ask[QStringLiteral("ask_seq")]     = seq;
    ask[QStringLiteral("ask_type")]    = a.ask_type;
    ask[QStringLiteral("ask_name")]    = QString::fromUtf8(a.name);
    ask[QStringLiteral("min")]         = 1;
    ask[QStringLiteral("max")]         = 1;
    // 选项集合：USE_CARD/HERO_PICK 给多条，响应类给"是/否"
    QVariantList opts;
    if (a.ask_type == 13) {           // USE_CARD：假手牌
        for (const QVariant& c : handCardsModel_->cards()) opts.append(c);
    } else if (a.ask_type == 17) {    // HERO_PICK：5 个假武将
        for (int i = 0; i < 5; ++i) {
            QVariantMap h;
            h[QStringLiteral("hero_id")]   = QString::fromUtf8(kFakeHero[i]);
            h[QStringLiteral("hero_name")] = QString::fromUtf8(kFakeNick[i]);
            opts.append(h);
        }
    } else {
        opts.append(QStringLiteral("是"));
        opts.append(QStringLiteral("否"));
    }
    // ★G-09/G-10 + 第 2 章：每个选项补 option_id / option_label / skill_id，
    //   与真实 AskPush.options 同键名，供第 4 章 Mock 触发对应表现。
    QVariantList richOpts;
    for (int i = 0; i < opts.size(); ++i) {
        const QVariant orig = opts.at(i);
        QVariantMap o = (orig.type() == QVariant::Map) ? orig.toMap() : QVariantMap();
        if (orig.type() != QVariant::Map) o[QStringLiteral("label")] = orig.toString();
        o[QStringLiteral("option_id")]    = i;
        o[QStringLiteral("option_label")] = QString::fromUtf8(a.option_label);
        const QString skid = QString::fromUtf8(a.skill_id);
        if (!skid.isEmpty()) o[QStringLiteral("skill_id")] = skid;
        richOpts.append(o);
    }
    ask[QStringLiteral("options")] = richOpts;
    // ★G-20：选将期候选走 hero_candidates（与真实 AskPush field13 解码一致），
    //   options 里仍保留带 hero_id/hero_name 的假选项供 Mock 预览器渲染。
    QVariantList heroes;
    if (a.ask_type == 17) {
        // ★EXP-02：与 seedDiagAsk(17) 同口径——新增包优先，无新增包回落固定 5 人
        QStringList ids;
        const QVariantList cat = heroCatalog();
        for (const QVariant& v : cat) {
            const QVariantMap h = v.toMap();
            if (h.value(QStringLiteral("pack")).toString() == QLatin1String("standard"))
                continue;
            const QString id = h.value(QStringLiteral("id")).toString();
            if (!id.isEmpty()) ids << id;
        }
        if (ids.isEmpty())
            for (int i = 0; i < 5; ++i) ids << QString::fromUtf8(kFakeHero[i]);
        for (int i = 0; i < ids.size() && i < 5; ++i) heroes.append(ids.at(i));
    }
    ask[QStringLiteral("hero_candidates")] = heroes;
    currentAsk_ = ask;
    // ★C-06 / D-01：随每条假 Ask emit 一条脱敏假 AskStatePush（7 字段白名单），
    //   与真实 GameClient.askState 同键名；不含 options / hero_candidates / 牌 id。
    QVariantMap st;
    st[QStringLiteral("askSeq")]      = static_cast<qlonglong>(askSeq_);
    st[QStringLiteral("deciderSeat")] = mySeat_;
    st[QStringLiteral("actorSeat")]   = a.actor;
    st[QStringLiteral("askType")]     = a.ask_type;
    st[QStringLiteral("timeoutMs")]   = static_cast<qlonglong>(a.timeout_ms);
    st[QStringLiteral("turnSeat")]    = turnSeat_;
    st[QStringLiteral("phaseId")]     = phaseId_;
    updateAskState(st);
    emit askReceived(currentAsk_);
}

// ★C-06：设置（或清空）假 askState 并同步 emit 两个信号，与真实 GameClient 同签名。
void MockGameClient::updateAskState(const QVariantMap& s) {
    askState_ = s;
    emit askStateChanged();
    emit askStateReceived(askState_);
}

// ---------------------------------------------------------------------------
// ③ 假 EventPush（每 3 秒一条）
// ---------------------------------------------------------------------------
// ★第 10 章取证专用：从**真实牌库**里取一张指定牌名的 id。
//   原实现给 `card` 填 `uint(200 + seq)` 这类自造 id —— sgs::card_spec() 查不到，
//   于是 C++ 的 card_code_of_raw() 返回空 → 中央处理区牌位恒显「?」、战报写
//   「使用了一张牌」、字效退回通用档、音效拿不到 sfx_card_<code>。
//   门禁全绿（零警告、有画面）却什么都没证明 = 「数据位填满≠数据有意」的假绿。
//   只读牌库、不发协议、不改公共 API（V2-17a / V4-4d）。
static uint32_t mockCardRaw(const char* code) {
    const std::string want(code);
    for (const sgs::CardId c : sgs::all_card_ids()) {
        const sgs::CardSpec* sp = sgs::card_spec(c);
        if (sp == nullptr) continue;
        if (sp->code == want) return c.raw;          // 牌库 code 为大写（SHA/SHAN）
    }
    return 0;
}

void MockGameClient::pushOneFakeEvent() {
    QVariantMap ev;
    ev[QStringLiteral("event_seq")] = ++eventSeq_;
    const int code = (diagEvtCode_ > 0) ? diagEvtCode_
                                        : 1 + (eventSeq_ % 21);   // ★C-01：覆盖 1..21 全部事件码
    ev[QStringLiteral("evt_code")]  = code;
    // ★与真实 applyEvent 组装的 em 同键名（第 4 章 Mock 据此触发对应表现）。
    ev[QStringLiteral("seq")]    = static_cast<qlonglong>(eventSeq_);
    ev[QStringLiteral("evt")]    = code;
    ev[QStringLiteral("seat")]   = eventSeq_ % 8;
    ev[QStringLiteral("target")] = (eventSeq_ + 1) % 8;
    // ★第 10 章取证：`value` 必须**语义正确**，不能一律 0。
    //   全 0 时 10.2 的战报会写出「回复 0 点体力」这种无意义行，判定也永远判失败，
    //   第 10 章的表现截图就失去证明力（"填满数据位"≠"数据有意"，见记忆里的假绿教训）。
    //   取值口径与服务端一致：伤害/回复是点数，判定用 0/1，阶段是 1..6，轮次是轮号。
    int evtValue = 0;
    switch (code) {
    case 1:  evtValue = int(eventSeq_ % 8);              break;   // 回合：座位号
    case 2:  evtValue = 1 + int(eventSeq_ % 6);          break;   // 阶段：1..6
    case 5:  evtValue = 1;                               break;   // 伤害 1 点
    case 6:  evtValue = (eventSeq_ % 2) ? -1 : 1;         break;   // 体力增减
    case 7:  evtValue = 1;                               break;   // 回复 1 点
    case 10: evtValue = int(eventSeq_ % 2);               break;   // 判定：成败交替
    case 15: evtValue = (eventSeq_ % 2) ? 1 : -1;         break;   // 标记增减
    case 20: evtValue = 1 + int(eventSeq_ % 5);           break;   // 轮次
    default: evtValue = 0;                               break;
    }
    ev[QStringLiteral("value")]  = evtValue;
    // ★牌面键必须是真实 id：只有 3/4/10/16 这几类带牌的码才填（与真机一致），
    //   其余码保持 0（= 「本次事件没有牌」），避免伪造语义。
    ev[QStringLiteral("card")]   = (code == 3 || code == 4) ? mockCardRaw("SHA") : uint(0);
    // ★与真实 applyEvent 组装的 em **同键名同语义**（第 10 章取证前提）：
    //   真实路径由 game_client.cpp 从静态牌库补 cardCode/cardNameCn/cardSuit/
    //   cardRank/cardType；Mock 不走那条解码，这里必须镜像一份，否则中央处理区
    //   牌位恒显「?」、战报写「一张牌」——门禁全绿却什么都没证明。
    if (code == 3 || code == 4 || code == 10 || code == 16) {
        const uint32_t raw = mockCardRaw("SHA");
        if (const sgs::CardSpec* sp = sgs::card_spec(sgs::CardId{raw})) {
            ev[QStringLiteral("cardCode")]   = QString::fromStdString(sp->code);
            ev[QStringLiteral("cardNameCn")] = QString::fromStdString(sp->name_cn);
            ev[QStringLiteral("cardSuit")]   = static_cast<int>(sp->suit);
            ev[QStringLiteral("cardRank")]   = static_cast<int>(sp->rank);
            ev[QStringLiteral("cardType")]   = static_cast<int>(sp->type);
        }
    }
    ev[QStringLiteral("skill")]  = QString();
    ev[QStringLiteral("reason")] = QString();
    ev[QStringLiteral("ts")]     = QDateTime::currentMSecsSinceEpoch();
    ev[QStringLiteral("desc")]   = QStringLiteral("mock event #%1").arg(eventSeq_);
    // ★C-02/C-03：msgId / args / targets / costs / cards / fromArea / toArea 与真实 em 同键名。
    //   EVT_MESSAGE(20) 轮次走 value、其余 msg_id 不编造 value；空值一律给空列表。
    if (code == 20) {
        static const char* const kMsgIds[] = {
            "round_start", "turn_start", "turn_before", "turn_after", "turn_end",
            "game_start", "skip_phase", "draw", "reshuffle", "judge_replace",
            "delayed_enter", "delayed_flow", "equip_replace", "gain", "steal",
            "wugu", "liuli", "evt"   // ★第 18 个：session.cpp 空 reason 的兜底 msg_id
        };
        constexpr int kMsgIdLen = int(sizeof(kMsgIds) / sizeof(kMsgIds[0]));
        const QString msgId = QString::fromUtf8(kMsgIds[eventSeq_ % kMsgIdLen]);
        ev[QStringLiteral("msgId")] = msgId;
        QVariantList args;
        args.push_back(msgId == QLatin1String("round_start")
                       ? QString::number(eventSeq_ / 21 + 1) : QStringLiteral("mock"));
        ev[QStringLiteral("args")] = args;
        if (msgId == QLatin1String("round_start"))
            ev[QStringLiteral("value")] = eventSeq_ / 21 + 1;   // 轮次权威
    }
    if (code == 4 || code == 12) {
        QVariantList targets;
        targets.push_back((eventSeq_ + 1) % 8);
        targets.push_back((eventSeq_ + 2) % 8);
        targets.push_back((eventSeq_ + 3) % 8);
        ev[QStringLiteral("targets")] = targets;
    }
    if (code == 12) {
        // ★10.1 第 12 行要「技能中文名飘字」：钉一个该座位武将**真实拥有**的技能 id，
        //   否则 fx 层查不到中文名 → 表现层静默（截图看着像"什么都没画"，
        //   与"数据位填满但语义不对"是同一类假绿）。
        const int sk = int(eventSeq_ % 8);
        const QVariantMap srow = playersModel_ ? playersModel_->playerAt(sk) : QVariantMap();
        const std::string hid = srow.value(QStringLiteral("heroId")).toString().toStdString();
        if (const sgs::HeroDef* hd = sgs::hero_def(hid)) {
            if (!hd->skills.empty())
                ev[QStringLiteral("skill")] = QString::fromStdString(hd->skills.front().id);
        }
        QVariantList costs;
        QVariantMap c;
        // ★id 用真实牌库 id（原 `100 + seq` 查不到 → 消耗牌显示「?」）；
        //   suit/rank/type/name 全 0 与 proto3「零值不上线」口径一致：
        //   黑桃 ♠、基本牌、【杀】。
        c[QStringLiteral("id")]   = mockCardRaw("SHA");
        c[QStringLiteral("suit")] = 0;
        c[QStringLiteral("rank")] = 0;
        c[QStringLiteral("type")] = 0;
        c[QStringLiteral("name")] = 0;
        costs.push_back(c);
        ev[QStringLiteral("costs")] = costs;
    }
    if (code == 3) {
        QVariantList cards;
        cards.push_back(mockCardRaw("SHA"));
        cards.push_back(mockCardRaw("SHAN"));
        ev[QStringLiteral("cards")] = cards;
        ev[QStringLiteral("fromArea")] = 0;   // 牌堆
        ev[QStringLiteral("toArea")]   = 3;   // 手牌（摸牌；10.3.5 ENTER 由 evt=4 取证）
    }
    emit eventPushed(ev);
    emit mockEventPushed(ev);
    if (eventSeq_ % 3 == 0) {
        const QString text = QStringLiteral("mock event #%1").arg(eventSeq_);
        chatModel_->appendBattleLog(text);
        QVariantMap m;
        m[QStringLiteral("kind")]    = ChatListModel::BattleLog;
        m[QStringLiteral("message")] = text;
        emit chatReceived(m);
    }
}

void MockGameClient::onMockTick() {
    if (paused_ || !inGame_) return;
    pushOneFakeEvent();
}

// ---------------------------------------------------------------------------
// ★第 13 章 EXP-09：回放 API 的 Mock 镜像（契约对等，不实现回放）
//   Mock 是离线预览桩，没有录像文件解析器；这里只保证：
//   ① QML 调这些方法不会 "undefined is not a function"；
//   ② 状态明确为「不可用」（errorCode=1 → 界面显示降级提示，而不是假装成功）。
//   验收脚本 `--dump-contract` 两端做差集，断言 GameClient ⊆ Mock。
// ---------------------------------------------------------------------------
bool MockGameClient::openReplay(const QString& file) {
    Q_UNUSED(file);
    emit replayErrorChanged();
    return false;
}

void MockGameClient::closeReplay() {}
void MockGameClient::replayStep(int n) { Q_UNUSED(n); }
void MockGameClient::replaySeekFrame(int index) { Q_UNUSED(index); }
void MockGameClient::replaySeekTurn(int turnIndex) { Q_UNUSED(turnIndex); }
void MockGameClient::replayPlay() {}
void MockGameClient::replayPause() {}
void MockGameClient::replaySetSpeed(double speed) { Q_UNUSED(speed); }

QString MockGameClient::exportReplayJson(const QString& path) const {
    Q_UNUSED(path);
    return QString();
}

QString MockGameClient::exportReplayJson() const { return QString(); }
