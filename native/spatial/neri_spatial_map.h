#pragma once

#include "spatial/neri_spatial_bands.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace neri::spatial {

/** 摆法的算法或者存法改了就加一，以前存的不再使用 */
constexpr uint32_t kAlgorithmRevision = 6;

/** 声音摆在三处：人声和贝斯在正中，鼓在前面两侧，其余乐器在四周 */
enum Place : int { kMiddle, kFront, kAround, kPlaces };

/** 占比存成 8 级：再细耳朵听不出来 */
constexpr int kShareLevels = 8;
/** 摆位一格多长，等于响度的两格 */
constexpr int kFramesPerCell = 2;
/** 分析时第 n 格响度量的是哪一刻：窗口从第 n 格开头算起，正中晚两格 */
constexpr int kFrameDelay = 2;
/** 六个小时多一点，再长的不是歌 */
constexpr int kMaxCells = 466'000;
constexpr float kLoudStep = 2.0f;
constexpr float kLoudFloor = -70.0f;
/** 四周的乐器最多有几成搬到身后，留一点在前面才有根 */
constexpr float kMostBehind = 0.91f;

/** 用户能单独加大的六样声音 */
enum Strength { kVoiceStrength, kDrumsStrength, kBassStrength, kOthersStrength, kLowStrength, kHighStrength, kStrengths };
/** 每一样单独加 kRiseStep dB，最响的地方涨多少 dB */
using Rises = std::array<float, kStrengths>;
constexpr float kRiseStep = 6.0f;

/** 一首歌自己的摆法，分析时按这首歌的内容定 */
struct Recipe {
    /** 左右一样的鼓和乐器，轮流偏向两边最多差多少 dB；原本就宽的不用 */
    float openFront = 0.0f;
    float openAround = 0.0f;
    /** 四周那一处的反射比直达声大多少 dB；不高于 kNoRoom 时没有反射 */
    float room = -15.0f;
    /** 按这首歌校准：低音、高音各加多少 dB */
    float low = 0.0f;
    float high = 0.0f;
    /**
     * 人声相对伴奏加多少 dB，两边就平衡。整首歌只有一个值：一段一段地调，听着会忽大忽小
     */
    float lift = 0.0f;
    /** 整首歌里人声占多少响度，0 到 1；抬人声、压伴奏时靠它保持整首一样响 */
    float sung = 0.0f;
    /**
     * 按默认设置拆开摆，最响的地方到多少 dB，0 是满：正中那个声道，和所有声音合到一只耳朵以后
     *
     * 播放时照它从头到尾统一留出余量，不靠限幅器一下一下地压，不然高潮会发破、刺耳
     */
    float topMiddle = kQuiet;
    float topEar = kQuiet;
    /** 用户把某一样加大以后，这两处再涨多少。鼓声小的歌加鼓，最响的地方几乎不涨，用不着把别的都压下去 */
    Rises middleRises{};
    Rises earRises{};
    /** 其余两处有多少照原曲直接送两只耳朵，0 到 1。本来就宽的歌全都换位置，反而没有原曲开阔 */
    float near = 0.0f;
    /** 自动时左右原样铺开：乐器本来就宽，拆开再摆没有好处，或者几乎没有乐器可摆 */
    bool plain = false;

    static constexpr float kNoRoom = -40.0f;
    /** 顶到这里或者更低的，不用留余量 */
    static constexpr float kQuiet = -12.0f;
};

/** 人声比伴奏多加 more dB、整首还一样响时，两边各乘多少。sung 是人声占多少响度 */
struct Balance {
    float voice, backing;
};
Balance balanceOf(float more, float sung);
/** 六样各乘多少（按能量）时，最响的地方涨多少 dB；减小的不算，不会为了它把整首抬高 */
float riseOf(const Rises& rises, const Rises& powers);
/** 自动抬人声时，这个频率少抬多少 dB：2.5 kHz 以上最容易刺耳，只抬一半 */
float calmAt(double hz, float lift);
/** 只抬人声，这以下多半是贝斯 */
constexpr double kLiftFrom = 150.0;
/** 低音、高音各加这么多 dB 时，这个频率实际加多少 dB */
float shelfAt(double hz, float low, float high);
/** 正中的声音在这个频率有多少进中置，剩下的放在前面两侧：低音听不出方向，不用挤到一个音箱里 */
float centredAt(double hz);

/** 一处声音在一个频段里，整首歌加起来的左右关系，都除以总能量 */
struct PlaceSound {
    /** 左边比右边多多少，-1 到 1 */
    float lean = 0.0f;
    /** 左右有多像，-1 到 1；两边完全一样时是 1 */
    float same = 0.0f;
    /** 占这首歌这个频段多少，0 到 1；0 表示这一处没有声音 */
    float part = 0.0f;
};
using PlaceSounds = std::array<std::array<PlaceSound, kGroups>, kPlaces>;

/** 分析的结果，还没有编码 */
struct Scene {
    Recipe recipe;
    PlaceSounds sounds{};
    /** [格][频段]：正中占多少；剩下的里面四周占多少。都是 0 到 kShareLevels − 1 */
    std::vector<std::array<uint8_t, kFineBands>> middle, around;
    /** [格][频段]：四周的那一份有几成在身后，按平方存，小的地方更细 */
    std::vector<std::array<uint8_t, kFineBands>> behind;
    /** 每 23 毫秒有多响，按 kLoudStep 取整；播放时靠它核对位置 */
    std::vector<uint8_t> loud;

    std::vector<uint8_t> encode() const;
};

/** 一首歌的摆法，不含任何声音。解开以后只读，可以跨线程用 */
class SpatialMap {
public:
    /** 数据损坏或者不是这一版算法算的，返回空 */
    static std::shared_ptr<const SpatialMap> decode(const uint8_t* data, size_t size);

    int cells() const { return static_cast<int>(scene_.middle.size()); }
    int frames() const { return cells() * kFramesPerCell; }
    double seconds() const { return frames() * kFrameSeconds; }

    const Recipe& recipe() const { return scene_.recipe; }
    const PlaceSounds& sounds() const { return scene_.sounds; }
    /** 一格里正中占多少、四周占多少，0 到 1；剩下的是前面 */
    float middle(int cell, int band) const { return static_cast<float>(scene_.middle[static_cast<size_t>(cell)][band]) / (kShareLevels - 1); }
    float around(int cell, int band) const {
        return (1.0f - middle(cell, band)) * static_cast<float>(scene_.around[static_cast<size_t>(cell)][band]) / (kShareLevels - 1);
    }
    /** 四周的那一份有几成在身后，按能量算，0 到 kMostBehind */
    float behind(int cell, int band) const {
        const float level = static_cast<float>(scene_.behind[static_cast<size_t>(cell)][band]) / (kShareLevels - 1);
        return kMostBehind * level * level;
    }
    /** 这一格原曲有多响，单位 dB */
    float loudness(int frame) const { return static_cast<float>(scene_.loud[static_cast<size_t>(frame)]) * kLoudStep + kLoudFloor; }

private:
    Scene scene_;
};

} // namespace neri::spatial
