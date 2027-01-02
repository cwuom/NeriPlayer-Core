#pragma once

#include "spatial/neri_spatial_map.h"
#include "spatial/neri_spatial_renderer.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace neri::spatial {

/** 原始立体声；六种乐器摆好位置，由自己渲染给两只耳朵；再加上房间反射 */
enum Take : int { kOriginalTake, kPlacedTake, kRoomTake, kTakes };
constexpr int kTakeRate = 48000;

/**
 * 同一段音乐的三种放法，开发时用来对比
 *
 * 都是 48 kHz 双声道、左右交错，一帧对一帧，按 BS.1770 一样响。自动平衡和个人设置全关着，也没有限幅，差别只来自摆位和反射
 */
using Takes = std::array<std::vector<float>, kTakes>;

/**
 * @param stereo 左右交错，第一帧在歌里的 songSeconds 处
 * @param lead 开头这么多秒只用来热身，不放进结果里：反射要攒起来才和平时听到的一样
 * @return 采样率不支持、没有声音或者只有热身那一段时为空
 */
std::optional<Takes> makeTakes(const std::shared_ptr<const SpatialMap>& map, const float* stereo, int frames, int sampleRate, double songSeconds, double lead);

/** 听感测试里的声音都这么响，单位 LUFS。比一般的歌轻一些，戴着听不会吓一跳 */
constexpr double kListeningLoudness = -20.0;

/** 听感测试里的一种声音：怎么设置。squeezed 时全挤在正中，用来看人有没有在认真听 */
struct Heard {
    Taste taste;
    bool squeezed = false;
};

/** 放给谁听：直接给两只耳朵，或者 5.1 交给系统。ears 是这副耳机校准过的结果，只对交给系统的有用 */
struct Listener {
    Room room = Room::kOwn;
    std::optional<MeasuredEars> ears{};

    int channels() const { return room == Room::kOwn ? SpatialRenderer::kEars : SpatialRenderer::kChannels; }
};

/**
 * 同一段音乐按 wanted 里的每一种各渲染一遍，次序一样，用来盲听比较。几种同时算，一种一个线程
 *
 * 都是 48 kHz、各声道交错，一帧对一帧，一样响，一般是 kListeningLoudness，起伏特别大的歌轻一些；别的参数和不能用的情况同 makeTakes
 */
std::optional<std::vector<std::vector<float>>> makeTasted(const std::shared_ptr<const SpatialMap>& map, const float* stereo, int frames, int sampleRate, double songSeconds, double lead,
                                                          const std::vector<Heard>& wanted, const Listener& listener);

/** 全挤到正中：两个声道的两边一样，六个声道的只剩中置 */
void squeeze(std::vector<float>& sound, int channels);

/** 各声道交错的声音按 BS.1770 有多响，单位 LUFS，六个声道的环绕多算 1.5 dB、低音炮不算；一直很轻时为空 */
std::optional<double> integratedLoudness(const std::vector<float>& sound, int sampleRate, int channels = 2);

/** 24 位的 WAV 文件 */
std::vector<uint8_t> wavOf(const std::vector<float>& stereo, int sampleRate);

} // namespace neri::spatial
