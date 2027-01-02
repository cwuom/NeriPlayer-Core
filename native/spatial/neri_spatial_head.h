#pragma once

#include <array>
#include <complex>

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
 */
ToEars toEars(Speaker speaker, double hz);

/**
 * 同样的声音，从前面来比从侧后方来哪些频率响一些、哪些轻一些，是乘多少。前后两处的能量加起来不变，整首歌的音色就不变
 *
 * 只留宽的起伏，谁的耳朵都差不多；尖的那些因人而异，抹掉了
 */
float turnedTone(Speaker speaker, double hz);

/** 和 earTable 一样的意思，用应用自己渲染时的头部数据算；中置不经过头部，那几项不用 */
const std::array<Ear, kFineBands>& ownEarTable();

} // namespace neri::spatial
