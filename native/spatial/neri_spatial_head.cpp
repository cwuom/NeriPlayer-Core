#include "spatial/neri_spatial_head.h"

#include <cmath>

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

/** 频段里均匀取这么多处求平均 */
constexpr int kPoints = 16;

Ear earOf(int band) {
    const double from = fineEdges()[static_cast<size_t>(band)];
    const double width = fineEdges()[static_cast<size_t>(band) + 1] - from;
    Ear ear{};
    ear.centre = 1.0f;
    for (int point = 0; point < kPoints; ++point) {
        const double hz = from + width * (point + 0.5) / kPoints;
        const ToEars front = toEars(kFrontSpeaker, hz);
        const ToEars around = toEars(kAroundSpeaker, hz);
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

ToEars toEars(Speaker speaker, double hz) {
    const auto levels = levelsAt(speaker, hz);
    const double high = hz / kTimedBelow;
    const double timed = 1.0 / (1.0 + high * high * high * high);
    const auto at = [&](size_t which) {
        const double late = timed * kMeasured.late[static_cast<size_t>(speaker) * 2 + which] / 1000.0;
        return std::complex<float>(std::polar(static_cast<double>(levels[which]), -2.0 * kPi * hz * late));
    };
    return {at(0), at(1)};
}

std::array<EarShare, 2> reflectedToEars(Speaker speaker) {
    // 墙上反射回来的主要是这一段
    constexpr double kFrom = 250.0;
    constexpr double kTo = 7000.0;
    std::array<float, 2> sum{};
    int count = 0;
    for (int group = 0; group < kGroups; ++group) {
        if (groupCentre(group) >= kFrom && groupCentre(group) < kTo) {
            const auto levels = levelsAt(speaker, groupCentre(group));
            sum[0] += levels[0] * levels[0];
            sum[1] += levels[1] * levels[1];
            ++count;
        }
    }
    const auto at = static_cast<size_t>(speaker) * 2;
    return {EarShare{kMeasured.late[at], std::sqrt(sum[0] / static_cast<float>(count))}, EarShare{kMeasured.late[at + 1], std::sqrt(sum[1] / static_cast<float>(count))}};
}

const std::array<Ear, kFineBands>& ownEarTable() {
    static const std::array<Ear, kFineBands> table = [] {
        std::array<Ear, kFineBands> all{};
        for (int band = 0; band < kFineBands; ++band) {
            all[static_cast<size_t>(band)] = earOf(band);
        }
        return all;
    }();
    return table;
}

} // namespace neri::spatial
