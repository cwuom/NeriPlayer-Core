#pragma once

#include "spatial/neri_spatial_sample.h"
#include "spatial/neri_spatial_takes.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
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

/** 听感测试的一道题：两种声音，一样长、一样响，48 kHz、16 位、各声道交错，可以一直循环。差得太少时 sounds 是空的，该换一道 */
struct Trial {
    double apart = 0.0;
    std::array<std::vector<int16_t>, 2> sounds;
};

/**
 * 用歌里的一段出题，差得不到 least 就不出。能不能听出来总是按直接给耳朵的那份算：交给系统的 5.1 到耳边什么样，应用看不到
 *
 * 首尾各淡一小会儿，从头再放时不突兀。别的参数和不能用的情况同 makeTasted
 */
std::optional<Trial> makeTrial(const std::shared_ptr<const SpatialMap>& map, const float* stereo, int frames, int sampleRate, double songSeconds, double lead, const std::array<Heard, 2>& wanted,
                               const Listener& listener, double least);

/** 没有歌可用时，用自带的声音出题 */
Trial makeTrial(Sample which, const std::array<Heard, 2>& wanted, const Listener& listener, double least);

} // namespace neri::spatial
