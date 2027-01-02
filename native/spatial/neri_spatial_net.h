#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace neri::spatial {

/**
 * 空间音频专用的小网络：看一段频谱，说出每个频带、每 46 毫秒里六种声音各占多少
 *
 * 只有几种简单运算，直接写成 C++，不依赖任何推理框架，安卓和 iPhone 结果一样。
 * 数据按“通道 × 频带 × 时间”摆，时间在最里面，向量指令沿时间走
 */
class SharesNet {
public:
    static constexpr int kInputs = 5;
    static constexpr int kInBands = 192;
    static constexpr int kOutBands = 104;
    static constexpr int kStems = 6;

    /** 前后各要多看这么多格，结果才不受切块影响 */
    static constexpr int kContext = 33;

    SharesNet() = default;
    SharesNet(const SharesNet &) = delete;
    SharesNet &operator=(const SharesNet &) = delete;

    /** 读随应用带的权重文件，格式见 neri_spatial_net.cpp。损坏或者不认识时返回假 */
    bool load(const uint8_t *file, size_t size);

    /** 直接给权重，按固定的顺序排。数量不对时返回假 */
    bool load(const float *weights, size_t count, int width, int depth);

    /** input 是 [5][192][frames]，logits 是 [6][104][frames]。同一个对象可以几条线同时用，work 各用各的 */
    template <typename Real>
    struct Work {
        std::vector<Real> a, b, up, enter, body;
    };
    template <typename Real>
    void run(const float *input, int frames, float *logits, Work<Real> &work) const;

    static size_t weightCount(int width, int depth);

    /** 每一组权重各有多少个，加起来是 weightCount */
    static std::vector<size_t> tensorSizes(int width, int depth);

private:
    struct Conv {
        int out, in;
        const float *weight, *bias;
    };
    struct Layer {
        const float *lookWeight, *lookBias;
        Conv wide, back, squeeze, widen;
        const float *mixWeight, *mixBias;
    };
    int width_ = 0, depth_ = 0;
    std::vector<float> weights_;
    const float *enterWeight_ = nullptr, *enterBias_ = nullptr, *downWeight_ = nullptr, *downBias_ = nullptr;
    const float *upWeight_ = nullptr, *upBias_ = nullptr, *headWeight_ = nullptr, *headBias_ = nullptr, *fitWeight_ = nullptr, *fitBias_ = nullptr;
    Conv skip_{};
    std::vector<Layer> layers_;
};

} // namespace neri::spatial
