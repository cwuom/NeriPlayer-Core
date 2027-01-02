#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace neri::spatial {

/** 200 Hz 以下分 8 段，200 Hz 到 16 kHz 按耳朵的分辨率分 96 段 */
constexpr int kLowBands = 8;
constexpr int kHighBands = 96;
constexpr int kFineBands = kLowBands + kHighBands;

/** 粗段：低频 4 段并一段，其余 3 段并一段，约等于一个听觉频带 */
constexpr int kLowGroups = 2;
constexpr int kSideGroups = 32;
constexpr int kGroups = kLowGroups + kSideGroups;

/** 摆位数据每格多长；和采样率无关，播放时按时间取 */
constexpr double kFrameSeconds = 1024.0 / 44100.0;

/** 坏掉的采样当成静音：一个非数就能毁掉整首的分析，或者让后面的声音全部消失 */
inline float sane(float sample) { return std::fabs(sample) < 1000.0f ? sample : 0.0f; }

constexpr int groupOf(int fine) { return fine < kLowBands ? fine / 4 : kLowGroups + (fine - kLowBands) / 3; }

/** 各段的边界，单位 Hz，比段数多一个 */
const std::array<double, kFineBands + 1>& fineEdges();

/** 一段的中心频率 */
double fineCentre(int fine);
double groupCentre(int group);

/** 在任何采样率下都约 93 毫秒的变换长度，频点才和 44.1 kHz 时对得上 */
int windowSizeFor(double sampleRate);

/** 每个频点属于哪个细段，不在 20 Hz 到 16 kHz 里的是 -1 */
std::vector<int> bandsOfBins(int fftSize, double sampleRate);

/** 声音从五个音箱到两只耳朵的平均能量和互相关，左右对称，已经按中置的平均响度归一 */
struct Ear {
    float centre, front, side;
    float frontPair, sidePair;
    float centreFrontRe, centreFrontIm;
    float centreSideRe, centreSideIm;
    float sameRe, sameIm;
    float acrossRe, acrossIm;
};

const std::array<Ear, kFineBands>& earTable();

/** 在用户自己的手机和耳机上量出来的。耳机没塞进耳朵，低音漏掉了，from 以下量不准，那里用 earTable 顶着、不补音色 */
struct MeasuredEars {
    std::array<Ear, kFineBands> bands;
    double from;
    /** 校准以后又凭耳朵调的：2 到 5 kHz 和更高的那一段各亮多少 dB。补音色时会把起伏拉平，所以单独记，不混进 bands */
    float presence = 0.0f;
    float treble = 0.0f;
    /** 低音重多少 dB。麦克风录不准低音，只能靠耳朵 */
    float bass = 0.0f;
    /** 这个频率要亮多少 dB，不含低音 */
    float tunedAt(double hz) const;
};
/** 每段依次是 centre、front、side、frontPair、sidePair、centreFrontRe、sameRe、acrossRe；没量到的低频全是 0 */
constexpr int kMeasuredParts = 8;
/** 凭耳朵调过的，末尾再多 presence、treble 和 bass 三个，各自不超过正负 kMostTuned */
constexpr int kTunedParts = 3;
constexpr float kMostTuned = 6.0f;
/** values 一共 kFineBands * kMeasuredParts 个，后面可以再跟 kTunedParts 个；数量不对、有坏值，或者 1.5 kHz 以上有没量到的，返回空 */
std::optional<MeasuredEars> measuredEars(const float* values, size_t count);

/** 音色最多补多少 dB，超出的不硬补 */
constexpr float kToneLimit = 6.0f;
/** 量出来的凹陷最多补这么多：头一转凹陷就换了频率，补多了反而尖 */
constexpr float kMeasuredLift = 2.0f;
/** 没分析过的歌，当它左右有这么像 */
float usualSame(int group);

} // namespace neri::spatial
