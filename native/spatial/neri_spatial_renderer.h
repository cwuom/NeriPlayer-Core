#pragma once

#include "spatial/neri_spatial_map.h"
#include "vocalsep/neri_vocalsep_fft.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace neri::spatial {

/** 边放边核对放的是不是算过的那一版，并找出两边差几格；拿响度的起伏比，所以调过音量也认得 */
class SpatialAlignment {
public:
    static constexpr int kReach = 8;

    void reset();
    /** at：这一格在摆法数据里的位置（还没加差值）；loudness：正在放的这一格有多响，单位 dB */
    void add(const SpatialMap& map, double at, float loudness);

    /** 播放位置要加上这么多格 */
    double shift() const { return shift_; }
    /** 对不上时为 false，这时不能用摆法数据 */
    bool matches() const { return matches_; }

private:
    static constexpr int kLags = 2 * kReach + 1;
    struct Sums {
        double s = 0.0, ss = 0.0, xs = 0.0;
    };
    void decide();

    std::array<Sums, kLags> sums_{};
    double weight_ = 0.0, x_ = 0.0, xx_ = 0.0;
    int seen_ = 0;
    double shift_ = 0.0;
    bool matches_ = true;
};

/** 六个声道一起压，超过上限前就开始收，不改变方向感 */
class SpatialLimiter {
public:
    static constexpr int kStep = 64;
    static constexpr int kAhead = 4;
    static constexpr float kCeiling = 0.98f;

    explicit SpatialLimiter(double sampleRate);
    void reset();
    /** peaks[0] 是马上要输出的一小段，后面是接下来的几段；返回这一小段末尾的增益 */
    float next(const float* peaks);
    float gain() const { return gain_; }

private:
    float gain_ = 1.0f;
    float release_;
};

/**
 * 把双声道的歌按摆法数据变成 5.1：左前、右前、中置、低音（恒为 0）、左环绕、右环绕
 *
 * 输出第 n 帧对应输入第 n 帧，不提前也不推后；代价是要多喂 latency() 帧才能取到同样多的输出。
 * 构造以后不再分配内存，可以在实时音频线程里用；同一个实例不能被多个线程同时使用
 */
class SpatialRenderer {
public:
    static constexpr int kChannels = 6;
    /** 整体留 2 dB 余量：人声集中到一个声道后峰值更高，不留就要靠限幅器一直压着，听起来忽大忽小 */
    static constexpr float kHeadroom = 0.794f;

    /** maxBlock：一次最多喂多少帧 */
    SpatialRenderer(std::shared_ptr<const SpatialMap> map, double sampleRate, int maxBlock);

    bool valid() const { return valid_; }
    /** 取第一帧之前要多喂多少 */
    int latency() const { return size_ + SpatialLimiter::kStep * SpatialLimiter::kAhead; }

    /** 从歌的这个位置重新开始，已经核对出来的时间差留着 */
    void start(double songSeconds);
    /** 再喂 count 帧，最多 maxBlock；返回实际收下的帧数，放不下时先取走一些输出 */
    int push(const float* left, const float* right, int count);
    /** 后面没有了：把剩下的都算完 */
    void finish();
    /** 现在能取多少帧 */
    int available() const;
    /** 取出最多 count 帧，六声道交错；返回实际帧数 */
    int pull(float* out, int count);

    const SpatialAlignment& alignment() const { return alignment_; }
    /**
     * 连着约 10 秒都对不上时为 false：放的多半是另一份录音，应该换回原来的双声道
     *
     * 对不上时这里只放前面两个声道，但系统仍按 5.1 渲染，听起来和直接放立体声不一样
     */
    bool fits() const { return strayed_ < kStrayLimit; }
    /** 限幅器收得最多的一次，1 表示从没收过 */
    float lowestGain() const { return lowestGain_; }

private:
    struct Spread {
        int low, high;
        float weight;
    };
    /** 一格 1024/44100 秒，430 格约 10 秒。中间短暂对不上的会自己恢复，不算 */
    static constexpr int kStrayLimit = 430;
    /** finish 要补多少静音，才能把已经收下的都推出来 */
    int tail() const { return size_ + SpatialLimiter::kStep * (SpatialLimiter::kAhead + 1); }
    void block();
    void shape(double at);
    void spread(const std::vector<Spread>& table, const float* bands, std::vector<float>& bins, size_t from = 0) const;
    void emit();

    std::shared_ptr<const SpatialMap> map_;
    double sampleRate_;
    int maxBlock_;
    int size_;
    int hop_;
    vocalsep::RealFft fft_;
    bool valid_;

    std::vector<int> bands_;
    std::vector<float> window_;
    std::vector<Spread> centreSpread_, sideSpread_, toneSpread_;
    /** 前面这么多个频点是低音，不分给中置和环绕 */
    size_t bassBins_ = 0;
    std::array<float, kGroups> neutral_{};

    std::array<std::vector<float>, 2> input_;
    int filled_ = 0;
    std::array<std::vector<float>, 2> re_, im_;
    std::vector<float> scratch_, outRe_, outIm_;
    std::vector<float> centreGain_, centreTone_, restTone_;
    std::array<std::vector<float>, 2> sideGain_;

    /** 五个有声音的声道，前面是已经完整的，后面还在叠加 */
    std::array<std::vector<float>, 5> mixed_;
    std::vector<float> peaks_;
    int ready_ = 0;
    int strayed_ = 0;

    std::vector<float> queue_;
    int queued_ = 0;
    int queueStart_ = 0;

    double origin_ = 0.0;
    int64_t blocks_ = 0;
    int64_t pushed_ = 0;
    int64_t emitted_ = 0;
    int skip_ = 0;
    bool finished_ = false;
    float trust_ = 1.0f;
    double shift_ = 0.0;
    float lowestGain_ = 1.0f;

    SpatialAlignment alignment_;
    SpatialLimiter limiter_;
};

} // namespace neri::spatial
