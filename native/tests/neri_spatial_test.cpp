#include "spatial/neri_spatial_analyzer.h"
#include "spatial/neri_spatial_coder.h"
#include "spatial/neri_spatial_head.h"
#include "spatial/neri_spatial_renderer.h"
#include "spatial/neri_spatial_sample.h"
#include "spatial/neri_spatial_takes.h"
#include "spatial/neri_spatial_trial.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <limits>
#include <new>
#include <thread>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

using namespace neri::spatial;

namespace {

std::atomic<long> allocations{0};
/** 现在占着多少字节，和这段时间里最多占过多少 */
std::atomic<long> heldBytes{0}, peakBytes{0};
/** 大于等于 0 时，别的线程再分配这么多次就没有内存了 */
std::atomic<long> allocationsLeft{-1};
const std::thread::id kMain = std::this_thread::get_id();

#define CHECK(condition)                                                                      \
    do {                                                                                      \
        if (!(condition)) {                                                                   \
            std::fprintf(stderr, "%s:%d CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
            return false;                                                                     \
        }                                                                                     \
    } while (0)

constexpr double kPi = 3.14159265358979323846;

class Random {
public:
    explicit Random(uint32_t seed) : state_(seed) {}
    uint32_t next() {
        state_ = state_ * 1664525u + 1013904223u;
        return state_ >> 8;
    }
    float noise() { return static_cast<float>(next() % 20001u) / 10000.0f - 1.0f; }

private:
    uint32_t state_;
};

using Stereo = std::array<std::vector<float>, 2>;

Stereo silence(size_t frames) { return {std::vector<float>(frames), std::vector<float>(frames)}; }

/** 一秒几下的包络，响度有起伏才能核对时间差 */
float pulse(double seconds, double rate, uint32_t seed) {
    Random random(seed + static_cast<uint32_t>(seconds * rate) * 7919u);
    return 0.15f + 0.85f * static_cast<float>(random.next() % 1000u) / 1000.0f;
}

/** 正中间的“人声”：带泛音，音量起伏 */
Stereo middleVoice(size_t frames, double rate, double from = 0.0) {
    Stereo out = silence(frames);
    for (size_t i = 0; i < frames; ++i) {
        const double t = from + static_cast<double>(i) / rate;
        double value = 0.0;
        for (int harmonic = 2; harmonic <= 12; ++harmonic) {
            value += std::sin(2.0 * kPi * 220.0 * harmonic * t) / harmonic;
        }
        out[0][i] = out[1][i] = static_cast<float>(0.15 * value) * pulse(t, 3.0, 11);
    }
    return out;
}

/** 左右互不相干的“伴奏” */
Stereo wideBacking(size_t frames, double rate, uint32_t seed = 5) {
    Stereo out = silence(frames);
    for (int channel = 0; channel < 2; ++channel) {
        Random random(seed + static_cast<uint32_t>(channel) * 77u);
        float low = 0.0f;
        for (size_t i = 0; i < frames; ++i) {
            low += 0.3f * (random.noise() - low);
            out[channel][i] = 0.25f * low * pulse(static_cast<double>(i) / rate, 4.0, seed);
        }
    }
    return out;
}

Stereo add(const Stereo& a, const Stereo& b) {
    Stereo out = a;
    for (int channel = 0; channel < 2; ++channel) {
        for (size_t i = 0; i < out[channel].size(); ++i) {
            out[channel][i] += b[channel][i];
        }
    }
    return out;
}

enum Stem { kVoice, kDrums, kBass, kGuitar, kPiano, kOther, kStems };

using Mix = std::array<float, kStems>;

/** 每一格每个频带都是同一份占比 */
std::vector<float> evenShares(const SpatialSong& song, const Mix& mix) {
    std::vector<float> out;
    for (int cell = 0; cell < song.cells(); ++cell) {
        for (const float part : mix) {
            out.insert(out.end(), kFineBands, part);
        }
    }
    return out;
}

std::unique_ptr<SpatialSong> listen(const Stereo& mix, double rate, int step = 5000) {
    auto song = std::make_unique<SpatialSong>(rate);
    const int frames = static_cast<int>(mix[0].size());
    for (int at = 0; at < frames; at += step) {
        song->push(&mix[0][at], &mix[1][at], std::min(step, frames - at));
    }
    song->finish();
    return song;
}

std::shared_ptr<const SpatialMap> decode(const Scene& scene) {
    const auto data = scene.encode();
    return SpatialMap::decode(data.data(), data.size());
}

Scene sceneOf(const SpatialSong& song, const std::vector<float>& shares) {
    SceneMaker maker;
    maker.add(song, shares);
    return maker.finish(song.loudness());
}

/** 只留下摆在哪里；该不该拆、按歌校准多少另外测 */
Scene onlyPlaces(Scene scene) {
    scene.recipe.plain = false;
    scene.recipe.low = scene.recipe.high = scene.recipe.lift = 0.0f;
    scene.recipe.topMiddle = scene.recipe.topEar = Recipe::kQuiet;
    return scene;
}

/** 占比整首不变时的摆法 */

std::shared_ptr<const SpatialMap> mapOf(const Stereo& mix, const Mix& shares, double rate = 44100.0) {
    const auto song = listen(mix, rate);
    return decode(onlyPlaces(sceneOf(*song, evenShares(*song, shares))));
}

constexpr Mix kOnlyVoice{1.0f};
constexpr Mix kOnlyDrums{0.0f, 1.0f};
constexpr Mix kOnlyOther{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
constexpr Mix kHalfVoice{0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f};

std::vector<float> renderAll(SpatialRenderer& renderer, const Stereo& in, uint32_t seed = 3) {
    Random random(seed);
    const int frames = static_cast<int>(in[0].size());
    const auto channels = static_cast<size_t>(renderer.channels());
    std::vector<float> out(static_cast<size_t>(frames) * channels);
    int got = 0;
    for (int at = 0; at < frames;) {
        at += renderer.push(&in[0][at], &in[1][at], std::min<int>(1 + static_cast<int>(random.next() % 1024u), frames - at));
        got += renderer.pull(&out[static_cast<size_t>(got) * channels], 1 + static_cast<int>(random.next() % 1500u));
    }
    renderer.finish();
    got += renderer.pull(&out[static_cast<size_t>(got) * channels], frames - got);
    out.resize(static_cast<size_t>(got + renderer.available()) * channels);
    return out;
}

/** 一个声道的能量；自己渲染的只有左右耳两个声道 */
double power(const std::vector<float>& out, int channel, size_t from = 0, int channels = SpatialRenderer::kChannels) {
    double sum = 0.0;
    for (size_t i = from * static_cast<size_t>(channels) + static_cast<size_t>(channel); i < out.size(); i += static_cast<size_t>(channels)) {
        sum += static_cast<double>(out[i]) * out[i];
    }
    return sum;
}

double power(const std::vector<float>& one) {
    double sum = 0.0;
    for (const float value : one) {
        sum += static_cast<double>(value) * value;
    }
    return sum;
}

bool testCoderRoundTrip() {
    Random random(1);
    std::vector<uint8_t> data;
    std::vector<int> symbols(50000);
    std::vector<int> contexts(symbols.size());
    for (size_t i = 0; i < symbols.size(); ++i) {
        contexts[i] = static_cast<int>(random.next() % 7u);
        // 一半几乎总是 0，另一半均匀，进位和长串的 255 都会遇到
        symbols[i] = contexts[i] < 4 ? static_cast<int>(random.next() % 40u == 0 ? random.next() % 32u : 0u) : static_cast<int>(random.next() % 32u);
    }
    {
        RangeEncoder coder(data);
        SymbolModel<5> model(7);
        for (size_t i = 0; i < symbols.size(); ++i) {
            model.encode(coder, contexts[i], symbols[i]);
        }
        coder.finish();
    }
    CHECK(data.size() < symbols.size() * 5 / 8);
    RangeDecoder coder(data.data(), data.size());
    SymbolModel<5> model(7);
    for (size_t i = 0; i < symbols.size(); ++i) {
        CHECK(model.decode(coder, contexts[i]) == symbols[i]);
    }
    CHECK(!coder.overrun());
    CHECK(coder.finished());
    return true;
}

Scene randomScene(Random& random, int cells) {
    Scene scene;
    scene.recipe.openFront = static_cast<float>(random.next() % 70u) * 0.05f;
    scene.recipe.openAround = static_cast<float>(random.next() % 140u) * 0.05f;
    scene.recipe.lift = (static_cast<float>(random.next() % 121u) - 60.0f) * 0.1f;
    scene.recipe.sung = static_cast<float>(random.next() % 256u) / 255.0f;
    scene.recipe.topMiddle = (static_cast<float>(random.next() % 200u) - 100.0f) * 0.1f;
    scene.recipe.topEar = (static_cast<float>(random.next() % 200u) - 100.0f) * 0.1f;
    for (Rises* rises : {&scene.recipe.middleRises, &scene.recipe.earRises}) {
        for (float& rise : *rises) {
            rise = static_cast<float>(random.next() % 241u) * 0.025f;
        }
    }
    scene.recipe.plain = random.next() % 2u == 0;
    scene.recipe.low = static_cast<float>(random.next() % 30u) * 0.1f - 1.5f;
    scene.recipe.high = static_cast<float>(random.next() % 30u) * 0.1f - 1.5f;
    for (auto& place : scene.sounds) {
        for (auto& sound : place) {
            sound = {random.noise(), random.noise(), std::fabs(random.noise())};
        }
    }
    scene.middle.resize(static_cast<size_t>(cells));
    scene.around.resize(static_cast<size_t>(cells));
    scene.behind.resize(static_cast<size_t>(cells));
    for (int cell = 0; cell < cells; ++cell) {
        for (int band = 0; band < kFineBands; ++band) {
            scene.middle[cell][band] = static_cast<uint8_t>(random.next() % kShareLevels);
            scene.around[cell][band] = static_cast<uint8_t>(random.next() % kShareLevels);
            scene.behind[cell][band] = static_cast<uint8_t>(random.next() % kShareLevels);
        }
    }
    for (int i = 0; i < cells * kFramesPerCell; ++i) {
        scene.loud.push_back(static_cast<uint8_t>(random.next() % 64u));
    }
    return scene;
}

bool testMapRoundTrip() {
    Random random(2);
    const Scene scene = randomScene(random, 151);
    const auto map = decode(scene);
    CHECK(map != nullptr);
    CHECK(map->cells() == 151);
    CHECK(map->frames() == 302);
    CHECK(std::fabs(map->recipe().openFront - scene.recipe.openFront) < 0.001f);
    CHECK(std::fabs(map->recipe().openAround - scene.recipe.openAround) < 0.001f);
    CHECK(map->recipe().plain == scene.recipe.plain);
    CHECK(std::fabs(map->recipe().low - scene.recipe.low) < 0.06f);
    CHECK(std::fabs(map->recipe().high - scene.recipe.high) < 0.06f);
    CHECK(std::fabs(map->recipe().lift - scene.recipe.lift) < 0.001f);
    CHECK(std::fabs(map->recipe().sung - scene.recipe.sung) < 0.001f);
    CHECK(std::fabs(map->recipe().topMiddle - scene.recipe.topMiddle) < 0.001f);
    CHECK(std::fabs(map->recipe().topEar - scene.recipe.topEar) < 0.001f);
    for (int strength = 0; strength < kStrengths; ++strength) {
        CHECK(std::fabs(map->recipe().middleRises[strength] - scene.recipe.middleRises[strength]) < 0.001f);
        CHECK(std::fabs(map->recipe().earRises[strength] - scene.recipe.earRises[strength]) < 0.001f);
    }
    for (int place = 0; place < kPlaces; ++place) {
        for (int group = 0; group < kGroups; ++group) {
            const PlaceSound& want = scene.sounds[place][group];
            const PlaceSound& got = map->sounds()[place][group];
            CHECK(std::fabs(want.lean - got.lean) < 0.005f && std::fabs(want.same - got.same) < 0.005f && std::fabs(want.part - got.part) < 0.003f);
        }
    }
    constexpr float kTop = kShareLevels - 1;
    for (int cell = 0; cell < map->cells(); ++cell) {
        for (int band = 0; band < kFineBands; ++band) {
            const auto middle = static_cast<float>(scene.middle[cell][band]) / kTop;
            CHECK(map->middle(cell, band) == middle);
            CHECK(std::fabs(map->around(cell, band) - (1.0f - middle) * static_cast<float>(scene.around[cell][band]) / kTop) < 1e-6f);
            const float behind = static_cast<float>(scene.behind[cell][band]) / kTop;
            CHECK(map->around(cell, band) == 0.0f || std::fabs(map->behind(cell, band) - kMostBehind * behind * behind) < 1e-6f);
        }
    }
    for (int frame = 0; frame < map->frames(); ++frame) {
        CHECK(map->loudness(frame) == static_cast<float>(scene.loud[frame]) * kLoudStep + kLoudFloor);
    }
    CHECK(Scene{}.encode().empty());
    return true;
}

bool testDamagedMapIsRefused() {
    Random random(3);
    const auto good = randomScene(random, 20).encode();
    CHECK(SpatialMap::decode(good.data(), good.size()) != nullptr);
    CHECK(SpatialMap::decode(nullptr, 0) == nullptr);
    for (size_t size = 0; size < good.size(); size += 7) {
        CHECK(SpatialMap::decode(good.data(), size) == nullptr);
    }
    for (size_t at = 0; at < good.size(); at += 5) {
        auto bad = good;
        bad[at] ^= 0x10;
        CHECK(SpatialMap::decode(bad.data(), bad.size()) == nullptr);
    }
    return true;
}

/** 格数不在校验和里，改大改小都要认出来。结尾是静音时多一格少一格内容完全一样，那不算坏 */
bool testWrongLengthIsRefused() {
    for (const bool quiet : {false, true}) {
        Random random(4);
        Scene scene = randomScene(random, 2000);
        if (quiet) {
            scene.middle.assign(2000, {});
            scene.around.assign(2000, {});
            scene.behind.assign(2000, {});
            scene.loud.assign(4000, 0);
        }
        const auto good = scene.encode();
        CHECK(SpatialMap::decode(good.data(), good.size()) != nullptr);
        for (uint32_t cells = 1; cells < 4096; cells += cells < 1990 || cells > 2010 ? 13 : 1) {
            auto bad = good;
            bad[8] = static_cast<uint8_t>(cells);
            bad[9] = static_cast<uint8_t>(cells >> 8);
            const bool accepted = SpatialMap::decode(bad.data(), bad.size()) != nullptr;
            CHECK(cells == 2000 ? accepted : !accepted || (quiet && cells >= 1998 && cells <= 2002));
        }
    }
    return true;
}

/** 环绕音箱的低音在耳边会发虚，分析时就不能分出去；自己渲染时低音也不经过头部，往上的全都要经过 */
bool testBassStaysInFront() {
    const double rate = 48000.0;
    const auto heard = [&](double hz, Room room) {
        Stereo in = silence(static_cast<size_t>(rate * 2));
        for (size_t i = 0; i < in[0].size(); ++i) {
            in[0][i] = static_cast<float>(0.3 * std::sin(2.0 * kPi * hz * static_cast<double>(i) / rate));
        }
        SpatialRenderer renderer(mapOf(in, kOnlyOther, rate), rate, 1024, room);
        // 只放一个音高时，房间声会和它互相抵消，看不出摆在哪里
        Taste taste;
        taste.room = 0.0f;
        renderer.season(taste);
        const auto out = renderAll(renderer, in);
        const size_t from = 9600;
        const auto of = [&](int channel) { return power(out, channel, from, renderer.channels()); };
        // 只有左边有声音：自己渲染时看右耳听到多少，交给系统时看离开前面的有多少
        return room == Room::kOwn ? of(1) / of(0) : (of(2) + of(4) + of(5)) / of(0);
    };
    for (const Room room : {Room::kOwn, Room::kFromSystem}) {
        for (const double hz : {40.0, 80.0, 105.0}) {
            CHECK(heard(hz, room) < 1e-3);
        }
        // 左右完全不同是最宽的歌，也要全部摆位：有一半原样进耳朵的话，另一只耳朵听到的不到 0.1
        CHECK(heard(400.0, room) > 0.3);
    }
    return true;
}

/** 全部留在前方的摆法 */
std::shared_ptr<const SpatialMap> flatMap(int cells) {
    Scene scene;
    scene.middle.assign(static_cast<size_t>(cells), {});
    scene.around.assign(static_cast<size_t>(cells), {});
    scene.behind.assign(static_cast<size_t>(cells), {});
    scene.loud.assign(static_cast<size_t>(cells) * kFramesPerCell, 0);
    return decode(scene);
}

/** 补音色不能挪动时间：一声脉冲出来以后，左右两边必须对称，正中就在原来的位置 */
bool testSoundKeepsItsTiming() {
    Random random(8);
    const Scene spread = randomScene(random, 60);
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        const auto frames = static_cast<size_t>(rate * 1.3) + 17;
        const size_t at = frames / 2;
        Stereo in = silence(frames);
        in[0][at] = 0.5f;
        for (const auto& map : {flatMap(100), decode(spread)}) {
            SpatialRenderer renderer(map, rate, 1024, Room::kFromSystem);
            CHECK(renderer.valid());
            const auto out = renderAll(renderer, in);
            CHECK(out.size() == frames * 6);
            for (const int channel : {0, 2, 4}) {
                const auto value = [&](size_t i) { return std::fabs(out[i * 6 + static_cast<size_t>(channel)]); };
                for (size_t i = 0; i < frames; ++i) {
                    CHECK(value(i) <= value(at));
                }
                for (size_t k = 1; k < 200; ++k) {
                    CHECK(std::fabs(value(at + k) - value(at - k)) < 0.02f);
                }
            }
            CHECK(power(out, 3) == 0.0);
            CHECK(power(out, 5) < 1e-9);
        }
    }
    return true;
}

bool testLatencyIsEnough() {
    for (const double rate : {8000.0, 11025.0, 16000.0, 22050.0, 24000.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0}) {
        SpatialRenderer renderer(flatMap(100), rate, 1024);
        const Stereo in = wideBacking(static_cast<size_t>(renderer.latency()) + 1024 * 300, rate);
        int fed = 0;
        while (fed < renderer.latency()) {
            fed += renderer.push(&in[0][fed], &in[1][fed], std::min(1024, renderer.latency() - fed));
        }
        std::vector<float> out(1024 * SpatialRenderer::kEars);
        const std::array<int, 7> sizes{1, 480, 1024, 7, 960, 333, 1000};
        for (size_t round = 0; round < 300; ++round) {
            // 各种长短混着取，再一直取同样长的，凑不满一步的零头才都会遇到
            const int want = round < 100 ? sizes[round % sizes.size()] : round < 200 ? 1000 : 1024;
            CHECK(renderer.push(&in[0][fed], &in[1][fed], want) == want);
            fed += want;
            CHECK(renderer.available() >= want);
            CHECK(renderer.pull(out.data(), want) == want);
        }
    }
    return true;
}

/** 播放端一直不取，也不能丢掉已经收下的声音 */
bool testNothingIsLostWhenTheOutputWaits() {
    const auto frames = static_cast<size_t>(44100 * 3);
    const Stereo voice = middleVoice(frames, 44100.0);
    const auto map = mapOf(voice, kHalfVoice);
    CHECK(map != nullptr);
    SpatialRenderer renderer(map, 44100.0, 512);
    int taken = 0;
    for (int part = -1; part != 0; taken += std::max(0, part)) {
        part = renderer.push(&voice[0][static_cast<size_t>(taken)], &voice[1][static_cast<size_t>(taken)], 512);
    }
    CHECK(taken > renderer.latency());
    renderer.finish();
    CHECK(renderer.available() == taken);
    std::vector<float> out(static_cast<size_t>(taken) * SpatialRenderer::kEars);
    CHECK(renderer.pull(out.data(), taken) == taken);
    // 环形队列要是被写过头，前面的声音会被后面的盖掉
    SpatialRenderer steady(map, 44100.0, 512);
    std::vector<float> expected;
    std::vector<float> block(512 * SpatialRenderer::kEars);
    const auto drain = [&] {
        for (int got = 1; got > 0;) {
            got = steady.pull(block.data(), 512);
            expected.insert(expected.end(), block.begin(), block.begin() + got * SpatialRenderer::kEars);
        }
    };
    for (int at = 0; at < taken;) {
        at += steady.push(&voice[0][static_cast<size_t>(at)], &voice[1][static_cast<size_t>(at)], std::min(512, taken - at));
        drain();
    }
    steady.finish();
    drain();
    CHECK(expected == out);
    return true;
}

/** 两只耳朵一共收到多少能量，按频段。从音箱放出来的各声道两两之间的关系都算上，和渲染里的公式无关 */
std::array<double, kGroups> atTheEars(const std::vector<float>& heard, double rate, Room room) {
    const size_t channels = room == Room::kOwn ? SpatialRenderer::kEars : SpatialRenderer::kChannels;
    const int size = windowSizeFor(rate);
    neri::vocalsep::RealFft fft(size);
    const auto bands = bandsOfBins(size, rate);
    std::array<std::vector<float>, 6> re;
    std::array<std::vector<float>, 6> im;
    for (int i = 0; i < 6; ++i) {
        re[i].resize(static_cast<size_t>(size / 2 + 1));
        im[i].resize(re[i].size());
    }
    std::vector<float> block(static_cast<size_t>(size));
    std::array<double, kGroups> out{};
    constexpr std::array<size_t, 6> kChannel{0, 1, 2, 4, 5, 3};
    for (size_t from = 0; from + block.size() <= heard.size() / channels; from += block.size() / 2) {
        for (size_t i = 0; i < channels; ++i) {
            for (size_t k = 0; k < block.size(); ++k) {
                block[k] = heard[(from + k) * channels + kChannel[i]] * static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(k) / size));
            }
            fft.forward(block.data(), re[i].data(), im[i].data());
        }
        for (size_t bin = 0; bin < re[0].size(); ++bin) {
            if (bands[bin] < 0) {
                continue;
            }
            const Ear& ear = earTable()[bands[bin]];
            const auto both = [&](int a, int b) { return static_cast<double>(re[a][bin]) * re[b][bin] + static_cast<double>(im[a][bin]) * im[b][bin]; };
            // 反射比直达声晚，两路之间的相位差也要算，只算实部会多出几分之一分贝
            const auto turn = [&](int a, int b) { return static_cast<double>(im[a][bin]) * re[b][bin] - static_cast<double>(re[a][bin]) * im[b][bin]; };
            const auto cross = [&](float real, float imaginary, int a, int b) { return 2.0 * (real * both(a, b) - imaginary * turn(a, b)); };
            double& sum = out[groupOf(bands[bin])];
            if (room == Room::kOwn) {
                sum += both(0, 0) + both(1, 1);
                continue;
            }
            sum += ear.front * (both(0, 0) + both(1, 1)) + ear.centre * both(2, 2) + ear.side * (both(3, 3) + both(4, 4)) + 2.0 * ear.frontPair * both(0, 1) + 2.0 * ear.sidePair * both(3, 4);
            sum += cross(ear.centreFrontRe, ear.centreFrontIm, 2, 0) + cross(ear.centreFrontRe, ear.centreFrontIm, 2, 1);
            sum += cross(ear.centreSideRe, ear.centreSideIm, 2, 3) + cross(ear.centreSideRe, ear.centreSideIm, 2, 4);
            sum += cross(ear.sameRe, ear.sameIm, 0, 3) + cross(ear.sameRe, ear.sameIm, 1, 4) + cross(ear.acrossRe, ear.acrossIm, 0, 4) + cross(ear.acrossRe, ear.acrossIm, 1, 3);
        }
    }
    return out;
}

/** 换了位置以后，每个频段到耳边都要和原来一样响，不然人声会显得远、整首会变亮 */
bool testEveryPlaceIsAsLoudAsBefore() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 8);
    Stereo in = wideBacking(frames, rate);
    Random random(21);
    for (size_t i = 0; i < frames; ++i) {
        // 左右有一部分相同，单独留意互相关有没有算进去
        const float both = 0.05f * random.noise();
        for (auto& channel : in) {
            channel[i] = channel[i] * 0.3f + 0.05f * random.noise() + both;
        }
    }
    std::vector<float> plain(frames * 6);
    for (size_t i = 0; i < frames; ++i) {
        plain[i * 6] = in[0][i];
        plain[i * 6 + 1] = in[1][i];
    }
    // 参照是同样的能量不经过耳朵：把耳形表换成 1
    const int size = windowSizeFor(rate);
    neri::vocalsep::RealFft fft(size);
    const auto bands = bandsOfBins(size, rate);
    std::array<double, kGroups> before{};
    std::vector<float> block(static_cast<size_t>(size));
    std::vector<float> re(block.size() / 2 + 1);
    std::vector<float> im(re.size());
    for (size_t from = 0; from + block.size() <= frames; from += block.size() / 2) {
        for (const auto& channel : in) {
            for (size_t k = 0; k < block.size(); ++k) {
                block[k] = channel[from + k] * static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(k) / size));
            }
            fft.forward(block.data(), re.data(), im.data());
            for (size_t bin = 0; bin < re.size(); ++bin) {
                if (bands[bin] >= 0) {
                    before[groupOf(bands[bin])] += static_cast<double>(re[bin]) * re[bin] + static_cast<double>(im[bin]) * im[bin];
                }
            }
        }
    }
    for (const Mix& mix : {kOnlyVoice, kOnlyDrums, kOnlyOther}) {
        for (const auto& [where, room] : {std::pair(Room::kFromSystem, 0.0f), std::pair(Room::kOwn, 0.0f), std::pair(Room::kOwn, 1.0f)}) {
            const auto song = listen(in, rate);
            Scene scene = onlyPlaces(sceneOf(*song, evenShares(*song, mix)));
            SpatialRenderer renderer(decode(scene), rate, 1024, where);
            Taste taste;
            taste.room = room;
            renderer.season(taste);
            const auto after = atTheEars(renderAll(renderer, in), rate, where);
            const bool placed = where == Room::kOwn && mix != kOnlyVoice;
            double whole = 0.0;
            int first = 6;
            // 250 Hz 以下一半直接送、一半从音箱放，不是这里要看的
            while (groupCentre(first) < 260.0) {
                ++first;
            }
            for (int group = first; group < kGroups - 1; ++group) {
                const double change = 10.0 * std::log10(after[group] / before[group]) - 20.0 * std::log10(where == Room::kOwn ? SpatialRenderer::kOwnHeadroom : SpatialRenderer::kHeadroom);
                // 自己渲染时还有方向带来的音色：前后各有多少，就在两条曲线之间
                const auto turned = [&](Speaker speaker) { return placed ? 20.0 * std::log10(turnedTone(speaker, groupCentre(group))) : 0.0; };
                CHECK(change > std::min(turned(kFrontSpeaker), turned(kAroundSpeaker)) - 1.25);
                CHECK(change < std::max(turned(kFrontSpeaker), turned(kAroundSpeaker)) + 1.25);
                whole += change / (kGroups - 1 - first);
            }
            // 方向带来的音色、房间声都不能让整首变响变轻
            CHECK(std::fabs(whole) < 0.25);
        }
    }
    return true;
}

/** 右耳比左耳晚多少毫秒：只看 800 赫兹以下，错开多少时两边最像 */
double laterOnTheRight(const std::vector<float>& ears, double rate, size_t from) {
    std::array<std::vector<float>, 2> low;
    for (size_t ear = 0; ear < 2; ++ear) {
        std::array<double, 3> held{};
        const double keep = std::exp(-2.0 * kPi * 800.0 / rate);
        for (size_t i = from * 2 + ear; i < ears.size(); i += 2) {
            double value = ears[i];
            for (double& stage : held) {
                value = stage += (1.0 - keep) * (value - stage);
            }
            low[ear].push_back(static_cast<float>(value));
        }
    }
    const int most = static_cast<int>(rate * 0.0015);
    std::vector<double> alike;
    for (int shift = -most; shift <= most; ++shift) {
        double sum = 0.0;
        for (size_t i = static_cast<size_t>(most); i + static_cast<size_t>(most) < low[0].size(); ++i) {
            sum += low[0][i] * low[1][static_cast<size_t>(static_cast<int>(i) + shift)];
        }
        alike.push_back(sum);
    }
    const auto best = static_cast<size_t>(std::max_element(alike.begin() + 1, alike.end() - 1) - alike.begin());
    const double bend = (alike[best - 1] - alike[best + 1]) / (2.0 * (alike[best - 1] - 2.0 * alike[best] + alike[best + 1]));
    return (static_cast<double>(best) + bend - most) / rate * 1000.0;
}

/** 头越大，旁边的乐器到两只耳朵差得越久；人声不动，也不会因此变响变轻 */
bool testHeadSizeMovesOnlyTheSides() {
    const double rate = 48000.0;
    const auto frames = static_cast<size_t>(rate * 4);
    const auto play = [&](const Stereo& in, const Mix& mix, float head) {
        const auto song = listen(in, rate);
        SpatialRenderer renderer(decode(onlyPlaces(sceneOf(*song, evenShares(*song, mix)))), rate, 1024);
        Taste taste;
        taste.room = 0.0f;
        taste.head = head;
        renderer.season(taste);
        return renderAll(renderer, in);
    };
    Stereo left = wideBacking(frames, rate);
    left[1].assign(frames, 0.0f);
    std::array<double, 3> late{};
    std::array<double, 3> loud{};
    const std::array<float, 3> sizes{0.85f, 1.0f, 1.15f};
    for (size_t i = 0; i < sizes.size(); ++i) {
        const auto out = play(left, kOnlyOther, sizes[i]);
        late[i] = laterOnTheRight(out, rate, static_cast<size_t>(rate));
        loud[i] = *integratedLoudness(out, 48000);
    }
    CHECK(late[1] > 0.3 && late[1] < 0.65);
    CHECK(std::fabs(late[0] / late[1] - 0.85) < 0.03 && std::fabs(late[2] / late[1] - 1.15) < 0.03);
    CHECK(std::fabs(loud[0] - loud[1]) < 0.1 && std::fabs(loud[2] - loud[1]) < 0.1);

    const Stereo voice = middleVoice(frames, rate);
    const auto usual = play(voice, kOnlyVoice, 1.0f);
    const auto wide = play(voice, kOnlyVoice, 1.15f);
    for (size_t i = 0; i < usual.size(); ++i) {
        CHECK(std::fabs(usual[i] - wide[i]) < 1e-5f);
    }
    Taste wild;
    wild.head = 3.0f;
    CHECK(wild.sane().head == 1.15f);
    wild.head = NAN;
    CHECK(wild.sane().head == 1.0f);
    return true;
}

/** 放到一半改头和耳朵的大小：从下一段起就和一开始就这么大的一样，中间没有爆音 */
bool testHeadAndEarsCanChangeWhilePlaying() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 4);
    const Stereo in = wideBacking(frames, rate);
    const auto song = listen(in, rate);
    const auto map = decode(onlyPlaces(sceneOf(*song, evenShares(*song, kOnlyOther))));
    Taste wide;
    wide.head = 1.15f;
    wide.ear = 1.25f;
    wide.shape = 1.6f;
    SpatialRenderer first(map, rate, 1024);
    first.season(wide);
    const auto always = renderAll(first, in);
    SpatialRenderer second(map, rate, 1024);
    std::vector<float> out;
    const auto half = static_cast<int>(frames / 2);
    std::vector<float> part(2048);
    const auto collect = [&] {
        for (int got = second.pull(part.data(), 1024); got > 0; got = second.pull(part.data(), 1024)) {
            out.insert(out.end(), part.begin(), part.begin() + got * 2);
        }
    };
    bool changed = false;
    for (int at = 0; at < static_cast<int>(frames);) {
        if (at >= half && !changed) {
            second.season(wide);
            changed = true;
        }
        at += second.push(&in[0][static_cast<size_t>(at)], &in[1][static_cast<size_t>(at)], std::min(1024, static_cast<int>(frames) - at));
        collect();
    }
    second.finish();
    collect();
    CHECK(out.size() == always.size());
    float jump = 0.0f;
    float usual = 0.0f;
    for (size_t i = 2; i < out.size(); ++i) {
        jump = std::max(jump, std::fabs(out[i] - out[i - 2]));
        usual = std::max(usual, std::fabs(always[i] - always[i - 2]));
    }
    CHECK(jump < 1.1f * usual);
    double apart = 0.0;
    double whole = 0.0;
    for (size_t i = (frames / 2 + static_cast<size_t>(rate / 2)) * 2; i < out.size(); ++i) {
        apart += (out[i] - always[i]) * (out[i] - always[i]);
        whole += always[i] * always[i];
    }
    CHECK(10.0 * std::log10(apart / whole + 1e-20) < -60.0);
    return true;
}

/** 耳朵的大小和前后音色的深浅：只动四周的声音，人声不变，整首也不会变响变轻 */
bool testEarShapeColoursOnlyTheSides() {
    const double rate = 48000.0;
    const auto frames = static_cast<size_t>(rate * 4);
    const auto play = [&](const Stereo& in, const Mix& mix, float ear, float shape) {
        const auto song = listen(in, rate);
        SpatialRenderer renderer(decode(onlyPlaces(sceneOf(*song, evenShares(*song, mix)))), rate, 1024);
        Taste taste;
        taste.room = 0.0f;
        taste.behind = 2.0f;
        taste.ear = ear;
        taste.shape = shape;
        renderer.season(taste);
        return renderAll(renderer, in);
    };
    const Stereo backing = wideBacking(frames, rate);
    const auto usual = play(backing, kOnlyOther, 1.0f, 1.0f);
    const auto loud = *integratedLoudness(usual, 48000);
    const auto even = atTheEars(play(backing, kOnlyOther, 1.0f, 0.0f), rate, Room::kOwn);
    for (const EarShape& one : {EarShape{0.8, 1.0}, EarShape{1.25, 1.0}, EarShape{1.0, 0.0}, EarShape{1.0, 2.0}}) {
        const auto out = play(backing, kOnlyOther, static_cast<float>(one.size), static_cast<float>(one.depth));
        CHECK(std::fabs(*integratedLoudness(out, 48000) - loud) < 0.5);
        // 和前后一个音色的比，起伏落在这副耳朵该在的地方：处在前后两处该有的之间，并且偏身后那一处
        const auto heard = atTheEars(out, rate, Room::kOwn);
        for (int group = 0; group < kGroups - 1; ++group) {
            const double change = 10.0 * std::log10(heard[group] / even[group]);
            const auto turned = [&](Speaker speaker) { return 20.0 * std::log10(turnedTone(speaker, groupCentre(group), one)); };
            CHECK(change > std::min(turned(kFrontSpeaker), turned(kAroundSpeaker)) - 1.25);
            CHECK(change < std::max(turned(kFrontSpeaker), turned(kAroundSpeaker)) + 1.25);
            CHECK(std::fabs(turned(kAroundSpeaker)) < 1.5 || change * turned(kAroundSpeaker) > 0.0);
        }
    }
    const Stereo voice = middleVoice(frames, rate);
    const auto before = play(voice, kOnlyVoice, 1.0f, 1.0f);
    const auto after = play(voice, kOnlyVoice, 1.25f, 2.0f);
    for (size_t i = 0; i < before.size(); ++i) {
        CHECK(std::fabs(before[i] - after[i]) < 1e-5f);
    }
    Taste wild;
    wild.ear = 9.0f;
    wild.shape = -3.0f;
    CHECK(wild.sane().ear == 1.25f && wild.sane().shape == 0.0f);
    wild.ear = wild.shape = NAN;
    CHECK(wild.sane().ear == 1.0f && wild.sane().shape == 1.0f);
    return true;
}

/** 六声道里身后两个占多少，只看 [from, to) 秒 */
double behindIn(const std::vector<float>& six, double rate, double from, double to) {
    double all = 0.0;
    double back = 0.0;
    for (size_t i = static_cast<size_t>(from * rate) * 6; i < std::min(six.size(), static_cast<size_t>(to * rate) * 6); ++i) {
        const double power = static_cast<double>(six[i]) * six[i];
        all += power;
        back += i % 6 >= 4 ? power : 0.0;
    }
    return back / all;
}

bool testVoiceGoesToTheCentreAndBackingAround() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const Stereo voice = middleVoice(frames, rate);
    const Stereo backing = wideBacking(frames, rate);
    SpatialRenderer first(mapOf(voice, kOnlyVoice), rate, 1024, Room::kFromSystem);
    const auto only = renderAll(first, voice);
    CHECK(power(only, 2) > power(voice[0]) * SpatialRenderer::kHeadroom * SpatialRenderer::kHeadroom);
    CHECK(power(only, 0) + power(only, 1) + power(only, 4) + power(only, 5) < 0.001 * power(only, 2));
    CHECK(power(only, 3) == 0.0);
    const auto heard = [&](const Mix& mix) {
        const auto song = listen(backing, rate);
        Scene scene = sceneOf(*song, evenShares(*song, mix));
        scene.recipe.plain = false;
        SpatialRenderer renderer(decode(scene), rate, 1024, Room::kFromSystem);
        return renderAll(renderer, backing);
    };
    const auto around = heard(kOnlyOther);
    CHECK(behindIn(around, rate, 1.0, 5.0) > 0.45);
    CHECK(power(around, 2) < 0.001 * power(around, 4));
    const auto front = heard(kOnlyDrums);
    CHECK(power(front, 4) + power(front, 5) < 0.001 * power(front, 0));
    CHECK(power(front, 2) < 0.001 * power(front, 0));
    return true;
}

/** 自己渲染时人声一个采样都不变，只差整体的余量和房间感。经过头部数据会偏向一边 */
bool testVoiceReachesTheEarsAsRecorded() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 4);
    Stereo in = middleVoice(frames, rate);
    for (float& value : in[1]) {
        value *= 0.8f;
    }
    const auto song = listen(in, rate);
    Scene scene = onlyPlaces(sceneOf(*song, evenShares(*song, kOnlyVoice)));
    SpatialRenderer renderer(decode(scene), rate, 1024);
    Taste taste;
    taste.room = 0.0f;
    renderer.season(taste);
    const auto out = renderAll(renderer, in);
    for (size_t i = 0; i < frames; ++i) {
        CHECK(std::fabs(out[i * 2] - in[0][i] * SpatialRenderer::kOwnHeadroom) < 1e-4f);
        CHECK(std::fabs(out[i * 2 + 1] - in[1][i] * SpatialRenderer::kOwnHeadroom) < 1e-4f);
    }
    return true;
}

/** 方向带来的音色：1 kHz 以下没有，往上前后两处一个多一个就少，加起来不变，最多差到几 dB */
bool testDirectionsSoundDifferentButEven() {
    for (double hz = 20.0; hz < 24000.0; hz *= 1.01) {
        const float front = turnedTone(kFrontSpeaker, hz);
        const float around = turnedTone(kAroundSpeaker, hz);
        CHECK(std::fabs((front * front + around * around) / 2.0f - 1.0f) < 0.02f);
        CHECK(hz > 1000.0 || (front == 1.0f && around == 1.0f));
        CHECK(std::fabs(20.0f * std::log10(front)) < 6.0f && std::fabs(20.0f * std::log10(around)) < 8.0f);
    }
    CHECK(turnedTone(kFrontSpeaker, 8000.0) < 0.75f);
    CHECK(turnedTone(kAroundSpeaker, 4000.0) < 0.75f);
    // 别人的耳朵：还是前后加起来不变，大耳朵的起伏落得低一些，越深差得越多
    for (double hz = 20.0; hz < 24000.0; hz *= 1.05) {
        for (const EarShape& shape : {EarShape{0.8, 1.0}, EarShape{1.25, 1.0}, EarShape{1.0, 2.0}, EarShape{1.0, 0.0}}) {
            const float front = turnedTone(kFrontSpeaker, hz, shape);
            const float around = turnedTone(kAroundSpeaker, hz, shape);
            CHECK(std::fabs((front * front + around * around) / 2.0f - 1.0f) < 1e-5f);
            CHECK(shape.depth != 0.0 || front == 1.0f);
            CHECK(shape.depth != 1.0 || front == turnedTone(kFrontSpeaker, hz * shape.size));
        }
    }
    CHECK(turnedTone(kAroundSpeaker, 4000.0, {1.0, 2.0}) < 0.75f * turnedTone(kAroundSpeaker, 4000.0));
    return true;
}

/** 某个频率的声音，以 at 为时间零点 */
std::complex<double> toneAt(const std::vector<float>& out, size_t ear, size_t at, double hz, double rate) {
    constexpr size_t kAround = 400;
    std::complex<double> sum = 0.0;
    for (size_t i = at - kAround; i < at + kAround; ++i) {
        const double time = (static_cast<double>(i) - static_cast<double>(at)) / rate;
        sum += static_cast<double>(out[i * 2 + ear]) * std::polar(1.0, -2.0 * kPi * hz * time);
    }
    return sum;
}

/** 不补音色时，左边一声脉冲到两只耳朵就是量到的头部响应；左右对调是镜像，正中的两边一样。没分析过的歌也这样铺开 */
bool testSoundsReachTheEarsLikeRealSpeakers() {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        const auto frames = static_cast<size_t>(rate);
        const size_t at = frames / 2;
        const auto heard = [&](const std::shared_ptr<const SpatialMap>& map, float left, float right) {
            Stereo in = silence(frames);
            in[0][at] = left;
            in[1][at] = right;
            SpatialRenderer bare(rate, 1024, Room::kOwn);
            SpatialRenderer placed(map, rate, 1024, Room::kOwn);
            SpatialRenderer& renderer = map != nullptr ? placed : bare;
            Taste taste;
            taste.tone = 0.0f;
            taste.open = 0.0f;
            taste.room = 0.0f;
            renderer.season(taste);
            return renderAll(renderer, in);
        };
        for (const auto& map : {std::shared_ptr<const SpatialMap>(), flatMap(100)}) {
            CHECK(SpatialRenderer(rate, 1024, Room::kOwn).channels() == SpatialRenderer::kEars);
            const auto left = heard(map, 0.5f, 0.0f);
            const auto right = heard(map, 0.0f, 0.5f);
            const auto middle = heard(map, 0.25f, 0.25f);
            CHECK(left.size() == frames * 2);
            for (const double hz : {400.0, 900.0, 1700.0, 3100.0, 6300.0, 11000.0}) {
                const ToEars ears = toEars(kFrontSpeaker, hz);
                // 只有先后和强弱，音色单独算：两只耳朵一共收到的和放出来的一样多
                CHECK(std::fabs(std::norm(ears.close) + std::norm(ears.far) - 1.0f) < 1e-5f);
                CHECK(std::norm(ears.close) > std::norm(ears.far));
                const double scale = 0.5 * SpatialRenderer::kOwnHeadroom * turnedTone(kFrontSpeaker, hz);
                CHECK(std::abs(toneAt(left, 0, at, hz, rate) - scale * std::complex<double>(ears.close)) < 0.02);
                CHECK(std::abs(toneAt(left, 1, at, hz, rate) - scale * std::complex<double>(ears.far)) < 0.02);
            }
            for (size_t i = 0; i < frames; ++i) {
                CHECK(std::fabs(left[i * 2] - right[i * 2 + 1]) < 1e-5f && std::fabs(left[i * 2 + 1] - right[i * 2]) < 1e-5f);
                CHECK(std::fabs(middle[i * 2] - middle[i * 2 + 1]) < 1e-5f);
            }
        }
    }
    return true;
}

/** 盖在伴奏里的人声往上抬，盖过伴奏的往下压；没有人唱的歌不动 */
bool testVoiceAndBackingAreBalanced() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 24);
    const auto song = listen(add(middleVoice(frames, rate), wideBacking(frames, rate)), rate);
    const auto mixOf = [](float voice) { return Mix{voice, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f - voice}; };
    // 前面 count 个频带全是人声，其余全是伴奏：一点都不含糊
    const auto clear = [&](int count) {
        std::vector<float> shares = evenShares(*song, kOnlyOther);
        constexpr size_t kRow = static_cast<size_t>(kStems) * kFineBands;
        for (size_t row = 0; row < shares.size(); row += kRow) {
            for (size_t band = 0; band < static_cast<size_t>(count); ++band) {
                shares[row + 5 * kFineBands + band] = 0.0f;
                shares[row + band] = 1.0f;
            }
        }
        return shares;
    };
    const auto wanted = [](const Recipe& recipe) { return 2.0f - 10.0f * std::log10(recipe.sung / (1.0f - recipe.sung)); };
    float least = 0.0f;
    float most = 0.0f;
    for (int count = 4; count < kFineBands; count += 4) {
        const Recipe recipe = sceneOf(*song, clear(count)).recipe;
        if (recipe.sung < 0.12f) {
            continue;
        }
        CHECK(std::fabs(recipe.lift - std::clamp(wanted(recipe), -6.0f, 3.0f)) < 0.05f);
        least = std::min(least, recipe.lift);
        most = std::max(most, recipe.lift);
    }
    CHECK(least == -6.0f && most == 3.0f);

    // 每个频带都说人声占一点，就是没有把握：占一半以下的一点不抬，越有把握抬得越多
    const auto balanceFor = [&](float voice) {
        const Scene scene = sceneOf(*song, evenShares(*song, mixOf(voice)));
        return std::fabs(scene.recipe.sung - voice) < 0.01f ? scene.recipe.lift : 99.0f;
    };
    CHECK(balanceFor(0.0f) == 0.0f);
    CHECK(balanceFor(0.3f) == 0.0f);
    CHECK(balanceFor(0.5f) == 0.0f);
    CHECK(balanceFor(0.56f) > 0.1f && balanceFor(0.56f) < 0.3f);
    CHECK(std::fabs(balanceFor(0.8f) + 4.0f) < 0.2f);
    CHECK(balanceFor(0.97f) == -6.0f);

    // 伴奏一段厚一段薄、后面没有人唱：还是一个值，只看有人唱的地方
    const int half = kFineBands / 3;
    const Recipe few = sceneOf(*song, clear(half)).recipe;
    const Recipe many = sceneOf(*song, clear(2 * half)).recipe;
    std::vector<float> shares = clear(half);
    const size_t third = shares.size() / 3 / (kStems * kFineBands) * (kStems * kFineBands);
    const std::vector<float> thin = clear(2 * half);
    const std::vector<float> none = evenShares(*song, mixOf(0.0f));
    std::copy(thin.begin() + static_cast<ptrdiff_t>(third), thin.begin() + static_cast<ptrdiff_t>(2 * third), shares.begin() + static_cast<ptrdiff_t>(third));
    std::copy(none.begin() + static_cast<ptrdiff_t>(2 * third), none.end(), shares.begin() + static_cast<ptrdiff_t>(2 * third));
    const Scene scene = sceneOf(*song, shares);
    const float both = (few.sung + many.sung) / 2.0f;
    CHECK(std::fabs(scene.recipe.sung - both * 2.0f / 3.0f) < 0.02f);
    CHECK(std::fabs(scene.recipe.lift - std::clamp(2.0f - 10.0f * std::log10(both / (1.0f - both)), -6.0f, 3.0f)) < 0.2f);
    return true;
}

/** 唱着唱着停下来，伴奏不能跟着变响；人声和伴奏加多少从头到尾都一样 */
bool testBalanceIsTheSameAllSongLong() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 12);
    Stereo in = silence(frames);
    for (size_t i = 0; i < frames; ++i) {
        const double t = 2.0 * kPi * static_cast<double>(i) / rate;
        const double voice = i / static_cast<size_t>(rate * 2) % 2 == 0 ? 0.15 * std::sin(1000.0 * t) : 0.0;
        in[0][i] = in[1][i] = static_cast<float>(voice + 0.15 * std::sin(3000.0 * t));
    }
    Scene scene;
    // 响度要对得上，不然放几秒就会当成另一份录音
    const auto song = listen(in, rate);
    scene.loud = sceneOf(*song, evenShares(*song, kOnlyOther)).loud;
    const size_t cells = scene.loud.size() / kFramesPerCell;
    scene.middle.assign(cells, {});
    scene.around.assign(cells, {});
    scene.behind.assign(cells, {});
    for (size_t cell = 0; cell < cells; ++cell) {
        for (int band = 0; band < kFineBands; ++band) {
            scene.middle[cell][static_cast<size_t>(band)] = fineCentre(band) < 1800.0 ? kShareLevels - 1 : 0;
        }
    }
    scene.recipe.lift = 4.0f;
    scene.recipe.sung = 0.3f;
    for (const float voice : {0.0f, 3.0f, -6.0f}) {
        SpatialRenderer renderer(decode(scene), rate, 1024, Room::kOwn);
        Taste taste;
        taste.way = Taste::Way::kPlaced;
        taste.voice = voice;
        taste.room = taste.open = taste.tone = 0.0f;
        renderer.season(taste);
        renderer.start(0.0);
        const auto out = renderAll(renderer, in);
        std::array<double, 5> backing{};
        for (size_t part = 0; part < backing.size(); ++part) {
            std::complex<double> sum = 0.0;
            for (size_t i = 0; i < 44100; ++i) {
                const size_t at = static_cast<size_t>(rate * (0.5 + 2.0 * static_cast<double>(part))) + i;
                sum += static_cast<double>(out[at * 2]) * std::polar(1.0, -2.0 * kPi * 3000.0 * static_cast<double>(at) / rate);
            }
            backing[part] = 10.0 * std::log10(std::norm(sum));
        }
        const auto [least, most] = std::minmax_element(backing.begin(), backing.end());
        CHECK(*most - *least < 0.05);
    }
    return true;
}

/** 抬人声就压伴奏，反过来也一样：两边的比例正好变这么多，总响度不变 */
bool testBalanceKeepsTheLoudness() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    Stereo in = silence(frames);
    for (size_t i = 0; i < frames; ++i) {
        const double t = 2.0 * kPi * static_cast<double>(i) / rate;
        // 1 kHz 是人声，3 kHz 是伴奏，一样响
        in[0][i] = in[1][i] = static_cast<float>(0.15 * std::sin(1000.0 * t) + 0.15 * std::sin(3000.0 * t));
    }
    Scene scene;
    const size_t cells = 130;
    scene.middle.assign(cells, {});
    for (auto& cell : scene.middle) {
        for (int band = 0; band < kFineBands; ++band) {
            cell[static_cast<size_t>(band)] = fineCentre(band) < 1800.0 ? kShareLevels - 1 : 0;
        }
    }
    scene.around.assign(cells, {});
    scene.behind.assign(cells, {});
    scene.loud.assign(cells * kFramesPerCell, 0);
    scene.recipe.sung = 0.5f;
    const auto heard = [&](float stored, bool calibrate, float voice, Taste::Way way = Taste::Way::kPlaced) {
        scene.recipe.lift = stored;
        SpatialRenderer renderer(decode(scene), rate, 1024, Room::kOwn);
        Taste taste;
        taste.way = way;
        taste.calibrate = calibrate;
        taste.voice = voice;
        taste.open = taste.tone = 0.0f;
        renderer.season(taste);
        renderer.start(0.0);
        const auto out = renderAll(renderer, in);
        std::array<double, 2> tones{};
        for (size_t tone = 0; tone < 2; ++tone) {
            std::complex<double> sum = 0.0;
            for (size_t i = frames / 2; i < frames / 2 + 44100; ++i) {
                sum += static_cast<double>(out[i * 2]) * std::polar(1.0, -2.0 * kPi * (tone == 0 ? 1000.0 : 3000.0) * static_cast<double>(i) / rate);
            }
            tones[tone] = std::norm(sum);
        }
        return tones;
    };
    const auto before = heard(0.0f, true, 0.0f);
    const auto apart = [&](const std::array<double, 2>& now) { return 10.0 * std::log10(now[0] / now[1] / (before[0] / before[1])); };
    const auto whole = [&](const std::array<double, 2>& now) { return 10.0 * std::log10((now[0] / before[0] + now[1] / before[1]) / 2.0); };
    for (const float balance : {-4.0f, 3.0f}) {
        const auto now = heard(balance, true, 0.0f);
        CHECK(std::fabs(apart(now) - balance) < 0.05);
        CHECK(std::fabs(whole(now)) < 0.1);
        // 自己调的加在上面；关掉自动平衡就只剩自己调的
        CHECK(std::fabs(apart(heard(balance, true, 2.0f)) - balance - 2.0) < 0.05);
        CHECK(std::fabs(apart(heard(balance, false, 2.0f)) - 2.0) < 0.05);
        CHECK(std::fabs(whole(heard(balance, false, 6.0f))) < 0.1);
        // 原样铺开就是不拆，平衡也不动它
        CHECK(heard(balance, true, 6.0f, Taste::Way::kPlain) == heard(0.0f, false, 0.0f, Taste::Way::kPlain));
    }
    return true;
}

/** 六声道加起来有多响，单位 dB */
double loudOf(const std::vector<float>& six) {
    double sum = 0.0;
    for (const float value : six) {
        sum += static_cast<double>(value) * value;
    }
    return 10.0 * std::log10(sum);
}

/** 低音太轻或者高音太亮的歌往多数歌靠一半，最多 1.5 dB；本来就差不多的不动 */
bool testOddToneIsPulledBack() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const auto mixed = [&](double deep, double bright) {
        Stereo out = silence(frames);
        for (size_t i = 0; i < frames; ++i) {
            const double t = 2.0 * kPi * static_cast<double>(i) / rate;
            out[0][i] = out[1][i] = static_cast<float>(0.1 * std::sin(900.0 * t) + 0.1 * std::pow(10.0, deep / 20.0) * std::sin(100.0 * t) + 0.1 * std::pow(10.0, bright / 20.0) * std::sin(8000.0 * t));
        }
        return out;
    };
    const auto recipe = [&](double deep, double bright) {
        const auto song = listen(mixed(deep, bright), rate);
        return sceneOf(*song, evenShares(*song, kOnlyOther)).recipe;
    };
    const Recipe usual = recipe(1.0, -12.0);
    CHECK(usual.low == 0.0f && usual.high == 0.0f);
    const Recipe thin = recipe(-3.4, -12.0);
    CHECK(std::fabs(thin.low - 1.0f) < 0.1f && thin.high == 0.0f);
    const Recipe harsh = recipe(1.0, 0.0);
    CHECK(harsh.low == 0.0f && harsh.high == -1.5f);
    CHECK(recipe(12.0, -40.0).low == -1.5f);
    CHECK(recipe(12.0, -40.0).high == 0.75f);
    return true;
}

/** 乐器本来就很宽的歌用原曲的左右就好；人声和鼓有多宽不算，整首只判断一次 */
bool testWideSongsAreLeftAsTheyAre() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 4);
    const Stereo wide = wideBacking(frames, rate);
    const auto mixed = [&](float shared) {
        Stereo out = wide;
        const float own = std::sqrt(1.0f - shared * shared);
        for (size_t i = 0; i < frames; ++i) {
            out[1][i] = shared * wide[0][i] + own * wide[1][i];
        }
        return out;
    };
    const auto plain = [&](const Stereo& in, const Mix& mix) {
        const auto song = listen(in, rate);
        return sceneOf(*song, evenShares(*song, mix)).recipe.plain;
    };
    CHECK(!plain(mixed(1.0f), kOnlyOther));
    CHECK(!plain(mixed(0.55f), kOnlyOther));
    CHECK(plain(mixed(0.25f), kOnlyOther));
    CHECK(plain(wide, kOnlyOther));
    CHECK(plain(silence(frames), kOnlyOther));
    // 宽的是人声，乐器在中间，还是拆开摆；反过来就不拆
    Stereo halves = mixed(1.0f);
    std::copy_n(wide[1].begin(), frames / 2, halves[1].begin());
    const auto song = listen(halves, rate);
    const auto halfAndHalf = [&](const Mix& first, const Mix& second) {
        std::vector<float> shares = evenShares(*song, first);
        const std::vector<float> rest = evenShares(*song, second);
        std::copy(rest.begin() + static_cast<ptrdiff_t>(rest.size() / 2), rest.end(), shares.begin() + static_cast<ptrdiff_t>(shares.size() / 2));
        return sceneOf(*song, shares).recipe.plain;
    };
    CHECK(!halfAndHalf(kOnlyVoice, kOnlyOther));
    CHECK(halfAndHalf(kOnlyOther, kOnlyVoice));
    return true;
}

/** 自动时宽的歌原样铺开，窄的拆开摆；自己选了就照选的来，播放中途换也不断音 */
bool testTheWayCanBeChosenWhilePlaying() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const Stereo wide = wideBacking(frames, rate);
    Stereo narrow = wide;
    narrow[1] = narrow[0];
    const auto behind = [&](const Stereo& in, Taste::Way way) {
        const auto song = listen(in, rate);
        SpatialRenderer renderer(decode(sceneOf(*song, evenShares(*song, kOnlyOther))), rate, 1024, Room::kFromSystem);
        Taste taste;
        taste.way = way;
        renderer.season(taste);
        renderer.start(0.0);
        return behindIn(renderAll(renderer, in), rate, 1.0, 5.0);
    };
    CHECK(Taste{}.way == Taste::Way::kPlaced);
    CHECK(behind(wide, Taste::Way::kAuto) == 0.0);
    CHECK(behind(wide, Taste::Way::kPlaced) > 0.3);
    CHECK(behind(narrow, Taste::Way::kAuto) > 0.3);
    CHECK(behind(narrow, Taste::Way::kPlain) == 0.0);

    SpatialRenderer renderer(mapOf(narrow, kOnlyOther), rate, 1024, Room::kFromSystem);
    std::vector<float> out(frames * 6);
    size_t got = 0;
    for (size_t at = 0; at < frames;) {
        Taste taste;
        taste.way = at < frames / 2 ? Taste::Way::kPlaced : Taste::Way::kPlain;
        renderer.season(taste);
        at += static_cast<size_t>(renderer.push(&narrow[0][at], &narrow[1][at], static_cast<int>(std::min<size_t>(1024, frames - at))));
        got += static_cast<size_t>(renderer.pull(&out[got * 6], renderer.available()));
    }
    CHECK(behindIn(out, rate, 1.0, 2.9) > 0.3);
    CHECK(behindIn(out, rate, 4.0, 5.0) == 0.0);
    double least = 1e9;
    for (size_t at = 44100; at + 2048 < got; at += 2048) {
        double sum = 0.0;
        for (size_t i = at * 6; i < (at + 2048) * 6; ++i) {
            sum += static_cast<double>(out[i]) * out[i];
        }
        least = std::min(least, sum);
    }
    CHECK(least > 0.0);
    return true;
}

/** 几乎清唱的地方压人声，剩下的那一点伴奏最多只抬 3 dB */
bool testFaintBackingIsNotBlownUp() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 4);
    Scene scene = onlyPlaces(sceneOf(*listen(wideBacking(frames, rate), rate), evenShares(*listen(wideBacking(frames, rate), rate), kOnlyOther)));
    scene.recipe.sung = 1.0f;
    const auto loud = [&](float voice) {
        SpatialRenderer renderer(decode(scene), rate, 1024, Room::kFromSystem);
        Taste taste;
        taste.voice = voice;
        renderer.season(taste);
        renderer.start(0.0);
        return loudOf(renderAll(renderer, wideBacking(frames, rate)));
    };
    CHECK(std::fabs(loud(-2.0f) - loud(0.0f) - 2.0) < 0.05);
    CHECK(std::fabs(loud(-6.0f) - loud(0.0f) - 3.0) < 0.05);
    return true;
}

/** 放到一半才算好的摆法：慢慢换上，声音不断，换好以后和一开始就有的一样；只收一次 */
bool testMapCanArriveWhilePlaying() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 8);
    const Stereo in = add(middleVoice(frames, rate), wideBacking(frames, rate));
    const auto map = mapOf(in, kHalfVoice);
    for (const Room room : {Room::kFromSystem, Room::kOwn}) {
        SpatialRenderer early(map, rate, 1024, room);
        SpatialRenderer bare(rate, 1024, room);
        SpatialRenderer late(rate, 1024, room);
        const auto placed = renderAll(early, in);
        const auto plain = renderAll(bare, in);
        const auto channels = static_cast<size_t>(late.channels());
        std::vector<float> out(frames * channels);
        size_t got = 0;
        const auto half = frames / 2 / 1024 * 1024;
        for (size_t at = 0; at < frames;) {
            if (at == half) {
                CHECK(!late.place(nullptr));
                CHECK(late.place(map));
                CHECK(!late.place(map));
            }
            at += static_cast<size_t>(late.push(&in[0][at], &in[1][at], static_cast<int>(std::min<size_t>(1024, frames - at))));
            got += static_cast<size_t>(late.pull(&out[got * channels], late.available()));
        }
        late.finish();
        got += static_cast<size_t>(late.pull(&out[got * channels], static_cast<int>(frames - got)));
        CHECK(got == frames);
        const auto apart = [&](const std::vector<float>& other, double from, double to) {
            double most = 0.0;
            for (size_t i = static_cast<size_t>(from * rate) * channels; i < static_cast<size_t>(to * rate) * channels; ++i) {
                most = std::max(most, std::fabs(static_cast<double>(out[i]) - other[i]));
            }
            return most;
        };
        CHECK(apart(plain, 0.0, 3.8) == 0.0);
        CHECK(apart(placed, 5.5, 8.0) < 0.005);
        CHECK(apart(plain, 5.5, 8.0) > 0.02);
        // 换的那半秒里，相邻两个采样不会比平时跳得更多
        const auto jump = [&](const std::vector<float>& one, double from, double to) {
            double most = 0.0;
            for (size_t i = (static_cast<size_t>(from * rate) + 1) * channels; i < static_cast<size_t>(to * rate) * channels; ++i) {
                most = std::max(most, std::fabs(static_cast<double>(one[i]) - one[i - channels]));
            }
            return most;
        };
        CHECK(jump(out, 3.8, 5.0) <= 1.05 * std::max(jump(plain, 3.8, 5.0), jump(placed, 3.8, 5.0)));
    }
    return true;
}

/** 有人唱的时候身后少放一些，唱完慢慢放开，不会一下子跳过去 */
bool testLessGoesBehindWhileSomeoneSings() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 24);
    const Stereo mix = wideBacking(frames, rate);
    const auto song = listen(mix, rate);
    std::vector<float> shares = evenShares(*song, {0.3f, 0.0f, 0.0f, 0.0f, 0.0f, 0.7f});
    const std::vector<float> rest = evenShares(*song, kOnlyOther);
    std::copy(rest.begin() + static_cast<ptrdiff_t>(rest.size() / 2), rest.end(), shares.begin() + static_cast<ptrdiff_t>(shares.size() / 2));
    SpatialRenderer renderer(decode(onlyPlaces(sceneOf(*song, shares))), rate, 1024, Room::kFromSystem);
    const auto out = renderAll(renderer, mix);
    const double sung = behindIn(out, rate, 2.0, 9.0);
    const double free = behindIn(out, rate, 15.0, 22.0);
    CHECK(sung > 0.05 && sung < 0.28);
    CHECK(free > 0.45 && free < 0.68);
    // 换段的时候不会冲过头再回来
    for (double at = 9.0; at < 15.0; at += 0.5) {
        CHECK(behindIn(out, rate, at, at + 0.5) < free + 0.1);
    }
    return true;
}

/** 站在正中的主奏留在前面，散在两边的先去身后 */
bool testCentredLeadsStayInFront() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 8);
    const Stereo wide = wideBacking(frames, rate);
    Stereo lead = silence(frames);
    for (size_t i = 0; i < frames; ++i) {
        lead[0][i] = lead[1][i] = static_cast<float>(0.25 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / rate));
    }
    const auto song = listen(add(lead, wide), rate);
    const Scene scene = sceneOf(*song, evenShares(*song, {0.1f, 0.3f, 0.0f, 0.0f, 0.0f, 0.6f}));
    const auto bandAt = [](double hz) {
        int band = 0;
        while (fineEdges()[static_cast<size_t>(band + 1)] < hz) {
            ++band;
        }
        return static_cast<size_t>(band);
    };
    const size_t cell = scene.behind.size() / 2;
    CHECK(scene.behind[cell][bandAt(1000.0)] < scene.behind[cell][bandAt(2500.0)]);
    CHECK(scene.behind[cell][bandAt(1000.0)] < scene.behind[cell][bandAt(600.0)]);
    return true;
}

/** 左右一样的乐器要散到两边；本来就互不相干的不用，散开前后一样响 */
bool testNarrowInstrumentsAreSpread() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const Stereo wide = wideBacking(frames, rate);
    Stereo narrow = wide;
    narrow[1] = narrow[0];
    const auto recipe = [&](const Stereo& in, const Mix& mix) {
        const auto song = listen(in, rate);
        return sceneOf(*song, evenShares(*song, mix)).recipe;
    };
    CHECK(std::fabs(recipe(narrow, kOnlyOther).openAround - 7.0f) < 0.01f);
    CHECK(std::fabs(recipe(narrow, kOnlyDrums).openFront - 3.5f) < 0.01f);
    CHECK(recipe(narrow, kOnlyDrums).openAround == 0.0f);
    CHECK(recipe(wide, kOnlyOther).openAround < 0.5f);
    const auto apart = [&](float open) {
        SpatialRenderer renderer(mapOf(narrow, kOnlyOther), rate, 1024, Room::kFromSystem);
        Taste taste;
        taste.open = open;
        renderer.season(taste);
        const auto out = renderAll(renderer, narrow);
        double different = 0.0;
        double all = 0.0;
        for (size_t i = 6 * 4096; i < out.size(); i += 6) {
            different += std::pow(out[i] - out[i + 1], 2.0) + std::pow(out[i + 4] - out[i + 5], 2.0);
            all += std::pow(out[i], 2.0) + std::pow(out[i + 1], 2.0) + std::pow(out[i + 4], 2.0) + std::pow(out[i + 5], 2.0);
        }
        return different / all;
    };
    CHECK(apart(0.0f) < 1e-9);
    CHECK(apart(1.0f) > 0.1);
    CHECK(apart(2.0f) > 1.5 * apart(1.0f));
    return true;
}

/** 两段一样长的声音差多少 dB，0 是和第一段一样响 */
double differenceOf(const std::vector<float>& a, const std::vector<float>& b) {
    double apart = 0.0;
    double whole = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        apart += std::pow(static_cast<double>(a[i]) - b[i], 2.0);
        whole += std::pow(static_cast<double>(a[i]), 2.0);
    }
    return 10.0 * std::log10(apart / whole);
}

/** 开阔和往身后放多少，在本来就宽、按歌算出来一点都不放身后的歌里也要听得出来；人声和总响度不变 */
bool testSlidersWorkInWideSongs() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const Stereo wide = wideBacking(frames, rate);
    const auto song = listen(wide, rate);
    Scene scene = sceneOf(*song, evenShares(*song, kOnlyOther));
    scene.recipe = Recipe{};
    for (auto& cell : scene.behind) {
        cell.fill(0);
    }
    const auto heard = [&](const Stereo& in, const std::shared_ptr<const SpatialMap>& map, Room room, const auto& change) {
        SpatialRenderer renderer(map, rate, 1024, room);
        Taste taste;
        taste.room = 0.0f;
        change(taste);
        renderer.season(taste);
        return renderAll(renderer, in);
    };
    struct Width {
        double sides, whole;
    };
    const auto widthAt = [&](Room room, float open) {
        const auto out = heard(wide, decode(scene), room, [&](Taste& taste) { taste.open = open; });
        const size_t width = room == Room::kOwn ? 2 : 6;
        Width found{};
        for (size_t i = width * 4096; i < out.size(); i += width) {
            found.sides += std::pow(out[i] - out[i + 1], 2.0);
            found.whole += std::pow(out[i], 2.0) + std::pow(out[i + 1], 2.0);
        }
        return found;
    };
    for (const Room room : {Room::kOwn, Room::kFromSystem}) {
        const auto narrow = widthAt(room, 0.0f);
        const auto usual = widthAt(room, 1.0f);
        const auto wider = widthAt(room, 2.0f);
        CHECK(wider.sides / wider.whole > 1.15 * usual.sides / usual.whole);
        CHECK(narrow.sides / narrow.whole < 0.75 * usual.sides / usual.whole);
        // 换成耳边听到的才一样响，音箱那边会差一点
        const double most = room == Room::kOwn ? 0.5 : 1.5;
        for (const auto& each : {narrow, wider}) {
            CHECK(std::fabs(10.0 * std::log10(each.whole / usual.whole)) < most);
        }
    }
    const auto behindAt = [&](float behind) { return behindIn(heard(wide, decode(scene), Room::kFromSystem, [&](Taste& taste) { taste.behind = behind; }), rate, 1.0, 5.0); };
    CHECK(behindAt(1.0f) == 0.0);
    CHECK(behindAt(1.5f) > 0.1 && behindAt(2.0f) > 1.5 * behindAt(1.5f));
    const Stereo voice = middleVoice(frames, rate);
    const auto sung = mapOf(voice, kOnlyVoice);
    const auto same = [&](float open) { return heard(voice, sung, Room::kOwn, [&](Taste& taste) { taste.open = taste.behind = open; }); };
    CHECK(differenceOf(same(1.0f), same(2.0f)) < -60.0);
    return true;
}

/** 个人设置各管各的，改了马上生效，乱填也不会出怪声 */
bool testEveryoneCanSeasonToTaste() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const Stereo voice = middleVoice(frames, rate);
    const Stereo backing = wideBacking(frames, rate);
    const auto heard = [&](const Stereo& in, const Mix& mix, const auto& change) {
        SpatialRenderer renderer(mapOf(in, mix), rate, 1024, Room::kFromSystem);
        Taste taste;
        taste.way = Taste::Way::kPlaced;
        change(taste);
        renderer.season(taste);
        renderer.start(0.0);
        return renderAll(renderer, in);
    };
    const auto usual = [](Taste&) {};
    const auto sung = heard(voice, kOnlyVoice, usual);
    const auto asRecorded = heard(voice, kOnlyVoice, [](Taste& taste) { taste.centre = 0.0f; });
    CHECK(power(sung, 2) > power(sung, 0));
    CHECK(power(asRecorded, 2) < 1e-6 * power(asRecorded, 0));
    const auto played = heard(backing, kOnlyOther, usual);
    const auto front = heard(backing, kOnlyOther, [](Taste& taste) { taste.behind = 0.0f; });
    const auto deeper = heard(backing, kOnlyOther, [](Taste& taste) { taste.behind = 1.4f; });
    CHECK(power(front, 4) + power(front, 5) == 0.0);
    CHECK(behindIn(deeper, rate, 1.0, 5.0) > 1.1 * behindIn(played, rate, 1.0, 5.0));
    const auto drums = heard(backing, kOnlyDrums, [](Taste& taste) { taste.drumsBehind = 0.5f; });
    CHECK(behindIn(drums, rate, 1.0, 5.0) > 0.3);
    CHECK(behindIn(heard(backing, kOnlyDrums, usual), rate, 1.0, 5.0) == 0.0);
    const auto right = heard(backing, kOnlyDrums, [](Taste& taste) { taste.balance = 6.0f; });
    CHECK(power(right, 1) / power(right, 0) > 3.5 * power(backing[1]) / power(backing[0]));

    Taste wild;
    wild.voice = std::numeric_limits<float>::quiet_NaN();
    wild.behind = std::numeric_limits<float>::infinity();
    wild.drumsBehind = -3.0f;
    wild.balance = 90.0f;
    const Taste tame = wild.sane();
    CHECK(tame.voice == 0.0f && tame.behind == 1.0f && tame.drumsBehind == 0.0f && tame.balance == 6.0f);
    CHECK(Taste{} == Taste{}.sane());
    CHECK(!(wild == tame));
    return true;
}

/** 每种声音的强弱只动它自己。原样铺开时一点都不拆，只有整首的低音高音管用 */
bool testEachSoundHasItsOwnStrength() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 5);
    const Stereo in = wideBacking(frames, rate);
    Stereo deep = silence(frames);
    for (size_t i = 0; i < frames; ++i) {
        deep[0][i] = deep[1][i] = static_cast<float>(0.3 * std::sin(2.0 * kPi * 60.0 * static_cast<double>(i) / rate));
    }
    const auto louder = [&](const Stereo& source, const Mix& mix, Taste::Way way, float Taste::*strength) {
        const auto map = mapOf(source, mix);
        double loud[2];
        for (const int turn : {0, 1}) {
            SpatialRenderer renderer(map, rate, 1024, Room::kFromSystem);
            Taste taste;
            taste.way = way;
            taste.*strength = turn == 0 ? 0.0f : -5.0f;
            renderer.season(taste);
            renderer.start(0.0);
            loud[turn] = loudOf(renderAll(renderer, source));
        }
        return loud[0] - loud[1];
    };
    for (const Taste::Way way : {Taste::Way::kPlaced, Taste::Way::kPlain}) {
        const std::array<std::pair<Mix, float Taste::*>, 3> sounds{{{kOnlyVoice, &Taste::voice}, {kOnlyDrums, &Taste::drums}, {kOnlyOther, &Taste::others}}};
        const bool placed = way == Taste::Way::kPlaced;
        for (const auto& [mix, own] : sounds) {
            for (const auto& [ignored, strength] : sounds) {
                const double change = louder(in, mix, way, strength);
                // 250 Hz 以下的乐器和鼓放在一起，跟着鼓变。只有人声时没有伴奏可以压，人声也就不动
                CHECK(!placed ? change == 0.0 : strength == own && own != &Taste::voice ? change > 4.0 : std::fabs(change) < 0.4);
            }
        }
        const double bass = louder(deep, {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f}, way, &Taste::bass);
        CHECK(placed ? bass > 4.5 : bass == 0.0);
        CHECK(louder(deep, {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f}, way, &Taste::voice) < 0.1);
        CHECK(louder(deep, kOnlyOther, way, &Taste::low) > 4.0);
        CHECK(louder(deep, kOnlyOther, way, &Taste::high) < 0.1);
    }
    return true;
}

/** 没有摆法数据时左右原样放在前面，只补音色；不补的时候就是原曲 */
bool testPlainSpreadKeepsTheRecording() {
    const double rate = 48000.0;
    const Stereo in = add(middleVoice(static_cast<size_t>(rate * 3), rate), wideBacking(static_cast<size_t>(rate * 3), rate));
    for (const float tone : {1.0f, 0.0f}) {
        SpatialRenderer renderer(rate, 1024, Room::kFromSystem);
        CHECK(renderer.valid());
        Taste taste;
        taste.tone = tone;
        taste.behind = 2.0f;
        taste.drumsBehind = 1.0f;
        taste.voice = 6.0f;
        renderer.season(taste);
        const auto out = renderAll(renderer, in);
        CHECK(out.size() == in[0].size() * 6);
        CHECK(renderer.fits());
        double changed = 0.0;
        for (size_t i = 0; i < in[0].size(); ++i) {
            CHECK(out[i * 6 + 2] == 0.0f && out[i * 6 + 3] == 0.0f && out[i * 6 + 4] == 0.0f && out[i * 6 + 5] == 0.0f);
            for (size_t side = 0; side < 2; ++side) {
                changed = std::max(changed, std::fabs(static_cast<double>(out[i * 6 + side]) - in[side][i] * SpatialRenderer::kHeadroom));
            }
        }
        CHECK(tone > 0.0f ? changed > 0.01 : changed < 1e-4);
    }
    return true;
}

/** 放着的时候把房间感关掉，安静下来以后再打开，不能冒出关掉以前的声音 */
bool testAClosedRoomKeepsNothing() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    Stereo in = add(middleVoice(frames, rate), wideBacking(frames, rate));
    for (auto& side : in) {
        std::fill(side.begin() + static_cast<std::ptrdiff_t>(frames / 2), side.end(), 0.0f);
    }
    SpatialRenderer renderer(rate, 1024, Room::kOwn);
    const auto setRoom = [&](float amount) {
        Taste taste;
        taste.room = amount;
        renderer.season(taste);
    };
    setRoom(2.0f);
    renderer.start(0.0);
    std::vector<float> out(frames * 2);
    size_t got = 0;
    size_t reopened = 0;
    for (size_t at = 0; at < frames;) {
        if (at >= frames / 3 && reopened == 0) {
            setRoom(0.0f);
        }
        if (at >= frames * 3 / 4 && reopened == 0) {
            setRoom(2.0f);
            reopened = got;
        }
        at += static_cast<size_t>(renderer.push(&in[0][at], &in[1][at], static_cast<int>(std::min<size_t>(1024, frames - at))));
        got += static_cast<size_t>(renderer.pull(&out[got * 2], renderer.available()));
    }
    CHECK(reopened > frames / 2 && got > reopened + static_cast<size_t>(rate / 2));
    for (size_t i = reopened * 2; i < got * 2; ++i) {
        CHECK(std::fabs(out[i]) < 1e-6f);
    }
    return true;
}

/** 自己渲染时每种声音都带一点房间感，不然听着在脑袋里：两只耳朵听到的不一样，比直达声小得多，能调能关 */
bool testEverySoundHasABitOfRoom() {
    const double rate = 44100.0;
    Stereo click = silence(30000);
    click[0][15000] = click[1][15000] = 0.5f;
    const auto heard = [&](const std::shared_ptr<const SpatialMap>& map, float amount) {
        SpatialRenderer bare(rate, 1024, Room::kOwn);
        SpatialRenderer placed(map, rate, 1024, Room::kOwn);
        SpatialRenderer& renderer = map != nullptr ? placed : bare;
        Taste taste;
        taste.room = amount;
        taste.open = 0.0f;
        renderer.season(taste);
        renderer.start(0.0);
        return renderAll(renderer, click);
    };
    Scene scene;
    scene.around.assign(20, {});
    scene.behind.assign(20, {});
    scene.loud.assign(40, 0);
    const auto filled = [&](uint8_t middle) {
        scene.middle.assign(20, {});
        for (auto& cell : scene.middle) {
            cell.fill(middle);
        }
        return decode(scene);
    };
    for (const auto& map : {filled(kShareLevels - 1), filled(0), std::shared_ptr<const SpatialMap>()}) {
        const auto dry = heard(map, 0.0f);
        const auto usual = heard(map, 1.0f);
        const auto most = heard(map, 2.0f);
        double direct = 0.0;
        double left = 0.0;
        double right = 0.0;
        double both = 0.0;
        double loudest = 0.0;
        double early = 0.0;
        double late = 0.0;
        for (size_t i = 0; i < click[0].size(); ++i) {
            const double l = usual[i * 2] - dry[i * 2];
            const double r = usual[i * 2 + 1] - dry[i * 2 + 1];
            direct += dry[i * 2] * dry[i * 2] + dry[i * 2 + 1] * dry[i * 2 + 1];
            left += l * l;
            right += r * r;
            both += l * r;
            loudest += std::pow(most[i * 2] - dry[i * 2], 2.0) + std::pow(most[i * 2 + 1] - dry[i * 2 + 1], 2.0);
            early += i < 15000 + 560 ? l * l + r * r : 0.0;
            late += i > 15000 + 4300 ? l * l + r * r : 0.0;
        }
        const double level = 10.0 * std::log10((left + right) / direct);
        CHECK(level > -19.0 && level < -11.0);
        CHECK(early < 1e-3 * (left + right));
        CHECK(std::fabs(10.0 * std::log10(loudest / (left + right)) - 6.0) < 0.1);
        CHECK(std::fabs(10.0 * std::log10(left / right)) < 1.5);
        CHECK(std::fabs(both) < 0.5 * std::sqrt(left * right));
        CHECK(late < 1e-3 * (left + right));
    }
    return true;
}

/** 人声直接送、乐器从侧面绕，两样混在一个频率里也不能互相抵消，不然 4 到 5 kHz 会塌下去 */
bool testMixedSoundsDoNotCancel() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 8);
    Random random(31);
    Stereo in = silence(frames);
    for (size_t i = 0; i < frames; ++i) {
        const float both = 0.1f * random.noise();
        for (auto& channel : in) {
            channel[i] = both + 0.03f * random.noise();
        }
    }
    const auto song = listen(in, rate);
    for (const Mix& mix : {Mix{0.5f, 0.5f}, kHalfVoice}) {
        Scene scene = onlyPlaces(sceneOf(*song, evenShares(*song, mix)));
        scene.recipe.openFront = scene.recipe.openAround = 0.0f;
        SpatialRenderer renderer(decode(scene), rate, 1024, Room::kOwn);
        Taste taste;
        taste.room = 0.0f;
        renderer.season(taste);
        const auto after = atTheEars(renderAll(renderer, in), rate, Room::kOwn);
        std::vector<float> same(frames * 2);
        for (size_t i = 0; i < frames; ++i) {
            same[i * 2] = in[0][i] * SpatialRenderer::kOwnHeadroom;
            same[i * 2 + 1] = in[1][i] * SpatialRenderer::kOwnHeadroom;
        }
        const auto before = atTheEars(same, rate, Room::kOwn);
        const auto change = [&](double from, double to) {
            double now = 0.0;
            double then = 0.0;
            for (int group = 0; group < kGroups; ++group) {
                if (groupCentre(group) >= from && groupCentre(group) < to) {
                    now += after[static_cast<size_t>(group)];
                    then += before[static_cast<size_t>(group)];
                }
            }
            return 10.0 * std::log10(now / then);
        };
        CHECK(change(3500.0, 6000.0) > change(600.0, 1500.0) - 1.0);
        CHECK(change(3500.0, 6000.0) > -1.0);
    }
    return true;
}

/** 系统自己会加房间感时不再加一层 */
bool testRoomCanBeLeftToTheSystem() {
    const double rate = 44100.0;
    Stereo click = silence(30000);
    click[0][15000] = 0.5f;
    Scene scene;
    scene.middle.assign(20, {});
    scene.around.assign(20, {});
    for (auto& cell : scene.around) {
        cell.fill(kShareLevels - 1);
    }
    scene.behind = scene.around;
    scene.loud.assign(40, 0);
    const auto map = decode(scene);
    const auto late = [&](Room room) {
        SpatialRenderer renderer(map, rate, 1024, room);
        const auto out = renderAll(renderer, click);
        const auto channels = static_cast<size_t>(renderer.channels());
        double sum = 0.0;
        for (size_t i = 15000 + 600; i < 15000 + 3900; ++i) {
            for (size_t channel = 0; channel < channels; ++channel) {
                sum += std::fabs(out[i * channels + channel]);
            }
        }
        return sum;
    };
    CHECK(late(Room::kOwn) > 20.0 * late(Room::kFromSystem));
    return true;
}

bool testAnalysisDoesNotDependOnTheRate() {
    std::array<std::unique_ptr<SpatialSong>, 2> songs;
    const std::array<double, 2> rates{44100.0, 48000.0};
    for (size_t i = 0; i < rates.size(); ++i) {
        songs[i] = listen(middleVoice(static_cast<size_t>(rates[i] * 20), rates[i]), rates[i]);
    }
    CHECK(std::abs(songs[0]->cells() - songs[1]->cells()) <= 1);
    int apart = 0;
    const size_t frames = std::min(songs[0]->loudness().size(), songs[1]->loudness().size());
    for (size_t at = 0; at < frames; ++at) {
        apart += std::fabs(songs[0]->loudness()[at] - songs[1]->loudness()[at]) > kLoudStep ? 1 : 0;
    }
    // 间隔要是按整数个采样累加，20 秒后会差出 4 格
    CHECK(apart < static_cast<int>(frames) / 50);
    const SharesNet none;
    CHECK(!SpatialAnalyzer(0.0, none, 1).valid());
    CHECK(!SpatialAnalyzer(44100.0, none, 0).valid());
    return true;
}

/** 能用的窗口长度只有几种，不会正好是 93 毫秒。量的时刻仍然要和 44.1 kHz 时一样，不然摆位会早一点或晚一点 */
bool testEveryRateLooksAtTheSameMoment() {
    for (const double rate : {8000.0, 11025.0, 16000.0, 22050.0, 24000.0, 32000.0, 44100.0, 48000.0, 96000.0}) {
        const auto frames = static_cast<size_t>(rate * 4);
        Stereo click = silence(frames);
        // 2 秒处响 10 毫秒
        for (size_t i = 0; i < static_cast<size_t>(rate / 100); ++i) {
            click[0][static_cast<size_t>(rate * 2) + i] = click[1][static_cast<size_t>(rate * 2) + i] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / rate));
        }
        const auto song = listen(click, rate);
        double sum = 0.0;
        double at = 0.0;
        for (size_t i = 0; i < song->loudness().size(); ++i) {
            const double power = std::pow(10.0, song->loudness()[i] / 10.0);
            sum += power;
            at += power * (static_cast<double>(i) + kFrameDelay) * kFrameSeconds;
        }
        CHECK(std::fabs(at / sum - 2.005) < 0.002);
    }
    return true;
}

/** 补静音时一次补太多，格数停不到偶数上，就会一直补下去。什么长度都要能停 */
bool testEveryLengthEnds() {
    for (int frames = 1; frames < 21000; frames += 509) {
        const Stereo in = wideBacking(static_cast<size_t>(frames), 44100.0);
        for (const double rate : {44100.0, 48000.0}) {
            const auto song = listen(in, rate);
            const double hop = 1024.0 * rate / 44100.0;
            CHECK(song->loudness().size() == static_cast<size_t>(song->cells()) * kFramesPerCell);
            CHECK(song->cells() * kFramesPerCell * hop >= frames - 1);
            CHECK(song->cells() * kFramesPerCell * hop < frames + 2.0 * hop + 1.0);
        }
    }
    return true;
}

/** 权重按固定的规则编出来，只看算得对不对，不看分得准不准 */
std::vector<float> madeUpWeights(int width, int depth) {
    Random random(77);
    std::vector<float> weights(SharesNet::weightCount(width, depth));
    for (float& value : weights) {
        value = random.noise() * 0.08f;
    }
    return weights;
}

/** 和导出工具同样的写法 */
std::vector<uint8_t> packed(const std::vector<float>& weights, int width, int depth) {
    std::vector<uint8_t> out{'N', 'S', 'N', '1'};
    const auto put32 = [&](size_t at, uint32_t value) {
        out.resize(std::max(out.size(), at + 4));
        for (size_t i = 0; i < 4; ++i) {
            out[at + i] = static_cast<uint8_t>(value >> (8 * i));
        }
    };
    put32(4, static_cast<uint32_t>(width));
    put32(8, static_cast<uint32_t>(depth));
    put32(12, 0);
    size_t from = 0;
    for (const size_t count : SharesNet::tensorSizes(width, depth)) {
        for (size_t at = 0; at < count; at += 64) {
            const size_t end = std::min(count, at + 64);
            float most = 0.0f;
            for (size_t i = at; i < end; ++i) {
                most = std::max(most, std::fabs(weights[from + i]));
            }
            const float scale = most / 127.0f;
            uint32_t bits = 0;
            std::memcpy(&bits, &scale, sizeof bits);
            put32(out.size(), bits);
            for (size_t i = at; i < end; ++i) {
                out.push_back(static_cast<uint8_t>(static_cast<int8_t>(scale > 0.0f ? std::lround(weights[from + i] / scale) : 0)));
            }
        }
        from += count;
    }
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t i = 16; i < out.size(); ++i) {
        a = (a + out[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    put32(12, b << 16 | a);
    return out;
}

bool testWeightFileIsChecked() {
    const auto weights = madeUpWeights(16, 2);
    const auto good = packed(weights, 16, 2);
    SharesNet direct;
    SharesNet read;
    CHECK(direct.load(weights.data(), weights.size(), 16, 2));
    CHECK(read.load(good.data(), good.size()));
    const auto song = listen(wideBacking(44100 * 4, 44100.0), 44100.0);
    const auto go = [] { return true; };
    const auto want = song->shares(direct, 0, song->cells(), 1, go);
    const auto got = song->shares(read, 0, song->cells(), 1, go);
    for (size_t i = 0; i < want.size(); ++i) {
        CHECK(std::fabs(want[i] - got[i]) < 0.02f);
    }
    SharesNet none;
    CHECK(!none.load(nullptr, 0));
    for (size_t size = 0; size < good.size(); size += 997) {
        CHECK(!none.load(good.data(), size));
    }
    for (size_t at = 0; at < good.size(); at += at < 16 ? 1 : 991) {
        auto bad = good;
        bad[at] ^= 0x04;
        CHECK(!none.load(bad.data(), bad.size()));
    }
    return true;
}

bool testNetworkSplitsIntoShares() {
    const auto weights = madeUpWeights(16, 2);
    SharesNet net;
    CHECK(!net.load(weights.data(), weights.size() - 1, 16, 2));
    CHECK(!net.load(weights.data(), weights.size(), 16, 3));
    CHECK(net.load(weights.data(), weights.size(), 16, 2));
    const auto song = listen(wideBacking(44100 * 30, 44100.0), 44100.0);
    const auto go = [] { return true; };
    const auto one = song->shares(net, 0, song->cells(), 1, go);
    CHECK(one.size() == static_cast<size_t>(song->cells()) * SharesNet::kStems * kFineBands);
    CHECK(one == song->shares(net, 0, song->cells(), 3, go));
    float least = 1.0f;
    float most = 0.0f;
    for (int cell = 0; cell < song->cells(); ++cell) {
        for (int band = 0; band < kFineBands; ++band) {
            float sum = 0.0f;
            for (int stem = 0; stem < SharesNet::kStems; ++stem) {
                const float share = one[(static_cast<size_t>(cell) * SharesNet::kStems + static_cast<size_t>(stem)) * kFineBands + static_cast<size_t>(band)];
                sum += share;
                least = std::min(least, share);
                most = std::max(most, share);
            }
            CHECK(std::fabs(sum - 1.0f) < 1e-4f);
        }
    }
    CHECK(least >= 0.0f && most > least);
    // 说停就停：一条线也好，活都被别的线领走也好
    for (const int lanes : {1, 4}) {
        for (const int last : {1, 2}) {
            int asked = 0;
            const bool stopped = song->shares(net, 0, song->cells(), lanes, [&] { return ++asked < last; }).empty();
            CHECK(stopped == (asked == last));
            CHECK(asked == last || lanes > 1);
        }
    }
    return true;
}

/** 边喂边算边丢，和整首听完再算一模一样 */
bool testAnalysisInPiecesIsTheSame() {
    const auto weights = madeUpWeights(16, 2);
    SharesNet net;
    CHECK(net.load(weights.data(), weights.size(), 16, 2));
    const auto go = [] { return true; };
    for (const int frames : {44100 * 75, 44100 * 41 + 77, 44100 * 2}) {
        const Stereo in = add(middleVoice(static_cast<size_t>(frames), 44100.0), wideBacking(static_cast<size_t>(frames), 44100.0));
        const auto song = listen(in, 44100.0);
        const auto want = sceneOf(*song, song->shares(net, 0, song->cells(), 1, go)).encode();
        CHECK(!want.empty());
        for (const auto& [lanes, step] : {std::pair{1, 5000}, std::pair{3, 4096}, std::pair{2, frames}}) {
            SpatialAnalyzer analyzer(44100.0, net, lanes);
            for (int at = 0; at < frames; at += step) {
                analyzer.push(&in[0][at], &in[1][at], std::min(step, frames - at));
            }
            CHECK(analyzer.finish(go) == want);
        }
    }
    return true;
}

/** 说了可以算的那些格，后面再来什么都不会变；说早了，前后文不够，算出来就不一样 */
bool testSettledCellsNeverChange() {
    const auto weights = madeUpWeights(64, 8);
    SharesNet net;
    CHECK(net.load(weights.data(), weights.size(), 64, 8));
    const auto go = [] { return true; };
    const int frames = 44100 * 24;
    const Stereo in = add(middleVoice(static_cast<size_t>(frames), 44100.0), wideBacking(static_cast<size_t>(frames), 44100.0));
    SpatialSong song(44100.0);
    int fed = 0;
    while (song.settled() < SpatialSong::kPiece) {
        song.push(&in[0][fed], &in[1][fed], 1000);
        fed += 1000;
    }
    const auto early = song.shares(net, 0, SpatialSong::kPiece, 1, go);
    song.push(&in[0][fed], &in[1][fed], frames - fed);
    song.finish();
    CHECK(song.settled() == song.cells());
    CHECK(early == song.shares(net, 0, SpatialSong::kPiece, 1, go));
    return true;
}

/** 歌长了四倍，占的内存几乎不变 */
bool testLongSongsNeedNoMoreMemory() {
    const auto weights = madeUpWeights(16, 2);
    SharesNet net;
    CHECK(net.load(weights.data(), weights.size(), 16, 2));
    const Stereo in = wideBacking(44100 * 10, 44100.0);
    std::array<long, 2> peaks{};
    for (size_t i = 0; i < peaks.size(); ++i) {
        const long before = heldBytes.load();
        peakBytes = before;
        SpatialAnalyzer analyzer(44100.0, net, 2);
        for (int part = 0; part < (i == 0 ? 15 : 60); ++part) {
            analyzer.push(in[0].data(), in[1].data(), 44100 * 10);
        }
        CHECK(!analyzer.finish([] { return true; }).empty());
        peaks[i] = peakBytes.load() - before;
    }
    // 摆法和响度本身每分钟约 0.3 MB，扩容时新旧两份同时在，最多三倍
    CHECK(peaks[1] - peaks[0] < 7'000'000);
    CHECK(peaks[1] < 32'000'000);
    return true;
}

/** 别的线程里内存不够，要回到调用的线程上报告，不能让整个应用退出 */
bool testRunningOutOfMemoryIsReported() {
    const auto weights = madeUpWeights(16, 2);
    SharesNet net;
    CHECK(net.load(weights.data(), weights.size(), 16, 2));
    const auto song = listen(wideBacking(44100 * 60, 44100.0), 44100.0);
    for (const long allowed : {0l, 1l, 2l}) {
        // 先停一下，让别的线程一定领到活
        const auto slow = [] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return true;
        };
        bool reported = false;
        allocationsLeft = allowed;
        try {
            song->shares(net, 0, song->cells(), 3, slow);
        } catch (const std::bad_alloc&) {
            reported = true;
        }
        allocationsLeft = -1;
        CHECK(reported);
    }
    return true;
}

/** 一份量出来的数据：from 以下没量到，以上每处都一样响、互不相干，中置的响度由 middle 决定 */
std::vector<float> madeUpEars(double from, const std::function<float(double)>& middle) {
    std::vector<float> values(static_cast<size_t>(kFineBands) * kMeasuredParts, 0.0f);
    for (int band = 0; band < kFineBands; ++band) {
        if (fineCentre(band) >= from) {
            float* row = values.data() + static_cast<size_t>(band) * kMeasuredParts;
            row[0] = middle(fineCentre(band));
            row[1] = row[2] = 1.0f;
        }
    }
    return values;
}

bool testMeasuredEarsAreChecked() {
    const auto even = [](double) { return 1.0f; };
    const auto good = madeUpEars(1000.0, even);
    const auto ears = measuredEars(good.data(), good.size());
    CHECK(ears.has_value() && ears->from > 900.0 && ears->from < 1100.0);
    // 没量到的低频用原来的顶着
    CHECK(ears->bands[0].centre == earTable()[0].centre);
    CHECK(!measuredEars(nullptr, good.size()));
    CHECK(!measuredEars(good.data(), good.size() - 1));
    const auto late = madeUpEars(3000.0, even);
    CHECK(!measuredEars(late.data(), late.size()));
    const std::vector<float> nothing(good.size(), 0.0f);
    CHECK(!measuredEars(nothing.data(), nothing.size()));
    for (const float bad : {0.0f, -1.0f, 1e6f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        auto broken = good;
        broken[static_cast<size_t>(kFineBands - 5) * kMeasuredParts + 1] = bad;
        CHECK(!measuredEars(broken.data(), broken.size()));
    }
    // 互相加强的部分比两路自己还大，说不通
    auto odd = good;
    odd[static_cast<size_t>(kFineBands - 5) * kMeasuredParts + 3] = 2.0f;
    CHECK(!measuredEars(odd.data(), odd.size()));
    return true;
}

/** 正中的人声经过校准以后，中置那一路各组频段有多响 */
std::array<double, kGroups> voiceLevels(const std::vector<float>& values, float tone) {
    const double rate = 48000.0;
    Stereo in;
    Random random(33);
    for (auto& channel : in) {
        channel.resize(static_cast<size_t>(rate * 4));
    }
    for (size_t i = 0; i < in[0].size(); ++i) {
        in[0][i] = in[1][i] = 0.1f * random.noise();
    }
    SpatialRenderer renderer(mapOf(in, kOnlyVoice, rate), rate, 1024, Room::kFromSystem);
    renderer.hear(measuredEars(values.data(), values.size()));
    Taste taste;
    taste.tone = tone;
    renderer.season(taste);
    const auto out = renderAll(renderer, in);
    const int size = windowSizeFor(rate);
    neri::vocalsep::RealFft fft(size);
    const auto bands = bandsOfBins(size, rate);
    std::array<double, kGroups> sum{};
    std::vector<float> block(static_cast<size_t>(size));
    std::vector<float> re(block.size() / 2 + 1);
    std::vector<float> im(re.size());
    for (size_t from = 0; from + block.size() <= out.size() / 6; from += block.size()) {
        for (size_t k = 0; k < block.size(); ++k) {
            block[k] = out[(from + k) * 6 + 2] * static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(k) / size));
        }
        fft.forward(block.data(), re.data(), im.data());
        for (size_t bin = 0; bin < re.size(); ++bin) {
            if (bands[bin] >= 0) {
                sum[groupOf(bands[bin])] += static_cast<double>(re[bin]) * re[bin] + static_cast<double>(im[bin]) * im[bin];
            }
        }
    }
    return sum;
}

/** 量出来偏响的频段压回去，凹陷只补一点，没量到的低频不动 */
bool testMeasuredEarsShapeTheVoice() {
    const auto shaped = [](double hz) { return hz > 4000.0 && hz < 6500.0 ? 2.5f : hz > 9000.0 && hz < 12500.0 ? 0.1f : 1.0f; };
    const auto even = [](double) { return 1.0f; };
    const auto before = voiceLevels(madeUpEars(1000.0, even), 1.0f);
    const auto after = voiceLevels(madeUpEars(1000.0, shaped), 1.0f);
    const auto asked = voiceLevels(madeUpEars(1000.0, even), 0.0f);
    for (int group = 0; group < kGroups; ++group) {
        const double hz = groupCentre(group);
        const double change = 10.0 * std::log10(after[group] / before[group]);
        if (hz > 4600.0 && hz < 5700.0) {
            CHECK(std::fabs(change + 4.0) < 0.4);
        } else if (hz > 10000.0 && hz < 11400.0) {
            CHECK(std::fabs(change - kMeasuredLift) < 0.3);
        } else if (hz > 300.0 && hz < 3300.0) {
            CHECK(std::fabs(change) < 0.2);
        }
        if (hz > 300.0 && hz < 900.0) {
            CHECK(std::fabs(10.0 * std::log10(before[group] / asked[group])) < 0.2);
        }
    }
    return true;
}

/** 凭耳朵调的三段各管各的：都调低就都低，不会因为拉平起伏而互相抵消 */
bool testTuningByEarAddsUp() {
    const auto even = madeUpEars(1000.0, [](double) { return 1.0f; });
    const auto with = [&](float presence, float treble, float bass) {
        auto values = even;
        values.insert(values.end(), {presence, treble, bass});
        return values;
    };
    const auto plain = voiceLevels(even, 1.0f);
    for (const auto& [presence, treble, bass] : {std::array{-3.0f, -3.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {0.0f, 3.0f, 0.0f}, {0.0f, 0.0f, 3.0f}, {-2.0f, 1.0f, -3.0f}}) {
        const auto tuned = voiceLevels(with(presence, treble, bass), 1.0f);
        const auto half = voiceLevels(with(presence, treble, bass), 0.5f);
        const auto off = voiceLevels(with(presence, treble, bass), 0.0f);
        const auto unchecked = voiceLevels(even, 0.0f);
        for (int group = 0; group < kGroups; ++group) {
            const double hz = groupCentre(group);
            const double deep = shelfAt(hz, bass, 0.0f);
            const double wanted = hz < 1300.0 ? deep : hz > 2500.0 && hz < 4300.0 ? deep + presence : hz > 7300.0 && hz < 15000.0 ? deep + treble : std::nan("");
            if (std::isnan(wanted)) {
                continue;
            }
            // 最低那一组跨得宽，中置又是从那里才慢慢接手的，只对个大概
            const double allowed = hz < 200.0 ? 0.5 : 0.2;
            CHECK(std::fabs(10.0 * std::log10(tuned[group] / plain[group]) - wanted) < allowed);
            // 音色校正调低一半，它也少一半；关掉就没有
            CHECK(std::fabs(10.0 * std::log10(half[group] / plain[group]) - wanted / 2.0) < allowed);
            CHECK(std::fabs(10.0 * std::log10(off[group] / unchecked[group])) < 0.01);
        }
    }
    const auto values = with(-3.0f, 1.0f, 2.0f);
    const auto ears = measuredEars(values.data(), values.size());
    CHECK(ears.has_value() && ears->presence == -3.0f && ears->treble == 1.0f && ears->bass == 2.0f);
    CHECK(!measuredEars(values.data(), values.size() - 1));
    for (const float bad : {7.0f, -7.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        for (const auto& wrong : {with(bad, 0.0f, 0.0f), with(0.0f, bad, 0.0f), with(0.0f, 0.0f, bad)}) {
            CHECK(!measuredEars(wrong.data(), wrong.size()));
        }
    }
    return true;
}

/** 低音、高音凭耳朵调响以后，很响的歌也不能破音 */
bool testTuningByEarLeavesRoom() {
    const double rate = 48000.0;
    const auto frames = static_cast<size_t>(rate * 4);
    Stereo in = add(middleVoice(frames, rate), wideBacking(frames, rate));
    for (size_t i = 0; i < frames; ++i) {
        const auto deep = static_cast<float>(0.8 * std::sin(2.0 * kPi * 60.0 * static_cast<double>(i) / rate));
        in[0][i] += deep;
        in[1][i] += deep;
    }
    float top = 0.0f;
    for (const auto& channel : in) {
        for (const float value : channel) {
            top = std::max(top, std::fabs(value));
        }
    }
    for (auto& channel : in) {
        for (float& value : channel) {
            value *= 0.99f / top;
        }
    }
    const auto map = mapOf(in, kHalfVoice, rate);
    const auto loudest = [&](float bass, float presence) {
        auto values = madeUpEars(1000.0, [](double) { return 1.0f; });
        values.insert(values.end(), {presence, 0.0f, bass});
        SpatialRenderer renderer(map, rate, 1024, Room::kFromSystem);
        renderer.hear(measuredEars(values.data(), values.size()));
        float most = 0.0f;
        for (const float value : renderAll(renderer, in)) {
            most = std::max(most, std::fabs(value));
        }
        return most;
    };
    const float usual = loudest(0.0f, 0.0f);
    std::printf("  loudest sample: usual %.3f, more bass %.3f, more presence %.3f\n", usual, loudest(3.0f, 0.0f), loudest(0.0f, 3.0f));
    CHECK(loudest(3.0f, 0.0f) <= std::max(1.0f, usual * 1.02f));
    CHECK(loudest(0.0f, 3.0f) <= std::max(1.0f, usual * 1.02f));
    return true;
}

/** 自己渲染时头部数据是已知的，给了量出来的也不用 */
bool testMeasuredEarsAreForTheSystem() {
    const double rate = 48000.0;
    const Stereo in = add(middleVoice(static_cast<size_t>(rate * 2), rate), wideBacking(static_cast<size_t>(rate * 2), rate));
    const auto map = mapOf(in, kHalfVoice, rate);
    const auto values = madeUpEars(1000.0, [](double hz) { return hz > 4000.0 ? 3.0f : 1.0f; });
    const auto ears = measuredEars(values.data(), values.size());
    for (const Room room : {Room::kOwn, Room::kFromSystem}) {
        SpatialRenderer usual(map, rate, 1024, room);
        SpatialRenderer told(map, rate, 1024, room);
        const long before = allocations.load();
        told.hear(ears);
        CHECK(allocations.load() == before);
        CHECK((renderAll(usual, in) == renderAll(told, in)) == (room == Room::kOwn));
        // 换回没校准过的耳机，就和从来没量过一样
        SpatialRenderer forgot(map, rate, 1024, room);
        SpatialRenderer fresh(map, rate, 1024, room);
        forgot.hear(ears);
        forgot.hear(std::nullopt);
        CHECK(renderAll(fresh, in) == renderAll(forgot, in));
    }
    return true;
}

/** 坏掉的采样只当成静音，前后的声音和整首的分析都不受影响 */
bool testBrokenSamplesActLikeSilence() {
    const auto weights = madeUpWeights(16, 2);
    SharesNet net;
    CHECK(net.load(weights.data(), weights.size(), 16, 2));
    const int frames = 44100 * 6;
    std::array<Stereo, 2> songs;
    songs[0] = songs[1] = add(middleVoice(static_cast<size_t>(frames), 44100.0), wideBacking(static_cast<size_t>(frames), 44100.0));
    const std::array<float, 4> broken{std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), 1e30f};
    for (size_t i = 0; i < broken.size(); ++i) {
        songs[0][i % 2][44100 * (i + 1)] = 0.0f;
        songs[1][i % 2][44100 * (i + 1)] = broken[i];
    }
    std::array<std::vector<uint8_t>, 2> maps;
    std::array<std::vector<float>, 2> sounds;
    for (size_t i = 0; i < songs.size(); ++i) {
        SpatialAnalyzer analyzer(44100.0, net, 1);
        analyzer.push(songs[i][0].data(), songs[i][1].data(), frames);
        maps[i] = analyzer.finish([] { return true; });
        const auto map = SpatialMap::decode(maps[i].data(), maps[i].size());
        CHECK(map != nullptr);
        SpatialRenderer renderer(map, 44100.0, 1024);
        sounds[i] = renderAll(renderer, songs[i]);
    }
    CHECK(maps[0] == maps[1]);
    CHECK(sounds[0] == sounds[1]);
    return true;
}

bool testOddInputsStayHarmless() {
    const auto weights = madeUpWeights(16, 2);
    SharesNet net;
    CHECK(net.load(weights.data(), weights.size(), 16, 2));
    const auto go = [] { return true; };
    const Stereo nothing = silence(30000);
    SpatialAnalyzer quiet(44100.0, net, 1);
    quiet.push(nothing[0].data(), nothing[1].data(), 30000);
    const auto data = quiet.finish(go);
    const auto map = SpatialMap::decode(data.data(), data.size());
    CHECK(map != nullptr);
    CHECK(map->recipe().plain);
    SpatialRenderer renderer(map, 44100.0, 1024);
    for (const float value : renderAll(renderer, nothing)) {
        CHECK(value == 0.0f);
    }
    SpatialAnalyzer empty(44100.0, net, 1);
    CHECK(empty.finish(go).empty());
    SpatialAnalyzer stopped(44100.0, net, 2);
    stopped.push(nothing[0].data(), nothing[1].data(), 30000);
    CHECK(stopped.finish([] { return false; }).empty());
    // 最后一段算完才说停，也不能交出结果
    SpatialAnalyzer late(44100.0, net, 1);
    late.push(nothing[0].data(), nothing[1].data(), 30000);
    int asked = 0;
    CHECK(late.finish([&] { return ++asked < 3; }).empty());
    CHECK(asked == 3);
    SpatialAnalyzer tiny(44100.0, net, 1);
    const Stereo few = wideBacking(10, 44100.0);
    tiny.push(few[0].data(), few[1].data(), 10);
    const auto little = tiny.finish(go);
    CHECK(SpatialMap::decode(little.data(), little.size()) != nullptr);
    CHECK(!SpatialRenderer(nullptr, 44100.0, 1024).valid());
    CHECK(!SpatialRenderer(map, 0.0, 1024).valid());
    CHECK(SpatialRenderer(map, 22050.0, 1024).valid());
    CHECK(SpatialRenderer(map, 192000.0, 1024).valid());
    return true;
}

bool testLoudSongNeverClips() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 3);
    Stereo voice = middleVoice(frames, rate);
    for (auto& channel : voice) {
        for (float& value : channel) {
            value = std::clamp(value * 9.0f, -1.0f, 1.0f);
        }
    }
    for (const Room room : {Room::kFromSystem, Room::kOwn}) {
        SpatialRenderer renderer(mapOf(voice, kOnlyVoice), rate, 1024, room);
        const auto out = renderAll(renderer, voice);
        float peak = 0.0f;
        for (const float value : out) {
            peak = std::max(peak, std::fabs(value));
        }
        // 左右合到中置才会超，各走各的本来就有余量
        CHECK(room == Room::kOwn || renderer.lowestGain() < 1.0f);
        CHECK(peak <= SpatialLimiter::kCeiling + 0.02f);
        CHECK(peak > 0.7f);
    }
    return true;
}

/** 加大一样声音时，别的只让出它真正需要的地方：鼓很小的歌加鼓，人声几乎不变小 */
bool testMoreOfOneSoundHardlyLowersTheRest() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    Stereo song = middleVoice(frames, rate);
    for (auto& channel : song) {
        for (float& value : channel) {
            value = std::clamp(value * 6.0f, -1.0f, 1.0f);
        }
    }
    const auto heard = listen(song, rate);
    const auto risesOf = [&](const Mix& mix) { return sceneOf(*heard, evenShares(*heard, mix)).recipe; };
    constexpr Mix kFewDrums{0.9f, 0.1f};
    const Recipe few = risesOf(kFewDrums);
    const Recipe only = risesOf(kOnlyDrums);
    // 本来就没有的声音，加大也不会更响；编译器安排计算的顺序不同，最后几位可能不一样
    constexpr float kNothing = 0.001f;
    CHECK(few.earRises[kDrumsStrength] < 1.0f && few.middleRises[kDrumsStrength] < kNothing);
    CHECK(few.earRises[kVoiceStrength] > 5.0f && few.middleRises[kVoiceStrength] > 5.0f);
    CHECK(few.earRises[kOthersStrength] < kNothing);
    CHECK(few.earRises[kBassStrength] < 0.3f);
    CHECK(std::fabs(only.earRises[kDrumsStrength] - kRiseStep) < 0.05f && only.earRises[kVoiceStrength] < kNothing);
    // 这段声音都在 440 Hz 以上，加低音只多一点
    CHECK(few.earRises[kLowStrength] < 2.0f);
    for (const Room room : {Room::kFromSystem, Room::kOwn}) {
        const auto voiceAt = [&](float drums, float low) {
            SpatialRenderer renderer(decode(sceneOf(*heard, evenShares(*heard, kFewDrums))), rate, 1024, room);
            Taste taste;
            taste.way = Taste::Way::kPlaced;
            taste.drums = drums;
            taste.low = low;
            renderer.season(taste);
            renderer.start(0.0);
            const auto out = renderAll(renderer, song);
            return std::pair{10.0 * std::log10(power(out, room == Room::kOwn ? 0 : 2, 0, renderer.channels())), renderer.lowestGain()};
        };
        const auto usual = voiceAt(0.0f, 0.0f);
        const auto drummed = voiceAt(6.0f, 0.0f);
        const auto both = voiceAt(6.0f, 6.0f);
        CHECK(usual.first - drummed.first < 1.5 && usual.first - both.first < 2.5);
        // 余量留得少了，也不能变成靠限幅器压
        CHECK(drummed.second > 0.8f && both.second > 0.8f);
    }
    return true;
}

bool testRisesAddUp() {
    const Rises rises{3.0f, 2.0f, 0.0f, 6.0f, 1.0f, 0.5f};
    const float full = std::pow(10.0f, kRiseStep / 10.0f);
    Rises same;
    same.fill(1.0f);
    CHECK(riseOf(rises, same) == 0.0f);
    float all = 0.0f;
    for (int strength = 0; strength < kStrengths; ++strength) {
        Rises one = same;
        one[strength] = full;
        CHECK(std::fabs(riseOf(rises, one) - rises[strength]) < 0.01f);
        one[strength] = 0.25f;
        CHECK(riseOf(rises, one) == 0.0f);
        all += rises[strength];
    }
    Rises both = same;
    both[kVoiceStrength] = both[kDrumsStrength] = full;
    CHECK(riseOf(rises, both) > 3.0f && riseOf(rises, both) < 5.0f);
    Rises every;
    every.fill(full);
    CHECK(riseOf(rises, every) < all);
    return true;
}

/** 响的歌从头到尾留一样多的余量，不靠限幅器一下一下地压；自己调高了低音也一样 */
bool testLoudSongKeepsRoom() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 8);
    const auto songAt = [&](float gain) {
        Stereo song = add(middleVoice(frames, rate), wideBacking(frames, rate));
        for (auto& channel : song) {
            for (float& value : channel) {
                value = std::clamp(value * gain, -1.0f, 1.0f);
            }
        }
        return song;
    };
    const Stereo loud = songAt(6.0f);
    const Stereo soft = songAt(0.3f);
    for (const Room room : {Room::kFromSystem, Room::kOwn}) {
        for (const float low : {0.0f, 6.0f}) {
            const auto render = [&](const Stereo& song) {
                SpatialRenderer renderer(mapOf(song, kHalfVoice), rate, 1024, room);
                Taste taste;
                taste.low = low;
                renderer.season(taste);
                renderer.start(0.0);
                const auto out = renderAll(renderer, song);
                float peak = 0.0f;
                for (const float value : out) {
                    peak = std::max(peak, std::fabs(value));
                }
                return std::pair{renderer.lowestGain(), peak};
            };
            // 自己渲染的要和原曲一样响，削平过的声音又削不平了，限幅器得多收一点
            CHECK(render(loud).first > (room == Room::kOwn ? 0.7f : 0.85f));
            CHECK(render(loud).second > 0.45f);
            CHECK(render(soft).first == 1.0f);
        }
    }
    return true;
}

/** 采样率再高，限幅器收和放的快慢也一样 */
bool testLimiterKeepsItsPace() {
    float atLowestRate = 0.0f;
    for (const double rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
        SpatialLimiter limiter(rate);
        std::array<float, SpatialLimiter::kAhead + 1> peaks{};
        peaks.back() = 2.0f;
        const double step = limiter.step() / rate;
        CHECK(step > 0.0012 && step < 0.0016);
        float before = 1.0f;
        for (int i = 0; i < SpatialLimiter::kAhead; ++i) {
            const float now = limiter.next(peaks.data());
            // 一步一步走下去，不会在最后一下猛收
            CHECK(now < before && before - now < 0.09f);
            before = now;
            std::rotate(peaks.begin(), peaks.begin() + 1, peaks.end());
        }
        peaks.fill(0.0f);
        for (int i = 0; i < static_cast<int>(0.4 / step); ++i) {
            before = limiter.next(peaks.data());
        }
        atLowestRate = rate == 44100.0 ? before : atLowestRate;
        // 零星一个 6 dB 的尖峰，0.4 秒以后放开一大半
        CHECK(before > 0.83f && std::fabs(before - atLowestRate) < 0.01f);
    }
    return true;
}

/** 一直很响的歌，压住以后稳在那里，不跟着一下一下的鼓点放开又收紧 */
bool testLimiterStaysSteadyInLoudSongs() {
    SpatialLimiter limiter(48000.0);
    std::array<float, SpatialLimiter::kAhead + 1> peaks{};
    const double step = limiter.step() / 48000.0;
    // 每 0.25 秒一下鼓，中间也不轻
    const int beat = static_cast<int>(0.25 / step);
    float least = 1.0f;
    float most = 0.0f;
    for (int i = 0; i < beat * 40; ++i) {
        std::rotate(peaks.begin(), peaks.begin() + 1, peaks.end());
        peaks.back() = i % beat < beat / 4 ? 1.4f : 0.9f;
        const float now = limiter.next(peaks.data());
        CHECK(now * peaks.front() <= SpatialLimiter::kCeiling + 1e-3f);
        if (i > beat * 30) {
            least = std::min(least, now);
            most = std::max(most, now);
        }
    }
    CHECK(20.0f * std::log10(most / least) < 1.0f);
    return true;
}

std::vector<float> interleaved(const Stereo& in) {
    std::vector<float> out;
    for (size_t i = 0; i < in[0].size(); ++i) {
        out.insert(out.end(), {in[0][i], in[1][i]});
    }
    return out;
}

/** 三个版本一样长、一样响；原曲那份一点没改；自动平衡、自动高低音都不掺进来 */
bool testTakesDifferOnlyInPlaceAndRoom() {
    const double rate = 48000.0;
    const Stereo in = add(middleVoice(static_cast<size_t>(rate * 5), rate), wideBacking(static_cast<size_t>(rate * 5), rate));
    const auto song = listen(in, rate);
    Scene scene = onlyPlaces(sceneOf(*song, evenShares(*song, kHalfVoice)));
    const auto map = decode(scene);
    const auto takes = makeTakes(map, interleaved(in).data(), static_cast<int>(in[0].size()), 48000, 0.0, 1.0);
    CHECK(takes.has_value());
    const auto loud = integratedLoudness((*takes)[kOriginalTake], kTakeRate);
    CHECK(loud.has_value());
    const float scale = (*takes)[kOriginalTake][0] / in[0][48000];
    float peak = 0.0f;
    for (const auto& take : *takes) {
        CHECK(take.size() == static_cast<size_t>(rate * 4) * 2);
        CHECK(std::fabs(*integratedLoudness(take, kTakeRate) - *loud) < 0.01);
        for (const float value : take) {
            peak = std::max(peak, std::fabs(value));
        }
    }
    CHECK(peak > 0.88f && peak < 0.9f);
    for (size_t i = 0; i < (*takes)[kOriginalTake].size(); ++i) {
        CHECK(std::fabs((*takes)[kOriginalTake][i] - scale * in[i % 2][48000 + i / 2]) < 1e-5f);
    }
    const auto apart = [&](const std::vector<float>& a, const std::vector<float>& b) {
        double difference = 0.0;
        double whole = 0.0;
        for (size_t i = 0; i < a.size(); ++i) {
            difference += (a[i] - b[i]) * (a[i] - b[i]);
            whole += a[i] * a[i];
        }
        return 10.0 * std::log10(difference / whole + 1e-20);
    };
    CHECK(apart((*takes)[kOriginalTake], (*takes)[kPlacedTake]) > -25.0);
    // 反射只是在摆好位置的那份上加一点，不会比它本身还大
    CHECK(apart((*takes)[kPlacedTake], (*takes)[kRoomTake]) > -25.0 && apart((*takes)[kPlacedTake], (*takes)[kRoomTake]) < -5.0);
    scene.recipe.lift = 3.0f;
    scene.recipe.low = 3.0f;
    scene.recipe.high = -3.0f;
    const auto automatic = makeTakes(decode(scene), interleaved(in).data(), static_cast<int>(in[0].size()), 48000, 0.0, 1.0);
    CHECK(automatic.has_value() && apart((*takes)[kRoomTake], (*automatic)[kRoomTake]) < -60.0);
    return true;
}

/** 整段都很轻的歌也一样：三份照样一样响，也不会因为太轻就做不出来 */
bool testQuietTakesAreEquallyLoud() {
    const double rate = 48000.0;
    const Stereo voice = middleVoice(static_cast<size_t>(rate * 5), rate);
    const auto map = mapOf(voice, kHalfVoice);
    const auto usual = makeTakes(map, interleaved(voice).data(), static_cast<int>(voice[0].size()), 48000, 0.0, 1.0);
    CHECK(usual.has_value());
    for (const double wanted : {-62.0, -66.0, -69.0}) {
        auto quiet = interleaved(voice);
        const double gain = std::pow(10.0, (wanted - *integratedLoudness(quiet, kTakeRate)) / 20.0);
        for (float& value : quiet) {
            value *= static_cast<float>(gain);
        }
        const auto takes = makeTakes(map, quiet.data(), static_cast<int>(voice[0].size()), 48000, 0.0, 1.0);
        CHECK(takes.has_value());
        for (const auto& take : *takes) {
            CHECK(std::fabs(*integratedLoudness(take, kTakeRate) - *integratedLoudness((*usual)[kOriginalTake], kTakeRate)) < 0.05);
        }
    }
    return true;
}

/** 什么采样率的歌，三个版本都对得上同一时刻：正中的人声在哪份里都不早不晚 */
bool testTakesOfEveryRateLineUp() {
    for (const int rate : {44100, 48000, 96000}) {
        Stereo in = silence(static_cast<size_t>(rate) * 4);
        const auto at = static_cast<size_t>(rate) * 2;
        for (size_t i = 0; i < in[0].size(); ++i) {
            const double time = (static_cast<double>(i) - static_cast<double>(at)) / rate;
            in[0][i] = in[1][i] = static_cast<float>(0.5 * std::exp(-time * time * 1e4) * std::cos(2.0 * kPi * 1000.0 * time) + 1e-3 * std::sin(2.0 * kPi * 300.0 * time));
        }
        const auto takes = makeTakes(mapOf(in, kOnlyVoice, rate), interleaved(in).data(), static_cast<int>(in[0].size()), rate, 0.0, 1.0);
        CHECK(takes.has_value());
        for (const auto& take : *takes) {
            CHECK(std::abs(static_cast<int>(take.size() / 2) - 3 * kTakeRate) <= 1);
            const auto top = std::max_element(take.begin(), take.end());
            CHECK(std::abs(static_cast<int>((top - take.begin()) / 2) - kTakeRate) <= 1);
        }
    }
    const Stereo in = middleVoice(48000 * 2, 48000.0);
    const auto map = mapOf(in, kOnlyVoice, 48000.0);
    const auto sound = interleaved(in);
    const int frames = static_cast<int>(in[0].size());
    CHECK(!makeTakes(nullptr, sound.data(), frames, 48000, 0.0, 0.0));
    CHECK(!makeTakes(map, sound.data(), frames, 1000, 0.0, 0.0));
    CHECK(!makeTakes(map, sound.data(), frames, 48000, 0.0, 2.0));
    CHECK(!makeTakes(map, sound.data(), frames, 48000, 0.0, -1.0));
    const std::vector<float> nothing(sound.size());
    CHECK(!makeTakes(map, nothing.data(), frames, 48000, 0.0, 0.0));
    return true;
}

/** 用歌盲听时，同一段按每套调整各渲染一份：确实不一样，但一样长、一样响、对得上同一时刻，也不会放破 */
bool testTastedExcerptsDifferOnlyInTaste() {
    const Stereo in = add(middleVoice(48000 * 5, 48000.0), wideBacking(48000 * 5, 48000.0));
    const auto sound = interleaved(in);
    const int frames = static_cast<int>(in[0].size());
    const auto map = mapOf(in, kHalfVoice);
    Taste changed;
    changed.low = 4.0f;
    changed.room = 1.8f;
    const auto both = makeTasted(map, sound.data(), frames, 48000, 0.0, 1.0, {{}, {changed}, {}}, {});
    CHECK(both.has_value() && both->size() == 3);
    for (const auto& one : *both) {
        CHECK(one.size() == static_cast<size_t>(48000 * 4) * 2);
        CHECK(std::fabs(*integratedLoudness(one, kTakeRate) - kListeningLoudness) < 0.05);
    }
    CHECK((*both)[0] == (*both)[2]);
    double difference = 0.0;
    double whole = 0.0;
    for (size_t i = 0; i < (*both)[0].size(); ++i) {
        difference += std::pow((*both)[0][i] - (*both)[1][i], 2.0);
        whole += std::pow((*both)[0][i], 2.0);
    }
    CHECK(10.0 * std::log10(difference / whole) > -20.0);
    // 大部分时间很轻、只有几下很响的，放到一样响会破，就都轻一些
    auto peaky = sound;
    for (size_t i = 0; i < peaky.size(); ++i) {
        peaky[i] *= i / 2 % 48000 < 240 ? 1.0f : 0.02f;
    }
    const auto softer = makeTasted(map, peaky.data(), frames, 48000, 0.0, 1.0, {{}, {changed}}, {});
    CHECK(softer.has_value());
    CHECK(std::fabs(*integratedLoudness((*softer)[0], kTakeRate) - *integratedLoudness((*softer)[1], kTakeRate)) < 0.05);
    CHECK(*integratedLoudness((*softer)[0], kTakeRate) < kListeningLoudness);
    for (const auto& one : *softer) {
        CHECK(std::all_of(one.begin(), one.end(), [](float value) { return std::fabs(value) < 0.9f; }));
    }
    CHECK(!makeTasted(nullptr, sound.data(), frames, 48000, 0.0, 0.0, {{}}, {}));
    CHECK(!makeTasted(map, sound.data(), frames, 48000, 0.0, 9.0, {{}}, {}));
    CHECK(!makeTasted(map, sound.data(), frames, 48000, 0.0, -1.0, {{}}, {}));
    CHECK(!makeTasted(map, std::vector<float>(sound.size()).data(), frames, 48000, 0.0, 0.0, {{}}, {}));
    return true;
}

/** 交给系统渲染时是六个声道，也一样响、对得上；全挤在正中的只剩中置 */
bool testTastedExcerptsCanBeLeftToTheSystem() {
    const Stereo in = add(middleVoice(48000 * 4, 48000.0), wideBacking(48000 * 4, 48000.0));
    const auto sound = interleaved(in);
    Taste changed;
    changed.low = 4.0f;
    const auto takes = makeTasted(mapOf(in, kHalfVoice), sound.data(), static_cast<int>(in[0].size()), 48000, 0.0, 1.0, {{}, {changed}, {{}, true}}, {Room::kFromSystem});
    CHECK(takes.has_value() && takes->size() == 3);
    constexpr auto kWidth = static_cast<size_t>(SpatialRenderer::kChannels);
    for (const auto& one : *takes) {
        CHECK(one.size() == static_cast<size_t>(48000 * 3) * kWidth);
        CHECK(std::fabs(*integratedLoudness(one, kTakeRate, SpatialRenderer::kChannels) - kListeningLoudness) < 0.05);
    }
    CHECK(differenceOf((*takes)[0], (*takes)[1]) > -25.0);
    const auto& middle = (*takes)[2];
    for (size_t at = 0; at < middle.size(); at += kWidth) {
        CHECK(middle[at] == 0.0f && middle[at + 1] == 0.0f && middle[at + 4] == 0.0f && middle[at + 5] == 0.0f);
    }
    CHECK(std::any_of(middle.begin(), middle.end(), [](float value) { return std::fabs(value) > 0.05f; }));
    const auto sample = sampleOf(Sample::kSpread, {}, {Room::kFromSystem});
    CHECK(sample.size() == static_cast<size_t>(kSampleFrames) * kWidth);
    return true;
}

/** 听起来差多少：响了几 dB 就是几，次序、相位都不影响，低音再响也不会盖过别的 */
bool testDifferenceIsWhatEarsHear() {
    const auto tones = [](double low, double high, double phase) {
        std::vector<float> out;
        for (int i = 0; i < 96000; ++i) {
            const double t = 2.0 * kPi * i / 48000.0;
            const auto value = static_cast<float>(0.2 * low * std::sin(80.0 * t) + 0.02 * high * std::sin(3000.0 * t + phase));
            out.insert(out.end(), {value, value});
        }
        return out;
    };
    const auto same = tones(1.0, 1.0, 0.0);
    CHECK(heardApart(same, same, 48000) == 0.0);
    CHECK(heardApart(same, tones(1.0, 1.0, 1.5), 48000) < 0.3);
    const auto louder = tones(1.413, 1.413, 0.0);
    CHECK(std::fabs(heardApart(same, louder, 48000) - 3.0) < 0.2);
    CHECK(std::fabs(heardApart(louder, same, 48000) - 3.0) < 0.2);
    // 高音只有低音的十分之一，单独变了也看得出来
    const double high = heardApart(same, tones(1.0, 1.413, 0.0), 48000);
    CHECK(high > 0.4 && high < 2.0);
    CHECK(heardApart({}, {}, 48000) == 0.0);
    CHECK(heardApart(std::vector<float>(96000), same, 48000) == 0.0);
    return true;
}

/** 一道题：听得出差别才给两种声音，一样长，首尾淡到没有；交给系统的是六个声道 */
bool testATrialIsOnlyGivenWhenItCanBeHeard() {
    const Stereo in = add(middleVoice(48000 * 5, 48000.0), wideBacking(48000 * 5, 48000.0));
    const auto sound = interleaved(in);
    const int frames = static_cast<int>(in[0].size());
    const auto map = mapOf(in, kHalfVoice);
    Taste brighter;
    brighter.high = 6.0f;
    Taste hardly;
    hardly.high = 0.2f;
    const auto make = [&](const Taste& other, const Listener& who) { return makeTrial(map, sound.data(), frames, 48000, 0.0, 1.0, {Heard{}, Heard{other}}, who, 0.5); };
    const auto clear = make(brighter, {});
    CHECK(clear.has_value() && clear->apart > 0.5);
    for (const auto& each : clear->sounds) {
        CHECK(each.size() == static_cast<size_t>(48000 * 4) * 2);
        CHECK(std::abs(each[0]) < 40 && std::abs(each[each.size() - 1]) < 40);
        CHECK(std::any_of(each.begin(), each.end(), [](int16_t value) { return std::abs(value) > 3000; }));
    }
    CHECK(clear->sounds[0] != clear->sounds[1]);
    const auto system = make(brighter, {Room::kFromSystem});
    CHECK(system.has_value() && system->apart == clear->apart);
    CHECK(system->sounds[1].size() == static_cast<size_t>(48000 * 4) * 6);
    const auto same = make(hardly, {});
    CHECK(same.has_value() && same->apart < 0.5 && same->sounds[0].empty() && same->sounds[1].empty());
    CHECK(!makeTrial(nullptr, sound.data(), frames, 48000, 0.0, 1.0, {Heard{}, Heard{brighter}}, {}, 0.5));
    const Trial beat = makeTrial(Sample::kBeat, {Heard{}, Heard{brighter}}, {}, 0.1);
    CHECK(beat.sounds[0].size() == static_cast<size_t>(kSampleFrames) * 2 && beat.sounds[1].size() == beat.sounds[0].size());
    CHECK(makeTrial(Sample::kBeat, {Heard{}, Heard{}}, {}, 0.1).sounds[0].empty());
    return true;
}

/** 挑的是有人唱、有伴奏、又响的那一段；太短的歌从头开始 */
bool testTheLiveliestPartIsChosen() {
    constexpr double kRate = 44100.0;
    const auto piece = static_cast<size_t>(kRate * 10);
    Stereo in = silence(piece * 4);
    const Stereo voice = middleVoice(piece * 4, kRate);
    const Stereo backing = wideBacking(piece * 4, kRate);
    for (size_t i = 0; i < in[0].size(); ++i) {
        const size_t part = i / piece;
        for (size_t side = 0; side < 2; ++side) {
            // 依次是轻的伴奏、只有人声、两样都有、轻的伴奏
            in[side][i] = (part == 1 || part == 2 ? voice[side][i] : 0.0f) + backing[side][i] * (part == 2 ? 1.0f : part == 1 ? 0.0f : 0.2f);
        }
    }
    const auto song = listen(in, kRate);
    auto shares = evenShares(*song, kHalfVoice);
    const Scene scene = sceneOf(*song, shares);
    const auto map = decode(scene);
    const double from = liveliestPart(*map, 8.0);
    CHECK(from > 15.0 && from < 24.0);
    CHECK(liveliestPart(*map, 100.0) == 0.0);
    CHECK(liveliestPart(*map, 0.0) == 0.0);
    return true;
}

/** BS.1770 自己给的校准点：左右两边都是 −23 dBFS 的 997 Hz 正弦，就是 −23 LUFS；中间的静音不算进去 */
bool testLoudnessFollowsTheStandard() {
    for (const int rate : {44100, 48000, 96000}) {
        std::vector<float> tone;
        for (int i = 0; i < rate * 4; ++i) {
            const auto value = static_cast<float>(std::pow(10.0, -23.0 / 20.0) * std::sin(2.0 * kPi * 997.0 * i / rate));
            tone.insert(tone.end(), {value, value});
        }
        const auto loud = integratedLoudness(tone, rate);
        CHECK(loud.has_value() && std::fabs(*loud + 23.0) < 0.1);
        tone.resize(tone.size() * 2);
        CHECK(std::fabs(*integratedLoudness(tone, rate) - *loud) < 0.5);
    }
    CHECK(!integratedLoudness(std::vector<float>(96000), 48000));
    CHECK(!integratedLoudness({}, 48000));
    return true;
}

bool testTakesAreWrittenAsWav() {
    const auto file = wavOf({0.0f, 1.0f, -1.0f, 0.5f, 2.0f, -2.0f}, kTakeRate);
    const auto number = [&](size_t at, int bytes) {
        uint32_t value = 0;
        for (int i = 0; i < bytes; ++i) {
            value |= static_cast<uint32_t>(file[at + static_cast<size_t>(i)]) << (8 * i);
        }
        return value;
    };
    CHECK(file.size() == 44 + 6 * 3);
    CHECK(std::memcmp(file.data(), "RIFF", 4) == 0 && std::memcmp(file.data() + 8, "WAVEfmt ", 8) == 0 && std::memcmp(file.data() + 36, "data", 4) == 0);
    CHECK(number(4, 4) == file.size() - 8 && number(40, 4) == 18);
    CHECK(number(20, 2) == 1 && number(22, 2) == 2 && number(24, 4) == 48000 && number(28, 4) == 288000 && number(32, 2) == 6 && number(34, 2) == 24);
    CHECK(number(44, 3) == 0 && number(47, 3) == 0x7FFFFF && number(50, 3) == 0x800001 && number(53, 3) == 0x400000);
    // 超出范围的收住，不会翻到另一头
    CHECK(number(56, 3) == 0x7FFFFF && number(59, 3) == 0x800001);
    return true;
}

/** 自己渲染的和原曲一样响：开关一比，变的只该是位置。摆法晚到时也不会忽然变小声 */
bool testOwnRenderingIsAsLoudAsTheSong() {
    const double rate = 48000.0;
    const Stereo in = add(middleVoice(static_cast<size_t>(rate * 6), rate), wideBacking(static_cast<size_t>(rate * 6), rate));
    const auto song = listen(in, rate);
    Scene scene = onlyPlaces(sceneOf(*song, evenShares(*song, kHalfVoice)));
    // 推算里最响的那些歌也不往下让
    scene.recipe.topEar = scene.recipe.topMiddle = 2.0f;
    const auto loudness = [&](const auto& sample, double from, double to) {
        double sum = 0.0;
        for (auto i = static_cast<size_t>(from * rate); i < static_cast<size_t>(to * rate); ++i) {
            for (size_t ear = 0; ear < 2; ++ear) {
                sum += static_cast<double>(sample(i, ear)) * sample(i, ear);
            }
        }
        return 10.0 * std::log10(sum);
    };
    const auto original = [&](size_t i, size_t ear) { return in[ear][i]; };
    SpatialRenderer placed(decode(scene), rate, 1024, Room::kOwn);
    const auto steady = renderAll(placed, in);
    SpatialRenderer late(rate, 1024, Room::kOwn);
    std::vector<float> out;
    std::vector<float> block(1024 * 2);
    for (size_t at = 0; at < in[0].size();) {
        if (at >= static_cast<size_t>(rate * 3)) {
            late.place(decode(scene));
        }
        const int taken = late.push(&in[0][at], &in[1][at], static_cast<int>(std::min<size_t>(512, in[0].size() - at)));
        at += static_cast<size_t>(taken);
        for (int got = late.pull(block.data(), 1024); got > 0; got = late.pull(block.data(), 1024)) {
            out.insert(out.end(), block.begin(), block.begin() + got * 2);
        }
    }
    for (const auto& [from, to] : {std::pair(0.5, 2.5), {3.1, 3.6}, {4.0, 5.5}}) {
        CHECK(std::fabs(loudness([&](size_t i, size_t ear) { return steady[i * 2 + ear]; }, from, to) - loudness(original, from, to)) < 0.8);
        CHECK(std::fabs(loudness([&](size_t i, size_t ear) { return out[i * 2 + ear]; }, from, to) - loudness(original, from, to)) < 0.8);
    }
    return true;
}

/** 怎么设置都一样响、不破音，循环起来接得上 */
bool testSamplesAreEvenAndSeamless() {
    Taste strong;
    strong.room = strong.open = strong.behind = strong.shape = 2.0f;
    strong.head = 1.15f;
    strong.ear = 1.25f;
    strong.low = strong.high = 6.0f;
    for (int which = 0; which < kSamples; ++which) {
        for (const Taste& taste : {Taste{}, strong}) {
            for (const bool squeezed : {false, true}) {
                const auto sound = sampleOf(static_cast<Sample>(which), {taste, squeezed}, {});
                CHECK(sound.size() == static_cast<size_t>(kSampleFrames) * 2);
                CHECK(std::fabs(*integratedLoudness(sound, kSampleRate) + 20.0) < 0.1);
                float peak = 0.0f;
                float step = 0.0f;
                for (size_t i = 0; i < sound.size(); ++i) {
                    peak = std::max(peak, std::fabs(sound[i]));
                    step = i < 2 ? step : std::max(step, std::fabs(sound[i] - sound[i - 2]));
                }
                CHECK(peak < 1.0f);
                CHECK(std::fabs(sound[0] - sound[sound.size() - 2]) < step && std::fabs(sound[1] - sound[sound.size() - 1]) < step);
                CHECK(!squeezed || (sound[2000] == sound[2001] && sound[90000] == sound[90001]));
            }
        }
    }
    CHECK(sampleOf(Sample::kTurning, {strong}, {}) == sampleOf(Sample::kTurning, {strong}, {}));
    return true;
}

/** 每道题都要听得出差别：换了要考的那一项，声音就明显不一样 */
bool testEachSampleShowsItsTopic() {
    struct Topic {
        Sample which;
        float Taste::*part;
        float less, more;
        double least;
    };
    for (const Topic& topic : {
             Topic{Sample::kSpread, &Taste::room, 0.2f, 1.8f, -12.0},
             {Sample::kSpread, &Taste::open, 0.2f, 1.8f, -7.0},
             {Sample::kSpread, &Taste::behind, 0.2f, 1.8f, -18.0},
             {Sample::kKnocks, &Taste::head, 0.88f, 1.12f, -19.0},
             {Sample::kShakers, &Taste::ear, 0.87f, 1.15f, -20.0},
             {Sample::kShakers, &Taste::shape, 0.2f, 1.8f, -17.0},
             {Sample::kTurning, &Taste::head, 0.88f, 1.12f, -22.0},
             {Sample::kTurning, &Taste::shape, 0.2f, 1.8f, -22.0},
             {Sample::kBeat, &Taste::low, -3.0f, 3.0f, -14.0},
             {Sample::kBeat, &Taste::high, -3.0f, 3.0f, -16.0},
         }) {
        Taste less;
        Taste more;
        less.*topic.part = topic.less;
        more.*topic.part = topic.more;
        CHECK(differenceOf(sampleOf(topic.which, {less}, {}), sampleOf(topic.which, {more}, {})) > topic.least);
    }
    return true;
}

/** 选了原样铺开、关了校准的人，听到的也是拆开摆的 */
bool testSamplesAreAlwaysPlaced() {
    Taste plain;
    plain.way = Taste::Way::kPlain;
    plain.calibrate = false;
    CHECK(sampleOf(Sample::kSpread, {plain}, {}) == sampleOf(Sample::kSpread, {}, {}));
    return true;
}

/** 自动抬人声时，2.5 kHz 以上只抬一半，不然高音刺耳；压的时候一样多，自己调的也不打折 */
bool testLiftStaysCalm() {
    CHECK(calmAt(1000.0, 3.0f) == 0.0f);
    CHECK(calmAt(2500.0, 3.0f) == 1.5f && calmAt(9000.0, 3.0f) == 1.5f);
    CHECK(calmAt(4000.0, -3.0f) == 0.0f);
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 4);
    Stereo in = silence(frames);
    for (size_t i = 0; i < frames; ++i) {
        const double t = 2.0 * kPi * static_cast<double>(i) / rate;
        in[0][i] = in[1][i] = static_cast<float>(0.1 * std::sin(1000.0 * t) + 0.1 * std::sin(4000.0 * t));
    }
    const auto song = listen(in, rate);
    Scene scene = onlyPlaces(sceneOf(*song, evenShares(*song, kOnlyVoice)));
    scene.recipe.sung = 0.0f;
    const auto apart = [&](float lift, float own) {
        scene.recipe.lift = lift;
        SpatialRenderer renderer(decode(scene), rate, 1024, Room::kOwn);
        Taste taste;
        taste.voice = own;
        taste.room = 0.0f;
        renderer.season(taste);
        renderer.start(0.0);
        const auto out = renderAll(renderer, in);
        std::array<double, 2> tones{};
        for (size_t tone = 0; tone < 2; ++tone) {
            std::complex<double> sum = 0.0;
            for (size_t i = frames / 2; i < frames / 2 + 44100; ++i) {
                sum += static_cast<double>(out[i * 2]) * std::polar(1.0, -2.0 * kPi * (tone == 0 ? 1000.0 : 4000.0) * static_cast<double>(i) / rate);
            }
            tones[tone] = 10.0 * std::log10(std::norm(sum));
        }
        return tones[0] - tones[1];
    };
    CHECK(std::fabs(apart(3.0f, 0.0f) - apart(0.0f, 0.0f) - 1.5) < 0.1);
    CHECK(std::fabs(apart(-3.0f, 0.0f) - apart(0.0f, 0.0f)) < 0.1);
    CHECK(std::fabs(apart(0.0f, 3.0f) - apart(0.0f, 0.0f)) < 0.1);
    return true;
}

bool testFindsTheTimeShift() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 12);
    const Stereo voice = middleVoice(frames, rate);
    const Stereo mix = add(voice, wideBacking(frames, rate));
    const auto map = mapOf(mix, kHalfVoice);
    for (const int delay : {-3000, 0, 2205, 5000}) {
        // delay 大于 0：正在放的这份开头多了这么多静音
        Stereo playing = silence(frames);
        for (int channel = 0; channel < 2; ++channel) {
            for (size_t i = 0; i < frames; ++i) {
                const auto from = static_cast<int64_t>(i) - delay;
                playing[channel][i] = from >= 0 && from < static_cast<int64_t>(frames) ? mix[channel][static_cast<size_t>(from)] * 0.5f : 0.0f;
            }
        }
        SpatialRenderer renderer(map, rate, 1024);
        renderAll(renderer, playing);
        CHECK(renderer.alignment().matches());
        CHECK(std::fabs(renderer.alignment().shift() + delay / 1024.0) < 0.4);
    }
    return true;
}

/** 正好错开 8 格也要认得：那是能找到的最边上，没有左右邻居可以比 */
bool testFindsTheFarthestShift() {
    Random random(21);
    const auto map = decode(randomScene(random, 400));
    for (const int lag : {-8, -7, 7, 8}) {
        SpatialAlignment alignment;
        for (int frame = 20; frame < 400; ++frame) {
            alignment.add(*map, frame, map->loudness(frame + lag));
        }
        CHECK(alignment.matches());
        CHECK(std::fabs(alignment.shift() - lag) < 0.5);
    }
    return true;
}

/** 存得下的一定读得回来，太长的当场就说不行 */
bool testLengthLimitIsShared() {
    Scene scene;
    for (const int cells : {kMaxCells, kMaxCells + 1}) {
        scene.middle.assign(static_cast<size_t>(cells), {});
        scene.around.assign(static_cast<size_t>(cells), {});
        scene.behind.assign(static_cast<size_t>(cells), {});
        scene.loud.assign(static_cast<size_t>(cells) * kFramesPerCell, 0);
        const auto data = scene.encode();
        CHECK(data.empty() == (cells > kMaxCells));
        CHECK(data.empty() || SpatialMap::decode(data.data(), data.size()) != nullptr);
    }
    // 六个小时放得下
    CHECK(6.0 * 3600.0 / SpatialSong::kCellSeconds < kMaxCells);
    return true;
}

bool testAnotherRecordingPlaysUntouched() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 12);
    const Stereo voice = middleVoice(frames, rate);
    const auto map = mapOf(add(voice, wideBacking(frames, rate)), kHalfVoice);
    const Stereo other = add(middleVoice(frames, rate, 500.0), wideBacking(frames, rate, 991));
    for (const Room room : {Room::kFromSystem, Room::kOwn}) {
        SpatialRenderer renderer(map, rate, 1024, room);
        Taste spread;
        spread.way = Taste::Way::kPlain;
        SpatialRenderer never(map, rate, 1024, room);
        never.season(spread);
        // 和选了原样铺开时一样
        const auto strayed = [&](const std::vector<float>& out, const std::vector<float>& plain, double seconds) {
            double changed = 0.0;
            for (size_t i = static_cast<size_t>(seconds * rate) * static_cast<size_t>(renderer.channels()); i < out.size(); ++i) {
                changed = std::max(changed, std::fabs(static_cast<double>(out[i]) - plain[i]));
            }
            return changed;
        };
        CHECK(strayed(renderAll(renderer, other), renderAll(never, other), 8.0) < 0.01);
        CHECK(!renderer.alignment().matches());
        // 重新开始以后仍然记得对不上
        renderer.start(0.0);
        never.start(0.0);
        CHECK(strayed(renderAll(renderer, other), renderAll(never, other), 0.0) < 0.01);
    }
    return true;
}

bool testAnotherRecordingIsGivenUpAfterAWhile() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 20);
    const Stereo voice = middleVoice(frames, rate);
    const Stereo mix = add(voice, wideBacking(frames, rate));
    const auto map = mapOf(mix, kHalfVoice);
    const Stereo other = add(middleVoice(frames, rate, 500.0), wideBacking(frames, rate, 991));
    SpatialRenderer renderer(map, rate, 1024);
    const auto feed = [&](const Stereo& song, double from, double to) {
        std::vector<float> sink(1024 * SpatialRenderer::kEars);
        for (auto at = static_cast<size_t>(from * rate); at + 1024 <= static_cast<size_t>(to * rate); at += 1024) {
            for (int done = 0; done < 1024;) {
                done += renderer.push(song[0].data() + at + done, song[1].data() + at + done, 1024 - done);
                while (renderer.pull(sink.data(), 1024) > 0) {
                }
            }
        }
    };
    renderer.start(0.0);
    feed(other, 0.0, 8.0);
    CHECK(renderer.fits());
    feed(other, 8.0, 19.0);
    CHECK(!renderer.fits());

    SpatialRenderer right(map, rate, 1024);
    renderAll(right, mix);
    CHECK(right.fits());
    return true;
}

bool testStartsInTheMiddle() {
    const double rate = 48000.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const auto analysed = static_cast<size_t>(44100.0 * 6);
    const auto map = mapOf(middleVoice(analysed, 44100.0), kOnlyVoice);
    const Stereo mix = middleVoice(frames, rate);
    SpatialRenderer whole(map, rate, 1024);
    const auto all = renderAll(whole, mix);
    const auto from = static_cast<size_t>(rate * 3.21);
    const Stereo rest{std::vector<float>(mix[0].begin() + static_cast<ptrdiff_t>(from), mix[0].end()),
                      std::vector<float>(mix[1].begin() + static_cast<ptrdiff_t>(from), mix[1].end())};
    SpatialRenderer part(map, rate, 1024);
    part.start(3.21);
    const auto tail = renderAll(part, rest);
    CHECK(tail.size() == rest[0].size() * 2);
    double error = 0.0;
    double total = 0.0;
    for (size_t i = 9600; i < rest[0].size(); ++i) {
        const double difference = tail[i * 2] - all[(from + i) * 2];
        error += difference * difference;
        total += static_cast<double>(all[(from + i) * 2]) * all[(from + i) * 2];
    }
    CHECK(error < 0.01 * total);
    return true;
}

bool testRenderingDoesNotAllocate() {
    const double rate = 48000.0;
    const Stereo in = wideBacking(static_cast<size_t>(rate * 2), rate);
    Random random(9);
    Scene scene = randomScene(random, 60);
    scene.recipe = {};
    const auto map = decode(scene);
    SpatialRenderer renderer(rate, 1024, Room::kOwn);
    std::vector<float> out(1024 * SpatialRenderer::kEars);
    const long before = allocations.load();
    renderer.start(0.0);
    for (size_t at = 0; at + 1024 <= in[0].size(); at += 1024) {
        if (at == 10 * 1024) {
            renderer.place(map);
        }
        renderer.push(&in[0][at], &in[1][at], 1024);
        renderer.pull(out.data(), 1024);
        Taste taste;
        taste.behind = static_cast<float>(at % 3);
        taste.voice = static_cast<float>(at % 5);
        taste.head = 0.9f + 0.1f * static_cast<float>(at % 3);
        taste.ear = 0.9f + 0.1f * static_cast<float>(at % 3);
        renderer.season(taste);
    }
    renderer.start(1.0);
    renderer.finish();
    CHECK(allocations.load() == before);
    return true;
}

} // namespace

/** 不内联，不然编译器看到 new 和 free 直接配对，会以为用错了 */
#if defined(_MSC_VER)
#define NEVER_INLINE __declspec(noinline)
#else
#define NEVER_INLINE __attribute__((noinline))
#endif

/** 系统实际给了多少字节 */
std::size_t sizeOf(void* memory) {
#if defined(_MSC_VER)
    return _msize(memory);
#elif defined(__APPLE__)
    return malloc_size(memory);
#else
    return malloc_usable_size(memory);
#endif
}

NEVER_INLINE void* operator new(std::size_t size) {
    ++allocations;
    if (allocationsLeft.load() >= 0 && std::this_thread::get_id() != kMain && allocationsLeft.fetch_sub(1) <= 0) {
        allocationsLeft = 0;
        throw std::bad_alloc();
    }
    void* memory = std::malloc(size == 0 ? 1 : size);
    if (memory == nullptr) {
        throw std::bad_alloc();
    }
    const long now = heldBytes += static_cast<long>(sizeOf(memory));
    for (long seen = peakBytes.load(); now > seen && !peakBytes.compare_exchange_weak(seen, now);) {
    }
    return memory;
}

NEVER_INLINE void operator delete(void* memory) noexcept {
    if (memory != nullptr) {
        heldBytes -= static_cast<long>(sizeOf(memory));
        std::free(memory);
    }
}
NEVER_INLINE void operator delete(void* memory, std::size_t) noexcept { operator delete(memory); }

/** 给两个数 i n 就只跑 n 份里的第 i 份，几份可以同时跑 */
int main(int argc, char** argv) {
    const int part = argc > 2 ? std::atoi(argv[1]) : 0;
    const int parts = argc > 2 ? std::max(1, std::atoi(argv[2])) : 1;
    const std::vector<std::pair<const char*, std::function<bool()>>> tests{
        {"coder round trip", testCoderRoundTrip},
        {"map round trip", testMapRoundTrip},
        {"damaged map is refused", testDamagedMapIsRefused},
        {"wrong length is refused", testWrongLengthIsRefused},
        {"bass stays in front", testBassStaysInFront},
        {"sound keeps its timing", testSoundKeepsItsTiming},
        {"latency is enough", testLatencyIsEnough},
        {"voice goes to the centre and backing around", testVoiceGoesToTheCentreAndBackingAround},
        {"voice reaches the ears as recorded", testVoiceReachesTheEarsAsRecorded},
        {"sounds reach the ears like real speakers", testSoundsReachTheEarsLikeRealSpeakers},
        {"directions sound different but even", testDirectionsSoundDifferentButEven},
        {"voice and backing are balanced", testVoiceAndBackingAreBalanced},
        {"balance keeps the loudness", testBalanceKeepsTheLoudness},
        {"balance is the same all song long", testBalanceIsTheSameAllSongLong},
        {"odd tone is pulled back", testOddToneIsPulledBack},
        {"measured ears are checked", testMeasuredEarsAreChecked},
        {"measured ears shape the voice", testMeasuredEarsShapeTheVoice},
        {"tuning by ear adds up", testTuningByEarAddsUp},
        {"tuning by ear leaves room", testTuningByEarLeavesRoom},
        {"measured ears are for the system", testMeasuredEarsAreForTheSystem},
        {"wide songs are left as they are", testWideSongsAreLeftAsTheyAre},
        {"the way can be chosen while playing", testTheWayCanBeChosenWhilePlaying},
        {"faint backing is not blown up", testFaintBackingIsNotBlownUp},
        {"map can arrive while playing", testMapCanArriveWhilePlaying},
        {"less goes behind while someone sings", testLessGoesBehindWhileSomeoneSings},
        {"centred leads stay in front", testCentredLeadsStayInFront},
        {"narrow instruments are spread", testNarrowInstrumentsAreSpread},
        {"sliders work in wide songs", testSlidersWorkInWideSongs},
        {"everyone can season to taste", testEveryoneCanSeasonToTaste},
        {"each sound has its own strength", testEachSoundHasItsOwnStrength},
        {"plain spread keeps the recording", testPlainSpreadKeepsTheRecording},
        {"every place is as loud as before", testEveryPlaceIsAsLoudAsBefore},
        {"every sound has a bit of room", testEverySoundHasABitOfRoom},
        {"a closed room keeps nothing", testAClosedRoomKeepsNothing},
        {"mixed sounds do not cancel", testMixedSoundsDoNotCancel},
        {"room can be left to the system", testRoomCanBeLeftToTheSystem},
        {"nothing is lost when the output waits", testNothingIsLostWhenTheOutputWaits},
        {"analysis does not depend on the rate", testAnalysisDoesNotDependOnTheRate},
        {"every length ends", testEveryLengthEnds},
        {"every rate looks at the same moment", testEveryRateLooksAtTheSameMoment},
        {"weight file is checked", testWeightFileIsChecked},
        {"network splits into shares", testNetworkSplitsIntoShares},
        {"analysis in pieces is the same", testAnalysisInPiecesIsTheSame},
        {"settled cells never change", testSettledCellsNeverChange},
        {"long songs need no more memory", testLongSongsNeedNoMoreMemory},
        {"running out of memory is reported", testRunningOutOfMemoryIsReported},
        {"broken samples act like silence", testBrokenSamplesActLikeSilence},
        {"odd inputs stay harmless", testOddInputsStayHarmless},
        {"loud song never clips", testLoudSongNeverClips},
        {"loud song keeps room", testLoudSongKeepsRoom},
        {"more of one sound hardly lowers the rest", testMoreOfOneSoundHardlyLowersTheRest},
        {"rises add up", testRisesAddUp},
        {"limiter keeps its pace", testLimiterKeepsItsPace},
        {"limiter stays steady in loud songs", testLimiterStaysSteadyInLoudSongs},
        {"own rendering is as loud as the song", testOwnRenderingIsAsLoudAsTheSong},
        {"head size moves only the sides", testHeadSizeMovesOnlyTheSides},
        {"head and ears can change while playing", testHeadAndEarsCanChangeWhilePlaying},
        {"ear shape colours only the sides", testEarShapeColoursOnlyTheSides},
        {"takes differ only in place and room", testTakesDifferOnlyInPlaceAndRoom},
        {"quiet takes are equally loud", testQuietTakesAreEquallyLoud},
        {"takes of every rate line up", testTakesOfEveryRateLineUp},
        {"tasted excerpts can be left to the system", testTastedExcerptsCanBeLeftToTheSystem},
        {"difference is what ears hear", testDifferenceIsWhatEarsHear},
        {"a trial is only given when it can be heard", testATrialIsOnlyGivenWhenItCanBeHeard},
        {"the liveliest part is chosen", testTheLiveliestPartIsChosen},
        {"loudness follows the standard", testLoudnessFollowsTheStandard},
        {"takes are written as wav", testTakesAreWrittenAsWav},
        {"samples are even and seamless", testSamplesAreEvenAndSeamless},
        {"each sample shows its topic", testEachSampleShowsItsTopic},
        {"samples are always placed", testSamplesAreAlwaysPlaced},
        {"tasted excerpts differ only in taste", testTastedExcerptsDifferOnlyInTaste},
        {"lift stays calm", testLiftStaysCalm},
        {"finds the time shift", testFindsTheTimeShift},
        {"finds the farthest shift", testFindsTheFarthestShift},
        {"length limit is shared", testLengthLimitIsShared},
        {"another recording plays untouched", testAnotherRecordingPlaysUntouched},
        {"another recording is given up after a while", testAnotherRecordingIsGivenUpAfterAWhile},
        {"starts in the middle", testStartsInTheMiddle},
        {"rendering does not allocate", testRenderingDoesNotAllocate},
    };
    int failed = 0;
    int number = 0;
    for (const auto& [name, test] : tests) {
        if (number++ % parts != part) {
            continue;
        }
        const bool passed = test();
        std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
        failed += passed ? 0 : 1;
    }
    return failed == 0 ? 0 : 1;
}
