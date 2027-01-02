#pragma once

#include <array>
#include <complex>
#include <vector>

#include "spatial/neri_spatial_bands.h"

namespace neri::spatial {

/** 前方和环绕的音箱；左右对称，所以只分近的那只耳朵和远的那只 */
enum Speaker : int { kFrontSpeaker, kAroundSpeaker, kSpeakers };

struct ToEars {
    std::complex<float> close, far;
};

/**
 * 一个音箱在这个频率的声音到了两只耳朵变成什么样。正前方的声音不早不晚，和直接送进耳朵的对得上
 *
 * 只有两只耳朵之间的先后和强弱，加起来的能量不变。测量里尖锐的起伏来自假人头的耳廓，换成别人的耳朵只会让音色变怪；
 * 高频的相位人耳听不出来，留着反而会让前后两处的同一件乐器互相抵消
 *
 * size 是头有多大，1 和测量用的假人头一样；头越大，两只耳朵听到的先后差得越多，两侧的声音就越靠外
 */
ToEars toEars(Speaker speaker, double hz, double size = 1.0);

/**
 * 同样的声音，从前面来比从侧后方来哪些频率响一些、哪些轻一些，是乘多少。前后两处的能量加起来不变，整首歌的音色就不变
 *
 * 只留宽的起伏，谁的耳朵都差不多；尖的那些因人而异，抹掉了
 */
float turnedTone(Speaker speaker, double hz);

/** 和 earTable 一样的意思，用应用自己渲染时的头部数据算；中置不经过头部，那几项不用 */
std::array<Ear, kFineBands> ownEarTable(double size);

/**
 * 让人自己调头的大小时放的声音：环绕音箱放的一下一下的沙沙声，左边的，左右交错，首尾相接可以一直放
 *
 * 只有两百到一千多赫兹，那里最靠先后来听。size 是 0 时两只耳朵同时听到，越大越靠外。frames 是 2 的幂，不然为空
 */
std::vector<float> besideEar(double size, int frames, int sampleRate);

} // namespace neri::spatial
