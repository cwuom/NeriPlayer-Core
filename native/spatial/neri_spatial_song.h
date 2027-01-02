#pragma once

#include "spatial/neri_spatial_net.h"
#include "vocalsep/neri_vocalsep_fft.h"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace neri::spatial {

/**
 * 边解码边喂一首歌，算出六种声音在每个频带、每 46 毫秒各占多少
 *
 * 不保存声音。每格约 5.5 KB，算过的用 drop 丢掉，内存就不会随着歌变长
 */
class SpatialSong {
public:
    static constexpr double kCellSeconds = 2048.0 / 44100.0;

    /** 一格里原曲左右两边的能量和互相关，按输出的 104 个频带 */
    struct Stereo {
        std::array<float, SharesNet::kOutBands> ll, rr, re, im;
        /** 这一格里波形最高到多少：左右合成一个声道（加起来除以根号二），和左右里高的那边 */
        float middle = 0.0f, side = 0.0f;
    };

    explicit SpatialSong(double sampleRate);

    bool valid() const { return valid_; }
    void push(const float *left, const float *right, int count);

    /** 后面没有了，最后不满一格的按静音补齐。之后不能再喂 */
    void finish();

    int cells() const { return kept_ + static_cast<int>(stereo_.size()); }
    /** 这一格以前的占比现在就能算，再喂下去结果也不会变 */
    int settled() const;
    /** 还留着的第一格 */
    int firstKept() const { return kept_; }
    /** cell 以前的不再用了 */
    void drop(int cell);
    /** 每 23 毫秒有多响，单位 dB，每格两个。和播放时量的办法一样，用来核对位置 */
    const std::vector<float> &loudness() const { return loudness_; }
    const Stereo &stereo(int cell) const { return stereo_[static_cast<size_t>(cell - kept_)]; }

    /** 每条线的占用和它成正比：192 格约 15 MB，384 格快一成、占用多一倍 */
    static constexpr int kPiece = 192;

    /**
     * 算 [from, to) 这些格的占比，结果按 [格][种][频带] 放，同一格同一带六种加起来是 1
     *
     * lanes 条线一起算，每条一次算 kPiece 格；from 是它的倍数时，分几次算都一样。
     * keepGoing 只在调用的这条线上问，返回假就停下，这时结果是空的。内存不够时抛出 std::bad_alloc
     */
    std::vector<float> shares(const SharesNet &net, int from, int to, int lanes, const std::function<bool()> &keepGoing) const;

    /** 送进网络的样子，[5][192][count]，从第 from 格开始，超出整首的地方按静音算。给测试用 */
    void features(int from, int count, float *out) const;

private:
    struct Weight {
        int bin, band;
        float part;
    };
    struct Raw {
        std::array<std::array<float, SharesNet::kInBands>, 5> value;
    };
    static std::vector<Weight> pool(const std::vector<double> &edges, int size, double sampleRate);
    int64_t windowStart(int64_t frame) const;
    void transform();
    float loudAround(int cell) const;

    double sampleRate_;
    int size_;
    vocalsep::RealFft fft_;
    bool valid_;
    std::vector<float> window_, scratch_;
    /** 每个窗口里正中的这一段归它找最高点，前后两个窗口的接得上 */
    size_t peakFrom_ = 0, peakTo_ = 0;
    std::array<std::vector<float>, 2> input_, re_, im_;
    std::vector<Weight> fine_, coarse_;
    /** input_ 里第一个采样在歌里的位置 */
    int64_t start_ = 0;
    int64_t pushed_ = 0;
    int64_t frame_ = 0;
    std::array<std::array<float, SharesNet::kInBands>, 3> halves_[2];
    Stereo half_{};
    /** raw_ 和 stereo_ 里第一格是整首的第几格 */
    int kept_ = 0;
    std::vector<Raw> raw_;
    std::vector<Stereo> stereo_;
    std::vector<float> loudness_;
    /** 从头到每一格一共有多少能量，比格数多一个 */
    std::vector<double> energy_{0.0};
    bool finished_ = false;
};

} // namespace neri::spatial
