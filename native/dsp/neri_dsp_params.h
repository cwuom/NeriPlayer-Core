#pragma once

namespace neri::dsp {

// Kotlin 的 NeriDspParams 与这里的下标逐项一致，有测试读这个文件核对；Rust 的常量在编译时由这个文件生成。
// 只在末尾追加，改动时同时提升版本号
constexpr int kParamLayoutVersion = 3;
constexpr int kGraphicBandCount = 10;
constexpr int kParametricBandCount = 10;
constexpr int kParametricBandStride = 5;

enum ParametricBandField : int {
    kBandEnabled = 0,
    kBandType = 1,
    kBandFrequencyHz = 2,
    kBandGainDb = 3,
    kBandQ = 4,
};

enum Param : int {
    kMasterEnabled = 0,
    kQualityMode = 1,
    kPreampDb = 2,
    kOutputGainDb = 3,
    kLimiterEnabled = 4,
    kLimiterCeilingDb = 5,
    kLimiterReleaseMs = 6,
    kDitherEnabled = 7,
    kGraphicEqEnabled = 8,
    kGraphicEqGain0 = 9,
    kParametricEqEnabled = kGraphicEqGain0 + kGraphicBandCount,
    kParametricBand0 = kParametricEqEnabled + 1,
    kBassGainDb = kParametricBand0 + kParametricBandCount * kParametricBandStride,
    kBassFrequencyHz,
    kTrebleGainDb,
    kTrebleFrequencyHz,
    kVirtualBassAmount,
    kVirtualBassFrequencyHz,
    kWarmthAmount,
    kExciterAmount,
    kExciterFrequencyHz,
    kVocalClarityAmount,
    kVocalRemovalAmount,
    kStereoWidth,
    kMonoBassFrequencyHz,
    kMonoMix,
    kChannelSwap,
    kCrossfeedAmount,
    kSurroundAmount,
    kReverbAmount,
    kReverbRoomSize,
    kReverbDamping,
    kReverbPreDelayMs,
    kCompressorEnabled,
    kCompressorThresholdDb,
    kCompressorRatio,
    kCompressorAttackMs,
    kCompressorReleaseMs,
    kCompressorKneeDb,
    kCompressorMakeupDb,
    kSpeakerEnabled,
    kSpeakerHighPassHz,
    kSpeakerBassHarmonics,
    kSpeakerLoudness,
    kSpeakerClarity,
    kSpeakerStereoExpand,
    // 响度补偿的低频和高频搁架增益，由控制端按播放器音量算好；不用时保持 0
    kLoudnessBassDb,
    kLoudnessTrebleDb,
    // 1 时扬声器响度从压缩比 1 起步，拖离零点不会跳变；0 时一开始就是 2.5，中段更响。
    // 桌面端用 1，手机端用 0，两端的听感都和共用之前一样
    kSpeakerLoudnessSoftStart,
    kParamCount
};

static_assert(kSpeakerStereoExpand == 103, "existing parameters must keep their positions");
static_assert(kParamCount == 107, "parameter layout changed: update Kotlin NeriDspParams and the count in NeriSound.h");
static_assert(kBassGainDb == 70 && kStereoWidth == 81, "parameter layout changed: update Kotlin NeriDspParams and the count in NeriSound.h");
static_assert(kCompressorEnabled == 91 && kSpeakerEnabled == 98, "parameter layout changed: update Kotlin NeriDspParams and the count in NeriSound.h");

enum class QualityMode : int {
    Eco = 0,
    Balanced = 1,
    High = 2,
};

inline constexpr float kGraphicBandFrequenciesHz[kGraphicBandCount] = {
    31.25f, 62.5f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f
};

inline constexpr float kLoudnessBassHz = 120.0f;
inline constexpr float kLoudnessTrebleHz = 10000.0f;

} // namespace neri::dsp
