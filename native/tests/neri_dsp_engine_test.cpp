#include "dsp/neri_dsp_engine.h"
#include "dsp/neri_dsp_engine_handles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

using namespace neri::dsp;

namespace {

constexpr int kSampleRate = 48000;

#define CHECK(condition)                                                                  \
    do {                                                                                  \
        if (!(condition)) {                                                               \
            std::fprintf(stderr, "%s:%d CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
            return false;                                                                 \
        }                                                                                 \
    } while (0)

using Params = std::array<float, kParamCount>;

Params neutralParams() {
    Params p{};
    p[kMasterEnabled] = 1.0f;
    p[kQualityMode] = 1.0f;
    p[kLimiterCeilingDb] = -1.0f;
    p[kLimiterReleaseMs] = 80.0f;
    for (int band = 0; band < kParametricBandCount; ++band) {
        const int base = kParametricBand0 + band * kParametricBandStride;
        p[base + kBandFrequencyHz] = 1000.0f;
        p[base + kBandQ] = 0.707f;
    }
    p[kBassFrequencyHz] = 100.0f;
    p[kTrebleFrequencyHz] = 8000.0f;
    p[kVirtualBassFrequencyHz] = 100.0f;
    p[kExciterFrequencyHz] = 5000.0f;
    p[kStereoWidth] = 1.0f;
    p[kReverbRoomSize] = 0.5f;
    p[kReverbDamping] = 0.5f;
    p[kCompressorThresholdDb] = -18.0f;
    p[kCompressorRatio] = 2.0f;
    p[kCompressorAttackMs] = 10.0f;
    p[kCompressorReleaseMs] = 150.0f;
    p[kCompressorKneeDb] = 6.0f;
    p[kSpeakerHighPassHz] = 150.0f;
    return p;
}

std::vector<float> stereoSine(float frequencyHz, float amplitude, int frames) {
    std::vector<float> samples(static_cast<size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        const float value = amplitude * static_cast<float>(std::sin(2.0 * kPi * frequencyHz * i / kSampleRate));
        samples[static_cast<size_t>(i) * 2] = value;
        samples[static_cast<size_t>(i) * 2 + 1] = value;
    }
    return samples;
}

std::vector<float> processFloat(Engine& engine, const std::vector<float>& input) {
    std::vector<float> output(input.size());
    const size_t bytes = input.size() * sizeof(float);
    engine.process(
        reinterpret_cast<const uint8_t*>(input.data()),
        reinterpret_cast<uint8_t*>(output.data()),
        bytes
    );
    return output;
}

double rms(const std::vector<float>& samples, size_t startSample) {
    double sum = 0.0;
    size_t count = 0;
    for (size_t i = startSample; i < samples.size(); ++i) {
        sum += static_cast<double>(samples[i]) * samples[i];
        ++count;
    }
    return count == 0 ? 0.0 : std::sqrt(sum / static_cast<double>(count));
}

float peak(const std::vector<float>& samples, size_t startSample) {
    float value = 0.0f;
    for (size_t i = startSample; i < samples.size(); ++i) {
        value = std::max(value, std::fabs(samples[i]));
    }
    return value;
}

// 单频点幅度，只看左声道的稳态段
double toneAmplitude(const std::vector<float>& samples, double frequencyHz, int startFrame,
                     int sampleRate = kSampleRate, int channels = 2) {
    double real = 0.0;
    double imag = 0.0;
    int count = 0;
    const auto stride = static_cast<size_t>(channels);
    for (size_t i = static_cast<size_t>(startFrame) * stride; i < samples.size(); i += stride) {
        const double phase = 2.0 * kPi * frequencyHz * static_cast<double>(i / stride) / sampleRate;
        real += samples[i] * std::cos(phase);
        imag += samples[i] * std::sin(phase);
        ++count;
    }
    return count == 0 ? 0.0 : 2.0 * std::sqrt(real * real + imag * imag) / count;
}

std::vector<float> mixedStereo(const std::vector<std::pair<float, float>>& tones, int frames) {
    std::vector<float> samples(static_cast<size_t>(frames) * 2, 0.0f);
    for (const auto& [frequencyHz, amplitude] : tones) {
        const auto tone = stereoSine(frequencyHz, amplitude, frames);
        for (size_t i = 0; i < samples.size(); ++i) {
            samples[i] += tone[i];
        }
    }
    return samples;
}

bool configured(Engine& engine, const Params& params, int channels = 2, int encoding = kEncodingPcmFloat) {
    CHECK(engine.setParams(params.data(), kParamCount));
    CHECK(engine.configure(kSampleRate, channels, encoding));
    return true;
}

bool testDisabledEngineIsBitExactPassthrough() {
    Params params = neutralParams();
    params[kMasterEnabled] = 0.0f;
    params[kGraphicEqEnabled] = 1.0f;
    params[kGraphicEqGain0 + 5] = 9.0f;
    Engine engine;
    CHECK(configured(engine, params, 2, kEncodingPcm16));
    std::vector<int16_t> input(4096);
    for (size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<int16_t>((static_cast<int>(i) * 7919) % 65536 - 32768);
    }
    std::vector<int16_t> output(input.size());
    const int status = engine.process(
        reinterpret_cast<const uint8_t*>(input.data()),
        reinterpret_cast<uint8_t*>(output.data()),
        input.size() * sizeof(int16_t)
    );
    CHECK((status & Engine::kStatusIdle) != 0);
    CHECK(std::memcmp(input.data(), output.data(), input.size() * sizeof(int16_t)) == 0);
    return true;
}

bool testNeutralEnabledChainIsTransparentForFloat() {
    Engine engine;
    CHECK(configured(engine, neutralParams()));
    const auto input = stereoSine(440.0f, 0.5f, 8192);
    const auto output = processFloat(engine, input);
    for (size_t i = 0; i < input.size(); ++i) {
        CHECK(std::fabs(input[i] - output[i]) < 1.0e-6f);
    }
    return true;
}

bool testGraphicBandBoostMatchesRequestedGain() {
    Params params = neutralParams();
    params[kGraphicEqEnabled] = 1.0f;
    params[kGraphicEqGain0 + 5] = 6.0f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto input = stereoSine(1000.0f, 0.05f, kSampleRate);
    const auto output = processFloat(engine, input);
    const double gainDb = 20.0 * std::log10(rms(output, kSampleRate / 2) / rms(input, kSampleRate / 2));
    CHECK(std::fabs(gainDb - 6.0) < 0.6);
    return true;
}

bool testPartialBlockRecoveryKeepsPreparedFilters() {
    Params params = neutralParams();
    params[kGraphicEqEnabled] = 1.0f;
    params[kGraphicEqGain0 + 5] = 12.0f;
    params[kLimiterEnabled] = 1.0f;
    params[kOutputGainDb] = 6.0f;
    Engine engine;
    Engine fresh;
    CHECK(configured(engine, params));
    CHECK(configured(fresh, params));
    const std::vector<float> overload(8, std::numeric_limits<float>::max());
    const auto recovered = processFloat(engine, overload);
    CHECK(engine.takeStats().recoveries == 1);
    for (const float sample : recovered) CHECK(std::isfinite(sample));
    const auto input = stereoSine(1000.0f, 0.05f, 24);
    const auto expected = processFloat(fresh, input);
    CHECK(rms(expected, 8) > rms(input, 8) * 1.1);
    CHECK(processFloat(engine, input) == expected);
    return true;
}

bool testFilterTypeChangeWaitsForTheNextBlock() {
    for (const int block : {32, 64}) {
        Params params = neutralParams();
        params[kQualityMode] = block == 32 ? 2.0f : 1.0f;
        params[kParametricEqEnabled] = 1.0f;
        params[kParametricBand0 + kBandEnabled] = 1.0f;
        params[kParametricBand0 + kBandGainDb] = -12.0f;
        Engine early;
        Engine boundary;
        CHECK(configured(early, params));
        CHECK(configured(boundary, params));
        const auto head = stereoSine(1000.0f, 0.15f, 13);
        CHECK(processFloat(early, head) == processFloat(boundary, head));
        params[kParametricBand0 + kBandType] = static_cast<float>(FilterType::LowPass);
        params[kParametricBand0 + kBandFrequencyHz] = 250.0f;
        CHECK(early.setParams(params.data(), kParamCount));
        const auto remainder = stereoSine(1000.0f, 0.15f, block - 13);
        const auto expected = processFloat(boundary, remainder);
        CHECK(expected != remainder);
        CHECK(processFloat(early, remainder) == expected);
        CHECK(boundary.setParams(params.data(), kParamCount));
        const auto next = stereoSine(4000.0f, 0.15f, block * 10);
        const auto changed = processFloat(early, next);
        CHECK(changed == processFloat(boundary, next));
        CHECK(rms(changed, next.size() / 2) < rms(next, next.size() / 2) * 0.05);
    }
    return true;
}

bool testParameterChangeIsSmoothedWithoutJumps() {
    Params params = neutralParams();
    params[kGraphicEqEnabled] = 1.0f;
    Engine engine;
    CHECK(configured(engine, params));
    auto input = stereoSine(250.0f, 0.2f, 4096);
    processFloat(engine, input);
    params[kGraphicEqGain0 + 3] = 12.0f;
    CHECK(engine.setParams(params.data(), kParamCount));
    const auto output = processFloat(engine, input);
    float largestStep = 0.0f;
    for (size_t i = 2; i < output.size(); i += 2) {
        largestStep = std::max(largestStep, std::fabs(output[i] - output[i - 2]));
    }
    // 250 Hz、+12 dB 的正弦相邻样本差不超过约 0.026，平滑失败时会出现明显跳变
    CHECK(largestStep < 0.05f);
    return true;
}

bool comparePartitions(
    Engine& continuous, Engine& fragmented, const std::vector<float>& input, const std::vector<int>& chunks
) {
    const auto expected = processFloat(continuous, input);
    std::vector<float> actual(input.size());
    size_t part = 0;
    for (size_t offset = 0; offset < input.size();) {
        const auto count = std::min(input.size() - offset, 2 * static_cast<size_t>(chunks[part++ % chunks.size()]));
        const int status = fragmented.process(
            reinterpret_cast<const uint8_t*>(input.data() + offset),
            reinterpret_cast<uint8_t*>(actual.data() + offset), count * sizeof(float)
        );
        CHECK(status >= 0 && (status & Engine::kStatusRecovered) == 0);
        offset += count;
    }
    for (size_t i = 0; i < expected.size(); ++i) {
        if (!(std::fabs(expected[i] - actual[i]) <= 2.0e-6f)) {
            std::fprintf(stderr, "partition mismatch at sample %zu: %f vs %f\n", i, expected[i], actual[i]);
            return false;
        }
    }
    CHECK(continuous.idle() == fragmented.idle());
    return true;
}

bool testPreampTracksElapsedFrames() {
    for (const int chunk : {1, 16, 32, 48, 64, 1024}) {
        Engine continuous;
        Engine fragmented;
        auto params = neutralParams();
        CHECK(configured(continuous, params) && configured(fragmented, params));
        params[kPreampDb] = -12.0f;
        CHECK(continuous.setParams(params.data(), kParamCount));
        CHECK(fragmented.setParams(params.data(), kParamCount));
        const std::vector<float> signal(2399 * 2, 0.25f);
        CHECK(comparePartitions(continuous, fragmented, signal, {chunk}));
        const float expected = dbToGain(-12.0f) + (1.0f - dbToGain(-12.0f)) * std::exp(-2.0f);
        for (Engine* engine : {&continuous, &fragmented}) {
            const float gain = processFloat(*engine, {0.25f, 0.25f})[0] * 4.0f;
            CHECK(std::fabs(gain - expected) < 0.0002f);
        }
    }
    return true;
}

bool testEffectsIgnoreCallbackBoundaries() {
    for (const float quality : {0.0f, 1.0f, 2.0f}) {
        Engine continuous;
        Engine fragmented;
        auto params = neutralParams();
        params[kQualityMode] = quality;
        CHECK(configured(continuous, params) && configured(fragmented, params));
        params[kGraphicEqEnabled] = 1.0f;
        params[kGraphicEqGain0 + 5] = 7.0f;
        params[kParametricEqEnabled] = 1.0f;
        params[kParametricBand0 + kBandEnabled] = 1.0f;
        params[kParametricBand0 + kBandGainDb] = -4.0f;
        params[kParametricBand0 + kBandFrequencyHz] = 640.0f;
        params[kParametricBand0 + kBandQ] = 2.0f;
        params[kBassGainDb] = 3.0f;
        params[kTrebleGainDb] = 5.0f;
        params[kOutputGainDb] = -3.0f;
        params[kStereoWidth] = 1.5f;
        params[kSpeakerEnabled] = 1.0f;
        for (const auto key : {kWarmthAmount, kVirtualBassAmount, kExciterAmount, kVocalClarityAmount,
                kVocalRemovalAmount, kReverbAmount, kSurroundAmount, kCrossfeedAmount, kSpeakerStereoExpand,
                kSpeakerBassHarmonics, kSpeakerClarity, kSpeakerLoudness}) {
            params[key] = 0.3f;
        }
        const std::vector<int> chunks = {1, 13, 97, 48, 32, 4, 63, 80};
        auto play = [&](int frames) {
            auto signal = mixedStereo({{93.0f, 0.14f}, {880.0f, 0.08f}, {5400.0f, 0.03f}}, frames);
            for (size_t i = 1; i < signal.size(); i += 2) signal[i] *= 0.4f;
            return continuous.setParams(params.data(), kParamCount) &&
                fragmented.setParams(params.data(), kParamCount) &&
                comparePartitions(continuous, fragmented, signal, chunks);
        };
        CHECK(play(3013));
        params[kTrebleGainDb] = -7.0f;
        params[kPreampDb] = -4.0f;
        CHECK(play(1999));
        // 低音跨过零点、保护频率和补偿增益的过渡同样不能依赖回调怎么切分
        params[kBassGainDb] = -6.0f;
        params[kSpeakerHighPassHz] = 210.0f;
        params[kCompressorEnabled] = 1.0f;
        params[kCompressorMakeupDb] = 6.0f;
        params[kLoudnessBassDb] = 5.0f;
        params[kLoudnessTrebleDb] = 2.0f;
        CHECK(play(2777));
        params[kBassGainDb] = 4.0f;
        params[kLoudnessBassDb] = 0.0f;
        CHECK(play(1234));
        params[kMasterEnabled] = 0.0f;
        CHECK(play(13001));
        CHECK(fragmented.idle());
        params[kMasterEnabled] = 1.0f;
        CHECK(play(2411));
        continuous.reset();
        fragmented.reset();
        params[kQualityMode] = quality == 2.0f ? 1.0f : 2.0f;
        CHECK(play(1881));
    }
    return true;
}

bool testFadeToExactBypassAcrossPcmCallbacks() {
    for (int encoding : {kEncodingPcm16, kEncodingPcm24, kEncodingPcm32}) {
        Engine continuous;
        Engine fragmented;
        auto params = neutralParams();
        params[kDitherEnabled] = 1.0f;
        params[kQualityMode] = 2.0f;
        params[kOutputGainDb] = -6.0f;
        CHECK(configured(continuous, params, 1, encoding));
        CHECK(configured(fragmented, params, 1, encoding));
        params[kMasterEnabled] = 0.0f;
        CHECK(continuous.setParams(params.data(), kParamCount));
        CHECK(fragmented.setParams(params.data(), kParamCount));
        const size_t stride = static_cast<size_t>(continuous.frameBytes());
        std::vector<uint8_t> input(12345 * stride);
        for (size_t i = 0; i < input.size(); ++i) input[i] = static_cast<uint8_t>(i * 17 + 7);
        std::vector<uint8_t> output(input.size());
        const int status = continuous.process(input.data(), output.data(), input.size());
        CHECK(status >= 0 && (status & Engine::kStatusIdle) != 0);
        CHECK(std::equal(input.end() - 1000, input.end(), output.end() - 1000));
        for (size_t offset = 0; offset < input.size();) {
            const size_t count = std::min(17 * stride, input.size() - offset);
            CHECK(fragmented.process(input.data() + offset, input.data() + offset, count) >= 0);
            offset += count;
        }
        CHECK(input == output);
        CHECK(fragmented.idle());
        CHECK(continuous.takeStats().processedFrames == fragmented.takeStats().processedFrames);
    }
    return true;
}

bool testLimiterKeepsPeaksBelowCeiling() {
    Params params = neutralParams();
    params[kOutputGainDb] = 12.0f;
    params[kLimiterEnabled] = 1.0f;
    params[kLimiterCeilingDb] = -1.0f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto output = processFloat(engine, stereoSine(200.0f, 0.5f, kSampleRate));
    CHECK(peak(output, 0) <= dbToGain(-1.0f) + 1.0e-4f);
    const EngineStats stats = engine.takeStats();
    CHECK(stats.maxLimiterReductionDb > 5.0f);
    CHECK(stats.limiterEvents > 0);
    CHECK(stats.processedFrames == kSampleRate);
    return true;
}

bool testSpeakerHighPassRemovesUnplayableBass() {
    Params params = neutralParams();
    params[kSpeakerEnabled] = 1.0f;
    params[kSpeakerHighPassHz] = 200.0f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto input = stereoSine(45.0f, 0.3f, kSampleRate);
    const auto output = processFloat(engine, input);
    const double attenuationDb = 20.0 * std::log10(rms(output, kSampleRate / 2) / rms(input, kSampleRate / 2));
    CHECK(attenuationDb < -20.0);
    return true;
}

bool testSpeakerLoudnessStartsContinuouslyAtZero() {
    for (const float frequency : {80.0f, 1200.0f, 6000.0f}) {
        Params params = neutralParams();
        params[kSpeakerEnabled] = 1.0f;
        params[kSpeakerHighPassHz] = 0.0f;
        params[kSpeakerLoudness] = 0.001f;
        params[kSpeakerLoudnessSoftStart] = 1.0f;
        Engine engine;
        CHECK(configured(engine, params));
        const auto input = stereoSine(frequency, 0.1f, kSampleRate);
        const auto output = processFloat(engine, input);
        const double gainDb = 20.0 * std::log10(rms(output, kSampleRate) / rms(input, kSampleRate));
        std::printf("speaker 0.1%% at %.0f Hz: %.6f dB\n", frequency, gainDb);
        CHECK(std::fabs(gainDb) < 0.1);
    }
    return true;
}

/** 不用平滑起步时保持原来的强度：默认的 40% 比平滑起步响将近 2 dB，拖到最大时两者相同 */
bool testSpeakerLoudnessKeepsItsStrengthWithoutSoftStart() {
    const auto level = [](float loudness, float softStart) {
        Params params = neutralParams();
        params[kSpeakerEnabled] = 1.0f;
        params[kSpeakerHighPassHz] = 0.0f;
        params[kSpeakerLoudness] = loudness;
        params[kSpeakerLoudnessSoftStart] = softStart;
        Engine engine;
        if (!configured(engine, params)) return 0.0;
        return 20.0 * std::log10(rms(processFloat(engine, stereoSine(1200.0f, 0.1f, kSampleRate)), kSampleRate));
    };
    const double middle = level(0.4f, 0.0f) - level(0.4f, 1.0f);
    std::printf("speaker 40%% without soft start: %+.3f dB\n", middle);
    CHECK(middle > 1.0 && middle < 3.0);
    CHECK(std::fabs(level(1.0f, 0.0f) - level(1.0f, 1.0f)) < 0.05);
    return true;
}

bool testSpeakerProtectionSlidesWithoutClearingFilterHistory() {
    StageContext context;
    context.smoothing = static_cast<float>(1.0 - std::exp(-64.0 / (kSampleRate * 0.025)));
    SpeakerStage changed;
    SpeakerStage reference;
    SpeakerSettings settings;
    settings.enabled = true;
    settings.highPassHz = 180.0f;
    for (SpeakerStage* stage : {&changed, &reference}) {
        stage->configure(context);
        stage->setTargets(settings);
        stage->snapToTargets();
    }
    const auto input = stereoSine(200.0f, 0.2f, 8192);
    for (int start = 0; start < 4096; start += 64) {
        std::array<float, 64> left{};
        std::array<float, 64> right{};
        for (int i = 0; i < 64; ++i) {
            left[static_cast<size_t>(i)] = input[static_cast<size_t>(start + i) * 2];
            right[static_cast<size_t>(i)] = left[static_cast<size_t>(i)];
        }
        auto otherLeft = left;
        auto otherRight = right;
        changed.process(left.data(), right.data(), ProcessingSpan{64, 0, 64});
        reference.process(otherLeft.data(), otherRight.data(), ProcessingSpan{64, 0, 64});
    }
    settings.highPassHz = 181.0f;
    changed.setTargets(settings);
    float largestDifference = 0.0f;
    for (int start = 4096; start < 8192; start += 64) {
        std::array<float, 64> left{};
        std::array<float, 64> right{};
        for (int i = 0; i < 64; ++i) {
            left[static_cast<size_t>(i)] = input[static_cast<size_t>(start + i) * 2];
            right[static_cast<size_t>(i)] = left[static_cast<size_t>(i)];
        }
        auto otherLeft = left;
        auto otherRight = right;
        changed.process(left.data(), right.data(), ProcessingSpan{64, 0, 64});
        reference.process(otherLeft.data(), otherRight.data(), ProcessingSpan{64, 0, 64});
        for (size_t i = 0; i < left.size(); ++i) {
            largestDifference = std::max(largestDifference, std::fabs(left[i] - otherLeft[i]));
        }
    }
    std::printf("speaker protection 180 -> 181 Hz maximum PCM difference: %.6f\n", largestDifference);
    CHECK(largestDifference < 0.005f);
    return true;
}

bool testCompressorMakeupSlidesWithoutAnInstantGainJump() {
    for (const QualityMode quality : {QualityMode::Eco, QualityMode::Balanced, QualityMode::High}) {
        StageContext context;
        context.quality = quality;
        CompressorStage stage;
        CompressorSettings settings;
        settings.enabled = true;
        settings.ratio = 1.0f;
        stage.configure(context);
        stage.setTargets(settings);
        std::array<float, 64> left{};
        std::array<float, 64> right{};
        left.fill(0.05f);
        right.fill(0.05f);
        stage.process(left.data(), right.data(), 64);
        settings.makeupDb = 18.0f;
        stage.setTargets(settings);
        left.fill(0.05f);
        right.fill(0.05f);
        stage.process(left.data(), right.data(), 64);
        std::printf("compressor makeup 0 -> 18 dB first PCM step: %.6f\n", left[0] - 0.05f);
        CHECK(std::fabs(left[0] - 0.05f) < 0.002f);
        for (int block = 0; block < 750; ++block) {
            left.fill(0.05f);
            right.fill(0.05f);
            stage.process(left.data(), right.data(), 64);
        }
        CHECK(std::fabs(left.back() - 0.05f * dbToGain(18.0f)) < 0.0001f);
    }
    return true;
}

bool testZeroWidthCollapsesToMono() {
    Params params = neutralParams();
    params[kStereoWidth] = 0.0f;
    Engine engine;
    CHECK(configured(engine, params));
    std::vector<float> input(4096);
    for (size_t i = 0; i < input.size(); i += 2) {
        input[i] = 0.4f;
        input[i + 1] = -0.2f;
    }
    const auto output = processFloat(engine, input);
    for (size_t i = 2048; i < output.size(); i += 2) {
        CHECK(std::fabs(output[i] - output[i + 1]) < 1.0e-4f);
    }
    return true;
}

bool testIntegerFormatsRoundTripWhenNeutral() {
    for (const int encoding : {kEncodingPcm16, kEncodingPcm24, kEncodingPcm32}) {
        Engine engine;
        CHECK(configured(engine, neutralParams(), 2, encoding));
        const int sampleBytes = encoding == kEncodingPcm16 ? 2 : (encoding == kEncodingPcm24 ? 3 : 4);
        std::vector<uint8_t> input(static_cast<size_t>(sampleBytes) * 2 * 1024);
        for (size_t i = 0; i < input.size(); ++i) {
            input[i] = static_cast<uint8_t>((i * 37 + 11) & 0xff);
        }
        // 最高字节控制在小幅度，避免触到软削波阈值
        for (size_t i = static_cast<size_t>(sampleBytes) - 1; i < input.size(); i += static_cast<size_t>(sampleBytes)) {
            input[i] = static_cast<uint8_t>(input[i] & 0x3f);
        }
        std::vector<uint8_t> output(input.size());
        engine.process(input.data(), output.data(), input.size());
        if (encoding == kEncodingPcm32) {
            for (size_t i = 0; i < input.size(); i += 4) {
                int32_t a = 0;
                int32_t b = 0;
                std::memcpy(&a, &input[i], 4);
                std::memcpy(&b, &output[i], 4);
                CHECK(std::abs(static_cast<int64_t>(a) - b) <= 256);
            }
        } else {
            CHECK(std::memcmp(input.data(), output.data(), input.size()) == 0);
        }
    }
    return true;
}

bool testMonoInputIsSupported() {
    Params params = neutralParams();
    params[kGraphicEqEnabled] = 1.0f;
    params[kGraphicEqGain0 + 5] = 6.0f;
    Engine engine;
    CHECK(configured(engine, params, 1, kEncodingPcmFloat));
    std::vector<float> input(kSampleRate);
    for (int i = 0; i < kSampleRate; ++i) {
        input[static_cast<size_t>(i)] = 0.05f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));
    }
    const auto output = processFloat(engine, input);
    const double gainDb = 20.0 * std::log10(rms(output, kSampleRate / 2) / rms(input, kSampleRate / 2));
    CHECK(std::fabs(gainDb - 6.0) < 0.6);
    return true;
}

bool testEverythingAtExtremesStaysFiniteAndBounded() {
    for (const float quality : {0.0f, 1.0f, 2.0f}) {
        Params params = neutralParams();
        params[kQualityMode] = quality;
        params[kPreampDb] = 12.0f;
        params[kGraphicEqEnabled] = 1.0f;
        for (int band = 0; band < kGraphicBandCount; ++band) {
            params[kGraphicEqGain0 + band] = band % 2 == 0 ? 15.0f : -15.0f;
        }
        params[kParametricEqEnabled] = 1.0f;
        for (int band = 0; band < kParametricBandCount; ++band) {
            const int base = kParametricBand0 + band * kParametricBandStride;
            params[base + kBandEnabled] = 1.0f;
            params[base + kBandType] = static_cast<float>(band % 7);
            params[base + kBandFrequencyHz] = 30.0f * static_cast<float>(band + 1) * static_cast<float>(band + 1);
            params[base + kBandGainDb] = 24.0f;
            params[base + kBandQ] = band % 2 == 0 ? 24.0f : 0.1f;
        }
        params[kBassGainDb] = 15.0f;
        params[kTrebleGainDb] = 15.0f;
        params[kVirtualBassAmount] = 1.0f;
        params[kWarmthAmount] = 1.0f;
        params[kExciterAmount] = 1.0f;
        params[kVocalClarityAmount] = 1.0f;
        params[kVocalRemovalAmount] = 1.0f;
        params[kStereoWidth] = 2.0f;
        params[kMonoBassFrequencyHz] = 120.0f;
        params[kCrossfeedAmount] = 1.0f;
        params[kSurroundAmount] = 1.0f;
        params[kReverbAmount] = 1.0f;
        params[kReverbRoomSize] = 1.0f;
        params[kReverbDamping] = 0.0f;
        params[kReverbPreDelayMs] = 120.0f;
        params[kCompressorEnabled] = 1.0f;
        params[kCompressorRatio] = 20.0f;
        params[kCompressorThresholdDb] = -60.0f;
        params[kCompressorMakeupDb] = 24.0f;
        params[kSpeakerEnabled] = 1.0f;
        params[kSpeakerBassHarmonics] = 1.0f;
        params[kSpeakerLoudness] = 1.0f;
        params[kSpeakerClarity] = 1.0f;
        params[kSpeakerStereoExpand] = 1.0f;
        params[kOutputGainDb] = 24.0f;
        params[kLimiterEnabled] = 1.0f;
        params[kDitherEnabled] = 1.0f;
        Engine engine;
        CHECK(configured(engine, params));
        uint32_t seed = 1234567u;
        std::vector<float> input(static_cast<size_t>(kSampleRate) * 2);
        for (int second = 0; second < 5; ++second) {
            for (auto& sample : input) {
                seed = seed * 1103515245u + 12345u;
                sample = (static_cast<float>(seed >> 8) / 16777216.0f - 0.5f) * 1.9f;
            }
            const auto output = processFloat(engine, input);
            for (const float sample : output) {
                CHECK(std::isfinite(sample));
                CHECK(std::fabs(sample) <= 1.0f);
            }
        }
    }
    return true;
}

bool testInvalidParamsAreRejected() {
    Engine engine;
    Params params = neutralParams();
    CHECK(!engine.setParams(params.data(), kParamCount - 1));
    params[kGraphicEqGain0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!engine.setParams(params.data(), kParamCount));
    CHECK(!engine.configure(kSampleRate, 6, kEncodingPcm16));
    CHECK(!engine.configure(kSampleRate, 2, 3));
    CHECK(engine.process(nullptr, nullptr, 0) == -1);
    return true;
}

bool testResetToIdleDropsTailsAndFadesInAgain() {
    Params params = neutralParams();
    params[kReverbAmount] = 1.0f;
    Engine engine;
    CHECK(configured(engine, params));
    processFloat(engine, stereoSine(440.0f, 0.5f, kSampleRate));
    params[kMasterEnabled] = 0.0f;
    CHECK(engine.setParams(params.data(), kParamCount));
    engine.resetToIdle();
    CHECK(engine.idle());
    const auto input = stereoSine(440.0f, 0.25f, 512);
    CHECK(processFloat(engine, input) == input);
    params[kMasterEnabled] = 1.0f;
    params[kReverbAmount] = 0.0f;
    CHECK(engine.setParams(params.data(), kParamCount));
    CHECK(!engine.idle());
    const auto silence = processFloat(engine, std::vector<float>(1024, 0.0f));
    for (const float sample : silence) CHECK(std::fabs(sample) < 1.0e-6f);
    return true;
}

bool testDisableFadesOutToIdle() {
    Params params = neutralParams();
    params[kGraphicEqEnabled] = 1.0f;
    params[kGraphicEqGain0 + 4] = 6.0f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto input = stereoSine(500.0f, 0.1f, 4096);
    processFloat(engine, input);
    params[kMasterEnabled] = 0.0f;
    CHECK(engine.setParams(params.data(), kParamCount));
    CHECK(!engine.idle());
    for (int i = 0; i < 20 && !engine.idle(); ++i) {
        processFloat(engine, input);
    }
    CHECK(engine.idle());
    return true;
}

double gainDbAt(Engine& engine, float frequencyHz) {
    const auto input = stereoSine(frequencyHz, 0.02f, kSampleRate);
    const auto output = processFloat(engine, input);
    return 20.0 * std::log10(rms(output, kSampleRate / 2) / rms(input, kSampleRate / 2));
}

bool testLoudnessShelvesLiftBassAndTrebleButKeepMids() {
    Params params = neutralParams();
    params[kLoudnessBassDb] = 6.0f;
    params[kLoudnessTrebleDb] = 2.0f;
    Engine engine;
    CHECK(configured(engine, params));
    CHECK(std::fabs(gainDbAt(engine, 40.0f) - 6.0) < 0.8);
    CHECK(std::fabs(gainDbAt(engine, 1000.0f)) < 0.6);
    CHECK(gainDbAt(engine, 16000.0f) > 1.2);
    params[kLoudnessBassDb] = 0.0f;
    params[kLoudnessTrebleDb] = 0.0f;
    CHECK(engine.setParams(params.data(), kParamCount));
    CHECK(std::fabs(gainDbAt(engine, 40.0f)) < 0.2);
    return true;
}

Params bassParams(float gainDb) {
    Params params = neutralParams();
    params[kBassGainDb] = gainDb;
    params[kBassFrequencyHz] = 100.0f;
    params[kLimiterEnabled] = 1.0f;
    params[kLimiterCeilingDb] = -1.0f;
    return params;
}

bool testBassBoostLiftsLowsAtNormalLevel() {
    Engine engine;
    CHECK(configured(engine, bassParams(6.0f)));
    const auto input = stereoSine(55.0f, 0.05f, kSampleRate);
    const auto output = processFloat(engine, input);
    const double gainDb = 20.0 * std::log10(toneAmplitude(output, 55.0, kSampleRate / 2) / 0.05);
    std::printf("  bass_lift gainDb=%.2f\n", gainDb);
    CHECK(gainDb > 4.8 && gainDb < 6.5);
    return true;
}

bool testBassBoostDoesNotSpendHeadroomOnSubsonics() {
    Engine engine;
    CHECK(configured(engine, bassParams(6.0f)));
    const auto input = stereoSine(12.0f, 0.05f, kSampleRate * 2);
    const auto output = processFloat(engine, input);
    const double gainDb = 20.0 * std::log10(toneAmplitude(output, 12.0, kSampleRate) / 0.05);
    std::printf("  bass_subsonic gainDb=%.2f\n", gainDb);
    CHECK(gainDb < 1.5);
    return true;
}

bool testLoudBassBoostKeepsMidsAtFullLevel() {
    Engine engine;
    CHECK(configured(engine, bassParams(9.0f)));
    const auto input = mixedStereo({{60.0f, 0.5f}, {1000.0f, 0.2f}}, kSampleRate * 2);
    const auto output = processFloat(engine, input);
    const double midDb = 20.0 * std::log10(toneAmplitude(output, 1000.0, kSampleRate) / 0.2);
    const double bassDb = 20.0 * std::log10(toneAmplitude(output, 60.0, kSampleRate) / 0.5);
    std::printf("  loud_bass midDb=%.2f bassDb=%.2f peak=%.3f\n", midDb, bassDb, peak(output, kSampleRate));
    // 低频已经很满时只收低频增益，中高频不该被限幅器一起压下去
    CHECK(midDb > -1.0);
    CHECK(bassDb > 0.5);
    CHECK(peak(output, kSampleRate) <= dbToGain(-1.0f) + 1.0e-4f);
    return true;
}

bool testQuietBassStillGetsFullBoostAfterLoudPassage() {
    Engine engine;
    CHECK(configured(engine, bassParams(6.0f)));
    processFloat(engine, stereoSine(55.0f, 0.6f, kSampleRate));
    const auto output = processFloat(engine, stereoSine(55.0f, 0.05f, kSampleRate));
    const double gainDb = 20.0 * std::log10(toneAmplitude(output, 55.0, kSampleRate / 2) / 0.05);
    std::printf("  bass_recovery gainDb=%.2f\n", gainDb);
    CHECK(gainDb > 4.8);
    return true;
}

bool testBassSignChangesKeepPcmContinuous() {
    double largestExtraStep = 0.0;
    for (const float quality : {0.0f, 1.0f, 2.0f}) {
        for (const float frequency : {20.0f, 55.0f}) {
            for (const float targetDb : {0.0f, -6.0f}) {
                Params params = bassParams(6.0f);
                params[kQualityMode] = quality;
                Engine engine;
                CHECK(configured(engine, params));
                const auto input = stereoSine(frequency, 0.2f, kSampleRate * 2);
                const auto split = input.begin() + static_cast<size_t>(kSampleRate) * 2;
                const std::vector<float> beforeInput(input.begin(), split);
                const std::vector<float> afterInput(split, input.end());
                const auto before = processFloat(engine, beforeInput);
                params[kBassGainDb] = targetDb;
                CHECK(engine.setParams(params.data(), kParamCount));
                const auto after = processFloat(engine, afterInput);
                double previousOutput = before[before.size() - 2];
                double previousInput = beforeInput[beforeInput.size() - 2];
                double maximum = 0.0;
                for (size_t sample = 0; sample < after.size(); sample += 2) {
                    CHECK(std::isfinite(after[sample]));
                    const double outputStep = after[sample] - previousOutput;
                    const double inputStep = afterInput[sample] - previousInput;
                    maximum = std::max(maximum, std::fabs(outputStep - inputStep));
                    previousOutput = after[sample];
                    previousInput = afterInput[sample];
                }
                std::printf("  bass_continuity quality=%.0f frequency=%.0f target=%.0f extraStep=%.6f\n",
                    quality, frequency, targetDb, maximum);
                largestExtraStep = std::max(largestExtraStep, maximum);
            }
        }
    }
    // 55 Hz 满额提升后的自然单样本变化小于 0.0029，额外台阶不应超过这个量级
    CHECK(largestExtraStep < 0.003);
    return true;
}

bool testNearZeroBoostTargetsPreserveAnAttenuationInProgress() {
    double largestDifference = 0.0;
    for (const float quality : {0.0f, 1.0f, 2.0f}) {
        for (const bool changeBass : {false, true}) {
            Params params = bassParams(changeBass ? -6.0f : 9.0f);
            params[kQualityMode] = quality;
            params[kTrebleGainDb] = changeBass ? 9.0f : -6.0f;
            Engine control;
            Engine changed;
            CHECK(configured(control, params));
            CHECK(configured(changed, params));
            const auto input = mixedStereo({{60.0f, changeBass ? 0.1f : 0.5f},
                                            {12000.0f, changeBass ? 0.5f : 0.1f}}, kSampleRate * 2);
            const auto split = input.begin() + static_cast<size_t>(kSampleRate) * 2;
            const std::vector<float> beforeInput(input.begin(), split);
            const std::vector<float> afterInput(split, split + 256 * 2);
            processFloat(control, beforeInput);
            processFloat(changed, beforeInput);
            const auto gainIndex = changeBass ? kBassGainDb : kTrebleGainDb;
            params[gainIndex] = 0.0f;
            CHECK(control.setParams(params.data(), kParamCount));
            params[gainIndex] = 0.001f;
            CHECK(changed.setParams(params.data(), kParamCount));
            const auto reference = processFloat(control, afterInput);
            const auto output = processFloat(changed, afterInput);
            double maximum = 0.0;
            for (size_t sample = 0; sample < output.size(); ++sample) {
                CHECK(std::isfinite(output[sample]) && std::isfinite(reference[sample]));
                maximum = std::max(maximum, std::fabs(static_cast<double>(output[sample] - reference[sample])));
            }
            std::printf("  attenuation_continuity quality=%.0f band=%s targetDelta=0.001 pcmDelta=%.8f\n",
                quality, changeBass ? "bass" : "treble", maximum);
            largestDifference = std::max(largestDifference, maximum);
        }
    }
    // 目标仅差 0.001 dB，衰减仍在平滑时不应跳变到另一条处理路径
    CHECK(largestDifference < 0.0001);
    return true;
}

// 底鼓：55 Hz 指数衰减正弦，每 500 ms 一下，叠加持续的 1 kHz 中频
std::vector<float> kickWithMids(float kickAmplitude, float midAmplitude, int frames) {
    std::vector<float> samples(static_cast<size_t>(frames) * 2, 0.0f);
    const int period = kSampleRate / 2;
    for (int i = 0; i < frames; ++i) {
        const int local = i % period;
        const double t = static_cast<double>(local) / kSampleRate;
        const double kick = kickAmplitude * std::exp(-t / 0.08) * std::sin(2.0 * kPi * 55.0 * t);
        const double mid = midAmplitude * std::sin(2.0 * kPi * 1000.0 * i / kSampleRate);
        samples[static_cast<size_t>(i) * 2] = static_cast<float>(kick + mid);
        samples[static_cast<size_t>(i) * 2 + 1] = static_cast<float>(kick + mid);
    }
    return samples;
}

// 20 ms Hann 窗内 1 kHz 幅度的最大最小差，衡量中高频被低频带着起伏的程度
double midPumpDb(const std::vector<float>& samples, int startFrame) {
    const int window = kSampleRate / 50;
    double low = 1.0e9;
    double high = 0.0;
    for (int start = startFrame; start + window <= static_cast<int>(samples.size() / 2); start += window / 2) {
        double real = 0.0;
        double imag = 0.0;
        double weightSum = 0.0;
        for (int i = start; i < start + window; ++i) {
            const double weight = 0.5 - 0.5 * std::cos(2.0 * kPi * (i - start) / (window - 1));
            const double phase = 2.0 * kPi * 1000.0 * i / kSampleRate;
            real += weight * samples[static_cast<size_t>(i) * 2] * std::cos(phase);
            imag += weight * samples[static_cast<size_t>(i) * 2] * std::sin(phase);
            weightSum += weight;
        }
        const double amplitude = 2.0 * std::sqrt(real * real + imag * imag) / weightSum;
        low = std::min(low, amplitude);
        high = std::max(high, amplitude);
    }
    return 20.0 * std::log10(high / std::max(low, 1.0e-9));
}

// 4 kHz 以上能量相对总能量，增益突跳产生的咔哒声会落在这里
double highBandRatioDb(const std::vector<float>& samples, int startFrame) {
    const BiquadCoefficients highPass = designBiquad(FilterType::HighPass, kSampleRate, 4000.0, 0.0, 0.707);
    BiquadState first;
    BiquadState second;
    double high = 0.0;
    double total = 0.0;
    for (size_t i = 0; i < samples.size(); i += 2) {
        const float filtered = second.process(highPass, first.process(highPass, samples[i]));
        if (static_cast<int>(i / 2) < startFrame) continue;
        high += static_cast<double>(filtered) * filtered;
        total += static_cast<double>(samples[i]) * samples[i];
    }
    return 10.0 * std::log10(std::max(high, 1.0e-20) / total);
}

double kickGainDb(const std::vector<float>& input, const std::vector<float>& output, int startFrame) {
    // 只看每下底鼓前 60 ms 的 55 Hz 能量
    const int period = kSampleRate / 2;
    const int window = kSampleRate * 60 / 1000;
    double inEnergy = 0.0;
    double outEnergy = 0.0;
    for (int base = startFrame; base + period <= static_cast<int>(input.size() / 2); base += period) {
        double ir = 0.0, ii = 0.0, orr = 0.0, oi = 0.0;
        for (int i = base; i < base + window; ++i) {
            const double phase = 2.0 * kPi * 55.0 * (i - base) / kSampleRate;
            ir += input[static_cast<size_t>(i) * 2] * std::cos(phase);
            ii += input[static_cast<size_t>(i) * 2] * std::sin(phase);
            orr += output[static_cast<size_t>(i) * 2] * std::cos(phase);
            oi += output[static_cast<size_t>(i) * 2] * std::sin(phase);
        }
        inEnergy += ir * ir + ii * ii;
        outEnergy += orr * orr + oi * oi;
    }
    return 10.0 * std::log10(outEnergy / inEnergy);
}

bool testLoudKickBoostPunchesWithoutPumping() {
    Params params = bassParams(6.0f);
    // 与 Kotlin 自动余量对 +6 dB 低音给出的前级一致
    params[kPreampDb] = -1.25f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto input = kickWithMids(0.6f, 0.25f, kSampleRate * 4);
    const auto output = processFloat(engine, input);
    const EngineStats stats = engine.takeStats();
    const double kick = kickGainDb(input, output, kSampleRate);
    const double pump = midPumpDb(output, kSampleRate);
    const double inputPump = midPumpDb(input, kSampleRate);
    std::printf("  loud_kick kickDb=%.2f midPumpDb=%.2f (input %.2f) limiterDb=%.2f events=%lld peak=%.3f\n",
                kick, pump, inputPump, stats.maxLimiterReductionDb,
                static_cast<long long>(stats.limiterEvents), peak(output, kSampleRate));
    const double clickInput = highBandRatioDb(input, kSampleRate);
    const double clickOutput = highBandRatioDb(output, kSampleRate);
    std::printf("  loud_kick highBandDb=%.2f (input %.2f)\n", clickOutput, clickInput);
    // 峰值已贴近满幅的母带只剩少量余量，低音仍要明显抬起，且不能带着中频起伏或咔哒声
    CHECK(clickOutput < clickInput + 1.0);
    CHECK(kick > 1.5);
    CHECK(pump - inputPump < 0.5);
    CHECK(stats.limiterEvents == 0);
    CHECK(peak(output, kSampleRate) <= dbToGain(-1.0f) + 1.0e-4f);
    return true;
}

bool testBassPresetWithHarmonicsDoesNotPumpLoudKicks() {
    // 与内置“低音增强”预设和它的自动余量一致
    Params params = bassParams(7.0f);
    params[kGraphicEqEnabled] = 1.0f;
    params[kGraphicEqGain0] = 1.0f;
    params[kGraphicEqGain0 + 1] = 1.0f;
    params[kGraphicEqGain0 + 2] = 0.5f;
    params[kVirtualBassAmount] = 0.25f;
    params[kPreampDb] = -3.0f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto input = kickWithMids(0.6f, 0.25f, kSampleRate * 4);
    const auto output = processFloat(engine, input);
    const EngineStats stats = engine.takeStats();
    const double kick = kickGainDb(input, output, kSampleRate);
    const double pump = midPumpDb(output, kSampleRate) - midPumpDb(input, kSampleRate);
    const double midDb = 20.0 * std::log10(toneAmplitude(output, 1000.0, kSampleRate) / 0.25);
    std::printf("  preset_kick kickDb=%.2f midPumpDb=%.2f midDb=%.2f limiterDb=%.2f events=%lld\n",
                kick, pump, midDb, stats.maxLimiterReductionDb, static_cast<long long>(stats.limiterEvents));
    CHECK(std::isfinite(kick) && std::isfinite(pump) && std::isfinite(midDb));
    CHECK(kick > 1.5);
    CHECK(midDb > -3.5 && midDb < -2.5);
    CHECK(pump < 0.3);
    CHECK(stats.limiterEvents == 0);
    return true;
}

bool testAttenuationIsNotUndoneByTheEnhancementLimiter() {
    std::vector<float> input = kickWithMids(0.6f, 0.0f, kSampleRate * 3);
    const auto treble = stereoSine(12000.0f, 0.1f, kSampleRate * 3);
    for (size_t i = 0; i < input.size(); ++i) {
        input[i] += treble[i];
    }
    auto attenuationDb = [&](float bassDb) {
        Params params = bassParams(bassDb);
        params[kTrebleGainDb] = -6.0f;
        params[kTrebleFrequencyHz] = 8000.0f;
        Engine engine;
        if (!configured(engine, params)) return 99.0;
        const auto output = processFloat(engine, input);
        return 20.0 * std::log10(toneAmplitude(output, 12000.0, kSampleRate) / 0.1);
    };
    const double cutOnly = attenuationDb(0.0f);
    const double cutWithBass = attenuationDb(9.0f);
    std::printf("  treble_cut alone=%.2f withBass=%.2f\n", cutOnly, cutWithBass);
    CHECK(cutOnly < -4.0);
    CHECK(std::fabs(cutWithBass - cutOnly) < 0.3);
    return true;
}

bool testModerateKickGetsNearlyTheFullBoost() {
    Params params = bassParams(6.0f);
    params[kPreampDb] = -1.25f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto input = kickWithMids(0.35f, 0.15f, kSampleRate * 4);
    const auto output = processFloat(engine, input);
    const EngineStats stats = engine.takeStats();
    const double kick = kickGainDb(input, output, kSampleRate);
    const double pump = midPumpDb(output, kSampleRate) - midPumpDb(input, kSampleRate);
    std::printf("  moderate_kick kickDb=%.2f midPumpDb=%.2f limiterEvents=%lld\n",
                kick, pump, static_cast<long long>(stats.limiterEvents));
    CHECK(kick > 3.5);
    CHECK(pump < 0.3);
    CHECK(stats.limiterEvents == 0);
    return true;
}

bool testDynamicBassDoesNotDistortLoudLows() {
    Engine engine;
    CHECK(configured(engine, bassParams(9.0f)));
    const auto output = processFloat(engine, stereoSine(60.0f, 0.55f, kSampleRate * 2));
    const double fundamental = toneAmplitude(output, 60.0, kSampleRate);
    double harmonics = 0.0;
    for (int order = 2; order <= 9; ++order) {
        const double amplitude = toneAmplitude(output, 60.0 * order, kSampleRate);
        harmonics += amplitude * amplitude;
    }
    const double thdDb = 20.0 * std::log10(std::sqrt(harmonics) / fundamental);
    std::printf("  dynamic_bass thdDb=%.2f gainDb=%.2f\n", thdDb, 20.0 * std::log10(fundamental / 0.55));
    CHECK(thdDb < -50.0);
    return true;
}

bool testBassCutStaysAStaticShelf() {
    Engine engine;
    CHECK(configured(engine, bassParams(-6.0f)));
    const auto input = mixedStereo({{55.0f, 0.5f}, {12.0f, 0.05f}}, kSampleRate * 2);
    const auto output = processFloat(engine, input);
    const double bassDb = 20.0 * std::log10(toneAmplitude(output, 55.0, kSampleRate) / 0.5);
    const double subsonicDb = 20.0 * std::log10(toneAmplitude(output, 12.0, kSampleRate) / 0.05);
    std::printf("  bass_cut bassDb=%.2f subsonicDb=%.2f\n", bassDb, subsonicDb);
    CHECK(bassDb < -4.8 && bassDb > -6.5);
    CHECK(std::fabs(subsonicDb + 6.0) < 0.5);
    return true;
}

bool testBassCutIsPreservedWhenTrebleBoostNeedsProtection() {
    const auto input = mixedStereo({{55.0f, 0.1f}, {12000.0f, 0.6f}}, kSampleRate * 3);
    auto attenuationDb = [&](float trebleDb) {
        Params params = bassParams(-6.0f);
        params[kTrebleGainDb] = trebleDb;
        Engine engine;
        if (!configured(engine, params)) return 99.0;
        const auto output = processFloat(engine, input);
        return 20.0 * std::log10(toneAmplitude(output, 55.0, kSampleRate) / 0.1);
    };
    const double cutOnly = attenuationDb(0.0f);
    const double cutWithTreble = attenuationDb(9.0f);
    std::printf("  bass_cut alone=%.2f withTreble=%.2f\n", cutOnly, cutWithTreble);
    CHECK(cutOnly < -4.8 && cutOnly > -6.5);
    CHECK(std::fabs(cutWithTreble - cutOnly) < 0.3);
    return true;
}

bool testDynamicBassSupportsMonoAndDifferentSampleRates() {
    for (const int sampleRate : {44100, 96000}) {
        for (const int channels : {1, 2}) {
            Engine engine;
            const Params params = bassParams(6.0f);
            CHECK(engine.setParams(params.data(), kParamCount));
            CHECK(engine.configure(sampleRate, channels, kEncodingPcmFloat));
            std::vector<float> input(static_cast<size_t>(sampleRate * 2 * channels));
            for (int frame = 0; frame < sampleRate * 2; ++frame) {
                const double phase = 2.0 * kPi * frame / sampleRate;
                const float sample = static_cast<float>(0.05 * std::sin(55.0 * phase)
                    + 0.05 * std::sin(12.0 * phase));
                for (int channel = 0; channel < channels; ++channel) {
                    input[static_cast<size_t>(frame * channels + channel)] = sample;
                }
            }
            const auto output = processFloat(engine, input);
            const double bassDb = 20.0 * std::log10(
                toneAmplitude(output, 55.0, sampleRate, sampleRate, channels) / 0.05);
            const double subsonicDb = 20.0 * std::log10(
                toneAmplitude(output, 12.0, sampleRate, sampleRate, channels) / 0.05);
            std::printf("  bass_format rate=%d channels=%d bassDb=%.2f subsonicDb=%.2f\n",
                sampleRate, channels, bassDb, subsonicDb);
            CHECK(bassDb > 4.8 && bassDb < 6.5);
            CHECK(subsonicDb < 1.5);
            for (const float sample : output) {
                CHECK(std::isfinite(sample));
                CHECK(std::fabs(sample) <= dbToGain(-1.0f) + 1.0e-4f);
            }
        }
    }
    return true;
}

bool testLimiterDoesNotModulateWithinBassCycles() {
    Params params = neutralParams();
    params[kOutputGainDb] = 12.0f;
    params[kLimiterEnabled] = 1.0f;
    params[kLimiterCeilingDb] = -1.0f;
    Engine engine;
    CHECK(configured(engine, params));
    const auto output = processFloat(engine, stereoSine(50.0f, 0.5f, kSampleRate * 2));
    const double fundamental = toneAmplitude(output, 50.0, kSampleRate);
    double harmonics = 0.0;
    for (int order = 2; order <= 9; ++order) {
        const double amplitude = toneAmplitude(output, 50.0 * order, kSampleRate);
        harmonics += amplitude * amplitude;
    }
    const double thdDb = 20.0 * std::log10(std::sqrt(harmonics) / fundamental);
    std::printf("  limiter_bass thdDb=%.2f\n", thdDb);
    CHECK(thdDb < -40.0);
    return true;
}

bool testReleasedEngineHandlesAreInvalid() {
    EngineHandles handles;
    const int64_t token = handles.create();
    CHECK(token > 0);
    auto activeCall = handles.acquire(token);
    CHECK(activeCall != nullptr);
    CHECK(configured(*activeCall, neutralParams()));
    const std::weak_ptr<Engine> previousEngine = activeCall;

    handles.destroy(token);
    handles.destroy(token);
    CHECK(handles.acquire(token) == nullptr);
    CHECK(handles.acquire(0) == nullptr);
    CHECK(handles.acquire(-1) == nullptr);

    activeCall->reset();
    CHECK(activeCall->configured());
    activeCall.reset();
    CHECK(previousEngine.expired());

    const int64_t next = handles.create();
    CHECK(next > token);
    CHECK(handles.acquire(next) != nullptr);
    CHECK(handles.acquire(token) == nullptr);
    return true;
}

/// 把一首歌拆成三对声道，分别处理后加回去，返回和一起处理相比差了多少分贝
double splitError(const Params& params, bool linked) {
    constexpr int kFrames = kSampleRate * 2;
    constexpr int kParts = 3;
    std::vector<float> whole(kFrames * 2);
    std::array<std::vector<float>, kParts> parts;
    for (auto& part : parts) part.resize(whole.size());
    for (int i = 0; i < kFrames; ++i) {
        const double time = static_cast<double>(i) / kSampleRate;
        const double kick = std::exp(-8.0 * std::fmod(time, 0.5)) * std::sin(2.0 * kPi * 60.0 * time);
        const double voice = (std::fmod(time, 1.3) < 0.8 ? 0.45 : 0.05) * std::sin(2.0 * kPi * 440.0 * time);
        const double cymbal = 0.12 * std::sin(2.0 * kPi * 7000.0 * time);
        const std::array<std::array<double, 2>, kParts> sounds = {{{0.5 * kick, 0.45 * kick}, {0.7 * voice, 0.7 * voice}, {cymbal, -0.6 * cymbal}}};
        for (size_t part = 0; part < kParts; ++part) {
            for (size_t channel = 0; channel < 2; ++channel) {
                const auto at = static_cast<size_t>(i) * 2 + channel;
                parts[part][at] = static_cast<float>(sounds[part][channel]);
                whole[at] += parts[part][at];
            }
        }
    }
    constexpr std::array<int, 4> kCallbacks = {512, 37, 1024, 300};
    LinkedGains gains;
    gains.reserve(1024);
    std::array<Engine, kParts + 1> engines;
    for (auto& engine : engines) {
        engine.configure(kSampleRate, 2, kEncodingPcmFloat);
        engine.setParams(params.data(), kParamCount);
    }
    const auto run = [&](Engine& engine, std::vector<float>& samples, int start, int frames) {
        auto* bytes = reinterpret_cast<uint8_t*>(samples.data() + static_cast<size_t>(start) * 2);
        return engine.process(bytes, bytes, static_cast<size_t>(frames) * 2 * sizeof(float), linked ? &gains : nullptr) >= 0;
    };
    int start = 0;
    for (size_t turn = 0; start < kFrames; ++turn) {
        const int frames = std::min(kCallbacks[turn % kCallbacks.size()], kFrames - start);
        gains.begin(true);
        if (!run(engines[kParts], whole, start, frames)) return 0.0;
        gains.begin(false);
        for (size_t part = 0; part < kParts; ++part) {
            if (!run(engines[part], parts[part], start, frames)) return 0.0;
        }
        start += frames;
    }
    double difference = 0.0;
    double power = 0.0;
    for (size_t i = 0; i < whole.size(); ++i) {
        const double sum = parts[0][i] + parts[1][i] + parts[2][i];
        difference += (sum - whole[i]) * (sum - whole[i]);
        power += static_cast<double>(whole[i]) * whole[i];
    }
    return 10.0 * std::log10(std::max(difference, 1.0e-20) / power);
}

bool testLinkedEnginesAddUpToTheWholeSong() {
    Params p = neutralParams();
    p[kGraphicEqEnabled] = 1.0f;
    p[kGraphicEqGain0 + 1] = 6.0f;
    p[kGraphicEqGain0 + 5] = -4.0f;
    p[kBassGainDb] = 8.0f;
    p[kTrebleGainDb] = 5.0f;
    p[kVocalClarityAmount] = 0.6f;
    p[kStereoWidth] = 1.4f;
    p[kReverbAmount] = 0.3f;
    p[kCompressorEnabled] = 1.0f;
    p[kCompressorRatio] = 6.0f;
    p[kCompressorMakeupDb] = 9.0f;
    p[kLimiterEnabled] = 1.0f;
    const double linked = splitError(p, true);
    const double separate = splitError(p, false);
    std::printf("  difference: linked %.1f dB, separate %.1f dB\n", linked, separate);
    CHECK(linked < -50.0);
    CHECK(separate > -25.0);
    return true;
}

bool testLinkedGainsHaveRoomOrAreRefused() {
    Engine engine;
    CHECK(engine.configure(kSampleRate, 2, kEncodingPcmFloat));
    LinkedGains gains;
    std::vector<float> samples(256, 0.25f);
    auto* bytes = reinterpret_cast<uint8_t*>(samples.data());
    CHECK(engine.process(bytes, bytes, samples.size() * sizeof(float), &gains) == -1);
    gains.reserve(128);
    gains.begin(true);
    CHECK(engine.process(bytes, bytes, samples.size() * sizeof(float), &gains) == Engine::kStatusIdle);
    CHECK(samples.front() == 0.25f);
    return true;
}

} // namespace

int main() {
    const std::array<std::pair<const char*, std::function<bool()>>, 41> tests = {{
        {"released_engine_handles", testReleasedEngineHandlesAreInvalid},
        {"disabled_passthrough", testDisabledEngineIsBitExactPassthrough},
        {"neutral_transparent", testNeutralEnabledChainIsTransparentForFloat},
        {"graphic_band_gain", testGraphicBandBoostMatchesRequestedGain},
        {"partial_block_recovery", testPartialBlockRecoveryKeepsPreparedFilters},
        {"filter_type_boundary", testFilterTypeChangeWaitsForTheNextBlock},
        {"smoothed_change", testParameterChangeIsSmoothedWithoutJumps},
        {"preamp_elapsed_frames", testPreampTracksElapsedFrames},
        {"effects_callback_boundaries", testEffectsIgnoreCallbackBoundaries},
        {"fade_to_exact_pcm_bypass", testFadeToExactBypassAcrossPcmCallbacks},
        {"limiter_ceiling", testLimiterKeepsPeaksBelowCeiling},
        {"speaker_high_pass", testSpeakerHighPassRemovesUnplayableBass},
        {"speaker_loudness_continuity", testSpeakerLoudnessStartsContinuouslyAtZero},
        {"speaker_loudness_strength", testSpeakerLoudnessKeepsItsStrengthWithoutSoftStart},
        {"speaker_protection_continuity", testSpeakerProtectionSlidesWithoutClearingFilterHistory},
        {"compressor_makeup_continuity", testCompressorMakeupSlidesWithoutAnInstantGainJump},
        {"zero_width_mono", testZeroWidthCollapsesToMono},
        {"integer_round_trip", testIntegerFormatsRoundTripWhenNeutral},
        {"mono_input", testMonoInputIsSupported},
        {"extremes_bounded", testEverythingAtExtremesStaysFiniteAndBounded},
        {"invalid_params", testInvalidParamsAreRejected},
        {"disable_fades_to_idle", testDisableFadesOutToIdle},
        {"reset_to_idle", testResetToIdleDropsTailsAndFadesInAgain},
        {"loudness_shelves", testLoudnessShelvesLiftBassAndTrebleButKeepMids},
        {"bass_lifts_lows", testBassBoostLiftsLowsAtNormalLevel},
        {"bass_skips_subsonics", testBassBoostDoesNotSpendHeadroomOnSubsonics},
        {"loud_bass_keeps_mids", testLoudBassBoostKeepsMidsAtFullLevel},
        {"quiet_bass_recovers_boost", testQuietBassStillGetsFullBoostAfterLoudPassage},
        {"bass_sign_change_continuity", testBassSignChangesKeepPcmContinuous},
        {"near_zero_boost_keeps_current_attenuation", testNearZeroBoostTargetsPreserveAnAttenuationInProgress},
        {"bass_cut_static_shelf", testBassCutStaysAStaticShelf},
        {"loud_kick_punch_no_pump", testLoudKickBoostPunchesWithoutPumping},
        {"moderate_kick_full_boost", testModerateKickGetsNearlyTheFullBoost},
        {"bass_preset_no_pump", testBassPresetWithHarmonicsDoesNotPumpLoudKicks},
        {"attenuation_outside_limiter", testAttenuationIsNotUndoneByTheEnhancementLimiter},
        {"bass_cut_with_treble_boost", testBassCutIsPreservedWhenTrebleBoostNeedsProtection},
        {"bass_mono_sample_rates", testDynamicBassSupportsMonoAndDifferentSampleRates},
        {"dynamic_bass_low_distortion", testDynamicBassDoesNotDistortLoudLows},
        {"limiter_bass_low_distortion", testLimiterDoesNotModulateWithinBassCycles},
        {"linked_engines_add_up", testLinkedEnginesAddUpToTheWholeSong},
        {"linked_gains_room", testLinkedGainsHaveRoomOrAreRefused},
    }};
    int failures = 0;
    for (const auto& [name, test] : tests) {
        const bool passed = test();
        std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
        failures += passed ? 0 : 1;
    }
    return failures == 0 ? 0 : 1;
}
