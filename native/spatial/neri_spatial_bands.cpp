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

} // namespace neri::spatial
