#include "spatial/neri_spatial_sample.h"

#include "spatial/neri_spatial_analyzer.h"
#include "spatial/neri_spatial_takes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace neri::spatial {
namespace {

constexpr double kPi = 3.14159265358979323846;
using Sides = std::array<std::vector<float>, 2>;

/** 一遍分成这么多拍，每拍 171 毫秒 */
constexpr int kSteps = 16;
constexpr int kStep = kSampleFrames / kSteps;

enum class Tool { kWood, kShaker, kString, kDrum };
enum class Side { kLeft, kRight, kBoth };
struct Event {
    int step;
    Tool tool;
    Side side;
    /** 放在身后的那一级，见 Scene::behind */
    uint8_t behind;
    /** 音高，沙锤没有 */
    double hz;
};

constexpr uint8_t kAhead = 0;
/** 一半在前、一半在后，往多往少都还有余地 */
constexpr uint8_t kHalfway = 5;
constexpr uint8_t kAfter = kShareLevels - 1;

/** 从第 first 拍起绕一圈：左前、右前、右后、左后 */
std::vector<Event> circle(Tool tool, int first) {
    constexpr double kHz = 620.0;
    return {{first, tool, Side::kLeft, kAhead, kHz}, {first + 2, tool, Side::kRight, kAhead, kHz * 1.122}, {first + 4, tool, Side::kRight, kAfter, kHz * 1.122}, {first + 6, tool, Side::kLeft, kAfter, kHz}};
}

std::vector<Event> eventsOf(Sample which) {
    std::vector<Event> out;
    const auto turn = [&](Tool tool, int first) {
        const auto more = circle(tool, first);
        out.insert(out.end(), more.begin(), more.end());
    };
    switch (which) {
    case Sample::kSpread:
        for (int at = 0; at < 8; ++at) {
            const Side side = at % 2 == 1 ? Side::kBoth : at % 4 == 0 ? Side::kLeft : Side::kRight;
            out.push_back({at * 2, Tool::kWood, side, kHalfway, side == Side::kBoth ? 740.0 : 620.0});
            out.push_back({at * 2 + 1, Tool::kShaker, side, kHalfway, 0.0});
        }
        break;
    case Sample::kKnocks:
        turn(Tool::kWood, 0);
        turn(Tool::kWood, 8);
        break;
    case Sample::kShakers:
        turn(Tool::kShaker, 0);
        turn(Tool::kShaker, 8);
        break;
    case Sample::kTurning:
        turn(Tool::kWood, 0);
        turn(Tool::kShaker, 8);
        break;
    case Sample::kBeat:
        for (const int step : {0, 6, 8, 14}) {
            out.push_back({step, Tool::kDrum, Side::kBoth, kAhead, 52.0});
        }
        for (const auto& [step, hz] : {std::pair{2, 65.41}, {4, 82.41}, {10, 73.42}, {12, 98.0}}) {
            out.push_back({step, Tool::kString, Side::kBoth, kAhead, hz});
        }
        for (int at = 0; at < 8; ++at) {
            out.push_back({at * 2 + 1, Tool::kShaker, at % 2 == 0 ? Side::kLeft : Side::kRight, kAhead, 0.0});
        }
        break;
    }
    return out;
}

/** 渲染前先放轻，限幅器就不会动；最后再统一放到 kListeningLoudness */
constexpr double kQuiet = 0.1;
/** 摆位变到下一处要提前这么多秒，不然那一下的开头还留在原处 */
constexpr double kEarly = 0.06;
/** 接缝处用这么多帧淡着换 */
constexpr int kSeam = 960;
/** 中间的声音散开多少 dB，照原本最挤的歌 */
constexpr float kOpen = 7.0f;

/** 响一下，从开头到听不见。同样的声音每次都一样 */
std::vector<double> strike(const Event& event) {
    constexpr int kLong = 4 * kStep;
    std::vector<double> out(kLong);
    uint32_t dice = 20270102;
    double slow = 0.0;
    double smooth = 0.0;
    double turned = 0.0;
    const auto at = [](double hz, double t) { return std::sin(2.0 * kPi * hz * t); };
    for (int i = 0; i < kLong; ++i) {
        const double t = static_cast<double>(i) / kSampleRate;
        double value = 0.0;
        switch (event.tool) {
        case Tool::kWood:
            // 木头的泛音不是整数倍，越高的停得越快
            value = 0.5 * std::exp(-t * 20.0) * at(event.hz, t) + 0.3 * std::exp(-t * 32.0) * at(event.hz * 1.68, t) + 0.15 * std::exp(-t * 55.0) * at(event.hz * 3.79, t) +
                    0.4 * std::exp(-t * 13.0) * at(event.hz / 2.0, t);
            break;
        case Tool::kShaker: {
            dice ^= dice << 13;
            dice ^= dice >> 17;
            dice ^= dice << 5;
            const double noise = static_cast<double>(dice) / 2147483648.0 - 1.0;
            // 两个一阶滤波器，留下约 2 到 12 kHz
            slow += (noise - slow) * 0.23;
            smooth += (noise - slow - smooth) * 0.8;
            value = 1.1 * (1.0 - std::exp(-t / 0.006)) * std::exp(-t / 0.055) * smooth;
            break;
        }
        case Tool::kString:
            for (int k = 1; k <= 10; ++k) {
                value += 0.7 * std::exp(-t * (3.5 + 2.0 * k)) / k * at(event.hz * k, t);
            }
            break;
        case Tool::kDrum:
            // 一开始高，很快落到鼓面的音高
            turned += event.hz * (1.0 + 2.5 * std::exp(-t / 0.018)) / kSampleRate;
            value = 1.1 * std::exp(-t * 11.0) * std::sin(2.0 * kPi * turned);
            break;
        }
        // 头 1 毫秒淡入，没有“啪”的一声；结尾收到零
        out[static_cast<size_t>(i)] = value * std::min({1.0, t / 0.001, static_cast<double>(kLong - i) / kStep});
    }
    return out;
}

/** 连着两遍，第二遍就和一直循环着听到的一样 */
Sides loopOf(const std::vector<Event>& events) {
    Sides out{std::vector<float>(2 * kSampleFrames), std::vector<float>(2 * kSampleFrames)};
    for (const Event& event : events) {
        const std::vector<double> sound = strike(event);
        const double gain = event.side == Side::kBoth ? kQuiet * std::sqrt(0.5) : kQuiet;
        for (size_t side = 0; side < out.size(); ++side) {
            if (event.side == (side == 0 ? Side::kRight : Side::kLeft)) {
                continue;
            }
            for (size_t i = 0; i < sound.size(); ++i) {
                const size_t to = (static_cast<size_t>(event.step * kStep) + i) % kSampleFrames;
                for (const size_t turn : {size_t{0}, size_t{kSampleFrames}}) {
                    out[side][turn + to] += static_cast<float>(gain * sound[i]);
                }
            }
        }
    }
    return out;
}

/** 照歌的办法分析，只是六种乐器里全当成别的乐器，放在前面还是身后由 events 定 */
std::shared_ptr<const SpatialMap> mapOf(const std::vector<Event>& events, const Sides& sound) {
    SpatialSong song(kSampleRate);
    song.push(sound[0].data(), sound[1].data(), static_cast<int>(sound[0].size()));
    song.finish();
    std::vector<float> shares;
    for (int cell = 0; cell < song.cells(); ++cell) {
        shares.insert(shares.end(), static_cast<size_t>(SharesNet::kStems - 1) * kFineBands, 0.0f);
        shares.insert(shares.end(), kFineBands, 1.0f);
    }
    SceneMaker maker;
    maker.add(song, shares);
    Scene scene = maker.finish(song.loudness());
    scene.recipe = Recipe{};
    scene.recipe.openAround = kOpen;
    for (size_t cell = 0; cell < scene.behind.size(); ++cell) {
        const double seconds = (static_cast<double>(cell) * kFramesPerCell + 0.5 + kFrameDelay) * kFrameSeconds + kEarly;
        const int step = static_cast<int>(seconds * kSampleRate / kStep) % kSteps;
        // 这一拍没有声音的，还听着上一下的尾巴
        const auto latest = std::max_element(events.begin(), events.end(), [&](const Event& a, const Event& b) { return (a.step + kSteps - step - 1) % kSteps < (b.step + kSteps - step - 1) % kSteps; });
        scene.behind[cell].fill(latest->behind);
    }
    const auto data = scene.encode();
    return SpatialMap::decode(data.data(), data.size());
}

} // namespace

std::vector<float> sampleOf(Sample which, const Heard& heard, const Listener& listener) {
    constexpr int kBlock = 1024;
    constexpr int kAll = 2 * kSampleFrames;
    const std::vector<Event> events = eventsOf(which);
    const Sides sound = loopOf(events);
    Taste usual = heard.taste;
    usual.way = Taste::Way::kPlaced;
    usual.calibrate = false;
    SpatialRenderer renderer(mapOf(events, sound), kSampleRate, kBlock, listener.room);
    renderer.season(usual);
    renderer.hear(listener.ears);
    const auto width = static_cast<size_t>(renderer.channels());
    std::vector<float> twice(static_cast<size_t>(kAll) * width);
    int got = 0;
    const auto collect = [&] {
        for (int part = 1; part > 0 && got < kAll; got += part) {
            part = renderer.pull(twice.data() + static_cast<size_t>(got) * width, kAll - got);
        }
    };
    for (int at = 0; at < kAll;) {
        at += renderer.push(sound[0].data() + at, sound[1].data() + at, std::min(kBlock, kAll - at));
        collect();
    }
    renderer.finish();
    collect();

    // 头一遍开头还没有前面传来的反射，取第二遍；结尾淡着换成头一遍的结尾，它后面接的正好是第二遍的开头
    std::vector<float> out(twice.begin() + static_cast<ptrdiff_t>(kSampleFrames * width), twice.end());
    for (size_t i = 0; i < static_cast<size_t>(kSeam) * width; ++i) {
        const float part = static_cast<float>(i / width + 1) / kSeam;
        const size_t at = out.size() - static_cast<size_t>(kSeam) * width + i;
        out[at] += (twice[at] - out[at]) * part;
    }
    if (heard.squeezed) {
        squeeze(out, renderer.channels());
    }
    if (const auto loudness = integratedLoudness(out, kSampleRate, renderer.channels())) {
        const auto gain = static_cast<float>(std::pow(10.0, (kListeningLoudness - *loudness) / 20.0));
        for (float& value : out) {
            value *= gain;
        }
    }
    return out;
}

} // namespace neri::spatial
