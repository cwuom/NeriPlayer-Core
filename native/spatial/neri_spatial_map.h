#pragma once

#include "spatial/neri_spatial_bands.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace neri::spatial {

/** 摆法的算法或者存法改了就加一，以前存的不再使用 */
constexpr uint32_t kAlgorithmRevision = 4;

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
    /** 其余两处有多少照原曲直接送两只耳朵，0 到 1。本来就宽的歌全都换位置，反而没有原曲开阔 */
    float near = 0.0f;
    /** 自动时左右原样铺开：乐器本来就宽，拆开再摆没有好处，或者几乎没有乐器可摆 */
    bool plain = false;

    static constexpr float kNoRoom = -40.0f;
};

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

/** 人声和伴奏的平衡，按一格一格存。中间的 0 dB 在第 32 级 */
constexpr float kBalanceStep = 0.25f;
constexpr int kBalanceMiddle = 32;
constexpr int kVoiceLevels = 64;

/** 分析的结果，还没有编码 */
struct Scene {
    Recipe recipe;
    PlaceSounds sounds{};
    /** 每格：人声相对伴奏要加多少 dB 才平衡；人声占这一刻响度的多少 */
    std::vector<uint8_t> balance, voice;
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
    /** 人声相对伴奏加这么多 dB，两边就平衡 */
    float balance(int cell) const { return static_cast<float>(scene_.balance[static_cast<size_t>(cell)] - kBalanceMiddle) * kBalanceStep; }
    /** 人声占这一刻响度的多少，0 到 1；抬人声、压伴奏时靠它保持总响度不变 */
    float voice(int cell) const { return static_cast<float>(scene_.voice[static_cast<size_t>(cell)]) / (kVoiceLevels - 1); }
    /** 这一格原曲有多响，单位 dB */
    float loudness(int frame) const { return static_cast<float>(scene_.loud[static_cast<size_t>(frame)]) * kLoudStep + kLoudFloor; }

private:
    Scene scene_;
};

} // namespace neri::spatial
