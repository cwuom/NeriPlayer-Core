#include "spatial/neri_spatial_analyzer.h"
#include "spatial/neri_spatial_renderer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <utility>
#include <vector>

using namespace neri::spatial;

namespace {

std::atomic<long> allocations{0};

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

std::vector<uint8_t> analyze(SpatialAnalyzer& analyzer, const Stereo& mix, const Stereo& voice, int step = 5000) {
    const int frames = static_cast<int>(mix[0].size());
    for (int at = 0; at < frames; at += step) {
        analyzer.push(&mix[0][at], &mix[1][at], &voice[0][at], &voice[1][at], std::min(step, frames - at));
    }
    return analyzer.finish();
}

std::shared_ptr<const SpatialMap> mapOf(const Stereo& mix, const Stereo& voice, double rate = 44100.0) {
    SpatialAnalyzer analyzer(rate);
    const auto data = analyze(analyzer, mix, voice);
    return SpatialMap::decode(data.data(), data.size());
}

std::vector<float> renderAll(SpatialRenderer& renderer, const Stereo& in, uint32_t seed = 3) {
    Random random(seed);
    const int frames = static_cast<int>(in[0].size());
    std::vector<float> out(static_cast<size_t>(frames) * SpatialRenderer::kChannels);
    int got = 0;
    for (int at = 0; at < frames;) {
        at += renderer.push(&in[0][at], &in[1][at], std::min<int>(1 + static_cast<int>(random.next() % 1024u), frames - at));
        got += renderer.pull(&out[static_cast<size_t>(got) * SpatialRenderer::kChannels], 1 + static_cast<int>(random.next() % 1500u));
    }
    renderer.finish();
    got += renderer.pull(&out[static_cast<size_t>(got) * SpatialRenderer::kChannels], frames - got);
    out.resize(static_cast<size_t>(got + renderer.available()) * SpatialRenderer::kChannels);
    return out;
}

double power(const std::vector<float>& six, int channel, size_t from = 0) {
    double sum = 0.0;
    for (size_t i = from * 6 + static_cast<size_t>(channel); i < six.size(); i += 6) {
        sum += static_cast<double>(six[i]) * six[i];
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

MapFrame randomFrame(Random& random) {
    MapFrame frame;
    for (auto& value : frame.centre) {
        value = static_cast<uint8_t>(random.next() % kGainLevels);
    }
    for (int part = 0; part < 2; ++part) {
        for (auto& value : frame.side[part]) {
            value = static_cast<uint8_t>(random.next() % kGainLevels);
        }
        for (auto& value : frame.tone[part]) {
            value = static_cast<uint8_t>(random.next() % kToneLevels);
        }
    }
    frame.loud = static_cast<uint8_t>(random.next() % 32u);
    return frame;
}

bool testMapRoundTrip() {
    Random random(2);
    std::vector<MapFrame> frames(301);
    MapWriter writer;
    for (auto& frame : frames) {
        frame = randomFrame(random);
        writer.add(frame);
    }
    const auto data = writer.finish();
    const auto map = SpatialMap::decode(data.data(), data.size());
    CHECK(map != nullptr);
    CHECK(map->frames() == 301);
    CHECK(map->halves() == 151);
    for (int at = 0; at < map->frames(); ++at) {
        CHECK(std::equal(frames[at].centre.begin(), frames[at].centre.end(), map->centre(at)));
        CHECK(map->loudness(at) == static_cast<float>(frames[at].loud) * kLoudStep + kLoudFloor);
        const MapFrame& even = frames[at / 2 * 2];
        for (int part = 0; part < 2; ++part) {
            CHECK(std::equal(even.side[part].begin(), even.side[part].end(), map->side(at / 2, part)));
            CHECK(std::equal(even.tone[part].begin(), even.tone[part].end(), map->tone(at / 2, part)));
        }
    }
    return true;
}

bool testDamagedMapIsRefused() {
    Random random(3);
    MapWriter writer;
    for (int i = 0; i < 40; ++i) {
        writer.add(randomFrame(random));
    }
    const auto good = writer.finish();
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
        MapWriter writer;
        for (int i = 0; i < 2000; ++i) {
            writer.add(quiet ? MapFrame{} : randomFrame(random));
        }
        const auto good = writer.finish();
        CHECK(SpatialMap::decode(good.data(), good.size()) != nullptr);
        for (uint32_t frames = 1; frames < 4096; frames += frames < 1990 || frames > 2010 ? 13 : 1) {
            auto bad = good;
            bad[8] = static_cast<uint8_t>(frames);
            bad[9] = static_cast<uint8_t>(frames >> 8);
            const bool accepted = SpatialMap::decode(bad.data(), bad.size()) != nullptr;
            CHECK(frames == 2000 ? accepted : !accepted || (quiet && (frames == 1999 || frames == 2001)));
        }
    }
    return true;
}

/** 分析时认定低音不分出去，音色也是照这个补的，放的时候也不能分 */
bool testBassStaysInFront() {
    const double rate = 48000.0;
    MapWriter writer;
    MapFrame frame;
    for (int part = 0; part < 2; ++part) {
        frame.tone[part].fill(kToneZero);
        frame.side[part].fill(kGainLevels - 1);
    }
    frame.centre.fill((kGainLevels - 1) / 2);
    for (int i = 0; i < 100; ++i) {
        writer.add(frame);
    }
    const auto data = writer.finish();
    const auto map = SpatialMap::decode(data.data(), data.size());
    const auto heard = [&](double hz) {
        Stereo in = silence(static_cast<size_t>(rate * 2));
        for (size_t i = 0; i < in[0].size(); ++i) {
            in[0][i] = static_cast<float>(0.3 * std::sin(2.0 * kPi * hz * static_cast<double>(i) / rate));
        }
        SpatialRenderer renderer(map, rate, 1024);
        const auto out = renderAll(renderer, in);
        const size_t from = 9600;
        return (power(out, 2, from) + power(out, 4, from) + power(out, 5, from)) / power(out, 0, from);
    };
    for (const double hz : {40.0, 100.0, 150.0}) {
        CHECK(heard(hz) < 1e-4);
    }
    CHECK(heard(300.0) > 0.1);
    return true;
}

/** 全部留在前方、不补音色的摆法 */
std::shared_ptr<const SpatialMap> flatMap(int frames) {
    MapWriter writer;
    MapFrame frame;
    frame.tone[0].fill(kToneZero);
    frame.tone[1].fill(kToneZero);
    for (int i = 0; i < frames; ++i) {
        writer.add(frame);
    }
    const auto data = writer.finish();
    return SpatialMap::decode(data.data(), data.size());
}

bool testUntouchedSoundKeepsItsTiming() {
    const auto map = flatMap(200);
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        const auto frames = static_cast<size_t>(rate * 1.3) + 17;
        const Stereo in = add(middleVoice(frames, rate), wideBacking(frames, rate));
        SpatialRenderer renderer(map, rate, 1024);
        CHECK(renderer.valid());
        const auto out = renderAll(renderer, in);
        CHECK(out.size() == frames * 6);
        for (size_t i = 0; i < frames; ++i) {
            CHECK(std::fabs(out[i * 6] - in[0][i] * SpatialRenderer::kHeadroom) < 2e-4f);
            CHECK(std::fabs(out[i * 6 + 1] - in[1][i] * SpatialRenderer::kHeadroom) < 2e-4f);
            CHECK(std::fabs(out[i * 6 + 2]) + std::fabs(out[i * 6 + 3]) + std::fabs(out[i * 6 + 4]) + std::fabs(out[i * 6 + 5]) < 2e-4f);
        }
    }
    return true;
}

bool testLatencyIsEnough() {
    for (const double rate : {44100.0, 48000.0}) {
        SpatialRenderer renderer(flatMap(100), rate, 1024);
        const Stereo in = wideBacking(static_cast<size_t>(rate), rate);
        int fed = 0;
        while (fed < renderer.latency()) {
            fed += renderer.push(&in[0][fed], &in[1][fed], std::min(1024, renderer.latency() - fed));
        }
        std::vector<float> out(1024 * 6);
        for (const int want : {1, 480, 1024, 7, 960, 333}) {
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
    const auto map = mapOf(voice, voice);
    CHECK(map != nullptr);
    SpatialRenderer renderer(map, 44100.0, 512);
    int taken = 0;
    for (int part = -1; part != 0; taken += std::max(0, part)) {
        part = renderer.push(&voice[0][static_cast<size_t>(taken)], &voice[1][static_cast<size_t>(taken)], 512);
    }
    CHECK(taken > renderer.latency());
    renderer.finish();
    CHECK(renderer.available() == taken);
    std::vector<float> out(static_cast<size_t>(taken) * SpatialRenderer::kChannels);
    CHECK(renderer.pull(out.data(), taken) == taken);
    // 环形队列要是被写过头，前面的声音会被后面的盖掉
    SpatialRenderer steady(map, 44100.0, 512);
    std::vector<float> expected;
    std::vector<float> block(512 * SpatialRenderer::kChannels);
    const auto drain = [&] {
        for (int got = renderer.kChannels; got > 0;) {
            got = steady.pull(block.data(), 512);
            expected.insert(expected.end(), block.begin(), block.begin() + got * SpatialRenderer::kChannels);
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

bool testVoiceGoesToTheCentreAndBackingAround() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 6);
    const Stereo voice = middleVoice(frames, rate);
    const Stereo backing = wideBacking(frames, rate);
    const Stereo mix = add(voice, backing);
    SpatialAnalyzer analyzer(rate);
    const auto data = analyze(analyzer, mix, voice);
    CHECK(analyzer.quality().keepsTheSong());
    const auto map = SpatialMap::decode(data.data(), data.size());
    CHECK(map != nullptr);
    CHECK(std::fabs(map->seconds() - 6.0) < 0.1);
    SpatialRenderer renderer(map, rate, 1024);
    const auto out = renderAll(renderer, mix);
    // 中置里主要是人声，环绕里有伴奏，低音声道是空的
    CHECK(power(out, 2) > 0.5 * 2.0 * power(voice[0]) * SpatialRenderer::kHeadroom * SpatialRenderer::kHeadroom);
    CHECK(power(out, 4) > 0.02 * power(backing[0]));
    CHECK(power(out, 5) > 0.02 * power(backing[1]));
    CHECK(power(out, 3) == 0.0);
    // 只有人声时，前方和环绕几乎听不到
    SpatialRenderer alone(mapOf(voice, voice), rate, 1024);
    const auto only = renderAll(alone, voice);
    CHECK(power(only, 0) + power(only, 1) + power(only, 4) + power(only, 5) < 0.1 * power(only, 2));
    return true;
}

bool testAnalysisDoesNotDependOnTheRate() {
    std::array<std::shared_ptr<const SpatialMap>, 2> maps;
    const std::array<double, 2> rates{44100.0, 48000.0};
    for (size_t i = 0; i < rates.size(); ++i) {
        const auto frames = static_cast<size_t>(rates[i] * 20);
        const Stereo voice = middleVoice(frames, rates[i]);
        maps[i] = mapOf(voice, voice, rates[i]);
        CHECK(maps[i] != nullptr);
    }
    CHECK(std::abs(maps[0]->frames() - maps[1]->frames()) <= 1);
    int apart = 0;
    const int frames = std::min(maps[0]->frames(), maps[1]->frames());
    for (int at = 0; at < frames; ++at) {
        apart += std::fabs(maps[0]->loudness(at) - maps[1]->loudness(at)) > kLoudStep ? 1 : 0;
    }
    // 间隔要是按整数个采样累加，20 秒后会差出 4 格
    CHECK(apart < frames / 50);
    CHECK(!SpatialAnalyzer(0.0).valid());
    return true;
}

bool testOddInputsStayHarmless() {
    const Stereo nothing = silence(30000);
    SpatialAnalyzer quiet(44100.0);
    const auto data = analyze(quiet, nothing, nothing);
    CHECK(quiet.quality().keepsTheSong());
    const auto map = SpatialMap::decode(data.data(), data.size());
    CHECK(map != nullptr);
    SpatialRenderer renderer(map, 44100.0, 1024);
    for (const float value : renderAll(renderer, nothing)) {
        CHECK(value == 0.0f);
    }
    SpatialAnalyzer empty(44100.0);
    CHECK(empty.finish().empty());
    SpatialAnalyzer tiny(44100.0);
    const Stereo few = wideBacking(10, 44100.0);
    const auto little = analyze(tiny, few, few);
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
    SpatialRenderer renderer(mapOf(voice, voice), rate, 1024);
    const auto out = renderAll(renderer, voice);
    float peak = 0.0f;
    for (const float value : out) {
        peak = std::max(peak, std::fabs(value));
    }
    CHECK(renderer.lowestGain() < 1.0f);
    CHECK(peak <= SpatialLimiter::kCeiling + 0.02f);
    CHECK(peak > 0.7f);
    return true;
}

bool testFindsTheTimeShift() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 12);
    const Stereo voice = middleVoice(frames, rate);
    const Stereo mix = add(voice, wideBacking(frames, rate));
    const auto map = mapOf(mix, voice);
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

bool testAnotherRecordingPlaysUntouched() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 12);
    const Stereo voice = middleVoice(frames, rate);
    const auto map = mapOf(add(voice, wideBacking(frames, rate)), voice);
    const Stereo other = add(middleVoice(frames, rate, 500.0), wideBacking(frames, rate, 991));
    SpatialRenderer renderer(map, rate, 1024);
    const auto out = renderAll(renderer, other);
    CHECK(!renderer.alignment().matches());
    const size_t late = static_cast<size_t>(rate * 8);
    CHECK(power(out, 2, late) + power(out, 4, late) + power(out, 5, late) < 1e-6 * power(out, 0, late));
    // 重新开始以后仍然记得对不上
    renderer.start(0.0);
    const auto again = renderAll(renderer, other);
    CHECK(power(again, 2) < 1e-6 * power(again, 0));
    return true;
}

bool testAnotherRecordingIsGivenUpAfterAWhile() {
    const double rate = 44100.0;
    const auto frames = static_cast<size_t>(rate * 20);
    const Stereo voice = middleVoice(frames, rate);
    const Stereo mix = add(voice, wideBacking(frames, rate));
    const auto map = mapOf(mix, voice);
    const Stereo other = add(middleVoice(frames, rate, 500.0), wideBacking(frames, rate, 991));
    SpatialRenderer renderer(map, rate, 1024);
    const auto feed = [&](const Stereo& song, double from, double to) {
        std::vector<float> sink(1024 * SpatialRenderer::kChannels);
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
    const auto map = mapOf(middleVoice(analysed, 44100.0), middleVoice(analysed, 44100.0));
    const Stereo mix = middleVoice(frames, rate);
    SpatialRenderer whole(map, rate, 1024);
    const auto all = renderAll(whole, mix);
    const auto from = static_cast<size_t>(rate * 3.21);
    const Stereo rest{std::vector<float>(mix[0].begin() + static_cast<ptrdiff_t>(from), mix[0].end()),
                      std::vector<float>(mix[1].begin() + static_cast<ptrdiff_t>(from), mix[1].end())};
    SpatialRenderer part(map, rate, 1024);
    part.start(3.21);
    const auto tail = renderAll(part, rest);
    CHECK(tail.size() == rest[0].size() * 6);
    double error = 0.0;
    double total = 0.0;
    for (size_t i = 9600; i < rest[0].size(); ++i) {
        const double difference = tail[i * 6 + 2] - all[(from + i) * 6 + 2];
        error += difference * difference;
        total += static_cast<double>(all[(from + i) * 6 + 2]) * all[(from + i) * 6 + 2];
    }
    CHECK(error < 0.01 * total);
    return true;
}

bool testRenderingDoesNotAllocate() {
    const double rate = 48000.0;
    const Stereo in = wideBacking(static_cast<size_t>(rate * 2), rate);
    SpatialRenderer renderer(flatMap(100), rate, 1024);
    std::vector<float> out(1024 * 6);
    const long before = allocations.load();
    renderer.start(0.0);
    for (size_t at = 0; at + 1024 <= in[0].size(); at += 1024) {
        renderer.push(&in[0][at], &in[1][at], 1024);
        renderer.pull(out.data(), 1024);
    }
    renderer.start(1.0);
    renderer.finish();
    CHECK(allocations.load() == before);
    return true;
}

} // namespace

void* operator new(std::size_t size) {
    ++allocations;
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    throw std::bad_alloc();
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

int main() {
    const std::vector<std::pair<const char*, std::function<bool()>>> tests{
        {"coder round trip", testCoderRoundTrip},
        {"map round trip", testMapRoundTrip},
        {"damaged map is refused", testDamagedMapIsRefused},
        {"wrong length is refused", testWrongLengthIsRefused},
        {"bass stays in front", testBassStaysInFront},
        {"untouched sound keeps its timing", testUntouchedSoundKeepsItsTiming},
        {"latency is enough", testLatencyIsEnough},
        {"voice goes to the centre and backing around", testVoiceGoesToTheCentreAndBackingAround},
        {"nothing is lost when the output waits", testNothingIsLostWhenTheOutputWaits},
        {"analysis does not depend on the rate", testAnalysisDoesNotDependOnTheRate},
        {"odd inputs stay harmless", testOddInputsStayHarmless},
        {"loud song never clips", testLoudSongNeverClips},
        {"finds the time shift", testFindsTheTimeShift},
        {"another recording plays untouched", testAnotherRecordingPlaysUntouched},
        {"another recording is given up after a while", testAnotherRecordingIsGivenUpAfterAWhile},
        {"starts in the middle", testStartsInTheMiddle},
        {"rendering does not allocate", testRenderingDoesNotAllocate},
    };
    int failed = 0;
    for (const auto& [name, test] : tests) {
        const bool passed = test();
        std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
        failed += passed ? 0 : 1;
    }
    return failed == 0 ? 0 : 1;
}
