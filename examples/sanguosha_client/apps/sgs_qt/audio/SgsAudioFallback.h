// apps/sgs_qt/audio/SgsAudioFallback.h —— 程序合成默认音（UI 方案书 3.9.4 第 ③ 层）
//
// ★零音频文件依赖：运行时生成 PCM 波形，经 QAudioOutput（push 模式）播放。
// ★铁律：VOICE 一律不伪造人声，只给"可感知的占位反馈"，字幕由 SgsAudioProvider 另出。
// ★规格统一：单声道 44.1kHz / 16bit，指数衰减包络，峰值 −18 dBFS。
#pragma once

#include <QByteArray>
#include <QString>

class SgsAudioFallback {
public:
    enum class Category {
        Ui,          // sfx_ui_*          正弦 660Hz / 60ms
        Card,        // sfx_card_*        三角 440Hz + 短噪声 / 120ms
        FlowDamage,  // 伤害类 flow       锯齿 220Hz + 噪声 / 180ms
        FlowJudge,   // 判定 / 警告        正弦 330·880Hz 间歇 / 150ms
        Voice,       // skill_* / voice_* 短正弦 520Hz × 2 声 / 100ms（不伪造人声）
        Silent       // bgm_*             静默（界面与对局完全正常）
    };

    static Category categoryOf(const QString& id);

    // 返回 s16le 单声道 PCM；Silent 返回空
    static QByteArray synth(Category c, int sampleRate = 44100);

    static constexpr int kSampleRate = 44100;
    static constexpr int kChannels = 1;
    static constexpr int kBitsPerSample = 16;
};
