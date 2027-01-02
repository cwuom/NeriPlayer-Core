#include "spatial/neri_spatial_takes.h"

#include "lyricalign/neri_lyricalign_resampler.h"
#include "spatial/neri_spatial_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace neri::spatial {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kBlock = 1024;
/** 渲染时放轻这么多倍，限幅器就不会动；还是碰到了就再轻一半 */
constexpr float kQuiet = 0.4f;
constexpr int kTries = 4;
/** 最响的采样留到 −1 dB，别的软件转换格式时才不会破 */
constexpr double kHighest = 0.891;
/** BS.1770：每 0.4 秒量一次，前后重叠四分之三；比 −70 LUFS 轻的、比平均轻 10 LU 以上的都不算 */
constexpr double kGateSeconds = 0.4;
constexpr double kSilent = -70.0;
constexpr double kRelativeGate = -10.0;
constexpr double kOffset = -0.691;

/** 二阶滤波器，一个声道一个 */
struct Biquad {
    double b0, b1, b2, a1, a2;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    double next(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};

/** BS.1770 的两级加权，按原始的模拟参数算，什么采样率都能用：先抬高音，再去掉低音 */
Biquad brighter(double rate) {
    const double t = std::tan(kPi * 1681.974450955533 / rate);
    const double q = 0.7071752369554196;
    const double high = std::pow(10.0, 3.999843853973347 / 20.0);
    const double middle = std::pow(high, 0.4996667741545416);
    const double a0 = 1.0 + t / q + t * t;
    return {(high + middle * t / q + t * t) / a0, 2.0 * (t * t - high) / a0, (high - middle * t / q + t * t) / a0, 2.0 * (t * t - 1.0) / a0, (1.0 - t / q + t * t) / a0};
}

Biquad lessBass(double rate) {
    const double t = std::tan(kPi * 38.13547087602444 / rate);
    const double q = 0.5003270373238773;
    const double a0 = 1.0 + t / q + t * t;
    return {1.0, -2.0, 1.0, 2.0 * (t * t - 1.0) / a0, (1.0 - t / q + t * t) / a0};
}

double decibels(double power) { return kOffset + 10.0 * std::log10(power); }

std::vector<float> resampled(const float* stereo, int frames, int side, int sampleRate) {
    std::vector<float> one(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) {
        one[static_cast<size_t>(i)] = stereo[2 * i + side];
    }
    lyricalign::Resampler resampler(sampleRate, kTakeRate);
    std::vector<float> out;
    if (resampler.valid()) {
        resampler.push(one.data(), frames, out);
        resampler.flush(out);
    }
    return out;
}

void scale(std::vector<float>& sound, double gain) {
    for (float& value : sound) {
        value *= static_cast<float>(gain);
    }
}

struct Rendered {
    std::vector<float> sound;
    /** 限幅器从头到尾没动过 */
    bool untouched;
};

Rendered render(const std::shared_ptr<const SpatialMap>& map, const std::array<std::vector<float>, 2>& in, double songSeconds, bool room, float gain) {
    Taste taste;
    taste.way = Taste::Way::kPlaced;
    taste.calibrate = false;
    taste.room = room ? taste.room : 0.0f;
    SpatialRenderer renderer(map, kTakeRate, kBlock, Room::kOwn);
    renderer.season(taste);
    renderer.start(songSeconds);
    std::array<std::vector<float>, 2> quiet = in;
    for (auto& side : quiet) {
        for (float& value : side) {
            value *= gain;
        }
    }
    const int frames = static_cast<int>(in[0].size());
    Rendered out{std::vector<float>(static_cast<size_t>(frames) * 2), true};
    int got = 0;
    const auto collect = [&] {
        while (got < frames) {
            const int part = renderer.pull(out.sound.data() + static_cast<ptrdiff_t>(got) * 2, frames - got);
            if (part == 0) {
                return;
            }
            got += part;
        }
    };
    for (int at = 0; at < frames;) {
        at += renderer.push(quiet[0].data() + at, quiet[1].data() + at, std::min(kBlock, frames - at));
        collect();
    }
    renderer.finish();
    collect();
    out.untouched = renderer.lowestGain() >= 1.0f;
    return out;
}

} // namespace

std::optional<double> integratedLoudness(const std::vector<float>& stereo, int sampleRate) {
    const auto hop = static_cast<size_t>(kGateSeconds / 4.0 * sampleRate);
    const size_t frames = stereo.size() / 2;
    if (hop == 0 || frames < 4 * hop) {
        return std::nullopt;
    }
    std::array<std::array<Biquad, 2>, 2> filters{{{brighter(sampleRate), lessBass(sampleRate)}, {brighter(sampleRate), lessBass(sampleRate)}}};
    std::vector<double> hops(frames / hop);
    for (size_t i = 0; i < hops.size() * hop; ++i) {
        for (size_t side = 0; side < 2; ++side) {
            const double value = filters[side][1].next(filters[side][0].next(stereo[i * 2 + side]));
            hops[i / hop] += value * value / static_cast<double>(4 * hop);
        }
    }
    std::vector<double> blocks;
    for (size_t i = 0; i + 4 <= hops.size(); ++i) {
        blocks.push_back(hops[i] + hops[i + 1] + hops[i + 2] + hops[i + 3]);
    }
    double gate = kSilent;
    double mean = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        double sum = 0.0;
        int count = 0;
        for (const double block : blocks) {
            if (block > 0.0 && decibels(block) > gate) {
                sum += block;
                ++count;
            }
        }
        if (count == 0) {
            return std::nullopt;
        }
        mean = decibels(sum / count);
        gate = std::max(kSilent, mean + kRelativeGate);
    }
    return mean;
}

std::optional<Takes> makeTakes(const std::shared_ptr<const SpatialMap>& map, const float* stereo, int frames, int sampleRate, double songSeconds, double lead) {
    if (map == nullptr || map->cells() == 0 || stereo == nullptr || frames <= 0 || lead < 0.0) {
        return std::nullopt;
    }
    const std::array<std::vector<float>, 2> in{resampled(stereo, frames, 0, sampleRate), resampled(stereo, frames, 1, sampleRate)};
    const auto skipped = static_cast<size_t>(std::lround(lead * kTakeRate));
    if (in[0].size() <= skipped) {
        return std::nullopt;
    }
    Takes takes;
    for (size_t i = 0; i < in[0].size(); ++i) {
        takes[kOriginalTake].push_back(in[0][i]);
        takes[kOriginalTake].push_back(in[1][i]);
    }
    for (const Take take : {kPlacedTake, kRoomTake}) {
        Rendered rendered{{}, false};
        float gain = kQuiet;
        for (int attempt = 0; attempt < kTries && !rendered.untouched; ++attempt, gain /= 2.0f) {
            rendered = render(map, in, songSeconds, take == kRoomTake, gain);
        }
        takes[take] = std::move(rendered.sound);
    }
    std::array<double, kTakes> loudness{};
    double target = 0.0;
    for (size_t take = 0; take < takes.size(); ++take) {
        auto& sound = takes[take];
        sound.erase(sound.begin(), sound.begin() + static_cast<ptrdiff_t>(skipped * 2));
        float peak = 0.0f;
        for (const float value : sound) {
            peak = std::max(peak, std::fabs(value));
        }
        // 先都放大到最响再量：太轻的段落不算进响度，各份放得不一样轻，漏掉的就不一样多
        scale(sound, peak > 0.0f ? kHighest / peak : 1.0);
        const auto measured = integratedLoudness(sound, kTakeRate);
        if (!measured) {
            return std::nullopt;
        }
        loudness[take] = *measured;
        target = std::min(target, loudness[take]);
    }
    for (size_t take = 0; take < takes.size(); ++take) {
        scale(takes[take], std::pow(10.0, (target - loudness[take]) / 20.0));
    }
    return takes;
}

std::vector<uint8_t> wavOf(const std::vector<float>& stereo, int sampleRate) {
    constexpr uint32_t kChannels = 2;
    constexpr uint32_t kBytes = 3;
    constexpr double kFull = 8388607.0;
    const auto data = static_cast<uint32_t>(stereo.size() * kBytes);
    const auto rate = static_cast<uint32_t>(sampleRate);
    std::vector<uint8_t> out;
    out.reserve(44 + data);
    const auto text = [&](const char* name) { out.insert(out.end(), name, name + 4); };
    const auto number = [&](uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.push_back(static_cast<uint8_t>(value >> (8 * i)));
        }
    };
    text("RIFF");
    number(36 + data, 4);
    text("WAVE");
    text("fmt ");
    number(16, 4);
    number(1, 2);
    number(kChannels, 2);
    number(rate, 4);
    number(rate * kChannels * kBytes, 4);
    number(kChannels * kBytes, 2);
    number(8 * kBytes, 2);
    text("data");
    number(data, 4);
    for (const float value : stereo) {
        number(static_cast<uint32_t>(static_cast<int32_t>(std::lround(std::clamp(static_cast<double>(value), -1.0, 1.0) * kFull))), static_cast<int>(kBytes));
    }
    return out;
}

} // namespace neri::spatial
