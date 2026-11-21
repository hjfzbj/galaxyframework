// modules/game/src/game_client_replay.cpp —— 第 12 章 F-49：录像回放（纯本地）
//
// ★设计约束（方案书 12.1–12.3 / 12.5）：
//   ① 回放**不联网、不重新结算、不写录像**：只调用本类既有的私有 apply* 四件套，
//      它们与线上推送走同一份解码/应用逻辑，因此保证「回放画面 == 实时对局画面」。
//   ② 打开顺序固定：打开 → 三版本门禁 → CRC → 读全部帧 → 0 帧判失败。
//      版本不符时负载语义已不可信，必须在 CRC 之前判定（12.5 明文要求）。
//   ③ 每帧比对 state_fp，首个不匹配立即中止并保留 seq/期望/实际。
//   ④ 跳转与顺序播放共用同一条应用路径；回退一律重建 GameState 后从头静默重放，
//      保证 V12-2「跳转后状态与顺序播放一致」。
#include "game_client.h"
#include "game_client_replay_internal.h"
#include "replay/sgsr_format.h"
#include "sgs/event.h"
#include "sgs/version.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace {
constexpr quint16 kMsgGameStart = 0x1104;
constexpr quint16 kMsgSeatState = 0x1108;
constexpr quint16 kMsgSnapshot  = 0x110A;
constexpr quint16 kMsgEvent     = 0x110E;

bool speedAllowed(double s) {
    return s == 0.5 || s == 1.0 || s == 2.0 || s == 4.0 || s == 8.0;
}

// ★V12-2：五档倍速必须**真实**生效。
//   录像里的 recv_ts 间隔可能只有几毫秒，而 QTimer 的实用下限是 16ms（约 60fps）；
//   若直接把间隔钳到 16ms，8× 与 1× 的推进速度会被拉平（实测仅约 1.5×）。
//   行业通行做法：显示刷新封顶 60fps，若单帧应有间隔 < 16ms，则改为
//   「每个 tick 批量推进 N 帧」，N = 16ms / 单帧应有间隔，保证倍速比例成立。
struct ReplayTick {
    int interval_ms = 16;
    int frames = 1;
};

ReplayTick planReplayTick(quint32 a, quint32 b, double speed) {
    if (speed <= 0.0) speed = 1.0;
    const double rawMs = double(b > a ? b - a : 0);
    // ★1× 基准节拍至少 16ms/帧：录像时间戳是按「服务端推送到达」记的，
    //   一局里常有几十帧落在同一毫秒（突发推送），若直接按 recv_ts 播放，
    //   1× 会变成上千帧/秒（实测 612 帧 0.6s 播完），倍速语义完全失真。
    //   大于 16ms 的真实停顿仍然保留，让长思考/断线在回放里可感知。
    const double baseMs = std::max(16.0, rawMs);
    const double perFrameMs = baseMs / speed;
    if (perFrameMs >= 16.0) {
        return { int(qBound(16.0, perFrameMs, 2000.0)), 1 };
    }
    const int frames = int(std::lround(16.0 / std::max(perFrameMs, 0.25)));
    return { 16, qBound(1, frames, 64) };
}
}  // namespace

// ---------------------------------------------------------------- 错误/复位

void GameClient::replaySetError(int code, const QString& msg) {
    replayErrorCode_ = code;
    replayError_ = msg;
    replayPlaying_ = false;
    if (replayTimer_) replayTimer_->stop();
    emit replayErrorChanged();
    emit replayPlaybackChanged();
}

void GameClient::replayEmitStateBurst() {
    // ★静默 seek 期间跳过了逐帧模型重建，这里按最终 state_ 统一刷新一次，
    //   保证跳转后的画面与顺序播放到同一帧完全一致（V12-2）。
    setSelfHand(selfHand_);
    refreshPlayersFromState();
    refreshSelfSeatInfo();
    emit gameStateChanged();
    emit playersUpdated();
    emit selfSeatUpdated();
    emit handCardsUpdated();
    emit turnChanged(turnSeat_);
    emit phaseChanged(phaseId_);
    emit replayFrameChanged();
}

void GameClient::replayResetState() {
    if (!replay_) return;
    // 与 sgs_headless runReplay 一致：先用 Header 建空座位，再由 GameStartPush 覆盖。
    *state_ = sgs::GameState();
    sgs::GameStartInfo info;
    info.seat_count = replay_->header.seat_count;
    info.lord_seat  = replay_->header.lord_seat;
    state_->apply_start(info);

    mySeat_ = -1;
    playerCount_ = 0;
    maxPlayers_ = replay_->header.seat_count;
    lordSeat_ = int(replay_->header.lord_seat);
    turnSeat_ = state_->data_.current_seat;
    phaseId_  = int(state_->data_.current_phase);
    lastStateFp_ = state_->fingerprint64();
    selfHand_.clear();
    currentAsk_.clear();
    askState_.clear();
    playersModel_->clear();
    playersModel_->setSelfSeat(-1);
    playersModel_->setOwnerSeat(-1);
    playersModel_->setLordSeat(-1);
    replayFrameIndex_ = -1;
}

// ---------------------------------------------------------------- 打开/关闭

bool GameClient::openReplay(const QString& path) {
    closeReplay();

    auto sess = std::unique_ptr<ReplaySession>(new ReplaySession());
    std::string err;
    if (!sess->reader.open(path.toStdString(), &err)) {
        replayFile_ = path;
        replayActive_ = false;
        replaySetError(1, QStringLiteral("无法打开录像：%1").arg(QString::fromStdString(err)));
        emit replayStateChanged();
        return false;
    }

    // ★三版本门禁：必须在 CRC 之前（12.5）。
    {
        const sgs::replay::Header& h = sess->reader.header();
        const std::string curClient = sgs::client_version_min();
        const std::string curCore   = sgs::core_version();
        const std::string curProto  = sgs::protocol_version();
        if (h.client_version != curClient ||
            h.sgs_core_version != curCore ||
            h.protocol_version != curProto) {
            sess->reader.close();
            replayFile_ = path;
            replayActive_ = false;
            replaySetError(3, QStringLiteral(
                "录像版本与当前客户端不一致，无法回放，请升级客户端。\n"
                "录像：client=%1 core=%2 proto=%3\n当前：client=%4 core=%5 proto=%6")
                .arg(QString::fromStdString(h.client_version),
                     QString::fromStdString(h.sgs_core_version),
                     QString::fromStdString(h.protocol_version),
                     QString::fromStdString(curClient),
                     QString::fromStdString(curCore),
                     QString::fromStdString(curProto)));
            emit replayStateChanged();
            return false;
        }
        sess->header = h;
    }

    if (!sess->reader.verify_crc(&err)) {
        sess->reader.close();
        replayFile_ = path;
        replayActive_ = false;
        replaySetError(2, QStringLiteral("录像 CRC 校验失败（文件损坏或不完整）：%1")
                              .arg(QString::fromStdString(err)));
        emit replayStateChanged();
        return false;
    }

    sgs::replay::RecordFrame f;
    bool eof = false;
    while (sess->reader.next_frame(&f, &eof, &err)) {
        // 回合索引：EventPush → TurnChangeEvt（12.1「按回合跳转」）
        if (f.msg_id == kMsgEvent) {
            const QByteArray p(reinterpret_cast<const char*>(f.payload.data()),
                               int(f.payload.size()));
            sgs::GameEvent e;
            if (sgs_decode_event_push(p, &e) && e.type == sgs::EventType::TurnChange)
                sess->turnFrames.push_back(int(sess->frames.size()));
        }
        sess->frames.push_back(std::move(f));
        f = sgs::replay::RecordFrame();
    }
    if (!eof && !err.empty()) {
        sess->reader.close();
        replayFile_ = path;
        replayActive_ = false;
        replaySetError(1, QStringLiteral("读取录像帧失败：%1")
                              .arg(QString::fromStdString(err)));
        emit replayStateChanged();
        return false;
    }
    if (!sess->reader.read_footer(&sess->footer, &err)) {
        sess->reader.close();
        replayFile_ = path;
        replayActive_ = false;
        replaySetError(1, QStringLiteral("读取录像尾部失败：%1")
                              .arg(QString::fromStdString(err)));
        emit replayStateChanged();
        return false;
    }
    sess->reader.close();

    // ★0 帧必须判失败：否则 mismatch 恒 0 会被当成"通过"（假通过）。
    if (sess->frames.empty()) {
        replayFile_ = path;
        replayActive_ = false;
        replaySetError(1, QStringLiteral("录像不含任何帧，无法回放（空录像视为损坏）。"));
        emit replayStateChanged();
        return false;
    }

    replay_ = std::move(sess);
    replayFile_ = path;
    replayActive_ = true;
    replayFrameCount_ = int(replay_->frames.size());
    replayFrameIndex_ = -1;
    replayFinished_ = false;
    replayPlaying_ = false;
    replayMismatchCount_ = 0;
    replayFirstBadFrame_ = -1;
    replayError_.clear();
    replayErrorCode_ = 0;
    replaySpeed_ = 1.0;
    replayBatch_ = 1;

    replayTurns_.clear();
    for (std::size_t i = 0; i < replay_->turnFrames.size(); ++i) {
        const int fi = replay_->turnFrames[i];
        QVariantMap t;
        t[QStringLiteral("turn")]  = int(i + 1);
        t[QStringLiteral("frame")] = fi;
        t[QStringLiteral("seq")]   = static_cast<qlonglong>(replay_->frames[fi].seq);
        if (fi < int(replay_->frames.size()) && replay_->frames[fi].msg_id == kMsgEvent) {
            const QByteArray p(reinterpret_cast<const char*>(replay_->frames[fi].payload.data()),
                               int(replay_->frames[fi].payload.size()));
            sgs::GameEvent e;
            if (sgs_decode_event_push(p, &e)) t[QStringLiteral("seat")] = e.seat;
        }
        replayTurns_.push_back(t);
    }

    if (replayTimer_ == nullptr) {
        replayTimer_ = new QTimer(this);
        connect(replayTimer_, &QTimer::timeout, this, &GameClient::replayAdvanceByTimer);
    }

    emit replayStateChanged();
    emit replayErrorChanged();

    // 应用第 0 帧：让回放页一进来就显示开局画面。
    replayResetState();
    if (replayApplyFrame(0, false)) {
        replayFrameIndex_ = 0;
        replayFinished_ = (replayFrameCount_ <= 1);
        replayEmitStateBurst();
    }
    return true;
}

void GameClient::closeReplay() {
    if (replayTimer_) replayTimer_->stop();
    replayPlaying_ = false;
    if (replay_) {
        replay_->reader.close();
        replay_.reset();
    }
    const bool wasActive = replayActive_;
    replayActive_ = false;
    replayFrameCount_ = 0;
    replayFrameIndex_ = -1;
    replayFinished_ = false;
    replayTurns_.clear();
    replayMismatchCount_ = 0;
    replayFirstBadFrame_ = -1;
    replayError_.clear();
    replayErrorCode_ = 0;
    replaySpeed_ = 1.0;
    replayBatch_ = 1;
    if (wasActive) resetRoomState();
    emit replayStateChanged();
    emit replayFrameChanged();
    emit replayPlaybackChanged();
    emit replayErrorChanged();
}

// ---------------------------------------------------------------- 逐帧应用

bool GameClient::replayApplyFrame(int index, bool silent) {
    if (!replayActive_ || !replay_) return false;
    if (index < 0 || index >= int(replay_->frames.size())) return false;

    const sgs::replay::RecordFrame& f = replay_->frames[std::size_t(index)];
    const QByteArray p(reinterpret_cast<const char*>(f.payload.data()), int(f.payload.size()));

    const bool prevSilent = replaySilent_;
    replaySilent_ = prevSilent || silent;

    if (f.msg_id == kMsgGameStart) {
        applyStart(p);
    } else if (f.msg_id == kMsgSnapshot) {
        applySnapshot(p);
    } else if (f.msg_id == kMsgEvent) {
        applyEvent(p);
    } else if (f.msg_id == kMsgSeatState) {
        applySeatState(p);
    }
    // 其它消息（Ask 等）不入帧；录像帧集合由 recordFrame 的白名单决定。

    replaySilent_ = prevSilent;
    lastStateFp_ = state_->fingerprint64();

    if (f.state_fp != 0 && lastStateFp_ != f.state_fp) {
        ++replayMismatchCount_;
        if (replayFirstBadFrame_ < 0) replayFirstBadFrame_ = index;
        replaySetError(1, QStringLiteral(
            "回放帧失配，已中止：frame=%1 seq=%2 期望 fp=%3 实际 fp=%4")
            .arg(index)
            .arg(static_cast<qulonglong>(f.seq))
            .arg(static_cast<qulonglong>(f.state_fp))
            .arg(static_cast<qulonglong>(lastStateFp_)));
        emit replayFrameChanged();
        return false;
    }
    return true;
}

void GameClient::replayApplyRange(int from, int to, bool silent) {
    if (!replayActive_) return;
    from = qMax(0, from);
    to = qMin(to, replayFrameCount_ - 1);
    for (int i = from; i <= to; ++i) {
        if (!replayApplyFrame(i, silent)) break;
        replayFrameIndex_ = i;
    }
}

void GameClient::replayStep(int n) {
    if (!replayActive_ || replayErrorCode_ != 0) return;
    replayPause();
    if (replayFinished_) return;
    const int count = qMax(1, n);
    for (int k = 0; k < count; ++k) {
        const int next = replayFrameIndex_ + 1;
        if (next >= replayFrameCount_) {
            replayFinished_ = true;
            emit replayPlaybackChanged();
            break;
        }
        if (!replayApplyFrame(next, false)) break;
        replayFrameIndex_ = next;
        emit replayFrameChanged();
        if (next + 1 >= replayFrameCount_) {
            replayFinished_ = true;
            emit replayPlaybackChanged();
        }
    }
}

void GameClient::replaySeekFrame(int index) {
    if (!replayActive_ || replayErrorCode_ != 0) return;
    index = qBound(0, index, replayFrameCount_ - 1);
    replayPause();
    if (replayFrameIndex_ < 0 || index < replayFrameIndex_) {
        replayResetState();
        replayApplyRange(0, index, true);
    } else {
        replayApplyRange(replayFrameIndex_ + 1, index, true);
    }
    replayFinished_ = (replayFrameIndex_ >= replayFrameCount_ - 1);
    replayEmitStateBurst();
}

void GameClient::replaySeekTurn(int turnIndex) {
    if (!replayActive_ || replayErrorCode_ != 0) return;
    if (turnIndex < 0 || turnIndex >= replayTurns_.size()) return;
    const QVariantMap t = replayTurns_.at(turnIndex).toMap();
    replaySeekFrame(t.value(QStringLiteral("frame"), 0).toInt());
}

// ---------------------------------------------------------------- 播放控制

void GameClient::replayPlay() {
    if (!replayActive_ || replayErrorCode_ != 0) return;
    if (replayFinished_ || replayFrameIndex_ >= replayFrameCount_ - 1) {
        // 播完后再点播放：从头开始（与主流播放器一致）
        replaySeekFrame(0);
    }
    replayFinished_ = false;
    replayPlaying_ = true;
    if (replayTimer_) {
        ReplayTick plan{16, 1};
        const int next = replayFrameIndex_ + 1;
        if (next < replayFrameCount_) {
            const quint32 a = replay_->frames[std::size_t(replayFrameIndex_)].recv_ts_ms;
            const quint32 b = replay_->frames[std::size_t(next)].recv_ts_ms;
            plan = planReplayTick(a, b, replaySpeed_);
        }
        replayBatch_ = plan.frames;
        replayTimer_->start(plan.interval_ms);
    }
    emit replayPlaybackChanged();
}

void GameClient::replayPause() {
    if (!replayPlaying_) return;
    replayPlaying_ = false;
    if (replayTimer_) replayTimer_->stop();
    emit replayPlaybackChanged();
}

void GameClient::replaySetSpeed(double speed) {
    if (!speedAllowed(speed)) return;
    replaySpeed_ = speed;
    if (replayPlaying_) {
        replayPause();
        replayPlay();
    } else {
        emit replayPlaybackChanged();
    }
}

void GameClient::replayAdvanceByTimer() {
    if (!replayActive_ || !replayPlaying_ || replayErrorCode_ != 0) return;

    // ★按 tick 批量推进：高倍速下单帧间隔 < 16ms，靠缩短定时器无法实现，
    //   改为一个 tick 内推进 plan.frames 帧（V12-2 倍速比例）。
    //   ★批量中的**中间帧一律静默**（只推进 state_），仅本 tick 最后一帧刷新模型/发信号：
    //     逐帧重建模型+广播信号约 10ms/帧，会让 8× 被拖成 1.7×（实测）；
    //     静默后每 tick 只付一次 UI 成本，倍速比例才真实成立。画面仍与逐帧播放一致，
    //     因为模型总是由最终 state_ 统一重建（与 seek 同一路径）。
    const int batch = qMax(1, replayBatch_);
    for (int k = 0; k < batch; ++k) {
        const int next = replayFrameIndex_ + 1;
        if (next >= replayFrameCount_) {
            replayPlaying_ = false;
            replayFinished_ = true;
            if (replayTimer_) replayTimer_->stop();
            emit replayPlaybackChanged();
            return;
        }
        const bool silent = (k + 1 < batch);
        if (!replayApplyFrame(next, silent)) {
            replayPlaying_ = false;
            if (replayTimer_) replayTimer_->stop();
            emit replayPlaybackChanged();
            return;
        }
        replayFrameIndex_ = next;

        if (next + 1 >= replayFrameCount_) {
            emit replayFrameChanged();
            replayPlaying_ = false;
            replayFinished_ = true;
            if (replayTimer_) replayTimer_->stop();
            emit replayPlaybackChanged();
            return;
        }
    }
    emit replayFrameChanged();

    const int cur = replayFrameIndex_;
    const quint32 a = replay_->frames[std::size_t(cur)].recv_ts_ms;
    const quint32 b = replay_->frames[std::size_t(cur + 1)].recv_ts_ms;
    const ReplayTick plan = planReplayTick(a, b, replaySpeed_);
    replayBatch_ = plan.frames;
    if (replayTimer_) replayTimer_->start(plan.interval_ms);
}

// ---------------------------------------------------------------- 导出战报

QString GameClient::exportReplayJson(const QString& outPath) {
    if (!replayActive_ || !replay_) {
        replaySetError(1, QStringLiteral("尚未打开录像，无法导出战报。"));
        return QString();
    }

    QJsonObject root;
    root[QStringLiteral("format")] = QStringLiteral("sgsr");
    root[QStringLiteral("fmt_version")] = int(sgs::replay::kFmtVersion);
    root[QStringLiteral("source")] = replayFile_;

    QJsonObject hdr;
    hdr[QStringLiteral("client_version")] = QString::fromStdString(replay_->header.client_version);
    hdr[QStringLiteral("sgs_core_version")] = QString::fromStdString(replay_->header.sgs_core_version);
    hdr[QStringLiteral("protocol_version")] = QString::fromStdString(replay_->header.protocol_version);
    hdr[QStringLiteral("mode_id")] = QString::fromStdString(replay_->header.mode_id);
    hdr[QStringLiteral("seat_count")] = int(replay_->header.seat_count);
    hdr[QStringLiteral("play_time_sec")] = int(replay_->header.play_time_sec);
    hdr[QStringLiteral("lord_seat")] = int(replay_->header.lord_seat);
    hdr[QStringLiteral("record_start_ts_ms")] =
        static_cast<qlonglong>(replay_->header.record_start_ts_ms);

    QJsonArray players;
    for (const sgs::replay::Header::Player& pl : replay_->header.players) {
        QJsonObject o;
        o[QStringLiteral("seat")] = int(pl.seat);
        o[QStringLiteral("player_id")] = static_cast<qlonglong>(pl.player_id);
        o[QStringLiteral("nickname")] = QString::fromStdString(pl.nickname);
        o[QStringLiteral("is_ai")] = pl.is_ai;
        players.append(o);
    }
    hdr[QStringLiteral("players")] = players;

    QJsonArray heroes;
    for (const std::string& hid : replay_->header.hero_ids)
        heroes.append(QString::fromStdString(hid));
    hdr[QStringLiteral("hero_ids")] = heroes;
    root[QStringLiteral("header")] = hdr;

    QJsonArray turns;
    for (const QVariant& v : replayTurns_) {
        const QVariantMap t = v.toMap();
        QJsonObject o;
        o[QStringLiteral("turn")] = t.value(QStringLiteral("turn")).toInt();
        o[QStringLiteral("frame")] = t.value(QStringLiteral("frame")).toInt();
        o[QStringLiteral("seq")] =
            static_cast<qlonglong>(t.value(QStringLiteral("seq")).toLongLong());
        o[QStringLiteral("seat")] = t.value(QStringLiteral("seat")).toInt();
        turns.append(o);
    }
    root[QStringLiteral("turns")] = turns;

    QJsonArray frames;
    for (const sgs::replay::RecordFrame& f : replay_->frames) {
        QJsonObject o;
        o[QStringLiteral("seq")] = static_cast<qlonglong>(f.seq);
        o[QStringLiteral("msg")] = int(f.msg_id);
        o[QStringLiteral("recv_ts_ms")] = int(f.recv_ts_ms);
        o[QStringLiteral("state_fp")] = QString::number(static_cast<qulonglong>(f.state_fp));
        frames.append(o);
    }
    root[QStringLiteral("frames")] = frames;

    QJsonObject footer;
    footer[QStringLiteral("total_frames")] = int(replay_->footer.total_frames);
    footer[QStringLiteral("winner_side")] = int(replay_->footer.winner_side);
    QJsonArray results;
    for (const sgs::replay::SeatResult& r : replay_->footer.results) {
        QJsonObject o;
        o[QStringLiteral("seat")] = int(r.seat);
        o[QStringLiteral("role")] = int(r.role);
        o[QStringLiteral("score_delta")] = int(r.score_delta);
        o[QStringLiteral("fled")] = r.fled;
        results.append(o);
    }
    footer[QStringLiteral("results")] = results;
    root[QStringLiteral("footer")] = footer;

    QString target = outPath;
    if (target.isEmpty()) {
        const QFileInfo fi(replayFile_);
        target = fi.path() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".json");
    }
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        replaySetError(1, QStringLiteral("无法写入战报：%1").arg(target));
        return QString();
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    out.close();
    return target;
}
