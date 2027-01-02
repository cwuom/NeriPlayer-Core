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

float toneOf(int group, float Ear::* speaker) {
    float sum = 0.0f;
    int members = 0;
    for (int fine = 0; fine < kFineBands; ++fine) {
        if (groupOf(fine) == group) {
            sum += earTable()[fine].*speaker;
            ++members;
        }
    }
    return std::clamp(-10.0f * std::log10(sum / static_cast<float>(members)), -kToneLimit, kToneLimit);
}

} // namespace

float centreTone(int group) { return toneOf(group, &Ear::centre); }
float frontTone(int group) { return toneOf(group, &Ear::front); }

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
