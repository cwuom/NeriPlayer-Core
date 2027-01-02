#pragma once

#include "spatial/neri_spatial_map.h"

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

/** 左右交错的声音按 BS.1770 有多响，单位 LUFS；一直很轻时为空 */
std::optional<double> integratedLoudness(const std::vector<float>& stereo, int sampleRate);

/** 24 位的 WAV 文件 */
std::vector<uint8_t> wavOf(const std::vector<float>& stereo, int sampleRate);

} // namespace neri::spatial
