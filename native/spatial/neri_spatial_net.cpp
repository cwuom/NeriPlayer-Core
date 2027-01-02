#include "spatial/neri_spatial_net.h"

#include <algorithm>
#include <cstring>

namespace neri::spatial {

namespace {

template <typename Real>
struct Lanes {
    static constexpr int kSize = static_cast<int>(16 / sizeof(Real));
#if defined(__GNUC__)
    typedef Real V __attribute__((vector_size(16), aligned(alignof(Real))));
#else
    // 没有向量写法的编译器用普通循环，结果一样
    struct V {
        Real value[kSize];
        V &operator+=(const V &other) {
            for (int i = 0; i < kSize; ++i) value[i] += other.value[i];
            return *this;
        }
        friend V operator*(V v, Real scale) {
            for (int i = 0; i < kSize; ++i) v.value[i] *= scale;
            return v;
        }
    };
#endif
};

template <typename Real>
inline typename Lanes<Real>::V load(const Real *p) {
    typename Lanes<Real>::V v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

template <typename Real>
inline void store(Real *p, typename Lanes<Real>::V v) { std::memcpy(p, &v, sizeof v); }

/** out[m][t] += Σ_k weight[m][k] · in[k][t]，一次算 kRows 行、kWide 个向量宽 */
template <typename Real, int kRows, int kWide>
inline void tile(const Real *const *in, int count, const float *const *weight, Real *const *out, int from) {
    using V = typename Lanes<Real>::V;
    constexpr int n = Lanes<Real>::kSize;
    V sum[kRows][kWide];
    for (int m = 0; m < kRows; ++m) {
        for (int w = 0; w < kWide; ++w) sum[m][w] = load(out[m] + from + w * n);
    }
    for (int k = 0; k < count; ++k) {
        V x[kWide];
        for (int w = 0; w < kWide; ++w) x[w] = load(in[k] + from + w * n);
        for (int m = 0; m < kRows; ++m) {
            const Real scale = static_cast<Real>(weight[m][k]);
            for (int w = 0; w < kWide; ++w) sum[m][w] += x[w] * scale;
        }
    }
    for (int m = 0; m < kRows; ++m) {
        for (int w = 0; w < kWide; ++w) store(out[m] + from + w * n, sum[m][w]);
    }
}

template <typename Real, int kRows>
inline void rows(const Real *const *in, int count, const float *const *weight, Real *const *out, int frames) {
    constexpr int n = Lanes<Real>::kSize;
    int t = 0;
    for (; t + 4 * n <= frames; t += 4 * n) tile<Real, kRows, 4>(in, count, weight, out, t);
    for (; t + n <= frames; t += n) tile<Real, kRows, 1>(in, count, weight, out, t);
    for (; t < frames; ++t) {
        for (int m = 0; m < kRows; ++m) {
            float sum = static_cast<float>(out[m][t]);
            for (int k = 0; k < count; ++k) sum += weight[m][k] * static_cast<float>(in[k][t]);
            out[m][t] = static_cast<Real>(sum);
        }
    }
}

/** out = weight · in + bias，weight 是 [outs][ins]，每行 frames 个数 */
template <typename Real>
void multiply(const float *weight, const float *bias, int outs, int ins, const Real *const *in, Real *const *out, int frames) {
    for (int m = 0; m < outs; ++m) std::fill_n(out[m], frames, static_cast<Real>(bias ? bias[m] : 0.0f));
    int m = 0;
    const float *line[4];
    for (; m + 4 <= outs; m += 4) {
        for (int i = 0; i < 4; ++i) line[i] = weight + (m + i) * ins;
        rows<Real, 4>(in, ins, line, out + m, frames);
    }
    for (; m < outs; ++m) {
        line[0] = weight + m * ins;
        rows<Real, 1>(in, ins, line, out + m, frames);
    }
}

/** 混合通道：每个频带各做一次。act 为真时接着做激活 */
template <typename Real>
void mixChannels(const float *weight, const float *bias, int outs, int ins, const Real *in, Real *out, int bands, int frames, bool add) {
    const Real *from[256];
    Real *to[256];
    std::vector<Real> spare(add ? static_cast<size_t>(outs) * frames : 0);
    for (int f = 0; f < bands; ++f) {
        for (int c = 0; c < ins; ++c) from[c] = in + (static_cast<size_t>(c) * bands + f) * frames;
        for (int c = 0; c < outs; ++c) to[c] = add ? spare.data() + static_cast<size_t>(c) * frames : out + (static_cast<size_t>(c) * bands + f) * frames;
        multiply(weight, bias, outs, ins, from, to, frames);
        if (!add) continue;
        for (int c = 0; c < outs; ++c) {
            Real *sum = out + (static_cast<size_t>(c) * bands + f) * frames;
            for (int t = 0; t < frames; ++t) sum[t] += to[c][t];
        }
    }
}

template <typename Real>
void hardswish(Real *x, size_t count) {
    const Real three = 3, six = 6, sixth = static_cast<Real>(1.0f / 6.0f), zero = 0;
    for (size_t i = 0; i < count; ++i) {
        const Real v = x[i] + three, up = v < zero ? zero : v, in = up > six ? six : up;
        x[i] = x[i] * in * sixth;
    }
}

/** 一行卷积：out[t] += Σ_j w[j] · in[t + (j − 1)·gap]，边上按零算 */
template <typename Real>
void sweep(const Real *in, const float *w, int gap, Real *out, int frames) {
    const Real a = static_cast<Real>(w[0]), b = static_cast<Real>(w[1]), c = static_cast<Real>(w[2]);
    const int edge = std::min(gap, frames);
    const auto at = [&](int t) { return t >= 0 && t < frames ? in[t] : static_cast<Real>(0); };
    for (int t = 0; t < edge; ++t) out[t] += a * at(t - gap) + b * in[t] + c * at(t + gap);
    for (int t = edge; t < frames - gap; ++t) out[t] += a * in[t - gap] + b * in[t] + c * in[t + gap];
    for (int t = std::max(edge, frames - gap); t < frames; ++t) out[t] += a * at(t - gap) + b * in[t] + c * at(t + gap);
}

/** 每个通道自己卷：频率 5、时间 3，时间上隔 gap 格 */
template <typename Real>
void look(const float *weight, const float *bias, const Real *in, Real *out, int channels, int bands, int gap, int frames) {
    for (int c = 0; c < channels; ++c) {
        const Real *x = in + static_cast<size_t>(c) * bands * frames;
        for (int f = 0; f < bands; ++f) {
            Real *y = out + (static_cast<size_t>(c) * bands + f) * frames;
            std::fill_n(y, frames, static_cast<Real>(bias[c]));
            for (int i = std::max(0, 2 - f); i < std::min(5, bands + 2 - f); ++i) sweep(x + static_cast<size_t>(f + i - 2) * frames, weight + c * 15 + i * 3, gap, y, frames);
        }
    }
}

/** 普通卷积，频率上可以隔着取。weight 是 [outs][ins][kernel][3] */
template <typename Real>
void convolve(const float *weight, const float *bias, int outs, int ins, int kernel, int stride, int pad, const Real *in, int bands, Real *out, int frames) {
    const int outBands = (bands + 2 * pad - kernel) / stride + 1;
    for (int o = 0; o < outs; ++o) {
        for (int f = 0; f < outBands; ++f) {
            Real *y = out + (static_cast<size_t>(o) * outBands + f) * frames;
            std::fill_n(y, frames, static_cast<Real>(bias[o]));
            for (int c = 0; c < ins; ++c) {
                for (int i = 0; i < kernel; ++i) {
                    const int band = f * stride + i - pad;
                    if (band >= 0 && band < bands) sweep(in + (static_cast<size_t>(c) * bands + band) * frames, weight + ((o * ins + c) * kernel + i) * 3, 1, y, frames);
                }
            }
        }
    }
}

/** 频率放大一倍：每个频带散到 4 个。weight 是 [ins][outs][4] */
template <typename Real>
void enlarge(const float *weight, const float *bias, int ins, int outs, const Real *in, int bands, Real *out, int frames) {
    for (int o = 0; o < outs; ++o) std::fill_n(out + static_cast<size_t>(o) * bands * 2 * frames, static_cast<size_t>(bands) * 2 * frames, static_cast<Real>(bias[o]));
    std::vector<float> table(static_cast<size_t>(outs) * ins);
    for (int i = 0; i < 4; ++i) {
        for (int o = 0; o < outs; ++o) for (int c = 0; c < ins; ++c) table[o * ins + c] = weight[(c * outs + o) * 4 + i];
        const Real *from[256];
        Real *to[256];
        for (int f = 0; f < bands; ++f) {
            const int target = f * 2 + i - 1;
            if (target < 0 || target >= bands * 2) continue;
            for (int c = 0; c < ins; ++c) from[c] = in + (static_cast<size_t>(c) * bands + f) * frames;
            for (int o = 0; o < outs; ++o) to[o] = out + (static_cast<size_t>(o) * bands * 2 + target) * frames;
            const float *line[4];
            int m = 0;
            for (; m + 4 <= outs; m += 4) {
                for (int k = 0; k < 4; ++k) line[k] = table.data() + (m + k) * ins;
                rows<Real, 4>(from, ins, line, to + m, frames);
            }
            for (; m < outs; ++m) {
                line[0] = table.data() + m * ins;
                rows<Real, 1>(from, ins, line, to + m, frames);
            }
        }
    }
}

/** 每个通道一张“频带到频带”的表 */
template <typename Real>
void mixBands(const float *weight, const float *bias, int channels, int come, int go, const Real *in, Real *out, int frames) {
    const Real *from[256];
    Real *to[256];
    for (int c = 0; c < channels; ++c) {
        for (int f = 0; f < come; ++f) from[f] = in + (static_cast<size_t>(c) * come + f) * frames;
        for (int f = 0; f < go; ++f) to[f] = out + (static_cast<size_t>(c) * go + f) * frames;
        multiply(weight + static_cast<size_t>(c) * go * come, bias + c * go, go, come, from, to, frames);
    }
}

} // namespace

/*
 * 权重文件：4 字节标志 NSN1，宽、深、后面内容的校验和各 4 字节，再接权重。
 * 权重压成 8 位：每组从头开始，每 64 个共用一个倍数，先是 4 字节浮点的倍数，再是这些数本身。都是低位在前
 */
namespace {

constexpr uint8_t kMagic[4] = {'N', 'S', 'N', '1'};
constexpr size_t kHeaderSize = 16;
constexpr size_t kScaleEvery = 64;

uint32_t get32(const uint8_t *data) {
    return static_cast<uint32_t>(data[0]) | static_cast<uint32_t>(data[1]) << 8 | static_cast<uint32_t>(data[2]) << 16 | static_cast<uint32_t>(data[3]) << 24;
}

uint32_t checksum(const uint8_t *data, size_t size) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return b << 16 | a;
}

bool isShape(int width, int depth) { return width >= 8 && width <= 128 && width % 2 == 0 && depth >= 1 && depth <= 32; }

} // namespace

std::vector<size_t> SharesNet::tensorSizes(int width, int depth) {
    const size_t w = static_cast<size_t>(width), h = w / 2, low = kInBands / 4, half = kInBands / 2;
    std::vector<size_t> out{h * kInputs * 15, h, w * h * 12, w};
    for (int i = 0; i < depth; ++i) {
        out.insert(out.end(), {w * 15, w, w * 2 * w, 2 * w, w * 2 * w, w, h * w, h, h * low * low, h * low, w * h, w});
    }
    out.insert(out.end(), {w * h * 4, h, h * h, h, kStems * h * 15, kStems, kStems * half * kOutBands, static_cast<size_t>(kStems) * kOutBands});
    return out;
}

size_t SharesNet::weightCount(int width, int depth) {
    size_t sum = 0;
    for (const size_t size : tensorSizes(width, depth)) sum += size;
    return sum;
}

bool SharesNet::load(const uint8_t *file, size_t size) {
    if (file == nullptr || size < kHeaderSize || std::memcmp(file, kMagic, sizeof kMagic) != 0) return false;
    const uint32_t width = get32(file + 4), depth = get32(file + 8);
    if (width > 128 || depth > 32 || !isShape(static_cast<int>(width), static_cast<int>(depth))) return false;
    const auto sizes = tensorSizes(static_cast<int>(width), static_cast<int>(depth));
    size_t expected = kHeaderSize;
    for (const size_t count : sizes) expected += count + (count + kScaleEvery - 1) / kScaleEvery * 4;
    if (size != expected || get32(file + 12) != checksum(file + kHeaderSize, size - kHeaderSize)) return false;
    std::vector<float> weights;
    weights.reserve(weightCount(static_cast<int>(width), static_cast<int>(depth)));
    const uint8_t *next = file + kHeaderSize;
    for (const size_t count : sizes) {
        for (size_t at = 0; at < count; at += kScaleEvery) {
            const uint32_t bits = get32(next);
            float scale = 0.0f;
            std::memcpy(&scale, &bits, sizeof scale);
            next += 4;
            for (size_t i = at; i < std::min(count, at + kScaleEvery); ++i) weights.push_back(scale * static_cast<float>(static_cast<int8_t>(*next++)));
        }
    }
    return load(weights.data(), weights.size(), static_cast<int>(width), static_cast<int>(depth));
}

bool SharesNet::load(const float *weights, size_t count, int width, int depth) {
    if (!isShape(width, depth) || count != weightCount(width, depth)) return false;
    weights_.assign(weights, weights + count);
    width_ = width;
    depth_ = depth;
    const float *next = weights_.data();
    const auto take = [&](size_t n) { const float *p = next; next += n; return p; };
    const auto conv = [&](int out, int in) { const float *w = take(static_cast<size_t>(out) * in); return Conv{out, in, w, take(out)}; };
    const int h = width / 2, low = kInBands / 4, half = kInBands / 2;
    enterWeight_ = take(static_cast<size_t>(h) * kInputs * 15); enterBias_ = take(h);
    downWeight_ = take(static_cast<size_t>(width) * h * 12); downBias_ = take(width);
    layers_.clear();
    for (int i = 0; i < depth; ++i) {
        Layer l{};
        l.lookWeight = take(static_cast<size_t>(width) * 15); l.lookBias = take(width);
        l.wide = conv(width * 2, width); l.back = conv(width, width * 2); l.squeeze = conv(h, width);
        l.mixWeight = take(static_cast<size_t>(h) * low * low); l.mixBias = take(static_cast<size_t>(h) * low);
        l.widen = conv(width, h);
        layers_.push_back(l);
    }
    upWeight_ = take(static_cast<size_t>(width) * h * 4); upBias_ = take(h);
    skip_ = conv(h, h);
    headWeight_ = take(static_cast<size_t>(kStems) * h * 15); headBias_ = take(kStems);
    fitWeight_ = take(static_cast<size_t>(kStems) * half * kOutBands); fitBias_ = take(static_cast<size_t>(kStems) * kOutBands);
    return true;
}

template <typename Real>
void SharesNet::run(const float *input, int frames, float *logits, Work<Real> &work) const {
    const int h = width_ / 2, low = kInBands / 4, half = kInBands / 2;
    const size_t n = static_cast<size_t>(frames), wide = static_cast<size_t>(width_) * 2 * low * n;
    work.a.resize(std::max(static_cast<size_t>(kInputs) * kInBands * n, wide)); work.b.resize(wide);
    work.enter.resize(static_cast<size_t>(h) * half * n); work.body.resize(static_cast<size_t>(width_) * low * n); work.up.resize(static_cast<size_t>(h) * half * n);
    std::transform(input, input + static_cast<size_t>(kInputs) * kInBands * n, work.a.begin(), [](float v) { return static_cast<Real>(v); });
    Real *enter = work.enter.data(), *body = work.body.data();
    convolve(enterWeight_, enterBias_, h, kInputs, 5, 2, 2, work.a.data(), kInBands, enter, frames);
    hardswish(enter, work.enter.size());
    convolve(downWeight_, downBias_, width_, h, 4, 2, 1, enter, half, body, frames);
    hardswish(body, work.body.size());
    for (int i = 0; i < depth_; ++i) {
        const Layer &l = layers_[i];
        look(l.lookWeight, l.lookBias, body, work.a.data(), width_, low, 1 << (i % 4), frames);
        mixChannels(l.wide.weight, l.wide.bias, l.wide.out, l.wide.in, work.a.data(), work.b.data(), low, frames, false);
        hardswish(work.b.data(), wide);
        mixChannels(l.back.weight, l.back.bias, l.back.out, l.back.in, work.b.data(), body, low, frames, true);
        mixChannels(l.squeeze.weight, l.squeeze.bias, h, width_, body, work.a.data(), low, frames, false);
        mixBands(l.mixWeight, l.mixBias, h, low, low, work.a.data(), work.b.data(), frames);
        hardswish(work.b.data(), static_cast<size_t>(h) * low * n);
        mixChannels(l.widen.weight, l.widen.bias, width_, h, work.b.data(), body, low, frames, true);
    }
    Real *up = work.up.data();
    enlarge(upWeight_, upBias_, width_, h, body, low, up, frames);
    hardswish(up, work.up.size());
    mixChannels(skip_.weight, skip_.bias, h, h, enter, up, half, frames, true);
    convolve(headWeight_, headBias_, kStems, h, 5, 1, 2, up, half, work.a.data(), frames);
    mixBands(fitWeight_, fitBias_, kStems, half, kOutBands, work.a.data(), work.b.data(), frames);
    std::transform(work.b.data(), work.b.data() + static_cast<size_t>(kStems) * kOutBands * n, logits, [](Real v) { return static_cast<float>(v); });
}

template void SharesNet::run<float>(const float *, int, float *, Work<float> &) const;
#if defined(__ARM_FEATURE_FP16_VECTOR_ARITHMETIC)
template void SharesNet::run<_Float16>(const float *, int, float *, Work<_Float16> &) const;
#endif

} // namespace neri::spatial
