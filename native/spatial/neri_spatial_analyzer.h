#pragma once

#include "spatial/neri_spatial_map.h"
#include "spatial/neri_spatial_song.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

namespace neri::spatial {

/** 一格一格收下占比，并成三处、取成 8 级，同时统计每一处的左右关系；收完再定这首歌的摆法 */
class SceneMaker {
public:
    SceneMaker();

    /** 接着上次的往下加。shares 是从第 cells() 格开始的占比，song 里这些格还没有丢掉 */
    void add(const SpatialSong& song, const std::vector<float>& shares);
    int cells() const { return static_cast<int>(scene_.middle.size()); }

    Scene finish(const std::vector<float>& loudness);


private:
    struct Sum {
        double ll = 0.0, rr = 0.0, re = 0.0;
    };
    using Groups = std::array<Sum, kGroups>;
    static std::optional<float> sameOf(const Groups& sums);
    /** 一格里和前后摆放有关的：人声和其余声音到耳边各有多响，乐器每个频段有多响、多该往后放 */
    struct Moment {
        float voice = 0.0f;
        float others = 0.0f;
        std::array<uint8_t, kFineBands> loud{}, want{};
    };
    /** 记下这一格的人声和其余声音各有多响 */
    void hearSinging(const SpatialSong& song, const float* shares);
    Moment momentOf(const SpatialSong& song, const float* shares) const;
    /** 一段频率，或者一段大小 */
    struct Range {
        float from, to;
    };
    static constexpr Range kBody{300.0f, 3000.0f};
    static constexpr Range kDeep{50.0f, 200.0f};
    static constexpr Range kBright{5000.0f, 12000.0f};
    /** 48 首测试歌里，中间一半的低音和高音比中音大多少 dB */
    static constexpr Range kUsualDeep{-1.4f, 3.9f};
    static constexpr Range kUsualBright{-14.8f, -10.7f};

    float backToUsual(const Range& range, const Range& usual) const;
    double heardIn(const Range& range) const;
    /** 整首收完以后，定每一格的乐器有几成到身后 */
    void placeBehind();
    /** 整首收完以后，定每一格的人声相对伴奏加多少 */
    void balanceVoice();

    Scene scene_;
    std::array<Groups, kPlaces> sums_{};
    /** 每个频带放到四周的那一份，低音不放 */
    std::array<float, kFineBands> high_{};
    /** 低音、高音各加 kRiseStep dB 时，每个频带的能量变成几倍 */
    std::array<std::array<float, 2>, kFineBands> shelves_{};
    std::array<float, kFineBands> peaky_{};
    /** 一格里的能量和波形有多高，用来算拆开摆会顶到多高 */
    struct Top {
        /** 进中置的人声和低音，照左右合成一个声道算；整格全部合起来是 together */
        float voice = 0.0f, bass = 0.0f, together = 0.0f;
        /** 到耳边的人声、低音和其余声音；整格全部是 all */
        float sung = 0.0f, deep = 0.0f, rest = 0.0f, all = 0.0f;
        /** 其余声音里只加大鼓、只加大乐器时的能量；正中和耳边的声音加低音、加高音时变成原来的几倍 */
        float drummed = 0.0f, played = 0.0f;
        std::array<float, 2> middleShelf{}, earShelf{};
        float middle = 0.0f, side = 0.0f;
    };
    /** 整首收完以后，算拆开摆会顶到多高 */
    void findTops();
    std::vector<Top> tops_;
    /** 每一格的人声和其余声音听起来各有多响，按能量 */
    std::vector<float> voice_, rest_;
    /** 每一格认出来的人声有多大把握，已经乘过它有多响 */
    std::vector<float> sure_;
    std::array<double, kFineBands> energy_{};
    /** 分块存：整首都要留到最后，连成一片的话扩容时会占两三倍 */
    std::deque<Moment> moments_;
    /** 整首的鼓和乐器左右有多像 */
    Sum drums_, others_;
    double around_ = 0.0;
    double all_ = 0.0;
};

/**
 * 边解码边喂一首歌，算出它的摆法：六种声音各占多少，再按这首歌的内容定怎么摆
 *
 * 每凑够一批就用 lanes 条线算掉，算完只留摆法，所以歌再长占用也差不多，每条线不到 20 MB。
 * 内存不够时抛出 std::bad_alloc，这时只能丢掉
 */
class SpatialAnalyzer {
public:
    /** net 要比这个对象活得久 */
    SpatialAnalyzer(double sampleRate, const SharesNet& net, int lanes) : song_(sampleRate), net_(net), lanes_(lanes) {}

    bool valid() const { return song_.valid() && lanes_ > 0; }
    void push(const float* left, const float* right, int count);

    /**
     * 整份摆法数据。一格都没有、超过 kMaxCells，或者 keepGoing 中途返回假时为空
     *
     * keepGoing 只在调用的这条线上问。之后不能再喂
     */
    std::vector<uint8_t> finish(const std::function<bool()>& keepGoing);


private:
    bool place(int to, const std::function<bool()>& keepGoing);

    SpatialSong song_;
    const SharesNet& net_;
    int lanes_;
    SceneMaker maker_;
};

} // namespace neri::spatial
