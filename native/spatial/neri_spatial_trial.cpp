#include "spatial/neri_spatial_trial.h"

#include "vocalsep/neri_vocalsep_fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

namespace neri::spatial {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr size_t kEars = 2;
/** 刚刚听得出来的差别：响 1 dB，或者两只耳朵相像的程度换成角度以后差 0.3 弧度，越像的时候人越敏感，换成角度才一样 */
constexpr double kLevel = 1.0;
constexpr double kAngle = 0.3;
/** 两只耳朵像不像要听约 0.2 秒 */
constexpr size_t kTogether = 4;
/** 比最响的频带轻这么多就听不见了 */
constexpr double kInaudible = 1e-7;
/** 响度大约是能量的 0.3 次方 */
constexpr double kSone = 0.3;
/** 人声主要在这一段 */
constexpr double kVoiceFrom = 300.0;
constexpr double kVoiceTo = 4000.0;
/** 只有人声或者只有伴奏的地方也算一点，纯音乐才挑得出来 */
constexpr double kAlone = 0.2;
/** 从头再放时淡出再淡入这么久 */
constexpr double kFade = 0.5;
/** 前奏和尾奏不挑：开头、结尾各跳过这么多 */
constexpr double kEdge = 0.1;

/** 一个频带里两只耳朵各有多少能量，和两边的互相关 */
struct EarBand {
    std::array<double, kEars> energy{};
    double alike = 0.0;
};
using Moment = std::array<EarBand, kGroups>;

/** 每只耳朵一格一格地变成频谱，相邻 kTogether 格合成一段 */
std::vector<Moment> momentsOf(const std::vector<float>& sound, int sampleRate) {
    const int size = windowSizeFor(sampleRate);
    const auto length = static_cast<size_t>(size);
    vocalsep::RealFft fft(size);
    const std::vector<int> bands = bandsOfBins(size, sampleRate);
    std::vector<float> samples(length);
    std::array<std::vector<float>, kEars> re, im;
    std::vector<Moment> out;
    size_t held = 0;
    for (size_t start = 0; start + length <= sound.size() / kEars; start += length / 2, ++held) {
        for (size_t ear = 0; ear < kEars; ++ear) {
            re[ear].resize(length / 2 + 1);
            im[ear].resize(length / 2 + 1);
            for (size_t i = 0; i < length; ++i) {
                samples[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / size)) * sound[(start + i) * kEars + ear];
            }
            fft.forward(samples.data(), re[ear].data(), im[ear].data());
        }
        if (held % kTogether == 0) {
            out.emplace_back();
        }
        for (size_t bin = 0; bin < bands.size(); ++bin) {
            if (bands[bin] < 0) {
                continue;
            }
            EarBand& band = out.back()[static_cast<size_t>(groupOf(bands[bin]))];
            for (size_t ear = 0; ear < kEars; ++ear) {
                band.energy[ear] += static_cast<double>(re[ear][bin]) * re[ear][bin] + static_cast<double>(im[ear][bin]) * im[ear][bin];
            }
            band.alike += static_cast<double>(re[0][bin]) * re[1][bin] + static_cast<double>(im[0][bin]) * im[1][bin];
        }
    }
    return out;
}

/** 换成 16 位；首尾各淡 fade 帧 */
std::vector<int16_t> packed(const std::vector<float>& sound, int channels, size_t fade) {
    const auto width = static_cast<size_t>(channels);
    const size_t frames = sound.size() / width;
    std::vector<int16_t> out(sound.size());
    for (size_t i = 0; i < out.size(); ++i) {
        const size_t frame = i / width;
        const size_t edge = std::min(frame, frames - 1 - frame) + 1;
        const float part = edge < fade ? static_cast<float>(edge) / static_cast<float>(fade) : 1.0f;
        out[i] = static_cast<int16_t>(std::lround(std::clamp(sound[i] * part, -1.0f, 1.0f) * 32767.0f));
    }
    return out;
}

/** 两只耳朵听到的有多不像，换算成刚刚听得出来的几倍 */
double spreadOf(const EarBand& band, double quiet) {
    return std::acos(std::clamp(band.alike / std::sqrt((band.energy[0] + quiet) * (band.energy[1] + quiet)), -1.0, 1.0)) / kAngle;
}

} // namespace

double heardApart(const std::vector<float>& first, const std::vector<float>& second, int sampleRate) {
    const std::vector<Moment> one = momentsOf(first, sampleRate);
    const std::vector<Moment> other = momentsOf(second, sampleRate);
    double loudest = 0.0;
    for (const Moment& moment : one) {
        for (const EarBand& band : moment) {
            loudest = std::max({loudest, band.energy[0], band.energy[1]});
        }
    }
    const double quiet = loudest * kInaudible;
    double sum = 0.0;
    double weights = 0.0;
    for (size_t at = 0; quiet > 0.0 && at < std::min(one.size(), other.size()); ++at) {
        for (size_t band = 0; band < kGroups; ++band) {
            const EarBand& a = one[at][band];
            const EarBand& b = other[at][band];
            double level = 0.0;
            for (size_t ear = 0; ear < kEars; ++ear) {
                level += std::fabs(10.0 * std::log10((a.energy[ear] + quiet) / (b.energy[ear] + quiet))) / kEars;
            }
            const double weight = std::pow(a.energy[0] + a.energy[1] + b.energy[0] + b.energy[1], kSone);
            sum += weight * std::hypot(level / kLevel, spreadOf(a, quiet) - spreadOf(b, quiet));
            weights += weight;
        }
    }
    return weights > 0.0 ? sum / weights : 0.0;
}

double liveliestPart(const SpatialMap& map, double seconds) {
    const int cells = map.cells();
    const int length = static_cast<int>(std::ceil(seconds / (kFramesPerCell * kFrameSeconds)));
    if (length <= 0 || cells <= length) {
        return 0.0;
    }
    std::vector<double> sofar(static_cast<size_t>(cells) + 1);
    for (int cell = 0; cell < cells; ++cell) {
        double middle = 0.0;
        int count = 0;
        for (int band = 0; band < kFineBands; ++band) {
            if (const double hz = fineCentre(band); hz >= kVoiceFrom && hz <= kVoiceTo) {
                middle += map.middle(cell, band);
                ++count;
            }
        }
        middle /= count;
        const double mixed = kAlone + 2.0 * std::min(middle, 1.0 - middle);
        const double loud = std::pow(10.0, map.loudness(cell * kFramesPerCell) * kSone / 10.0);
        sofar[static_cast<size_t>(cell) + 1] = sofar[static_cast<size_t>(cell)] + mixed * loud;
    }
    const int edge = std::min(static_cast<int>(cells * kEdge), (cells - length) / 2);
    int best = edge;
    for (int from = edge; from + length <= cells - edge; ++from) {
        const auto worth = [&](int at) { return sofar[static_cast<size_t>(at + length)] - sofar[static_cast<size_t>(at)]; };
        best = worth(from) > worth(best) ? from : best;
    }
    return best * kFramesPerCell * kFrameSeconds;
}

std::optional<Trial> makeTrial(const std::shared_ptr<const SpatialMap>& map, const float* stereo, int frames, int sampleRate, double songSeconds, double lead, const std::array<Heard, 2>& wanted,
                               const Listener& listener, double least) {
    const auto render = [&](const Listener& who) { return makeTasted(map, stereo, frames, sampleRate, songSeconds, lead, {wanted[0], wanted[1]}, who); };
    auto sounds = render({});
    if (!sounds) {
        return std::nullopt;
    }
    Trial trial;
    trial.apart = heardApart((*sounds)[0], (*sounds)[1], kTakeRate);
    if (trial.apart < least) {
        return trial;
    }
    if (listener.room != Room::kOwn) {
        sounds = render(listener);
    }
    for (size_t i = 0; sounds && i < trial.sounds.size(); ++i) {
        trial.sounds[i] = packed((*sounds)[i], listener.channels(), static_cast<size_t>(kFade * kTakeRate));
    }
    return sounds ? std::optional(std::move(trial)) : std::nullopt;
}

Trial makeTrial(Sample which, const std::array<Heard, 2>& wanted, const Listener& listener, double least) {
    Trial trial;
    trial.apart = heardApart(sampleOf(which, wanted[0], {}), sampleOf(which, wanted[1], {}), kSampleRate);
    for (size_t i = 0; trial.apart >= least && i < trial.sounds.size(); ++i) {
        // 自带的声音首尾本来就接得上
        trial.sounds[i] = packed(sampleOf(which, wanted[i], listener), listener.channels(), 0);
    }
    return trial;
}

} // namespace neri::spatial
