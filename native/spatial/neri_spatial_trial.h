#pragma once

#include "spatial/neri_spatial_map.h"

#include <vector>

namespace neri::spatial {

/**
 * 两份一样长、左右交错的声音听起来差多少，1 大约是刚刚听得出来，一样时是 0。越响的地方越算数
 *
 * 每个听觉频带里看两样：每只耳朵响了几 dB，一般人差 1 dB 才听得出；两只耳朵听到的有多像，它决定声音宽不宽、在头里还是头外。
 * 不直接比波形：相位变了波形差很多，人却听不出来
 */
double heardApart(const std::vector<float>& first, const std::vector<float>& second, int sampleRate);

/** 这首歌最适合拿来比较的 seconds 秒从第几秒开始：人声和伴奏都在，又比较响，多半是副歌。歌不够长时是 0 */
double liveliestPart(const SpatialMap& map, double seconds);

} // namespace neri::spatial
