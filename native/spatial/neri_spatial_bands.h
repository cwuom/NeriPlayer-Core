#pragma once

#include <array>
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

/** 声音全在中置或全在正前方时，补多少 dB 才和原曲在耳边一样响；超出上限的不硬补 */
constexpr float kToneLimit = 6.0f;
float centreTone(int group);
float frontTone(int group);

} // namespace neri::spatial
