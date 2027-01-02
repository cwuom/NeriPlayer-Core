#include "spatial/neri_spatial_head.h"

#include "vocalsep/neri_vocalsep_fft.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace neri::spatial {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Measured {
    /** 前方近耳、前方远耳、环绕近耳、环绕远耳各比正前方的声音晚多少毫秒 */
    std::array<float, 4> late;
    /** 近的那只耳朵响多少 dB：前方、环绕 */
    std::array<std::array<float, kSpeakers>, kGroups> louder;
};
constexpr Measured kMeasured{
#include "spatial/neri_spatial_head.inc"
};

constexpr double kTurnedFrom = 1000.0;
constexpr double kTurnedPerOctave = 12.0;
constexpr int kTurnedPoints = 49;
constexpr std::array<std::array<float, kTurnedPoints>, kSpeakers> kTurned{{
#include "spatial/neri_spatial_turn.inc"
}};

/** 近的、远的那只耳朵各收到多大，平方和是 1 */
std::array<float, 2> levelsAt(Speaker speaker, double hz) {
    int high = 0;
    while (high < kGroups - 1 && groupCentre(high) < hz) {
        ++high;
    }
    const int low = high > 0 && groupCentre(high) > hz ? high - 1 : high;
    const double width = groupCentre(high) - groupCentre(low);
    const auto part = static_cast<float>(width > 0.0 ? (hz - groupCentre(low)) / width : 0.0);
    const auto at = [&](int group) { return kMeasured.louder[static_cast<size_t>(group)][speaker]; };
    const float ratio = std::pow(10.0f, (at(low) + (at(high) - at(low)) * part) / 10.0f);
    return {std::sqrt(ratio / (1.0f + ratio)), std::sqrt(1.0f / (1.0f + ratio))};
}

/**
 * 人声直接进两只耳朵，乐器从侧面绕过来早到一点点。同一个频率里两样都有时，早到 0.11 毫秒在 4.5 kHz 正好是半圈，会互相抵消，高音就塌下去一块。
 * 先后主要靠 1.2 kHz 以下来听，再往上人耳靠强弱差，所以时间差到这里就慢慢收掉
 */
constexpr double kTimedBelow = 1200.0;

/** 调头的大小时放的声音：从多少赫兹到多少赫兹、每秒几下、多响（有效值），比歌轻一些 */
constexpr double kBesideFrom = 200.0;
constexpr double kBesideTo = 1400.0;
constexpr double kPuffsPerSecond = 3.0;
constexpr double kBesideLevel = 0.05;

/** 频段里均匀取这么多处求平均 */
constexpr int kPoints = 16;

Ear earOf(int band, double size) {
    const double from = fineEdges()[static_cast<size_t>(band)];
    const double width = fineEdges()[static_cast<size_t>(band) + 1] - from;
    Ear ear{};
    ear.centre = 1.0f;
    for (int point = 0; point < kPoints; ++point) {
        const double hz = from + width * (point + 0.5) / kPoints;
        const ToEars front = toEars(kFrontSpeaker, hz, size);
        const ToEars around = toEars(kAroundSpeaker, hz, size);
        const auto both = [](const ToEars& a, const ToEars& b) { return (a.close * std::conj(b.close) + a.far * std::conj(b.far)) / static_cast<float>(kPoints); };
        const auto crossed = [](const ToEars& a, const ToEars& b) { return (a.close * std::conj(b.far) + a.far * std::conj(b.close)) / static_cast<float>(kPoints); };
        const std::complex<float> same = both(front, around);
        const std::complex<float> across = crossed(front, around);
        ear.front += both(front, front).real();
        ear.side += both(around, around).real();
        ear.frontPair += crossed(front, front).real();
        ear.sidePair += crossed(around, around).real();
        ear.sameRe += same.real();
        ear.sameIm += same.imag();
        ear.acrossRe += across.real();
        ear.acrossIm += across.imag();
    }
    return ear;
}

} // namespace

ToEars toEars(Speaker speaker, double hz, double size) {
    const auto levels = levelsAt(speaker, hz);
    const double high = hz / kTimedBelow;
    const double timed = 1.0 / (1.0 + high * high * high * high);
    const auto at = [&](size_t which) {
        const double late = size * timed * kMeasured.late[static_cast<size_t>(speaker) * 2 + which] / 1000.0;
        return std::complex<float>(std::polar(static_cast<double>(levels[which]), -2.0 * kPi * hz * late));
    };
    return {at(0), at(1)};
}

float turnedTone(Speaker speaker, double hz) {
    const double at = std::clamp(std::log2(std::max(hz, 1.0) / kTurnedFrom) * kTurnedPerOctave, 0.0, static_cast<double>(kTurnedPoints - 1));
    const int low = std::min(static_cast<int>(at), kTurnedPoints - 2);
    const auto part = static_cast<float>(at - low);
    const auto& curve = kTurned[speaker];
    const auto from = static_cast<size_t>(low);
    return std::pow(10.0f, (curve[from] + (curve[from + 1] - curve[from]) * part) / 20.0f);
}

std::array<Ear, kFineBands> ownEarTable(double size) {
    std::array<Ear, kFineBands> all{};
    for (int band = 0; band < kFineBands; ++band) {
        all[static_cast<size_t>(band)] = earOf(band, size);
    }
    return all;
}

std::vector<float> besideEar(double size, int frames, int sampleRate) {
    vocalsep::RealFft fft(frames);
    if (!fft.valid() || sampleRate <= 0) {
        return {};
    }
    const auto count = static_cast<size_t>(frames);
    std::vector<float> wave(count);
    uint32_t random = 1;
    for (float& value : wave) {
        random = random * 1664525u + 1013904223u;
        value = static_cast<float>(random) / 2147483648.0f - 1.0f;
    }
    std::vector<float> re(count / 2 + 1);
    std::vector<float> im(count / 2 + 1);
    // 先定下音色再一起一伏，起伏也要跟着早晚
    fft.forward(wave.data(), re.data(), im.data());
    for (size_t bin = 0; bin < re.size(); ++bin) {
        const double hz = static_cast<double>(bin) * sampleRate / frames;
        const auto loud = static_cast<float>(hz > kBesideFrom && hz < kBesideTo ? 1.0 / std::sqrt(hz) : 0.0);
        re[bin] *= loud;
        im[bin] *= loud;
    }
    fft.inverse(re.data(), im.data(), wave.data());
    const int puffs = std::max(1, static_cast<int>(std::lround(kPuffsPerSecond * frames / sampleRate)));
    for (size_t i = 0; i < count; ++i) {
        const double swell = std::sin(kPi * puffs * static_cast<double>(i) / frames);
        wave[i] *= static_cast<float>(swell * swell);
    }
    fft.forward(wave.data(), re.data(), im.data());
    std::array<std::vector<float>, 2> ears;
    for (size_t ear = 0; ear < ears.size(); ++ear) {
        std::vector<float> earRe(re.size());
        std::vector<float> earIm(re.size());
        for (size_t bin = 0; bin < re.size(); ++bin) {
            const ToEars both = toEars(kAroundSpeaker, static_cast<double>(bin) * sampleRate / frames, size);
            const std::complex<float> out = std::complex<float>(re[bin], im[bin]) * (ear == 0 ? both.close : both.far);
            earRe[bin] = out.real();
            earIm[bin] = out.imag();
        }
        ears[ear].resize(count);
        fft.inverse(earRe.data(), earIm.data(), ears[ear].data());
    }
    std::vector<float> out(count * 2);
    double power = 0.0;
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = ears[i % 2][i / 2];
        power += out[i] * out[i];
    }
    const auto gain = static_cast<float>(kBesideLevel / std::sqrt(power / static_cast<double>(out.size()) + 1e-12));
    for (float& value : out) {
        value *= gain;
    }
    return out;
}

} // namespace neri::spatial
