// apps/sgs_headless/main.cpp —— 无头客户端入口（QCoreApplication，零 GUI 依赖）
//
// ★正确的异步顺序：connected → versionCheck → login → 建房/PVE → 对局
//   （禁止 connect 后立即同步发 login）
//
// 三种运行模式（互斥）：
//   --replay <file.sgsr>  纯本地：读录像逐帧重放并与落盘的 state_fp 逐帧比对
//   --script <file.json>  联网：按剧本**逐条应答**（确定性强，供最小冒烟）
//   默认                  联网：AutoPlayDriver 自动走子（压测/整局跑通）
#include <QCoreApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QThread>
#include <QTimer>
#include <QVariantList>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include "game_client.h"
#include "auto_play_driver.h"
#include "room_flow_driver.h"
#include "replay/sgsr_format.h"
#include "sgs/card_db.h"
#include "sgs/event.h"
#include "sgs/game_state.h"
#include "sgs/version.h"
#include "sgs/hero_db.h"   // ★--dump-heroes：从权威武将表导出全集（不硬编码 27）

namespace {
// —— CI 可观测的结构化进度输出（黑盒测试的唯一判据来源）——
//   ★为什么必须有：端到端只能看到 stdout + 退出码。若客户端全程不打印，
//     "无 10021" 这类断言在**空输出**下会 vacuously 通过（假 PASS），
//     而 "收到对局结束" 又会永远失败——两种都是无效断言。
//   ★所有行统一前缀 "[s9] "，便于测试脚本抓取与人工阅读。
void slog(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::printf("[s9] ");
    std::vprintf(fmt, ap);
    std::fflush(stdout);
    va_end(ap);
}

// —— 数据加载：统一走 modules/game 的共享实现（G-07）——
//   ★原先本文件自带一套 findDataFile/loadCardDb，与 GUI 进程各写一份，
//     两处查找顺序一旦分叉就会出现"无头能跑、GUI 空白"的怪象。
//     现改为调用 modules/game 的 sgs_load_game_data()（同一份实现、同一套查找顺序）。
bool loadGameData(std::string* err) {
    QString qerr;
    if (sgs_load_game_data(QString(), &qerr)) return true;
    *err = qerr.toStdString();
    return false;
}

// —— 剧本模式（方案书 12.3 / 12.6 A7）：按 action 步骤驱动单客户端 ——
//   ★不启用 RoomFlowDriver：登录/建 PVE 会话/等开局/自动打完整局全部由本类推进；
//     mode/expect_players 取剧本 JSON（CLI 的 --room-role/--expect-players 不参与）。
//   ★支持 12.6 smoke.json 的六种 action：
//     connect / login / pve_create / wait_game_start /
//     auto_play_until_game_over / assert_game_over
//   ★另增第七种 wait_ms（S10 第 2 章 V2-5 人工项专用）：保持连接、不作答、
//     不启动 AutoPlayDriver 地等待 ms 毫秒，用于观察服务端 0x1110 AskTimeoutPush。
//     期间 onAsk 只 stash 不应答；到点后继续下一步（最后一步则正常 script_done）。
//   ★S10 第 6 章另增 wait_banner：等服务端 cron 下发的 0x1023 定时横幅，
//     收到后打印 `banner seq=... text=...` 事实行（客户端不会启动即补发）。
//   另保留旧的"直接应答 Ask"步骤（无 action 字段的 {ask_type,indices,...}）。
class ScriptDriver : public QObject {
public:
    ScriptDriver(GameClient* c, AutoPlayDriver* ap, const QJsonObject& script,
                 int timeoutSec, QObject* parent)
        : QObject(parent), client_(c), autoPlay_(ap), steps_(script.value("steps").toArray()),
          timeoutMs_(qMax(1, timeoutSec) * 1000) {
        for (const QJsonValue& v : steps_) {
            if (v.toObject().value("action").toString() == QStringLiteral("connect")) {
                hasConnectStep_ = true;
                break;
            }
        }
        mode_ = script.value("mode").toString();
        if (!mode_.isEmpty()) client_->setModeId(mode_);
        expectPlayers_ = script.value("expect_players").toInt(5);
        // ★0 = 不指定，由服务端按 mode 配置取默认（PVE 配置区间为 [15,90] 秒）
        playTimeSec_  = script.value("play_time_sec").toInt(0);
        connect(client_, &GameClient::askReceived, this, [this](const QVariant& a) { onAsk(a); });
        connect(client_, &GameClient::gameOver, this, [this](const QVariant& o) {
            gameOverSeen_ = true;
            gameOverResult_ = o;
        });
        connect(autoPlay_, &AutoPlayDriver::maxRoundsExceeded, this, [this](int r) {
            slog("max_rounds_exceeded rounds=%d\n", r);
            finish(2, QStringLiteral("max-rounds exceeded"));
        });
        // ---- S10 第 6 章：房间类证据通道（M6-* 手动项自动化的判据来源）----
        //   一律以 slog 落"可 grep 的事实行"，不参与业务判断；QML/业务逻辑零改动。
        connect(client_, &GameClient::roomEvent, this, [this](int evt) {
            slog("room_event evt=%d room_id=%llu\n", evt,
                 static_cast<unsigned long long>(client_->roomId()));
        });
        connect(client_, &GameClient::roomDismissed, this, [this]() {
            slog("room_dismissed room_id=%llu\n",
                 static_cast<unsigned long long>(client_->roomId()));
        });
        connect(client_, &GameClient::askLeaveReceived, this, [this](int seat, bool autoAction) {
            slog("ask_leave seat=%d auto=%d\n", seat, autoAction ? 1 : 0);
        });
        connect(client_, &GameClient::kickSuggestReceived, this, [this](int seat, bool autoAction) {
            slog("kick_suggest seat=%d auto=%d\n", seat, autoAction ? 1 : 0);
        });
        // ★S-14 / C-12：倒计时广播的双端同步（M6-7）就靠这条行的时间戳比对
        connect(client_, &GameClient::roomTimerReceived, this, [this](const QVariantMap& t) {
            slog("room_timer kind=%s seat=%d remaining_ms=%lld total_ms=%lld action=%s\n",
                 qPrintable(t.value(QStringLiteral("kind")).toString()),
                 t.value(QStringLiteral("seat")).toInt(),
                 static_cast<long long>(t.value(QStringLiteral("remainingMs")).toLongLong()),
                 static_cast<long long>(t.value(QStringLiteral("totalMs")).toLongLong()),
                 qPrintable(t.value(QStringLiteral("action")).toString()));
        });
        connect(client_, &GameClient::roomConfigUpdated, this,
                [this](bool ok, int code, const QString& reason) {
            slog("room_config_updated ok=%d code=%d reason=%s\n",
                 ok ? 1 : 0, code, qPrintable(reason));
        });
        // ★0x1023：服务端定时横幅（与 0x1020 公告列表是两套机制）。
        //   收到即打印事实行，供 `wait_banner` 剧本步骤与验收脚本 grep。
        connect(client_, &GameClient::bannerChanged, this, [this]() {
            slog("banner seq=%d repeat=%d speed=%d text=%s\n",
                 client_->bannerSeq(), client_->bannerRepeat(), client_->bannerSpeed(),
                 qPrintable(client_->bannerText()));
        });
        connect(client_, &GameClient::playerKicked, this,
                [this](bool ok, int code, const QString& reason) {
            slog("player_kicked ok=%d code=%d reason=%s\n", ok ? 1 : 0, code, qPrintable(reason));
        });
    }

    bool hasConnectStep() const { return hasConnectStep_; }
    std::function<void(int, const QString&)> onDone;

    void start() {
        slog("script_start mode=%s expect_players=%d steps=%d\n",
             qPrintable(mode_), expectPlayers_, int(steps_.size()));
        runStep(0);
    }

private:
    void finish(int rc, const QString& why) {
        if (done_) return;
        done_ = true;
        if (timer_ != nullptr) { timer_->stop(); }
        slog("script_%s rc=%d %s\n", rc == 0 ? "done" : "failed", rc, qPrintable(why));
        if (onDone) onDone(rc, why);
    }

    void armTimeout(const QString& what) {
        if (timer_ != nullptr) { timer_->stop(); timer_->deleteLater(); }
        timer_ = new QTimer(this);
        timer_->setSingleShot(true);
        connect(timer_, &QTimer::timeout, this, [this, what]() {
            finish(4, what + QStringLiteral(" timeout"));
        });
        timer_->start(timeoutMs_);
    }

    // 通用「等一条信号再走下一步」：省掉每个 action 重复的 armTimeout + 一次性连接。
    // sub 负责建连接并发请求；拿到信号后调用 next()。fired 保证只推进一次。
    void waitUntil(int i, std::function<void(std::function<void()>)> sub) {
        auto fired = std::make_shared<bool>(false);
        std::function<void()> next = [this, i, fired]() {
            if (*fired) return;
            *fired = true;
            if (timer_ != nullptr) timer_->stop();
            runStep(i + 1);
        };
        sub(next);
    }

    void dumpRoom(const char* tag) {
        const QVariantMap info = client_->roomInfo();
        slog("%s room_id=%llu mode=%s seat_count=%d max_players=%d play_time=%d "
             "allow_chat=%d allow_spectate=%d locked=%d owner_seat=%d is_same_ip=%d "
             "has_hero_packs=%d has_card_packs=%d players=%d all_ready=%d is_owner=%d my_seat=%d\n",
             tag,
             static_cast<unsigned long long>(client_->roomId()),
             qPrintable(info.value(QStringLiteral("mode_id")).toString()),
             info.value(QStringLiteral("seat_count")).toInt(),
             info.value(QStringLiteral("max_players")).toInt(),
             info.value(QStringLiteral("play_time_sec")).toInt(),
             info.value(QStringLiteral("allow_chat")).toBool() ? 1 : 0,
             info.value(QStringLiteral("allow_spectate")).toBool() ? 1 : 0,
             info.value(QStringLiteral("locked")).toBool() ? 1 : 0,
             info.value(QStringLiteral("owner_seat")).toInt(),
             info.value(QStringLiteral("is_same_ip")).toBool() ? 1 : 0,
             info.contains(QStringLiteral("hero_packs")) ? 1 : 0,
             info.contains(QStringLiteral("card_packs")) ? 1 : 0,
             client_->playerCount(),
             client_->allReady() ? 1 : 0,
             client_->isOwner() ? 1 : 0,
             client_->mySeat());
        // 座位逐行：昵称 / 就绪 / 同 IP / 剩余毫秒（C-09 / C-12 的判据来源）
        for (int s = 0; s < client_->playerCount() + 8; ++s) {
            const QVariantMap p = client_->players()->playerAt(s);
            if (p.isEmpty()) continue;
            slog("%s seat=%d player_id=%lld nick=%s ready=%d same_ip=%s remaining_ms=%lld\n",
                 tag, s,
                 static_cast<long long>(p.value(QStringLiteral("playerId")).toLongLong()),
                 qPrintable(p.value(QStringLiteral("nickname")).toString()),
                 p.value(QStringLiteral("ready")).toBool() ? 1 : 0,
                 qPrintable(p.value(QStringLiteral("sameIpWith")).toString()),
                 static_cast<long long>(p.value(QStringLiteral("remainingMs")).toLongLong()));
        }
    }

    void runStep(int i) {
        idx_ = i;
        if (i >= steps_.size()) { finish(0, QStringLiteral("script complete")); return; }
        const QJsonObject s = steps_.at(i).toObject();
        if (!s.contains(QStringLiteral("action"))) {
            // 旧式应答步骤：等到下一条 Ask 再消费
            if (!stashedAsk_.isNull()) {
                answerAskStep(s);
                stashedAsk_ = QVariant();
                runStep(i + 1);
            }
            return;
        }
        const QString action = s.value(QStringLiteral("action")).toString();
        if (action == QStringLiteral("connect")) {
            const QString host = s.value(QStringLiteral("host")).toString(QStringLiteral("127.0.0.1"));
            const quint16 port = quint16(s.value(QStringLiteral("port")).toInt(7777));
            const QString transport = s.value(QStringLiteral("transport")).toString(QStringLiteral("tcp"));
            const quint16 wsPort = quint16(s.value(QStringLiteral("ws_port")).toInt(0));
            armTimeout(action);
            auto conn = std::make_shared<QMetaObject::Connection>();
            *conn = connect(client_, &GameClient::connectedChanged, this,
                            [this, conn, i](bool ok) {
                QObject::disconnect(*conn);
                if (!ok) { finish(1, QStringLiteral("connect failed")); return; }
                if (timer_ != nullptr) timer_->stop();
                runStep(i + 1);
            });
            client_->connectToServer(host, port, QString(), wsPort, transport);
        } else if (action == QStringLiteral("login")) {
            const QString user = s.value(QStringLiteral("user")).toString();
            const QString pwd  = s.value(QStringLiteral("password")).toString();
            const bool autoReg = s.value(QStringLiteral("auto_register")).toBool(false);
            armTimeout(action);
            auto conn = std::make_shared<QMetaObject::Connection>();
            *conn = connect(client_, &GameClient::loggedInChanged, this,
                            [this, conn, i](bool ok) {
                QObject::disconnect(*conn);
                if (!ok) { finish(1, QStringLiteral("login failed")); return; }
                if (timer_ != nullptr) timer_->stop();
                runStep(i + 1);
            });
            if (autoReg) client_->loginOrRegister(user, pwd);
            else         client_->login(user, pwd);
        } else if (action == QStringLiteral("wait_banner")) {
            // ★0x1023：等服务端 cron 命中的定时横幅。客户端**不会**在启动时
            //   自行补发横幅，所以这一步只能等到服务端真正广播的那一刻。
            if (!client_->bannerText().isEmpty()) { runStep(i + 1); return; }
            armTimeout(action);
            auto conn = std::make_shared<QMetaObject::Connection>();
            *conn = connect(client_, &GameClient::bannerChanged, this,
                            [this, conn, i]() {
                if (client_->bannerText().isEmpty()) return;
                QObject::disconnect(*conn);
                if (timer_ != nullptr) timer_->stop();
                runStep(i + 1);
            });
        } else if (action == QStringLiteral("pve_create")) {
            const int seats = s.value(QStringLiteral("seat_count")).toInt(expectPlayers_);
            const int pts   = s.value(QStringLiteral("play_time_sec")).toInt(playTimeSec_);
            const quint64 seed = s.value(QStringLiteral("dbg_seed")).toVariant().toULongLong();
            const QString hero = s.value(QStringLiteral("dbg_hero")).toString();
            const int heroSeat = s.contains(QStringLiteral("dbg_seat"))
                                     ? s.value(QStringLiteral("dbg_seat")).toInt() : -1;
            // ★S-16（V7-6 / V7-7）：扩展字段全部可选，逗号分隔。
            //   出现任一扩展键就改走 createPveSessionWithConfig（C-13 新契约），
            //   否则仍走旧签名 —— 两条路都必须在同一个剧本入口下可复现。
            auto splitList = [](const QVariant& v) {
                QVariantList out;
                const QStringList parts = v.toString().split(QLatin1Char(','),
                                                             Qt::SkipEmptyParts);
                for (const QString& t : parts) {
                    const QString trimmed = t.trimmed();
                    if (!trimmed.isEmpty()) out << trimmed;
                }
                return out;
            };
            const bool hasExt = s.contains(QStringLiteral("hero_packs"))
                             || s.contains(QStringLiteral("card_packs"))
                             || s.contains(QStringLiteral("banned_heroes"))
                             || s.contains(QStringLiteral("preferred_hero"));
            if (hasExt) {
                QVariantMap cfg;
                cfg[QStringLiteral("seatCount")]     = seats;
                cfg[QStringLiteral("playTimeSec")]   = pts;
                cfg[QStringLiteral("heroPacks")]     = splitList(s.value(QStringLiteral("hero_packs")));
                cfg[QStringLiteral("cardPacks")]     = splitList(s.value(QStringLiteral("card_packs")));
                cfg[QStringLiteral("bannedHeroes")]  = splitList(s.value(QStringLiteral("banned_heroes")));
                cfg[QStringLiteral("preferredHero")] = s.value(QStringLiteral("preferred_hero")).toString();
                slog("pve_create_with_config seats=%d time=%d hero_packs=%s banned=%s preferred=%s\n",
                     seats, pts,
                     qPrintable(s.value(QStringLiteral("hero_packs")).toString()),
                     qPrintable(s.value(QStringLiteral("banned_heroes")).toString()),
                     qPrintable(cfg.value(QStringLiteral("preferredHero")).toString()));
                client_->createPveSessionWithConfig(cfg);
            } else {
                client_->createPveSession(seats, pts, seed, hero, heroSeat);
            }
            runStep(i + 1);
        } else if (action == QStringLiteral("wait_game_start")) {
            if (client_->inGame()) { runStep(i + 1); return; }
            armTimeout(action);
            auto conn = std::make_shared<QMetaObject::Connection>();
            *conn = connect(client_, &GameClient::gameStateChanged, this,
                            [this, conn, i]() {
                if (!client_->inGame()) return;
                QObject::disconnect(*conn);
                if (timer_ != nullptr) timer_->stop();
                runStep(i + 1);
            });
        } else if (action == QStringLiteral("auto_play_until_game_over")) {
            if (gameOverSeen_) { runStep(i + 1); return; }
            autoPlay_->setMaxRounds(s.value(QStringLiteral("max_rounds")).toInt(200));
            armTimeout(action);
            auto conn = std::make_shared<QMetaObject::Connection>();
            *conn = connect(client_, &GameClient::gameOver, this,
                            [this, conn, i](const QVariant&) {
                QObject::disconnect(*conn);
                if (timer_ != nullptr) timer_->stop();
                runStep(i + 1);
            });
            autoPlay_->start(s.value(QStringLiteral("seed")).toVariant().toULongLong());
        } else if (action == QStringLiteral("wait_ms")) {
            // ★V2-5：故意不作答、不启动 AutoPlayDriver，保持连接等服务端 Ask 超时。
            //   与 armTimeout() 不同：到点后**继续剧本**，而不是判超时失败退出，
            //   否则进程会在 timeout_ms 到期前 std::exit()，永远收不到 0x1110。
            const int ms = qBound(1, s.value(QStringLiteral("ms")).toInt(1000), 600000);
            slog("wait_ms begin=%d\n", ms);
            if (timer_ != nullptr) { timer_->stop(); timer_->deleteLater(); }
            timer_ = new QTimer(this);
            timer_->setSingleShot(true);
            connect(timer_, &QTimer::timeout, this, [this, i]() {
                slog("wait_ms elapsed\n");
                runStep(i + 1);
            });
            timer_->start(ms);
        } else if (action == QStringLiteral("assert_game_over")) {
            const QString want = s.value(QStringLiteral("expected_winner_side"))
                                     .toString(QStringLiteral("any"));
            if (!gameOverSeen_) {
                finish(1, QStringLiteral("assert_game_over: no GameOverPush received"));
                return;
            }
            if (want != QStringLiteral("any")) {
                const int got = gameOverResult_.toMap()
                                    .value(QStringLiteral("winner_side")).toInt();
                bool ok = false;
                const int w = want.toInt(&ok);
                if (!ok || got != w) {
                    finish(1, QStringLiteral("assert_game_over: winner_side=%1 want=%2")
                                  .arg(got).arg(want));
                    return;
                }
            }
            finish(0, QStringLiteral("assert_game_over ok"));

        // ================= S10 第 6 章：房间类 action（M6-* 手动项自动化） =================
        //   ★这些 action 只调用 GameClient 已有的 Q_INVOKABLE，不新增契约、不改协议；
        //     判据一律走 slog 事实行，由 tests/ 下的脚本 grep 断言。
        } else if (action == QStringLiteral("get_modes")) {
            armTimeout(action);
            waitUntil(i, [this](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::modeInfoReceived, this,
                             [this, c, next](bool ok, int code, const QVariantList& modes) {
                    QObject::disconnect(*c);
                    slog("modes ok=%d code=%d count=%d\n", ok ? 1 : 0, code, int(modes.size()));
                    for (const QVariant& v : modes) {
                        const QVariantMap m = v.toMap();
                        slog("mode id=%s name=%s min=%d max=%d\n",
                             qPrintable(m.value(QStringLiteral("mode_id")).toString()),
                             qPrintable(m.value(QStringLiteral("display_name")).toString()),
                             m.value(QStringLiteral("min_seats")).toInt(),
                             m.value(QStringLiteral("max_seats")).toInt());
                    }
                    if (!ok) { finish(1, QStringLiteral("get_modes failed")); return; }
                    next();
                });
                client_->getModeInfo();
            });
        } else if (action == QStringLiteral("room_list")) {
            armTimeout(action);
            waitUntil(i, [this](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::roomListReceived, this,
                             [this, c, next](const QVariantList& rooms) {
                    QObject::disconnect(*c);
                    slog("room_list count=%d\n", int(rooms.size()));
                    for (const QVariant& v : rooms) {
                        const QVariantMap r = v.toMap();
                        slog("room_row id=%lld state=%d encrypted=%d locked=%d "
                             "cur=%d max=%d label=%s category=%s\n",
                             static_cast<long long>(r.value(QStringLiteral("room_id")).toLongLong()),
                             r.value(QStringLiteral("state")).toInt(),
                             r.value(QStringLiteral("encrypted")).toBool() ? 1 : 0,
                             r.value(QStringLiteral("locked")).toBool() ? 1 : 0,
                             r.value(QStringLiteral("current_players")).toInt(),
                             r.value(QStringLiteral("max_players")).toInt(),
                             qPrintable(r.value(QStringLiteral("label")).toString()),
                             qPrintable(r.value(QStringLiteral("category")).toString()));
                    }
                    next();
                });
                client_->refreshRoomList();
            });
        } else if (action == QStringLiteral("room_join_expect")) {
            // 预期失败：错误码匹配才算通过（M6-3 的 WrongPassword / PasswordTooLong）
            const quint64 rid = quint64(s.value(QStringLiteral("room_id"))
                                            .toVariant().toULongLong());
            const QString pwd = s.value(QStringLiteral("password")).toString();
            const int want = s.value(QStringLiteral("code")).toInt();
            slog("room_join_expect_req room_id=%llu password_len=%d want=%d\n",
                 static_cast<unsigned long long>(rid), int(pwd.size()), want);
            armTimeout(action);
            waitUntil(i, [this, rid, pwd, want](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::errorOccurred, this,
                             [this, c, next, want](int code, QString msg) {
                    QObject::disconnect(*c);
                    slog("room_join_expect got=%d want=%d msg=%s\n",
                         code, want, qPrintable(msg));
                    if (code != want) {
                        finish(1, QStringLiteral("room_join_expect: got %1 want %2")
                                      .arg(code).arg(want));
                        return;
                    }
                    next();
                });
                client_->joinRoom(rid, pwd);
            });
        } else if (action == QStringLiteral("quick_join_expect")) {
            const QString cat = s.value(QStringLiteral("category"))
                                    .toString(QStringLiteral("sanguosha_identity"));
            const int want = s.value(QStringLiteral("code")).toInt(2001);
            slog("quick_join_expect_req category=%s want=%d\n", qPrintable(cat), want);
            armTimeout(action);
            waitUntil(i, [this, cat, want](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::errorOccurred, this,
                             [this, c, next, want](int code, QString msg) {
                    QObject::disconnect(*c);
                    slog("quick_join_expect got=%d want=%d msg=%s\n",
                         code, want, qPrintable(msg));
                    if (code != want) {
                        finish(1, QStringLiteral("quick_join_expect: got %1 want %2")
                                      .arg(code).arg(want));
                        return;
                    }
                    next();
                });
                client_->quickJoin(cat);
            });
        } else if (action == QStringLiteral("room_create")) {
            const QString mid = s.value(QStringLiteral("mode_id"))
                                    .toString(mode_.isEmpty() ? QStringLiteral("identity_normal") : mode_);
            const int seats = s.value(QStringLiteral("seat_count")).toInt(expectPlayers_);
            const int pts = s.value(QStringLiteral("play_time_sec"))
                                .toInt(playTimeSec_ > 0 ? playTimeSec_ : 30);
            QString label = s.value(QStringLiteral("label")).toString();
            if (label.isEmpty()) label = QStringLiteral("m6;mode=%1").arg(mid);
            // ★与 GUI（CreateRoomDialog::submit）同一契约：label 必须带 ";mode=<mode_id>"，
            //   否则插件 on_before_room_create 的 ② 会拒绝建房并回 3。
            if (!label.contains(QStringLiteral(";mode=")))
                label += QStringLiteral(";mode=%1").arg(mid);
            QVariantMap cfg;
            cfg[QStringLiteral("category")] =
                s.value(QStringLiteral("category")).toString(QStringLiteral("sanguosha_identity"));
            cfg[QStringLiteral("maxPlayers")]     = seats;
            cfg[QStringLiteral("mode_id")]        = mid;
            cfg[QStringLiteral("label")]          = label;
            cfg[QStringLiteral("play_time_sec")]  = pts;
            cfg[QStringLiteral("allow_chat")]     = s.value(QStringLiteral("allow_chat")).toBool(true);
            cfg[QStringLiteral("allow_spectate")] = s.value(QStringLiteral("allow_spectate")).toBool(false);
            cfg[QStringLiteral("encrypted")]      = s.value(QStringLiteral("encrypted")).toBool(false);
            cfg[QStringLiteral("password")]       = s.value(QStringLiteral("password")).toString();
            client_->setModeId(mid);
            slog("room_create_req seats=%d play_time=%d encrypted=%d allow_chat=%d "
                 "allow_spectate=%d label=%s password_len=%d\n",
                 seats, pts, cfg.value(QStringLiteral("encrypted")).toBool() ? 1 : 0,
                 cfg.value(QStringLiteral("allow_chat")).toBool() ? 1 : 0,
                 cfg.value(QStringLiteral("allow_spectate")).toBool() ? 1 : 0,
                 qPrintable(label), int(cfg.value(QStringLiteral("password")).toString().size()));
            armTimeout(action);
            waitUntil(i, [this, cfg](std::function<void()> next) {
                auto c1 = std::make_shared<QMetaObject::Connection>();
                auto c2 = std::make_shared<QMetaObject::Connection>();
                *c1 = connect(client_, &GameClient::roomStateChanged, this, [this, c1, c2, next]() {
                    if (!client_->inRoom()) return;
                    QObject::disconnect(*c1);
                    QObject::disconnect(*c2);
                    slog("room_create_ok room_id=%llu owner=%d\n",
                         static_cast<unsigned long long>(client_->roomId()),
                         client_->isOwner() ? 1 : 0);
                    next();
                });
                *c2 = connect(client_, &GameClient::errorOccurred, this,
                              [this, c1, c2](int code, QString msg) {
                    QObject::disconnect(*c1);
                    QObject::disconnect(*c2);
                    slog("room_create_fail code=%d msg=%s\n", code, qPrintable(msg));
                    finish(1, QStringLiteral("room_create failed: %1").arg(code));
                });
                client_->createRoom(cfg);
            });
        } else if (action == QStringLiteral("room_create_expect")) {
            // 预期建房被拒（如 play_time_sec=91 → 10002），错误码匹配才算通过
            const QString mid = s.value(QStringLiteral("mode_id"))
                                    .toString(mode_.isEmpty() ? QStringLiteral("identity_normal") : mode_);
            const int seats = s.value(QStringLiteral("seat_count")).toInt(expectPlayers_);
            const int pts = s.value(QStringLiteral("play_time_sec"))
                                .toInt(playTimeSec_ > 0 ? playTimeSec_ : 30);
            const int want = s.value(QStringLiteral("code")).toInt();
            QString label = s.value(QStringLiteral("label")).toString();
            if (label.isEmpty()) label = QStringLiteral("m6;mode=%1").arg(mid);
            if (!label.contains(QStringLiteral(";mode=")))
                label += QStringLiteral(";mode=%1").arg(mid);
            QVariantMap cfg;
            cfg[QStringLiteral("category")] = s.value(QStringLiteral("category"))
                                                  .toString(QStringLiteral("sanguosha_identity"));
            cfg[QStringLiteral("maxPlayers")]     = seats;
            cfg[QStringLiteral("mode_id")]        = mid;
            cfg[QStringLiteral("label")]          = label;
            cfg[QStringLiteral("play_time_sec")]  = pts;
            cfg[QStringLiteral("allow_chat")]     = s.value(QStringLiteral("allow_chat")).toBool(true);
            cfg[QStringLiteral("allow_spectate")] = s.value(QStringLiteral("allow_spectate")).toBool(false);
            cfg[QStringLiteral("encrypted")]      = s.value(QStringLiteral("encrypted")).toBool(false);
            cfg[QStringLiteral("password")]       = s.value(QStringLiteral("password")).toString();
            client_->setModeId(mid);
            slog("room_create_expect_req seats=%d play_time=%d want=%d\n", seats, pts, want);
            armTimeout(action);
            waitUntil(i, [this, cfg, want](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::errorOccurred, this,
                             [this, c, next, want](int code, QString msg) {
                    QObject::disconnect(*c);
                    slog("room_create_expect got=%d want=%d msg=%s\n",
                         code, want, qPrintable(msg));
                    if (code != want) {
                        finish(1, QStringLiteral("room_create_expect: got %1 want %2")
                                      .arg(code).arg(want));
                        return;
                    }
                    next();
                });
                client_->createRoom(cfg);
            });
        } else if (action == QStringLiteral("room_join")) {
            const quint64 rid = quint64(s.value(QStringLiteral("room_id"))
                                            .toVariant().toULongLong());
            const QString pwd = s.value(QStringLiteral("password")).toString();
            slog("room_join_req room_id=%llu password_len=%d\n",
                 static_cast<unsigned long long>(rid), int(pwd.size()));
            armTimeout(action);
            waitUntil(i, [this, rid, pwd](std::function<void()> next) {
                auto c1 = std::make_shared<QMetaObject::Connection>();
                auto c2 = std::make_shared<QMetaObject::Connection>();
                *c1 = connect(client_, &GameClient::roomStateChanged, this, [this, c1, c2, next]() {
                    if (!client_->inRoom()) return;
                    QObject::disconnect(*c1);
                    QObject::disconnect(*c2);
                    slog("room_join_ok room_id=%llu my_seat=%d\n",
                         static_cast<unsigned long long>(client_->roomId()), client_->mySeat());
                    next();
                });
                *c2 = connect(client_, &GameClient::errorOccurred, this,
                              [this, c1, c2](int code, QString msg) {
                    QObject::disconnect(*c1);
                    QObject::disconnect(*c2);
                    slog("room_join_fail code=%d msg=%s\n", code, qPrintable(msg));
                    finish(1, QStringLiteral("room_join failed: %1").arg(code));
                });
                client_->joinRoom(rid, pwd);
            });
        } else if (action == QStringLiteral("quick_join")) {
            const QString cat = s.value(QStringLiteral("category"))
                                    .toString(QStringLiteral("sanguosha_identity"));
            slog("quick_join_req category=%s\n", qPrintable(cat));
            armTimeout(action);
            waitUntil(i, [this, cat](std::function<void()> next) {
                auto c1 = std::make_shared<QMetaObject::Connection>();
                auto c2 = std::make_shared<QMetaObject::Connection>();
                *c1 = connect(client_, &GameClient::roomStateChanged, this, [this, c1, c2, next]() {
                    if (!client_->inRoom()) return;
                    QObject::disconnect(*c1);
                    QObject::disconnect(*c2);
                    slog("quick_join_ok room_id=%llu\n",
                         static_cast<unsigned long long>(client_->roomId()));
                    next();
                });
                *c2 = connect(client_, &GameClient::errorOccurred, this,
                              [this, c1, c2](int code, QString msg) {
                    QObject::disconnect(*c1);
                    QObject::disconnect(*c2);
                    slog("quick_join_fail code=%d msg=%s\n", code, qPrintable(msg));
                    finish(1, QStringLiteral("quick_join failed: %1").arg(code));
                });
                client_->quickJoin(cat);
            });
        } else if (action == QStringLiteral("room_ready")) {
            const bool ready = s.value(QStringLiteral("ready")).toBool(true);
            armTimeout(action);
            waitUntil(i, [this, ready](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::playersUpdated, this, [this, c, next]() {
                    QObject::disconnect(*c);
                    slog("room_ready_ack ready=%d\n", client_->allReady() ? 1 : 0);
                    next();
                });
                client_->setReady(ready);
            });
        } else if (action == QStringLiteral("room_config")) {
            QVariantMap patch;
            patch[QStringLiteral("seat_count")] = 0;
            if (s.contains(QStringLiteral("play_time_sec")))
                patch[QStringLiteral("play_time_sec")] = s.value(QStringLiteral("play_time_sec")).toInt();
            if (s.contains(QStringLiteral("allow_chat")))
                patch[QStringLiteral("allow_chat")] = s.value(QStringLiteral("allow_chat")).toBool();
            if (s.contains(QStringLiteral("allow_spectate")))
                patch[QStringLiteral("allow_spectate")] = s.value(QStringLiteral("allow_spectate")).toBool();
            armTimeout(action);
            waitUntil(i, [this, patch](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::roomConfigUpdated, this,
                             [this, c, next](bool ok, int code, const QString& reason) {
                    QObject::disconnect(*c);
                    slog("room_config_ack ok=%d code=%d reason=%s play_time=%d allow_chat=%d "
                         "allow_spectate=%d\n",
                         ok ? 1 : 0, code, qPrintable(reason),
                         client_->roomInfo().value(QStringLiteral("play_time_sec")).toInt(),
                         client_->roomInfo().value(QStringLiteral("allow_chat")).toBool() ? 1 : 0,
                         client_->roomInfo().value(QStringLiteral("allow_spectate")).toBool() ? 1 : 0);
                    next();
                });
                client_->updateRoomConfig(patch);
            });
        } else if (action == QStringLiteral("room_query")) {
            const quint64 rid = quint64(s.value(QStringLiteral("room_id"))
                                            .toVariant().toULongLong());
            armTimeout(action);
            waitUntil(i, [this, rid](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::roomQueried, this,
                             [this, c, next](bool ok, int code, const QVariantMap& m) {
                    QObject::disconnect(*c);
                    slog("room_queried ok=%d code=%d state=%d in_game=%d allow_chat=%d "
                         "allow_spectate=%d seats=%d hero_packs=%d card_packs=%d\n",
                         ok ? 1 : 0, code,
                         m.value(QStringLiteral("state")).toInt(),
                         m.value(QStringLiteral("in_game")).toInt(),
                         m.value(QStringLiteral("allow_chat")).toBool() ? 1 : 0,
                         m.value(QStringLiteral("allow_spectate")).toBool() ? 1 : 0,
                         int(m.value(QStringLiteral("seats")).toList().size()),
                         m.contains(QStringLiteral("hero_packs")) ? 1 : 0,
                         m.contains(QStringLiteral("card_packs")) ? 1 : 0);
                    next();
                });
                client_->queryRoom(rid);
            });
        } else if (action == QStringLiteral("room_kick")) {
            const int seat = s.value(QStringLiteral("seat")).toInt(-1);
            slog("room_kick_req seat=%d\n", seat);
            armTimeout(action);
            waitUntil(i, [this, seat](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::playersUpdated, this, [this, c, next]() {
                    QObject::disconnect(*c);
                    slog("room_kick_ack players=%d\n", client_->playerCount());
                    next();
                });
                client_->kickPlayer(seat);
            });
        } else if (action == QStringLiteral("room_kick_expect")) {
            // 预期踢人被拒（自踢 → 2016），错误码匹配才算通过
            const int seat = s.value(QStringLiteral("seat")).toInt(-1);
            const int want = s.value(QStringLiteral("code")).toInt();
            slog("room_kick_expect_req seat=%d want=%d\n", seat, want);
            armTimeout(action);
            waitUntil(i, [this, seat, want](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::errorOccurred, this,
                             [this, c, next, want](int code, QString msg) {
                    QObject::disconnect(*c);
                    slog("room_kick_expect got=%d want=%d msg=%s\n",
                         code, want, qPrintable(msg));
                    if (code != want) {
                        finish(1, QStringLiteral("room_kick_expect: got %1 want %2")
                                      .arg(code).arg(want));
                        return;
                    }
                    next();
                });
                client_->kickPlayer(seat);
            });
        } else if (action == QStringLiteral("room_leave")) {
            armTimeout(action);
            waitUntil(i, [this](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::roomStateChanged, this, [this, c, next]() {
                    if (client_->inRoom()) return;
                    QObject::disconnect(*c);
                    slog("room_leave_ok\n");
                    next();
                });
                client_->leaveRoom();
            });
        } else if (action == QStringLiteral("dump_room")) {
            dumpRoom("room_dump");
            runStep(i + 1);
        } else if (action == QStringLiteral("assert_room")) {
            const QString key = s.value(QStringLiteral("key")).toString();
            const QString want = s.value(QStringLiteral("equals")).toString();
            const QVariantMap info = client_->roomInfo();
            if (!info.contains(key)) {
                finish(1, QStringLiteral("assert_room: key '%1' absent").arg(key));
                return;
            }
            const QString got = info.value(key).toString();
            slog("assert_room key=%s got=%s want=%s\n",
                 qPrintable(key), qPrintable(got), qPrintable(want));
            if (got.compare(want, Qt::CaseInsensitive) != 0) {
                finish(1, QStringLiteral("assert_room: %1=%2 want=%3").arg(key, got, want));
                return;
            }
            runStep(i + 1);
        } else if (action == QStringLiteral("assert_players")) {
            const int want = s.value(QStringLiteral("count")).toInt(-1);
            slog("assert_players got=%d want=%d\n", client_->playerCount(), want);
            if (want >= 0 && client_->playerCount() != want) {
                finish(1, QStringLiteral("assert_players: got %1 want %2")
                              .arg(client_->playerCount()).arg(want));
                return;
            }
            runStep(i + 1);
        } else if (action == QStringLiteral("wait_room_event")) {
            const int want = s.value(QStringLiteral("evt")).toInt(-1);
            armTimeout(action);
            waitUntil(i, [this, want](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::roomEvent, this, [this, c, next, want](int evt) {
                    if (want > 0 && evt != want) return;
                    QObject::disconnect(*c);
                    slog("waited_room_event evt=%d\n", evt);
                    next();
                });
            });
        } else if (action == QStringLiteral("wait_in_room")) {
            armTimeout(action);
            waitUntil(i, [this](std::function<void()> next) {
                auto c = std::make_shared<QMetaObject::Connection>();
                *c = connect(client_, &GameClient::roomStateChanged, this, [this, c, next]() {
                    if (!client_->inRoom()) return;
                    QObject::disconnect(*c);
                    next();
                });
            });
        } else {
            finish(1, QStringLiteral("unknown script action: ") + action);
        }
    }

    void onAsk(const QVariant& ask) {
        // ★4.5.5 红线 2：answerAsk() 应答后会 emit askReceived(空 QVariant) 供
        //   QML 绑定刷新/浮层自动消失。空 ask 不是真提问，绝不能再次应答——
        //   否则向服务端发 AnswerReq 会被拒（10021 answer rejected ask_type=-1）。
        if (!ask.isValid() || ask.isNull()) return;
        const QVariantMap am = ask.toMap();
        if (am.isEmpty() || am.value(QStringLiteral("type")).toInt() < 0) return;
        if (idx_ < 0 || idx_ >= steps_.size()) return;
        const QJsonObject s = steps_.at(idx_).toObject();
        if (s.contains(QStringLiteral("action"))) { stashedAsk_ = ask; return; }
        answerAskStep(s);
        runStep(idx_ + 1);
    }

    void answerAskStep(const QJsonObject& s) {
        QVariantMap ans;
        if (s.contains(QStringLiteral("indices")))
            ans[QStringLiteral("indices")] = s.value(QStringLiteral("indices")).toVariant();
        if (s.contains(QStringLiteral("targets")))
            ans[QStringLiteral("targets")] = s.value(QStringLiteral("targets")).toVariant();
        if (s.contains(QStringLiteral("skill")))
            ans[QStringLiteral("skill")] = s.value(QStringLiteral("skill")).toString();
        client_->answerAsk(ans);
    }

    GameClient*    client_ = nullptr;
    AutoPlayDriver* autoPlay_ = nullptr;
    QJsonArray     steps_;
    QString        mode_;
    int            timeoutMs_ = 120000;
    int            expectPlayers_ = 5;
    int            playTimeSec_ = 0;
    bool           hasConnectStep_ = false;
    int            idx_ = -1;
    bool           done_ = false;
    bool           gameOverSeen_ = false;
    QVariant       gameOverResult_;
    QVariant       stashedAsk_;
    QTimer*        timer_ = nullptr;
};

// —— 回放模式：逐帧重放并比对 state_fp ——
int runReplay(const QString& path, bool step, int speedMs) {
    sgs::replay::SgsrReader rd;
    std::string err;
    if (!rd.open(path.toStdString(), &err)) {
        qCritical("replay open failed: %s", err.c_str());
        slog("replay_open_failed err=%s\n", err.c_str());
        return 1;
    }
    // ★12.5/12.6：三版本（client/core/proto）任一不同即拒绝加载并提示升级。
    //   必须在 CRC 校验之前判定：版本不符时负载语义已不可信，先报升级比报 CRC 可诊断。
    {
        const sgs::replay::Header& hdr = rd.header();
        const std::string curClient = sgs::client_version_min();
        const std::string curCore   = sgs::core_version();
        const std::string curProto  = sgs::protocol_version();
        if (hdr.client_version != curClient ||
            hdr.sgs_core_version != curCore ||
            hdr.protocol_version != curProto) {
            qCritical("replay rejected: version mismatch "
                      "(recording client=%s core=%s proto=%s; current client=%s core=%s proto=%s); "
                      "please upgrade the client",
                      hdr.client_version.c_str(), hdr.sgs_core_version.c_str(),
                      hdr.protocol_version.c_str(), curClient.c_str(), curCore.c_str(),
                      curProto.c_str());
            slog("replay_version_mismatch rec_client=%s rec_core=%s rec_proto=%s "
                 "cur_client=%s cur_core=%s cur_proto=%s\n",
                 hdr.client_version.c_str(), hdr.sgs_core_version.c_str(),
                 hdr.protocol_version.c_str(), curClient.c_str(), curCore.c_str(),
                 curProto.c_str());
            slog("replay_rejected=1\n");
            rd.close();
            return 3;
        }
    }
    if (!rd.verify_crc(&err)) {
        qCritical("replay CRC verify failed: %s", err.c_str());
        slog("replay_crc_failed err=%s\n", err.c_str());
        rd.close();
        return 1;
    }
    slog("replay_file=%s seats=%u lord=%u\n", qPrintable(path),
         unsigned(rd.header().seat_count), unsigned(rd.header().lord_seat));
    sgs::GameState st;
    {
        sgs::GameStartInfo info;
        info.seat_count = rd.header().seat_count;
        info.lord_seat  = rd.header().lord_seat;
        st.apply_start(info);
    }
    sgs::replay::RecordFrame f;
    bool eof = false;
    quint64 total = 0, bad = 0, first_bad = 0;
    while (rd.next_frame(&f, &eof, &err)) {
        const QByteArray p(reinterpret_cast<const char*>(f.payload.data()), int(f.payload.size()));
        if (f.msg_id == 0x1104) {          // GameStartPush：初始化座位/本人手牌/身份
            //   ★必须与线上共用同一份 apply 逻辑：只用 header 的空座位 apply_start
            //   会让 fp 从第一帧起就与录制侧漂移。
            sgs::GameStartInfo info;
            if (!sgs_apply_game_start(p, &st, &info, nullptr, nullptr)) {
                qWarning("replay: bad GameStartPush payload");
            }
        } else if (f.msg_id == 0x110A) {   // SnapshotPush：全量校正
            sgs::SnapshotInfo snap;
            if (!sgs_apply_snapshot(p, &st, &snap, nullptr, nullptr)) {
                qWarning("replay: bad SnapshotPush payload");
            }
        } else if (f.msg_id == 0x110E) {   // EventPush：还原事件
            sgs::GameEvent e;
            if (sgs_decode_event_push(p, &e)) st.apply_event(e);
        } else if (f.msg_id == 0x1108) {   // ★SeatStatePush：座状态变更（非事件）
            //   不入帧/不重放都会导致 fp 从该帧起永久漂移。
            std::vector<sgs::PlayerPublicInfo> pis;
            if (sgs_decode_seat_state_push(p, &pis))
                for (const sgs::PlayerPublicInfo& pi : pis) st.apply_seat_state(pi);
        }
        ++total;
        if (f.state_fp != 0 && st.fingerprint64() != f.state_fp) {
            ++bad;
            if (first_bad == 0) first_bad = total;
        }
        if (step) {
            slog("replay_frame n=%llu msg=0x%04X want_fp=%llu got_fp=%llu\n",
                 static_cast<unsigned long long>(total), f.msg_id,
                 static_cast<unsigned long long>(f.state_fp),
                 static_cast<unsigned long long>(st.fingerprint64()));
        }
        if (speedMs > 0) QThread::msleep(uint32_t(speedMs));
    }
    if (!eof && !err.empty()) { qCritical("replay read error: %s", err.c_str()); rd.close(); return 1; }
    sgs::replay::Footer ft;
    if (!rd.read_footer(&ft, &err)) { qCritical("replay footer failed: %s", err.c_str()); rd.close(); return 1; }
    rd.close();
    // ★空录像不得判成功：0 帧时 mismatch 恒为 0，直接退出 0 就是**假通过**。
    if (total == 0) {
        qCritical("replay: no frames recorded");
        slog("replay frames=0 mismatch=0 empty=1\n");
        return 1;
    }
    slog("replay frames=%llu mismatch=%llu first_bad=%llu winner=%u\n",
         static_cast<unsigned long long>(total), static_cast<unsigned long long>(bad),
         static_cast<unsigned long long>(first_bad), ft.winner_side);
    return bad == 0 ? 0 : 1;
}
}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("sgs_headless"));
    QCoreApplication::setApplicationVersion(QStringLiteral("%1 (core %2 / proto %3)")
        .arg(QString::fromStdString(sgs::client_version_min()),
              QString::fromStdString(sgs::core_version()),
              QString::fromStdString(sgs::protocol_version())));
    QCommandLineParser p;
    p.addHelpOption();
    p.addVersionOption();
    p.addOptions({
        {{"host","H"}, "server host", "host", "127.0.0.1"},
        {{"port","P"}, "server TCP port", "port", "7777"},
        {"ws-host", "websocket host", "host", "127.0.0.1"},
        {"ws-port", "websocket port (default 7778)", "port", "7778"},
        {{"user","u"}, "login user (email)", "user"},
        {{"password","p"}, "login password", "password"},
        {"auto-register", "register the account if login fails"},
        {"register", "register a new account directly (skip first login)"},
        {"transport", "tcp|ws", "transport", "tcp"},
        {"mode", "mode_id (e.g. identity_normal|identity_pve|<new_mode>)", "mode", "identity_pve"},
        {"room-role", "host|guest", "role", "host"},
        {"room-id", "join room id", "id", "0"},
        {"room-label", "room label (default ci;mode=<mode>)", "label"},
        {"expect-players", "expect N players", "N", "5"},
        {"play-time-sec", "per-game play time seconds (0 = no limit)", "sec", "0"},
        {"rounds", "consecutive rounds", "N", "1"},
        {"room-timeout", "wait timeout sec", "sec", "120"},
        // ★200 是"全程不出牌"时代的旧默认：主动出牌后一局询问数可达数千，
        //   过低会把正常对局误判为死循环（exit 2）。保留上限仅作死循环兜底。
        {"max-rounds", "max asks per game (deadloop guard)", "N", "20000"},
        {"room-id-output", "write roomId after first room created", "file"},
        {"auto-play", "auto play with AutoPlayDriver"},
        {"auto-play-seed", "AutoPlayDriver rng seed", "seed", "0"},
        {"script", "answer asks from a JSON script", "file"},
        {"replay", "replay a .sgsr and verify state_fp per frame", "file"},
        {"replay-step", "print each replayed frame"},
        {"replay-speed", "ms sleep between replayed frames", "ms", "0"},
        {"record-dir", "directory to write *.sgsr recordings", "dir"},
        {"json-log", "append structured event log to file", "file"},
        {"debug-tools", "enable 0x120A/0x120C debug channels"},
        // ---- S10 第 5 章联调证据通道（M-3/M-5/M-6 手动项）----
        //   昵称/聊天/公告的收发与失败码走真实服务端，全部以 slog 落证据行。
        {"create-nick", "create nickname after login (real-server nickname tests)", "nick"},
        {"change-nick", "change nickname after login (cooldown/10005 tests)", "nick"},
        {"change-pwd", "change password after login (M-7 token revoke tests), old:new", "old:new"},
        {"chat-world", "send one chat to __world__ after login", "msg"},
        {"chat-room", "send one chat to room:<roomId> after room joined", "msg"},
        // ---- P-2/P-4/S4：指定武将、服务端种子、事件日志、武将全集导出 ----
        //   --hero 可重复：--hero 0:caocao --hero 1:guanyu ...（一批最多 8 个）
        {"hero", "force hero: <seat>:<hero_id> (repeatable, host+PREPARING only)", "seat:hero"},
        //   ★与 --auto-play-seed **完全不同**：本参数管服务端洗牌/判定牌（0x120C），
        //     --auto-play-seed 只管客户端本地 AI 怎么应答。确定性回放两者都要固定。
        {"server-seed", "server RNG seed (0x120C; 0 = clock-derived, not reproducible)", "seed", "0"},
        {"event-log", "append structured JSONL event log (for judgement scripts)", "file"},
        {"dump-heroes", "print all hero ids (one per line) and exit"},
        // ★方案书 5.3：L3 触达清单需要"技能全集"才能做差集，必须由权威源导出，
        //   不得由判定脚本硬编码（武将与技能都会扩充，硬编码必然漏测新增技能）。
        {"dump-skills", "print all hero skill ids (one per line) and exit"},
        // ★P-6：周期主动快照（0x1206）。0=关闭（默认，保持既有行为）
        {"snapshot-interval", "request server snapshot every N sec (0=off)", "sec", "0"},
    });
    p.process(app);   // ★只调用一次 process

    // —— 纯本地：导出武将全集（供批量脚本分批，武将数不硬编码）——
    if (p.isSet("dump-heroes") || p.isSet("dump-skills")) {
        // ★走共享实现：与联机/GUI 同一份查找顺序（G-07）
        std::string dbErr;
        if (!loadGameData(&dbErr)) {
            std::fprintf(stderr, "hero db load failed: %s\n", dbErr.c_str());
            return 1;
        }
    }
    if (p.isSet("dump-heroes")) {
        for (const std::string& h : sgs::all_hero_ids()) std::printf("%s\n", h.c_str());
        std::fflush(stdout);
        return 0;
    }
    // —— 纯本地：导出技能全集（L3 触达清单的"全集"来源，方案书 5.3）——
    //   走 sgs_core 权威 hero_db（而非脚本读 JSON），保证与引擎同一份数据。
    if (p.isSet("dump-skills")) {
        std::vector<std::string> ids;
        for (const std::string& h : sgs::all_hero_ids()) {
            const sgs::HeroDef* hd = sgs::hero_def(h);
            if (hd == nullptr) continue;
            for (const sgs::HeroSkillDef& sd : hd->skills) {
                if (sd.id.empty()) continue;
                bool dup = false;
                for (const std::string& x : ids) { if (x == sd.id) { dup = true; break; } }
                if (!dup) ids.push_back(sd.id);
            }
        }
        for (const std::string& s : ids) std::printf("%s\n", s.c_str());
        std::fflush(stdout);
        return 0;
    }

    const bool useScript = p.isSet("script");
    const bool useAuto   = p.isSet("auto-play");

    // —— 三种运行模式互斥（方案书 12.3）：replay 不联网，auto-play/script 必须联网 ——
    if (p.isSet("replay")) {
        if (useAuto || useScript) {
            qFatal("--replay is mutually exclusive with --auto-play/--script");
        }
        return runReplay(p.value("replay"), p.isSet("replay-step"), p.value("replay-speed").toInt());
    }
    if (useScript && useAuto) {
        qFatal("--script and --auto-play are mutually exclusive");
    }

    const QString mode = p.value("mode");
    const bool isPve   = (mode == QStringLiteral("identity_pve"));
    const int  expect  = p.value("expect-players").toInt();
    const int  playSec = p.value("play-time-sec").toInt();

    // —— CLI 硬校验：**仅对 --auto-play** 生效（方案书 12.3 CLI 澄清）——
    //   ★--script 不启用 RoomFlowDriver，mode/expect_players 写在剧本 JSON 内；
    //     若在脚本模式也强制 --room-role/--expect-players，最小冒烟命令
    //     `--script smoke.json` 会在启动期直接失败。
    if (useAuto) {
        if (isPve && p.value("room-role") != QStringLiteral("host")) {
            qFatal("identity_pve requires --room-role host");
        }
        if (expect < 3 || expect > 8) {
            qFatal("--expect-players must be in [3,8]");
        }
        if (isPve && p.isSet("room-id") && p.value("room-id") != QStringLiteral("0")) {
            qFatal("identity_pve does not accept --room-id");
        }
    }
    if (useScript && p.isSet("rounds")) {
        qWarning("--rounds is ignored in --script mode");
    }

    std::string dataErr;
    if (!loadGameData(&dataErr)) {
        std::fprintf(stderr, "game data load failed: %s\n", dataErr.c_str());
        return 1;
    }
    slog("data_loaded cards=%zu heroes=%zu\n", sgs::card_db_size(), sgs::hero_db_size());

    GameClient client;
    client.setModeId(mode);
    client.setPlayTimeSec(playSec);
    if (p.isSet("room-label"))  client.setRoomLabel(p.value("room-label"));
    if (p.isSet("record-dir"))  client.enableRecording(p.value("record-dir"));
    if (p.isSet("json-log"))    client.setJsonLogPath(p.value("json-log"));
    if (p.isSet("debug-tools")) client.setDebugTools(true);
    if (p.isSet("event-log"))   client.setEventLogPath(p.value("event-log"));

    AutoPlayDriver autoPlay(&client);
    RoomFlowDriver flow;
    flow.setModeId(mode);
    flow.setPlayTimeSec(playSec);
    if (p.isSet("room-label")) flow.setRoomLabel(p.value("room-label"));

    // ---- P-2：解析 --hero <seat>:<hero_id>（可重复）----
    //   ★指定武将必须开 debug-tools：0x120A 仅在 debug_tools=true 时注册，
    //     未注册时服务端只打 WARN 并丢弃，客户端**收不到任何响应**（静默失效）。
    QList<QPair<int, QString>> forcedHeroes;
    for (const QString& spec : p.values("hero")) {
        const int colon = spec.indexOf(QLatin1Char(':'));
        if (colon <= 0) qFatal("--hero expects <seat>:<hero_id>, got: %s", qPrintable(spec));
        bool okSeat = false;
        const int seat = spec.left(colon).toInt(&okSeat);
        if (!okSeat) qFatal("--hero seat must be an integer, got: %s", qPrintable(spec));
        const QString hero = spec.mid(colon + 1).trimmed();
        if (hero.isEmpty()) qFatal("--hero hero_id is empty: %s", qPrintable(spec));
        forcedHeroes.push_back(qMakePair(seat, hero));
    }
    if (!forcedHeroes.isEmpty()) {
        if (!p.isSet("debug-tools")) {
            qFatal("--hero requires --debug-tools (0x120A is registered only then)");
        }
        // ★P-3：交给驱动器，在 PREPARING 期、startGame 之前连发 0x120A
        client.setForcedHeroes(forcedHeroes);
        flow.setForcedHeroes(forcedHeroes);
        for (const QPair<int, QString>& h : forcedHeroes)
            slog("forced_hero seat=%d hero=%s\n", h.first, qPrintable(h.second));
    }
    // ---- P-4：服务端种子（区别于 --auto-play-seed）----
    const quint64 serverSeed = p.value("server-seed").toULongLong();
    if (serverSeed != 0) {
        if (!p.isSet("debug-tools")) {
            qFatal("--server-seed requires --debug-tools (0x120C is registered only then)");
        }
        client.setServerSeed(serverSeed);
        flow.setServerSeed(serverSeed);
        slog("server_seed=%llu\n", static_cast<unsigned long long>(serverSeed));
    }
    // ---- P-6：周期主动快照（0x1206），0=关闭 ----
    {
        bool okInt = false;
        const int snapSec = p.value("snapshot-interval").toInt(&okInt);
        if (!okInt || snapSec < 0) qFatal("--snapshot-interval must be >= 0");
        if (snapSec > 0) {
            // 与 --hero/--server-seed 同理：0x1206 仅在 debug_tools=true 时注册
            if (!p.isSet("debug-tools")) {
                qFatal("--snapshot-interval requires --debug-tools (0x1206 registered only then)");
            }
            flow.setSnapshotInterval(snapSec);
            slog("snapshot_interval=%d\n", snapSec);
        }
    }
    autoPlay.setMaxRounds(p.value("max-rounds").toInt());

    ScriptDriver* script = nullptr;
    if (useScript) {
        QFile sf(p.value("script"));
        if (!sf.open(QIODevice::ReadOnly)) { qFatal("cannot open --script file"); }
        const QJsonDocument d = QJsonDocument::fromJson(sf.readAll());
        sf.close();
        QJsonObject root;
        if (d.isObject())      root = d.object();
        else if (d.isArray())  root.insert(QStringLiteral("steps"), d.array());
        if (root.value(QStringLiteral("steps")).toArray().isEmpty()) {
            qFatal("--script contains no steps");
        }
        // ★parent 设为 &client：随客户端生命周期存活，无需持有裸指针
        script = new ScriptDriver(&client, &autoPlay, root,
                                  p.value("room-timeout").toInt(), &client);
        script->onDone = [](int rc, const QString& why) {
            if (rc != 0) qWarning("script failed: %s", qPrintable(why));
            std::exit(rc);
        };
    }

    // ★进度打印统一注册在**最前面**：Qt 按连接顺序调用，确保 game_over 先落盘
    //   再被 RoomFlowDriver::finished 触发 exit()，不会丢最后一行。
    QObject::connect(&client, &GameClient::connectedChanged, [&](bool ok) {
        slog("connected ok=%d\n", int(ok));
        // ★剧本模式由剧本的 login 步骤控制账号，CLI 账号不参与（避免双重登录）
        if (!ok || useScript) return;
        if (p.isSet("register"))           client.registerAccount(p.value("user"), p.value("password"));
        else if (p.isSet("auto-register")) client.loginOrRegister(p.value("user"), p.value("password"));
        else                               client.login(p.value("user"), p.value("password"));
    });
    QObject::connect(&client, &GameClient::errorOccurred, [](int code, const QString& msg) {
        qWarning("error code=%d msg=%s", code, qPrintable(msg));
        slog("error code=%d msg=%s\n", code, qPrintable(msg));
    });
    QObject::connect(&client, &GameClient::loggedInChanged, [&](bool ok) {
        slog("login ok=%d player_id=%lld\n", int(ok), (long long)client.playerId());
        // ★S10 第 5 章 M-3/M-6：登录成功后按需驱动昵称与世界聊天（真实服务端证据）
        if (!ok || useScript) return;
        if (p.isSet("create-nick")) {
            client.createNickname(p.value("create-nick"));
            slog("create_nick sent name=%s\n", qPrintable(p.value("create-nick")));
        }
        if (p.isSet("change-nick")) {
            client.changeNickname(p.value("change-nick"));
            slog("change_nick sent name=%s\n", qPrintable(p.value("change-nick")));
        }
        // ★M-7 改密吊销 token：old:new 两段式；成功后服务端吊销 token 断连，slog 落证据
        if (p.isSet("change-pwd")) {
            const QString pair = p.value("change-pwd");
            const int sep = pair.indexOf(QLatin1Char(':'));
            if (sep <= 0 || sep >= pair.size() - 1) {
                qFatal("--change-pwd format must be old:new");
            }
            client.changePassword(pair.left(sep), pair.mid(sep + 1));
            slog("change_pwd sent\n");
        }
        if (p.isSet("chat-world")) {
            client.sendChat(QStringLiteral("__world__"), p.value("chat-world"));
            slog("chat_sent channel=__world__\n");
        }
    });
    QObject::connect(&client, &GameClient::pveSessionStarted, [&]() {
        slog("pve_session_started session_id=%llu\n", (unsigned long long)client.sessionId());
    });
    // ★S-16 / V7-6：服务端回显的"实际生效值"。旧服务端不带扩展字段时 echoed=false，
    //   此时**不做任何覆盖**（客户端 pveEcho 为空 map）。判据就在这一行输出上。
    QObject::connect(&client, &GameClient::pveConfigEchoed, [&]() {
        const QVariantMap e = client.pveEcho();
        auto join = [](const QVariant& v) {
            QStringList out;
            const QVariantList l = v.toList();
            for (const QVariant& x : l) out << x.toString();
            return out.join(QLatin1Char(','));
        };
        slog("pve_echo echoed=%d hero_packs=%s card_packs=%s banned=%s preferred=%s\n",
             e.value(QStringLiteral("echoed")).toBool() ? 1 : 0,
             qPrintable(join(e.value(QStringLiteral("heroPacks")))),
             qPrintable(join(e.value(QStringLiteral("cardPacks")))),
             qPrintable(join(e.value(QStringLiteral("bannedHeroes")))),
             qPrintable(e.value(QStringLiteral("preferredHero")).toString()));
    });
    QObject::connect(&client, &GameClient::roomInfoUpdated, [&]() {
        slog("room_info room_id=%llu owner=%d\n",
             (unsigned long long)client.roomId(), int(client.isOwner()));
        // ★M-6：房间频道聊天（权威串 room:<roomId>，C-01 口径）
        static bool roomChatSent = false;
        if (!roomChatSent && !useScript && p.isSet("chat-room") && client.roomId() > 0) {
            roomChatSent = true;
            const QString ch = QStringLiteral("room:%1").arg(
                static_cast<qlonglong>(client.roomId()));
            client.sendChat(ch, p.value("chat-room"));
            slog("chat_sent channel=%s\n", qPrintable(ch));
        }
    });
    QObject::connect(&client, &GameClient::playersUpdated, [&]() {
        slog("players count=%d all_ready=%d\n", client.playerCount(), int(client.allReady()));
    });
    QObject::connect(&client, &GameClient::gameStateChanged, [&]() {
        slog("game_state in_game=%d\n", int(client.inGame()));
    });
    // ★2026-11-24：全员选将完成（GameStart 事件）→ 客户端收口选将浮层，正式开战。
    QObject::connect(&client, &GameClient::heroPickDoneChanged, [&]() {
        slog("hero_pick_done=%d\n", int(client.heroPickDone()));
    });
    QObject::connect(&client, &GameClient::askReceived, [](const QVariant& a) {
        const QVariantMap m = a.toMap();
        slog("ask type=%d seq=%lld\n", m.value(QStringLiteral("type")).toInt(),
             (long long)m.value(QStringLiteral("seq")).toLongLong());
        // ★2026-11-24 官方选将流程：HERO_PICK 的身份 / 主公 / 阶段证据行。
        //   phase=1 主公选将，phase=2 其余玩家选将；lord_hero 非空即「主公已选择」。
        if (m.value(QStringLiteral("type")).toInt() == 17) {
            slog("ask_role self_role=%d lord_seat=%d lord_hero=%s phase=%d\n",
                 m.value(QStringLiteral("self_role"), 255).toInt(),
                 m.value(QStringLiteral("lord_seat"), -1).toInt(),
                 qPrintable(m.value(QStringLiteral("lord_hero_id")).toString()),
                 m.value(QStringLiteral("hero_pick_phase")).toInt());
        }
        // ★S-16 / V7-7：选将询问里的候选池是「禁将 + 点将」唯一可外部观测的落点。
        //   判据：候选池里 **不含** 被禁武将、**含** 点将武将（点将只在主公座位注入）。
        if (m.contains(QStringLiteral("hero_candidates"))) {
            QStringList ids;
            const QVariantList l = m.value(QStringLiteral("hero_candidates")).toList();
            for (const QVariant& x : l) ids << x.toString();
            slog("hero_candidates seat=%d count=%d list=%s\n",
                 m.value(QStringLiteral("seat")).toInt(), int(ids.size()),
                 qPrintable(ids.join(QLatin1Char(','))));
        }
        // ★S10 第 9 章取证（只读诊断，环境变量开启）：AskPush.options 逐项落盘。
        //   这是"9.1 的 card map 到底有没有 nameCn/code"与"转化技/group_id 有没有下发"
        //   在**真实链路上**的唯一可断言证据（Mock 自带这些键，截图无法证伪）。
        if (qEnvironmentVariableIsSet("SGS_LOG_ASK_OPTIONS")) {
            const QVariantList opts = m.value(QStringLiteral("options")).toList();
            for (int i = 0; i < opts.size(); ++i) {
                const QVariantMap o = opts.at(i).toMap();
                const QVariantMap c = o.value(QStringLiteral("card")).toMap();
                slog("ask_opt type=%d i=%d id=%u nameCn=%s suit=%s rank=%s code=%s "
                     "target=%d option_id=%d group=%d skill=%s cardtype=%d cardname=%d suitid=%d rankid=%d\n",
                     m.value(QStringLiteral("type")).toInt(), i,
                     c.value(QStringLiteral("id")).toUInt(),
                     qPrintable(c.value(QStringLiteral("nameCn")).toString()),
                     qPrintable(c.value(QStringLiteral("suitName")).toString()),
                     qPrintable(c.value(QStringLiteral("rankName")).toString()),
                     qPrintable(c.value(QStringLiteral("code")).toString()),
                     o.value(QStringLiteral("target_seat"), -1).toInt(),
                     o.value(QStringLiteral("option_id"), -1).toInt(),
                     o.value(QStringLiteral("group_id")).toInt(),
                     qPrintable(o.value(QStringLiteral("viewas_skill")).toString()),
                     c.value(QStringLiteral("type"), -1).toInt(),
                     c.value(QStringLiteral("name"), -1).toInt(),
                     c.value(QStringLiteral("suit"), -1).toInt(),
                     c.value(QStringLiteral("rank"), -1).toInt());
            }
        }
    });
    // ★S10 第 5 章 M-3/M-5/M-6/M-15 证据通道：昵称失败码 / 公告热加载 / 聊天频道串
    QObject::connect(&client, &GameClient::nicknameCreated,
                     [](bool ok, int code, const QString& nick) {
        slog("nickname_created ok=%d code=%d name=%s\n", int(ok), code, qPrintable(nick));
    });
    QObject::connect(&client, &GameClient::nicknameChanged,
                     [](bool ok, int code, const QString& nick) {
        slog("nickname_changed ok=%d code=%d name=%s\n", int(ok), code, qPrintable(nick));
    });
    // ★M-7 改密回执证据：ok=1 之后服务端吊销 token，随后 connected ok=0
    QObject::connect(&client, &GameClient::passwordChanged,
                     [](bool ok, int code, const QString& msg) {
        slog("password_changed ok=%d code=%d msg=%s\n", int(ok), code, qPrintable(msg));
    });
    QObject::connect(&client, &GameClient::announcementChanged,
                     [](quint32 revision, int enabledCount) {
        slog("announcement_changed revision=%u enabled=%d\n",
             revision, enabledCount);
    });
    QObject::connect(&client, &GameClient::announcementsUpdated, [&client]() {
        slog("announcements_updated count=%d\n", client.announcements().size());
    });
    QObject::connect(&client, &GameClient::chatReceived, [](const QVariant& m) {
        const QVariantMap mm = m.toMap();
        slog("chat_recv channel=%s kind=%d from=%s\n",
             qPrintable(mm.value(QStringLiteral("channel")).toString()),
             mm.value(QStringLiteral("kind")).toInt(),
             qPrintable(mm.value(QStringLiteral("senderName")).toString()));
    });
    QObject::connect(&client, &GameClient::versionMismatch,
                     [](const QString& core, const QString& proto, const QString& cmin) {
        slog("version_mismatch core=%s proto=%s client_min=%s\n",
             qPrintable(core), qPrintable(proto), qPrintable(cmin));
    });
    // ★S10 第 2 章 V2-5 / V2-24 / V2-25 的运行期证据通道：
    //   askTimedOut 证明超时清 currentAsk；askStateReceived 证明每个真人座位都收到
    //   脱敏广播（只含 7 个字段）；本地清条（clearAskState）单独打印为 cleared。
    QObject::connect(&client, &GameClient::askTimedOut, [&client](quint64 seq) {
        // ★V2-5 值级证据：超时后 currentAsk 必须为空，且 askState 必须被清成全零。
        const QVariantMap ask = client.currentAsk().toMap();
        const QVariantMap st  = client.askState();
        slog("ask_timeout seq=%llu currentAsk_empty=%d askState_empty=%d "
             "askState_seq=%lld askState_timeout_ms=%lld\n",
             (unsigned long long)seq, int(ask.isEmpty()), int(st.isEmpty()),
             (long long)st.value(QStringLiteral("askSeq")).toLongLong(),
             (long long)st.value(QStringLiteral("timeoutMs")).toLongLong());
    });
    QObject::connect(&client, &GameClient::askStateReceived, [](const QVariant& s) {
        const QVariantMap m = s.toMap();
        // ★证据可读性：空 map 是**客户端本地清条**（clearAskState()），不是服务端
        //   广播的「全零 AskStatePush」。两者若不分开打印，日志里都会显示成
        //   seq=0 decider=0 ... 的全零行，容易被误判成服务端发了空状态。
        if (m.isEmpty()) {
            slog("ask_state cleared\n");
            return;
        }
        slog("ask_state seq=%lld decider=%d actor=%d ask_type=%d timeout_ms=%lld turn=%d phase=%d\n",
             (long long)m.value(QStringLiteral("askSeq")).toLongLong(),
             m.value(QStringLiteral("deciderSeat")).toInt(),
             m.value(QStringLiteral("actorSeat")).toInt(),
             m.value(QStringLiteral("askType")).toInt(),
             (long long)m.value(QStringLiteral("timeoutMs")).toLongLong(),
             m.value(QStringLiteral("turnSeat")).toInt(),
             m.value(QStringLiteral("phaseId")).toInt());
    });
    // ★E2E-1：技能触发逐条打印 —— "武将技能/卡牌技能是否真的被触发"在黑盒侧的
    //   唯一判据。只判"没报错"等于什么都没测。
    QObject::connect(&client, &GameClient::skillTriggered, [](const QString& s) {
        slog("skill id=%s\n", qPrintable(s));
    });
    QObject::connect(&client, &GameClient::versionMismatch,
                     [](const QString& c, const QString& pr, const QString& mn) {
        slog("version_mismatch core=%s proto=%s min=%s\n",
             qPrintable(c), qPrintable(pr), qPrintable(mn));
    });
    QObject::connect(&client, &GameClient::snapshotFpMismatched,
                     [](quint64 a, quint64 b) {
        slog("fp_mismatch got=%llu want=%llu\n", (unsigned long long)a, (unsigned long long)b);
    });
    QObject::connect(&client, &GameClient::gameOver, [](const QVariant& o) {
        const QVariantMap m = o.toMap();
        slog("game_over winner_side=%d results=%d\n",
             m.value(QStringLiteral("winner_side")).toInt(),
             m.value(QStringLiteral("results")).toList().size());
    });
    QObject::connect(&flow, &RoomFlowDriver::finished, [](int rc) {
        slog("finished rc=%d\n", rc);
    });
    // ★驱动器进度外抛（定位"卡在哪一步"的唯一手段）
    QObject::connect(&flow, &RoomFlowDriver::progress, [](const QString& s) {
        slog("flow %s\n", qPrintable(s));
    });
    if (useAuto) {
        QObject::connect(&autoPlay, &AutoPlayDriver::maxRoundsExceeded, [](int r) {
            qWarning("max-rounds exceeded (%d) -> exit(2)", r);
            slog("max_rounds_exceeded rounds=%d\n", r);
            std::exit(2);   // ★不调 leaveRoom（对局中被拦截判逃跑，照样挂死）
        });
        QObject::connect(&flow, &RoomFlowDriver::finished, [&flow](int rc) {
            slog("finished rc=%d last_error=%s\n", rc, qPrintable(flow.lastError()));
            std::exit(rc);
        });
    }

    // ★必须在 connectToServer **之前**完成接线：
    //   1) flow 的 onGameOver 若挂在 main 的 gameOver 打印之后，才有机会先打印
    //      "[s9] game_over" 再 exit（否则 E2E 永远看不到结束事件）；
    //   2) 若在 loggedInChanged 发射过程中才 start()，新挂的槽不会被本次发射调用
    //      → onLoggedIn 永不触发 → 不建房不开局 → 静默挂死（历史 E2E exit(3) 根因）。
    // ★--script 不启用 RoomFlowDriver（方案书 12.3）：房间/会话流程由剧本步骤驱动。
    if (useAuto) {
        autoPlay.start(p.value("auto-play-seed").toULongLong());
        flow.start(&client,
                   p.value("room-role") == QStringLiteral("guest")
                       ? RoomFlowDriver::Role::Guest : RoomFlowDriver::Role::Host,
                   isPve ? RoomFlowDriver::Mode::Pve : RoomFlowDriver::Mode::Normal,
                   expect, p.value("rounds").toInt(),
                   p.value("room-timeout").toInt(),
                   p.value("room-id").toULongLong(),
                   p.value("room-id-output"));
    }
    if (useScript) {
        script->start();   // 剧本若含 connect 步骤则由剧本发起连接
        if (!script->hasConnectStep()) {
            client.connectToServer(p.value("host"), p.value("port").toUShort(),
                                   QString(),
                                   quint16(p.value("ws-port").toUShort()),
                                   p.value("transport"));
        }
    } else {
        client.connectToServer(p.value("host"), p.value("port").toUShort(),
                               QString(),
                               quint16(p.value("ws-port").toUShort()),
                               p.value("transport"));
    }
    // ★全局兜底看门狗：防止任何阶段永久挂死。
    //   **必须是活动复位型**。--room-timeout 的语义是"每个等待阶段"的超时（方案书 12.3
    //   CLI：WaitJoin/WaitStart/WaitBackPreparing/WaitRecreate 四个独立阶段），
    //   而 --rounds N 的连续对局总时长远超单阶段（8 人普通场 50 局实测 >10 分钟）。
    //   旧实现用一次性 singleShot(room-timeout+30)，等于给整个进程只留 150 秒寿命，
    //   12.6 第 1 条的 50 局长跑必然在正常推进中被 exit(3) 打死（实测第 13 局即挂）。
    //   现在只要对局还在推进（EventPush / Ask / 房间事件 / 驱动器阶段进度）就重新计时，
    //   真挂死（一段时间内一个事件都没有）时仍在 room-timeout+30 秒后 exit(3)。
    QTimer watchdog;
    watchdog.setSingleShot(true);
    const int watchdogMs = (p.value("room-timeout").toInt() + 30) * 1000;
    QObject::connect(&watchdog, &QTimer::timeout, []() {
        qWarning("global watchdog timeout -> exit(3)");
        slog("watchdog_timeout\n");
        std::exit(3);
    });
    const auto kickWatchdog = [&watchdog, watchdogMs]() { watchdog.start(watchdogMs); };
    QObject::connect(&client, &GameClient::eventPushed,     kickWatchdog);
    QObject::connect(&client, &GameClient::askReceived,      kickWatchdog);
    QObject::connect(&client, &GameClient::roomEvent,        kickWatchdog);
    QObject::connect(&client, &GameClient::gameStateChanged, kickWatchdog);
    QObject::connect(&client, &GameClient::connectedChanged, kickWatchdog);
    QObject::connect(&flow,   &RoomFlowDriver::progress,     kickWatchdog);
    kickWatchdog();
    return app.exec();
}
