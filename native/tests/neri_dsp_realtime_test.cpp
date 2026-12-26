// 音频线程上改参数和处理声音都不能分配内存，否则会偶发爆音
#include "dsp/neri_dsp_engine.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {

using namespace neri::dsp;

constexpr int kSampleRate = 48000;

thread_local bool tracking = false;
thread_local size_t allocations = 0;

void* allocate(size_t bytes) {
    if (tracking) ++allocations;
    if (void* memory = std::malloc(bytes == 0 ? 1 : bytes)) return memory;
    throw std::bad_alloc();
}

std::array<float, kParamCount> parameters(int iteration) {
    std::array<float, kParamCount> params{};
    params[kMasterEnabled] = iteration % 7 == 0 ? 0.0f : 1.0f;
    params[kGraphicEqEnabled] = 1.0f;
    params[kGraphicEqGain0 + 5] = static_cast<float>(iteration % 12);
    params[kParametricEqEnabled] = 1.0f;
    params[kParametricBand0 + kBandEnabled] = 1.0f;
    params[kParametricBand0 + kBandType] = static_cast<float>(iteration % 6);
    params[kParametricBand0 + kBandFrequencyHz] = 100.0f + static_cast<float>(iteration * 31 % 9000);
    params[kParametricBand0 + kBandQ] = 0.707f;
    params[kBassGainDb] = iteration % 2 == 0 ? 9.0f : -6.0f;
    params[kBassFrequencyHz] = 40.0f + static_cast<float>(iteration % 211);
    params[kTrebleGainDb] = iteration % 3 == 0 ? -6.0f : 9.0f;
    params[kTrebleFrequencyHz] = 1000.0f + static_cast<float>((iteration * 137) % 15001);
    params[kLoudnessBassDb] = static_cast<float>(iteration % 11);
    params[kLoudnessTrebleDb] = static_cast<float>(iteration % 5);
    params[kVirtualBassAmount] = iteration % 5 == 0 ? 0.0f : 0.6f;
    params[kVirtualBassFrequencyHz] = 50.0f + static_cast<float>(iteration % 151);
    params[kWarmthAmount] = 0.8f;
    params[kExciterAmount] = 0.5f;
    params[kStereoWidth] = 1.2f;
    params[kCrossfeedAmount] = 0.4f;
    params[kSurroundAmount] = 0.8f;
    params[kReverbAmount] = 0.8f;
    params[kReverbPreDelayMs] = static_cast<float>(iteration % 100);
    params[kSpeakerEnabled] = 1.0f;
    params[kSpeakerBassHarmonics] = 0.5f;
    params[kSpeakerHighPassHz] = 40.0f + static_cast<float>((iteration * 17) % 360);
    params[kSpeakerLoudness] = static_cast<float>(iteration % 101) / 100.0f;
    params[kSpeakerLoudnessSoftStart] = static_cast<float>(iteration / 101 % 2);
    params[kCompressorEnabled] = 1.0f;
    params[kCompressorRatio] = 3.0f;
    params[kCompressorMakeupDb] = static_cast<float>(iteration % 19);
    params[kLimiterEnabled] = 1.0f;
    return params;
}

bool staysAllocationFree(QualityMode quality) {
    Engine engine;
    auto params = parameters(1);
    params[kQualityMode] = static_cast<float>(quality);
    if (!engine.setParams(params.data(), kParamCount) || !engine.configure(kSampleRate, 2, kEncodingPcmFloat)) {
        return false;
    }
    std::array<float, 960> samples{};
    bool valid = true;
    allocations = 0;
    tracking = true;
    for (int iteration = 0; iteration < 200; ++iteration) {
        params = parameters(iteration);
        params[kQualityMode] = static_cast<float>(quality);
        for (size_t frame = 0; frame < samples.size() / 2; ++frame) {
            const double phase = 2.0 * kPi * static_cast<double>(frame) / kSampleRate;
            const auto sample = static_cast<float>(
                0.2 * std::sin(55.0 * phase) + 0.1 * std::sin(1000.0 * phase) + 0.1 * std::sin(12000.0 * phase)
            );
            samples[frame * 2] = sample;
            samples[frame * 2 + 1] = sample;
        }
        if (iteration % 50 == 49) engine.resetToIdle();
        valid = engine.setParams(params.data(), kParamCount) && valid;
        auto* bytes = reinterpret_cast<uint8_t*>(samples.data());
        valid = engine.process(bytes, bytes, sizeof(samples)) >= 0 && valid;
        for (const float sample : samples) valid = std::isfinite(sample) && valid;
    }
    tracking = false;
    std::printf("quality %d: %zu allocations, valid=%d\n", static_cast<int>(quality), allocations, valid ? 1 : 0);
    return valid && allocations == 0;
}

} // namespace

void* operator new(size_t bytes) { return allocate(bytes); }
void* operator new[](size_t bytes) { return allocate(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, size_t) noexcept { std::free(memory); }

int main() {
    bool passed = true;
    for (const auto quality : {QualityMode::Eco, QualityMode::Balanced, QualityMode::High}) {
        passed = staysAllocationFree(quality) && passed;
    }
    return passed ? 0 : 1;
}
