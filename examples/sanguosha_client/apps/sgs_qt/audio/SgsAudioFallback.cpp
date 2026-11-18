#include "SgsAudioFallback.h"

#include <QtGlobal>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

// 峰值 −18 dBFS ≈ 0.1259 满量程
constexpr double kPeak = 0.1259;
constexpr double kMaxI16 = 32767.0;

enum class Wave { Sine, Triangle, Saw };

double waveAt(Wave w, double phase) {
    switch (w) {
        case Wave::Sine:
            return std::sin(kTwoPi * phase);
        case Wave::Triangle: {
            const double t = phase - std::floor(phase);
            return 4.0 * std::fabs(t - 0.5) - 1.0;
        }
        case Wave::Saw:
        default: {
            const double t = phase - std::floor(phase);
            return 2.0 * t - 1.0;
        }
    }
}

// 简单可重复的伪随机（不引入 rand() 全局状态）
double noiseAt(quint32& state) {
    state = state * 1664525u + 1013904223u;
    return (static_cast<double>((state >> 8) & 0xFFFFu) / 32767.5) - 1.0;
}

struct Tone {
    Wave wave;
    double freq;
    double durationMs;
    double noiseMix;   // 0..1
};

QByteArray render(const Tone& t, int sampleRate) {
    const int n = qMax(1, static_cast<int>(sampleRate * t.durationMs / 1000.0));
    QByteArray out;
    out.resize(n * static_cast<int>(sizeof(qint16)));

    auto* pcm = reinterpret_cast<qint16*>(out.data());
    quint32 rng = 0x9E3779B9u;

    for (int i = 0; i < n; ++i) {
        const double timeSec = static_cast<double>(i) / sampleRate;
        double s = waveAt(t.wave, t.freq * timeSec);
        if (t.noiseMix > 0.0) s = s * (1.0 - t.noiseMix) + noiseAt(rng) * t.noiseMix;

        // 指数衰减包络：起点满幅，尾部平滑归零（避免爆音）
        const double x = static_cast<double>(i) / n;
        const double env = std::exp(-4.0 * x) * (1.0 - x);

        const double v = qBound(-1.0, s * env * kPeak, 1.0);
        pcm[i] = static_cast<qint16>(v * kMaxI16);
    }
    return out;
}

QByteArray concat(const QByteArray& a, const QByteArray& b) {
    QByteArray out = a;
    out.append(b);
    return out;
}

}  // namespace

SgsAudioFallback::Category SgsAudioFallback::categoryOf(const QString& id) {
    if (id.startsWith(QLatin1String("bgm_"))) return Category::Silent;
    if (id.startsWith(QLatin1String("sfx_ui_"))) return Category::Ui;
    if (id.startsWith(QLatin1String("sfx_card_"))) return Category::Card;
    if (id.startsWith(QLatin1String("skill_")) || id.startsWith(QLatin1String("voice_"))) {
        return Category::Voice;
    }
    if (id.contains(QLatin1String("damage")) || id.contains(QLatin1String("death")) ||
        id.contains(QLatin1String("dying"))) {
        return Category::FlowDamage;
    }
    // 判定 / 警告 / 超时 / 其它 flow 一律给判定音（可感知但不刺耳）
    if (id.startsWith(QLatin1String("sfx_flow_")) || id.startsWith(QLatin1String("sfx_"))) {
        return Category::FlowJudge;
    }
    return Category::FlowJudge;
}

QByteArray SgsAudioFallback::synth(Category c, int sampleRate) {
    switch (c) {
        case Category::Ui:
            return render(Tone{Wave::Sine, 660.0, 60.0, 0.0}, sampleRate);
        case Category::Card:
            return render(Tone{Wave::Triangle, 440.0, 120.0, 0.12}, sampleRate);
        case Category::FlowDamage:
            return render(Tone{Wave::Saw, 220.0, 180.0, 0.20}, sampleRate);
        case Category::FlowJudge: {
            // 330Hz 一声 + 880Hz 一声，间歇 150ms 总长
            const QByteArray a = render(Tone{Wave::Sine, 330.0, 60.0, 0.0}, sampleRate);
            const QByteArray b = render(Tone{Wave::Sine, 880.0, 60.0, 0.0}, sampleRate);
            QByteArray gap;
            gap.fill('\0', static_cast<int>(sampleRate * 30 / 1000) * static_cast<int>(sizeof(qint16)));
            return concat(concat(a, gap), b);
        }
        case Category::Voice: {
            // 520Hz × 2 声；★不伪造人声，只有提示音
            const QByteArray a = render(Tone{Wave::Sine, 520.0, 45.0, 0.0}, sampleRate);
            QByteArray gap;
            gap.fill('\0', static_cast<int>(sampleRate * 10 / 1000) * static_cast<int>(sizeof(qint16)));
            return concat(concat(a, gap), a);
        }
        case Category::Silent:
        default:
            return {};
    }
}
