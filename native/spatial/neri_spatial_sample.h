#pragma once

#include "spatial/neri_spatial_renderer.h"

#include <vector>

namespace neri::spatial {

/**
 * 听感测试放的声音。自己合成，每次都一样，听出来的差别就只来自设置，和放什么歌无关
 *
 * 顺序不能变，应用按数字传
 */
enum class Sample : int {
    /** 木鱼左一下、中一下、右一下：听房间感、开不开阔、有没有被围着 */
    kSpread,
    /** 木鱼绕着人敲：低的部分听两只耳朵的先后，听得出头的大小 */
    kKnocks,
    /** 沙锤绕着人摇：高的部分听音色，听得出耳朵的大小和前后 */
    kShakers,
    /** 上面两种各绕一圈，一起比的时候用 */
    kTurning,
    /** 大鼓、贝斯和沙锤：听低音和高音 */
    kBeat,
};
constexpr int kSamples = 5;
constexpr int kSampleRate = 48000;
/** 约 2.7 秒一遍，首尾接得上，可以一直循环 */
constexpr int kSampleFrames = 131072;

/**
 * 用 taste 渲染给两只耳朵的一遍，左右交错，一共 kSampleFrames 帧。怎么设置都一样响，不会因为更响就觉得更好
 *
 * 走的就是放歌时的渲染，只是一定拆开摆、不按歌校准。squeezed 时全挤在正中，用来看人有没有在认真听。
 * 内存不够时抛出 std::bad_alloc
 */
std::vector<float> sampleOf(Sample which, const Taste& taste, bool squeezed);

} // namespace neri::spatial
