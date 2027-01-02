#include "spatial/neri_spatial_bands.h"

#include <algorithm>
#include <cmath>

namespace neri::spatial {

namespace {

constexpr double kLowest = 20.0;
constexpr double kSplit = 200.0;
constexpr double kHighest = 16000.0;

double toErb(double hz) { return 21.4 * std::log10(1.0 + 0.00437 * hz); }
double fromErb(double erb) { return (std::pow(10.0, erb / 21.4) - 1.0) / 0.00437; }

/** 48 首歌的平均值：低音几乎一样，越往上越宽 */
constexpr float kUsualSame[kGroups] = {0.93f, 0.91f, 0.85f, 0.79f, 0.74f, 0.67f, 0.65f, 0.66f, 0.66f, 0.64f, 0.65f, 0.65f, 0.63f, 0.63f, 0.62f, 0.64f, 0.61f,
                                       0.60f, 0.60f, 0.62f, 0.62f, 0.61f, 0.60f, 0.59f, 0.57f, 0.56f, 0.57f, 0.58f, 0.57f, 0.58f, 0.60f, 0.57f, 0.54f, 0.54f};

} // namespace

float usualSame(int group) { return kUsualSame[group]; }

const std::array<double, kFineBands + 1>& fineEdges() {
    static const std::array<double, kFineBands + 1> edges = [] {
        std::array<double, kFineBands + 1> out{};
        for (int i = 0; i < kLowBands; ++i) {
            out[i] = kLowest + (kSplit - kLowest) * i / kLowBands;
        }
        const double from = toErb(kSplit);
        const double to = toErb(kHighest);
        for (int i = 0; i <= kHighBands; ++i) {
            out[kLowBands + i] = fromErb(from + (to - from) * i / kHighBands);
        }
        return out;
    }();
    return edges;
}

double fineCentre(int fine) { return (fineEdges()[fine] + fineEdges()[fine + 1]) / 2.0; }

double groupCentre(int group) {
    const int first = group < kLowGroups ? group * 4 : kLowBands + (group - kLowGroups) * 3;
    const int count = group < kLowGroups ? 4 : 3;
    return (fineEdges()[first] + fineEdges()[first + count]) / 2.0;
}

int windowSizeFor(double sampleRate) {
    const double wanted = 4096.0 * sampleRate / 44100.0;
    int best = 1024;
    for (int size = 1024; size <= 32768; size *= 2) {
        for (const int candidate : {size, size / 32 * 35}) {
            if (std::fabs(std::log(candidate / wanted)) < std::fabs(std::log(best / wanted))) {
                best = candidate;
            }
        }
    }
    return best;
}

std::vector<int> bandsOfBins(int fftSize, double sampleRate) {
    const auto& edges = fineEdges();
    std::vector<int> bands(static_cast<size_t>(fftSize / 2 + 1), -1);
    for (size_t bin = 0; bin < bands.size(); ++bin) {
        const double hz = static_cast<double>(bin) * sampleRate / fftSize;
        if (hz >= edges.front() && hz < edges.back()) {
            bands[bin] = static_cast<int>(std::upper_bound(edges.begin(), edges.end(), hz) - edges.begin()) - 1;
        }
    }
    return bands;
}

const std::array<Ear, kFineBands>& earTable() {
    static const std::array<Ear, kFineBands> table{{
#include "spatial/neri_spatial_ear.inc"
    }};
    return table;
}

namespace {

/** 这一段量到了，而且数值说得通：两路互相加强的部分不会比它们自己还大 */
bool plausible(const Ear& ear) {
    constexpr float kMost = 100.0f;
    constexpr float kSlack = 1.2f;
    for (const float power : {ear.centre, ear.front, ear.side}) {
        if (!(power > 1.0f / kMost && power < kMost)) {
            return false;
        }
    }
    const auto within = [&](float pair, float a, float b) { return std::fabs(pair) <= kSlack * std::sqrt(a * b); };
    return within(ear.frontPair, ear.front, ear.front) && within(ear.sidePair, ear.side, ear.side) && within(ear.centreFrontRe, ear.centre, ear.front) &&
           within(ear.sameRe, ear.front, ear.side) && within(ear.acrossRe, ear.front, ear.side);
}

} // namespace

float MeasuredEars::tunedAt(double hz) const {
    const auto between = [hz](double start, double end) { return static_cast<float>(std::clamp(std::log(hz / start) / std::log(end / start), 0.0, 1.0)); };
    const float high = between(4800.0, 6500.0);
    return presence * between(1500.0, 2200.0) * (1.0f - high) + treble * high;
}

std::optional<MeasuredEars> measuredEars(const float* values, size_t count) {
    constexpr double kLatest = 1500.0;
    constexpr size_t kMeasured = static_cast<size_t>(kFineBands) * kMeasuredParts;
    if (values == nullptr || (count != kMeasured && count != kMeasured + kTunedParts)) {
        return std::nullopt;
    }
    MeasuredEars out{earTable(), 0.0};
    if (count > kMeasured) {
        out.presence = values[kMeasured];
        out.treble = values[kMeasured + 1];
        out.bass = values[kMeasured + 2];
        if (!(std::fabs(out.presence) <= kMostTuned && std::fabs(out.treble) <= kMostTuned && std::fabs(out.bass) <= kMostTuned)) {
            return std::nullopt;
        }
    }
    int first = 0;
    while (first < kFineBands && values[static_cast<size_t>(first) * kMeasuredParts] == 0.0f) {
        ++first;
    }
    if (first == kFineBands || fineEdges()[static_cast<size_t>(first)] > kLatest) {
        return std::nullopt;
    }
    out.from = fineEdges()[static_cast<size_t>(first)];
    double level = 0.0;
    for (int band = first; band < kFineBands; ++band) {
        const float* from = values + static_cast<size_t>(band) * kMeasuredParts;
        Ear& ear = out.bands[static_cast<size_t>(band)];
        ear = Ear{from[0], from[1], from[2], from[3], from[4], from[5], 0.0f, 0.0f, 0.0f, from[6], 0.0f, from[7], 0.0f};
        if (!plausible(ear)) {
            return std::nullopt;
        }
        // 左右像平常的歌时，两边的声音到耳边有多响
        level += std::log(std::max(ear.front + usualSame(groupOf(band)) * ear.frontPair, 0.01f));
    }
    // 只抹平高低起伏，整体响度和低音与高音的比例照系统原来的
    const auto even = static_cast<float>(std::exp(-level / (kFineBands - first)));
    for (int band = first; band < kFineBands; ++band) {
        Ear& ear = out.bands[static_cast<size_t>(band)];
        for (float Ear::*part : {&Ear::centre, &Ear::front, &Ear::side, &Ear::frontPair, &Ear::sidePair, &Ear::centreFrontRe, &Ear::sameRe, &Ear::acrossRe}) {
            ear.*part *= even;
        }
    }
    return out;
}

} // namespace neri::spatial
