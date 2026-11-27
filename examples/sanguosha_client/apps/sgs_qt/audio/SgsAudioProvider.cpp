#include "SgsAudioProvider.h"

#include "SgsAudioFallback.h"

#include <QAudioDeviceInfo>
#include <QAudioFormat>
#include <QAudioOutput>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMediaContent>
#include <QMediaPlayer>
#include <QSettings>
#include <QUrl>

#include <cmath>
#include <cstdio>

namespace {

QString externalAudioRoot() {
    const QString root = qEnvironmentVariable("SGS_ART_DIR").trimmed();
    if (root.isEmpty()) return QString();
    return QDir(root).filePath(QStringLiteral("audio"));
}

// 随安装分发的音频：<root>/share/sanguosha/audio（总体方案书 2.6.5 安装布局）。
// ★与 SgsThemeStore::installedDir() / SgsArtProvider::installedImagesRoot() 同一条约定：
//   不读安装目录，用户在安装根放音频就永远不生效（3.9.2"外部同结构优先"就落空）。
QString installedAudioRoot() {
    const QString exeDir = QCoreApplication::applicationDirPath();
    if (exeDir.isEmpty()) return QString();
    return QDir(exeDir).filePath(QStringLiteral("../share/sanguosha/audio"));
}

// id → resources/audio 下的相对路径（3.9.2 / 3.9.3 命名规范）
QString relPathOf(const QString& id) {
    if (id.startsWith(QLatin1String("bgm_"))) return QStringLiteral("bgm/%1.ogg").arg(id);
    if (id.startsWith(QLatin1String("skill_")) || id.startsWith(QLatin1String("voice_"))) {
        // skill_<heroId>__<skillId>_<nn> / voice_<heroId>__<clipId>_<nn>
        const int sep = id.indexOf(QLatin1String("__"));
        const QString hero = (sep > 0) ? id.mid(id.indexOf(QLatin1Char('_')) + 1,
                                                sep - id.indexOf(QLatin1Char('_')) - 1)
                                       : QString();
        if (hero.isEmpty()) return QString();
        return QStringLiteral("voice/%1/%2.ogg").arg(hero, id);
    }
    return QStringLiteral("sfx/%1.ogg").arg(id);
}

QUrl toUrl(const QString& path) {
    if (path.startsWith(QLatin1String(":/"))) return QUrl(QStringLiteral("qrc") + path);
    return QUrl::fromLocalFile(path);
}

// SGS_DEBUG=1 时逐次打点（第 10 章 M10-7 取证：事件 → 音频 id → 实际落地档位）。
// 档位：FILE（用户/qrc 文件）/ SYNTH（程序合成）/ SILENT（BGM 合成规则=静默）/
//       NODEV（无输出设备）/ NOFMT（设备不支持格式）/ MUTED（总静音）。
void tracePlay(const QString& id, const QString& tier) {
    static const bool on = qEnvironmentVariableIsSet("SGS_DEBUG");
    if (!on) return;
    std::fprintf(stdout, "audio.play id=%s tier=%s\n", qPrintable(id), qPrintable(tier));
    std::fflush(stdout);
}

}  // namespace

SgsAudioProvider::SgsAudioProvider(QObject* parent) : QObject(parent) {
    initPool(&bgm_, 1);
    initPool(&sfx_, 3);
    initPool(&voice_, 1);
    loadVolumes();
    loadSubtitles();
}

SgsAudioProvider::~SgsAudioProvider() {
    for (QVector<Voice>* pool : {&bgm_, &sfx_, &voice_}) {
        for (Voice& v : *pool) stopVoice(v);
    }
}

void SgsAudioProvider::initPool(QVector<Voice>* pool, int count) {
    pool->reserve(count + 1);  // 只 append 到 count，之后不再改大小（引用稳定）
    for (int i = 0; i < count; ++i) {
        Voice v;
        v.media = new QMediaPlayer(this);
        v.buffer = new QBuffer(this);
        pool->append(v);

        Voice* slot = &(*pool)[i];
        QObject::connect(slot->media, &QMediaPlayer::mediaStatusChanged, this,
                         [this, slot](QMediaPlayer::MediaStatus st) {
            if (st == QMediaPlayer::EndOfMedia) {
                if (slot->loop) {
                    // 3.9.5「BGM 1 路循环」：Qt5 无 setLoops，播完回卷重播
                    slot->media->setPosition(0);
                    slot->media->play();
                } else {
                    slot->busy = false;
                }
            } else if (st == QMediaPlayer::InvalidMedia) {
                // ★用户文件存在但解码器不支持 → 立刻降级到程序合成（3.9.4 第 ③ 层）。
                //   forceSynth=true 是必须的：否则 startIn 又会命中同一个坏文件，造成死循环。
                const QString id = slot->id;
                const qreal vol = slot->volume;
                slot->busy = false;
                slot->media->setMedia(QMediaContent());
                if (!id.isEmpty() && !muteAll_) startIn(*slot, id, vol, true);
            }
        });
    }
}

QString SgsAudioProvider::normaliseGroup(const QString& group) {
    const QString g = group.trimmed().toUpper();
    if (g == QLatin1String("BGM") || g == QLatin1String("MUSIC")) return QStringLiteral("BGM");
    if (g == QLatin1String("VOICE") || g == QLatin1String("SPEECH")) return QStringLiteral("VOICE");
    return QStringLiteral("SFX");
}

qreal SgsAudioProvider::volumeOf(const QString& group) const {
    if (muteAll_) return 0.0;
    if (group == QLatin1String("BGM")) return ducking_ ? volumeBgm_ * 0.30 : volumeBgm_;
    if (group == QLatin1String("VOICE")) return volumeVoice_;
    return volumeSfx_;
}

int SgsAudioProvider::priorityOf(const QString& id) {
    if (id.startsWith(QLatin1String("voice_")) && id.contains(QLatin1String("__death_"))) return 5;
    if (id.startsWith(QLatin1String("skill_"))) return 4;
    if (id.startsWith(QLatin1String("voice_")) && id.contains(QLatin1String("__win_"))) return 3;
    if (id.startsWith(QLatin1String("voice_")) && id.contains(QLatin1String("__enter_"))) return 2;
    return 1;
}

QString SgsAudioProvider::findFile(const QString& id) const {
    const QString hit = findExact(id);
    if (!hit.isEmpty()) return hit;

    // 3.9.3：`code` / `skillId` 未知时统一回落到域通用音，
    //   **禁止因未知 id 报错**（与"未知 AskType 降级"同一纪律）。
    //   ★只在用户确实提供了通用音文件时命中；否则继续走第 ③ 层程序合成。
    if (id.startsWith(QLatin1String("sfx_card_")) && id != QLatin1String("sfx_card_generic")) {
        return findExact(QStringLiteral("sfx_card_generic"));
    }
    if (id.startsWith(QLatin1String("sfx_flow_")) && id != QLatin1String("sfx_flow_generic")) {
        return findExact(QStringLiteral("sfx_flow_generic"));
    }
    return QString();
}

QString SgsAudioProvider::findExact(const QString& id) const {
    const QString rel = relPathOf(id);
    if (rel.isEmpty()) return QString();

    // 第 ① / ② 层：用户文件（SGS_ART_DIR/audio > 安装目录 share/sanguosha/audio），
    //   以及随程序编译进 qrc 的 :/audio/。三处都没命中才落到第 ③ 层程序合成（3.9.4）。
    QString relWav = rel;
    relWav.chop(4);
    relWav += QStringLiteral(".wav");   // .wav 兼容（3.9.2）

    const QString ext = externalAudioRoot();
    const QString inst = installedAudioRoot();
    for (const QString& root : {ext, inst}) {
        if (root.isEmpty()) continue;
        for (const QString& r : {rel, relWav}) {
            const QString p = QDir(root).filePath(r);
            if (QFileInfo::exists(p)) return p;
        }
    }
    for (const QString& r : {rel, relWav}) {
        const QString qrc = QStringLiteral(":/audio/") + r;
        if (QFileInfo::exists(qrc)) return qrc;
    }
    return QString();
}

void SgsAudioProvider::loadVolumes() {
    // 3.9.5：QSettings 持久化。键名与 11.3 设置页共用，页面只管读写同一组键。
    QSettings s;
    volumeBgm_ = qBound(0.0, s.value(QStringLiteral("audio/volumeBgm"), volumeBgm_).toReal(), 1.0);
    volumeSfx_ = qBound(0.0, s.value(QStringLiteral("audio/volumeSfx"), volumeSfx_).toReal(), 1.0);
    volumeVoice_ = qBound(0.0, s.value(QStringLiteral("audio/volumeVoice"), volumeVoice_).toReal(), 1.0);
    muteAll_ = s.value(QStringLiteral("audio/muteAll"), muteAll_).toBool();
    ducking_ = s.value(QStringLiteral("audio/ducking"), ducking_).toBool();
    subtitlesEnabled_ = s.value(QStringLiteral("audio/subtitlesEnabled"), subtitlesEnabled_).toBool();
}

void SgsAudioProvider::saveVolumes() const {
    QSettings s;
    s.setValue(QStringLiteral("audio/volumeBgm"), volumeBgm_);
    s.setValue(QStringLiteral("audio/volumeSfx"), volumeSfx_);
    s.setValue(QStringLiteral("audio/volumeVoice"), volumeVoice_);
    s.setValue(QStringLiteral("audio/muteAll"), muteAll_);
    s.setValue(QStringLiteral("audio/ducking"), ducking_);
    s.setValue(QStringLiteral("audio/subtitlesEnabled"), subtitlesEnabled_);
}

bool SgsAudioProvider::roundtripSelfTest() {
    // ★11.5 V11-9：把设置写出去，再用一个全新的 QSettings 读回来，最后恢复原值。
    //   只比对"持久化层往返"，不涉及任何音频设备（无音频素材的机器同样可测）。
    const qreal oldBgm = volumeBgm_;
    const qreal oldSfx = volumeSfx_;
    const qreal oldVoice = volumeVoice_;
    const bool oldMute = muteAll_;
    const bool oldDuck = ducking_;
    const bool oldSub = subtitlesEnabled_;

    setVolumeBgm(0.37);
    setVolumeSfx(0.58);
    setVolumeVoice(0.79);
    setMuteAll(true);
    setDucking(true);
    setSubtitlesEnabled(false);

    QSettings rd;
    const auto closeTo = [](qreal a, qreal b) { return std::abs(a - b) < 0.0001; };
    const bool ok =
        closeTo(rd.value(QStringLiteral("audio/volumeBgm")).toReal(), 0.37)
        && closeTo(rd.value(QStringLiteral("audio/volumeSfx")).toReal(), 0.58)
        && closeTo(rd.value(QStringLiteral("audio/volumeVoice")).toReal(), 0.79)
        && rd.value(QStringLiteral("audio/muteAll")).toBool()
        && rd.value(QStringLiteral("audio/ducking")).toBool()
        && !rd.value(QStringLiteral("audio/subtitlesEnabled")).toBool();

    // 无论成败都恢复，避免诊断开关污染用户偏好。
    setVolumeBgm(oldBgm);
    setVolumeSfx(oldSfx);
    setVolumeVoice(oldVoice);
    setMuteAll(oldMute);
    setDucking(oldDuck);
    setSubtitlesEnabled(oldSub);
    return ok;
}

bool SgsAudioProvider::bgmProvided() const {
    // 与 main.qml 的 A1–A8 场景一一对应；只要命中任意一个文件就说明有 BGM。
    static const char* const kIds[] = {
        "bgm_connect", "bgm_hall", "bgm_room", "bgm_game_pve",
        "bgm_game_identity", "bgm_victory", "bgm_defeat"
    };
    for (const char* id : kIds) {
        if (!findExact(QString::fromLatin1(id)).isEmpty()) return true;
    }
    return false;
}

void SgsAudioProvider::setSubtitlesEnabled(bool v) {
    if (subtitlesEnabled_ == v) return;
    subtitlesEnabled_ = v;
    // 关闭时立即清空当前字幕，避免「开关关了但字幕还挂在屏幕上」
    if (!subtitlesEnabled_ && !subtitle_.isEmpty()) {
        subtitle_.clear();
        emit subtitleChanged();
    }
    saveVolumes();
    emit subtitlesEnabledChanged();
}

bool SgsAudioProvider::hasUserAudio(const QString& id) const {
    return !findFile(id).isEmpty();
}

QString SgsAudioProvider::resolvedPath(const QString& id) const {
    return findFile(id);
}

void SgsAudioProvider::loadSubtitles() {
    QStringList candidates;
    const QString ext = externalAudioRoot();
    if (!ext.isEmpty()) candidates << QDir(ext).filePath(QStringLiteral("subtitles.json"));
    const QString inst = installedAudioRoot();
    if (!inst.isEmpty()) candidates << QDir(inst).filePath(QStringLiteral("subtitles.json"));
    candidates << QStringLiteral(":/audio/subtitles.json");

    for (const QString& path : candidates) {
        QFile f(path);
        if (!f.exists() || !f.open(QIODevice::ReadOnly)) continue;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        f.close();
        if (!doc.isObject()) continue;
        const QVariantMap m = doc.object().toVariantMap();
        for (auto it = m.constBegin(); it != m.constEnd(); ++it) {
            subtitles_.insert(it.key(), it.value().toString());
        }
        return;  // 第一个可用文件即最终来源
    }
}

SgsAudioProvider::Voice* SgsAudioProvider::pickSlot(QVector<Voice>& pool, int priority,
                                                    bool stealOldest) {
    if (pool.isEmpty()) return nullptr;

    for (Voice& v : pool) {
        if (!v.busy) return &v;
    }

    if (stealOldest) {
        // SFX：池满丢最旧（3.9.5「超出丢弃最旧」）
        Voice* oldest = &pool[0];
        for (Voice& v : pool) {
            if (v.serial < oldest->serial) oldest = &v;
        }
        return oldest;
    }

    // VOICE：按优先级抢占，同级也允许新打断旧（「新武将语音打断旧语音」）
    Voice* weakest = &pool[0];
    for (Voice& v : pool) {
        if (v.priority < weakest->priority) weakest = &v;
    }
    if (priority >= weakest->priority) return weakest;
    return nullptr;
}

void SgsAudioProvider::stopVoice(Voice& v) {
    if (v.media) {
        v.media->stop();
        v.media->setMedia(QMediaContent());
    }
    if (v.synth) {
        v.synth->stop();
        v.synth->deleteLater();
        v.synth = nullptr;
    }
    if (v.buffer) {
        if (v.buffer->isOpen()) v.buffer->close();
        v.buffer->setData(QByteArray());
    }
    v.busy = false;
    v.loop = false;
    v.id.clear();
    v.priority = 0;
}

void SgsAudioProvider::startIn(Voice& v, const QString& id, qreal volume, bool forceSynth,
                               bool loop) {
    stopVoice(v);
    v.id = id;
    v.serial = ++serial_;
    v.priority = priorityOf(id);
    v.volume = volume;
    v.busy = true;
    v.loop = loop;

    const QString file = forceSynth ? QString() : findFile(id);
    if (!file.isEmpty()) {
        v.media->setMedia(QMediaContent(toUrl(file)));
        v.media->setVolume(volume);
        v.media->play();
        tracePlay(id, QStringLiteral("FILE"));
        emit played(id, QStringLiteral("FILE"), false);
        return;
    }

    // ★第 ③ 层：程序合成（零音频文件也能跑）
    const auto cat = SgsAudioFallback::categoryOf(id);
    const QByteArray pcm = SgsAudioFallback::synth(cat);
    if (pcm.isEmpty()) {
        // BGM 合成规则 = 静默（3.9.4）；界面与对局完全正常，不是失败
        v.busy = false;
        tracePlay(id, QStringLiteral("SILENT"));
        emit played(id, QStringLiteral("SILENT"), true);
        return;
    }

    QAudioFormat fmt;
    fmt.setCodec(QStringLiteral("audio/pcm"));
    fmt.setSampleRate(SgsAudioFallback::kSampleRate);
    fmt.setChannelCount(SgsAudioFallback::kChannels);
    fmt.setSampleSize(SgsAudioFallback::kBitsPerSample);
    fmt.setByteOrder(QAudioFormat::LittleEndian);
    fmt.setSampleType(QAudioFormat::SignedInt);

    const QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
    if (info.isNull()) {
        // 设备不可用：静默降级，不弹框、不记 ERROR（3.9.4）
        v.busy = false;
        tracePlay(id, QStringLiteral("NODEV"));
        emit played(id, QStringLiteral("NODEV"), true);
        return;
    }
    if (!info.isFormatSupported(fmt)) fmt = info.nearestFormat(fmt);
    if (!fmt.isValid()) {
        v.busy = false;
        tracePlay(id, QStringLiteral("NOFMT"));
        emit played(id, QStringLiteral("NOFMT"), true);
        return;
    }

    v.synth = new QAudioOutput(fmt, this);
    v.synth->setVolume(volume);
    v.buffer->setData(pcm);
    v.buffer->open(QIODevice::ReadOnly);
    v.synth->start(v.buffer);

    Voice* slot = &v;
    QObject::connect(v.synth, &QAudioOutput::stateChanged, this, [slot](QAudio::State st) {
        if (st == QAudio::IdleState || st == QAudio::StoppedState) slot->busy = false;
    });

    tracePlay(id, QStringLiteral("SYNTH"));
    emit played(id, QStringLiteral("SYNTH"), true);
}

void SgsAudioProvider::play(const QString& id, const QString& group) {
    if (id.isEmpty()) return;

    const QString g = normaliseGroup(group);

    // 字幕与静音无关：muteAll 时仍走 id 解析与字幕（3.9.5）；
    // ★11.3「语音字幕」关闭后不输出任何字幕。
    const auto it = subtitles_.constFind(id);
    const QString sub = (subtitlesEnabled_ && it != subtitles_.constEnd())
                        ? it.value() : QString();
    if (sub != subtitle_) {
        subtitle_ = sub;
        emit subtitleChanged();
    }

    if (muteAll_) {
        tracePlay(id, QStringLiteral("MUTED"));
        emit played(id, g, false);
        return;
    }

    const qreal vol = volumeOf(g);

    if (g == QLatin1String("BGM")) {
        if (bgm_.isEmpty()) return;
        // 同一场景重复触发不重启
        if (bgm_[0].busy && bgm_[0].id == id) {
            if (qEnvironmentVariableIsSet("SGS_DEBUG")) {
                std::fprintf(stdout, "audio.skip id=%s reason=same\n", qPrintable(id));
                std::fflush(stdout);
            }
            return;
        }
        startIn(bgm_[0], id, vol, false, /*loop=*/true);
        return;
    }

    if (g == QLatin1String("VOICE")) {
        Voice* slot = pickSlot(voice_, priorityOf(id), false);
        if (!slot) return;
        startIn(*slot, id, vol);
        return;
    }

    Voice* slot = pickSlot(sfx_, 0, true);
    if (!slot) return;
    startIn(*slot, id, vol);
}

void SgsAudioProvider::stop(const QString& group) {
    const QString g = normaliseGroup(group);
    QVector<Voice>* pool = (g == QLatin1String("BGM")) ? &bgm_
                          : (g == QLatin1String("VOICE")) ? &voice_
                                                          : &sfx_;
    for (Voice& v : *pool) stopVoice(v);
}

void SgsAudioProvider::stopAll() {
    stop(QStringLiteral("BGM"));
    stop(QStringLiteral("SFX"));
    stop(QStringLiteral("VOICE"));
}

void SgsAudioProvider::setVolumeBgm(qreal v) {
    v = qBound(0.0, v, 1.0);
    if (qFuzzyCompare(v + 1.0, volumeBgm_ + 1.0)) return;
    volumeBgm_ = v;
    if (!bgm_.isEmpty() && bgm_[0].media) bgm_[0].media->setVolume(volumeOf(QStringLiteral("BGM")));
    if (!bgm_.isEmpty() && bgm_[0].synth) bgm_[0].synth->setVolume(volumeOf(QStringLiteral("BGM")));
    saveVolumes();
    emit volumesChanged();
}

void SgsAudioProvider::setVolumeSfx(qreal v) {
    v = qBound(0.0, v, 1.0);
    if (qFuzzyCompare(v + 1.0, volumeSfx_ + 1.0)) return;
    volumeSfx_ = v;
    saveVolumes();
    emit volumesChanged();
}

void SgsAudioProvider::setVolumeVoice(qreal v) {
    v = qBound(0.0, v, 1.0);
    if (qFuzzyCompare(v + 1.0, volumeVoice_ + 1.0)) return;
    volumeVoice_ = v;
    saveVolumes();
    emit volumesChanged();
}

void SgsAudioProvider::setMuteAll(bool v) {
    if (muteAll_ == v) return;
    muteAll_ = v;
    if (muteAll_) stopAll();
    saveVolumes();
    emit volumesChanged();
}

void SgsAudioProvider::setDucking(bool v) {
    if (ducking_ == v) return;
    ducking_ = v;
    if (!bgm_.isEmpty() && bgm_[0].media) bgm_[0].media->setVolume(volumeOf(QStringLiteral("BGM")));
    saveVolumes();
    emit volumesChanged();
}
