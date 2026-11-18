// apps/sgs_qt/audio/SgsAudioProvider.h —— 唯一播放入口（UI 方案书 3.9）
//
// ★QML 只调 SgsAudio.play(id, group) / SgsAudio.stop(group)；禁止在 QML 内直接
//   创建 SoundEffect / MediaPlayer（3.9.1）。
// ★三层兜底（3.9.4）：① SGS_ART_DIR/audio/ ② 内嵌 :/audio/ ③ 程序合成（SgsAudioFallback）。
//   任何一层缺失都不得崩溃、阻塞 Ask、弹框或刷 ERROR 日志。
// ★分组音量 / 并发 / 打断（3.9.5）：BGM 1 路循环；SFX 3 路、超出丢最旧；VOICE 1 路、
//   新语音打断旧语音，优先级 阵亡 > 技能 > 胜利 > 登场 > 出牌。音量走 QSettings 持久化。
#pragma once

#include <QBuffer>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QAudioOutput;
class QMediaPlayer;

class SgsAudioProvider : public QObject {
    Q_OBJECT
    Q_PROPERTY(qreal volumeBgm READ volumeBgm WRITE setVolumeBgm NOTIFY volumesChanged)
    Q_PROPERTY(qreal volumeSfx READ volumeSfx WRITE setVolumeSfx NOTIFY volumesChanged)
    Q_PROPERTY(qreal volumeVoice READ volumeVoice WRITE setVolumeVoice NOTIFY volumesChanged)
    Q_PROPERTY(bool muteAll READ muteAll WRITE setMuteAll NOTIFY volumesChanged)
    Q_PROPERTY(bool ducking READ ducking WRITE setDucking NOTIFY volumesChanged)
    Q_PROPERTY(QString subtitle READ subtitle NOTIFY subtitleChanged)

public:
    explicit SgsAudioProvider(QObject* parent = nullptr);
    ~SgsAudioProvider() override;

    qreal volumeBgm() const { return volumeBgm_; }
    qreal volumeSfx() const { return volumeSfx_; }
    qreal volumeVoice() const { return volumeVoice_; }
    bool muteAll() const { return muteAll_; }
    bool ducking() const { return ducking_; }
    QString subtitle() const { return subtitle_; }

    void setVolumeBgm(qreal v);
    void setVolumeSfx(qreal v);
    void setVolumeVoice(qreal v);
    void setMuteAll(bool v);
    void setDucking(bool v);

    // group: "BGM" / "SFX" / "VOICE"（大小写不敏感，未知名按 SFX）
    Q_INVOKABLE void play(const QString& id, const QString& group = QStringLiteral("SFX"));
    Q_INVOKABLE void stop(const QString& group);
    Q_INVOKABLE void stopAll();

    // 供验收与测试断言：该 id 是否命中用户音频文件（false = 走合成兜底）
    Q_INVOKABLE bool hasUserAudio(const QString& id) const;
    Q_INVOKABLE QString resolvedPath(const QString& id) const;

signals:
    void volumesChanged();
    void subtitleChanged();
    // 运行期证据：synthesised=true 表示走了程序合成兜底（V3-12 用）
    void played(const QString& id, const QString& group, bool synthesised);

private:
    struct Voice {
        QMediaPlayer* media = nullptr;
        QAudioOutput* synth = nullptr;
        QBuffer* buffer = nullptr;
        QString id;
        quint32 serial = 0;
        int priority = 0;
        qreal volume = 1.0;
        bool busy = false;
        // ★Qt 5 的 QMediaPlayer 没有 setLoops（那是 Qt 6 / QSoundEffect 的 API），
        //   BGM 的「1 路循环」只能在 EndOfMedia 时自行重播（3.9.5）。
        bool loop = false;
    };

    void initPool(QVector<Voice>* pool, int count);
    // stealOldest=true：SFX 策略（超出丢最旧）；false：VOICE 策略（按优先级打断）
    Voice* pickSlot(QVector<Voice>& pool, int priority, bool stealOldest);
    // forceSynth=true 表示"文件存在但解码失败"，必须跳过文件层直接合成，避免死循环
    // loop=true 仅用于 BGM（3.9.5「1 路循环」）
    void startIn(Voice& v, const QString& id, qreal volume, bool forceSynth = false,
                 bool loop = false);
    void stopVoice(Voice& v);
    static int priorityOf(const QString& id);
    static QString normaliseGroup(const QString& group);
    qreal volumeOf(const QString& group) const;
    // 精确按 id 查文件（不含 3.9.3 的通用回落）
    QString findExact(const QString& id) const;
    // 3.9.3：未知 code / skillId 回落到 sfx_card_generic / sfx_flow_generic，不报错
    QString findFile(const QString& id) const;
    void loadSubtitles();
    // 3.9.5：QSettings 持久化（11.3 设置页读写同一组键）
    void loadVolumes();
    void saveVolumes() const;

    QVector<Voice> bgm_;
    QVector<Voice> sfx_;
    QVector<Voice> voice_;

    qreal volumeBgm_ = 0.60;
    qreal volumeSfx_ = 0.80;
    qreal volumeVoice_ = 0.90;
    bool muteAll_ = false;
    bool ducking_ = false;

    QString subtitle_;
    QHash<QString, QString> subtitles_;
    quint32 serial_ = 0;
};
