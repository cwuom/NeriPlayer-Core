#include "spatial/neri_spatial_song.h"

#include "spatial/neri_spatial_bands.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>
#include <new>
#include <system_error>
#include <thread>

namespace neri::spatial {

namespace {

/** 训练时每段 150 格，按整段的响度归一；这里取前后各 75 格 */
constexpr int kAround = 75;
/** 中间和两侧最多差这么多 dB：几乎是单声道时，小的那个只是舍入误差 */
constexpr float kFar = 50.0f;
constexpr float kTiny = 1e-10f;
constexpr double kPi = 3.14159265358979323846;

float decibels(float power) { return 10.0f * std::log10(power + kTiny); }

/** 低处一个频点一带，约 430 Hz 以后每带宽 2.5%，到 20 kHz */
std::vector<double> inputEdges() {
    constexpr int low = 40;
    constexpr double bin = 44100.0 / 4096.0;
    std::vector<double> edges;
    for (int i = 0; i < low; ++i) edges.push_back((i + 0.5) * bin);
    const int count = SharesNet::kInBands - low;
    const double ratio = std::pow(20000.0 / bin / low, 1.0 / count);
    for (int i = 0; i <= count; ++i) edges.push_back((low * std::pow(ratio, i) + 0.5) * bin);
    return edges;
}

/** 不管怎么离开，都等所有线程做完 */
struct Crew {
    std::vector<std::thread> threads;
    ~Crew() {
        for (auto &thread : threads) thread.join();
    }
};

} // namespace

std::vector<SpatialSong::Weight> SpatialSong::pool(const std::vector<double> &edges, int size, double sampleRate) {
    std::vector<Weight> out;
    const double hz = sampleRate / size;
    for (int bin = 0; bin <= size / 2; ++bin) {
        const double left = (bin - 0.5) * hz;
        for (size_t band = 0; band + 1 < edges.size(); ++band) {
            const double part = (std::min(edges[band + 1], left + hz) - std::max(edges[band], left)) / hz;
            if (part > 0.0) out.push_back({bin, static_cast<int>(band), static_cast<float>(part)});
        }
    }
    return out;
}

SpatialSong::SpatialSong(double sampleRate) : sampleRate_(sampleRate), size_(windowSizeFor(sampleRate)), fft_(size_), valid_(fft_.valid() && sampleRate >= 8000.0) {
    if (!valid_) return;
    window_.resize(static_cast<size_t>(size_));
    scratch_.resize(window_.size());
    for (int i = 0; i < size_; ++i) window_[static_cast<size_t>(i)] = static_cast<float>((0.5 - 0.5 * std::cos(2.0 * kPi * i / size_)) / std::sqrt(size_));
    for (int side = 0; side < 2; ++side) {
        re_[side].resize(window_.size() / 2 + 1);
        im_[side].resize(re_[side].size());
    }
    const auto hop = static_cast<size_t>(std::ceil(1024.0 * sampleRate / 44100.0));
    peakFrom_ = (window_.size() - hop) / 2;
    peakTo_ = peakFrom_ + hop;
    fine_ = pool(inputEdges(), size_, sampleRate);
    coarse_ = pool({fineEdges().begin(), fineEdges().end()}, size_, sampleRate);
    // 窗口比 93 毫秒长一点时，第一格要从歌开始以前取起
    start_ = std::min<int64_t>(0, windowStart(0));
    for (auto &side : input_) side.assign(static_cast<size_t>(-start_), 0.0f);
}

/** 窗口的正中和 44.1 kHz 时对齐：能用的窗口长度只有几种，别的采样率下不会正好是 93 毫秒 */
int64_t SpatialSong::windowStart(int64_t frame) const { return std::llround(static_cast<double>(frame + 2) * 1024.0 * sampleRate_ / 44100.0) - size_ / 2; }

void SpatialSong::push(const float *left, const float *right, int count) {
    for (int side = 0; side < 2; ++side) {
        const float *from = side == 0 ? left : right;
        std::transform(from, from + count, std::back_inserter(input_[side]), sane);
    }
    pushed_ += count;
    while (start_ + static_cast<int64_t>(input_[0].size()) >= windowStart(frame_) + size_) transform();
    const int64_t used = windowStart(frame_) - start_;
    if (used < 16 * size_) return;
    for (auto &side : input_) side.erase(side.begin(), side.begin() + static_cast<ptrdiff_t>(used));
    start_ += used;
}

void SpatialSong::finish() {
    const int64_t end = pushed_;
    const double hop = 1024.0 * sampleRate_ / 44100.0;
    const std::vector<float> silence(static_cast<size_t>(2 * size_), 0.0f);
    // 一次只补到够算下一格，两格才凑成一个摆位，补多了停不到偶数上
    while (end > 0 && (static_cast<double>(frame_) * hop < static_cast<double>(end) || frame_ % 2 != 0)) push(silence.data(), silence.data(), static_cast<int>(windowStart(frame_) + size_ - pushed_));
    finished_ = true;
}

void SpatialSong::transform() {
    const size_t from = static_cast<size_t>(windowStart(frame_) - start_);
    for (int side = 0; side < 2; ++side) {
        const float *in = input_[side].data() + from;
        for (size_t i = 0; i < scratch_.size(); ++i) scratch_[i] = in[i] * window_[i];
        fft_.forward(scratch_.data(), re_[side].data(), im_[side].data());
    }
    const int half = static_cast<int>(frame_ % 2);
    auto &cell = halves_[half];
    for (auto &row : cell) row.fill(0.0f);
    if (half == 0) half_ = {};
    const auto *left = input_[0].data() + from, *right = input_[1].data() + from;
    for (size_t i = peakFrom_; i < peakTo_; ++i) {
        half_.middle = std::max(half_.middle, std::fabs(left[i] + right[i]) * 0.70710678f);
        half_.side = std::max({half_.side, std::fabs(left[i]), std::fabs(right[i])});
    }
    std::vector<float> &ll = re_[0];
    const auto power = [&](int bin) {
        const float lr = ll[bin], li = im_[0][bin], rr = re_[1][bin], ri = im_[1][bin];
        return std::array<float, 4>{lr * lr + li * li, rr * rr + ri * ri, lr * rr + li * ri, li * rr - lr * ri};
    };
    for (const Weight &w : fine_) {
        const auto p = power(w.bin);
        for (int i = 0; i < 3; ++i) cell[i][w.band] += w.part * p[i];
    }
    float whole = 0.0f;
    for (const Weight &w : coarse_) {
        const auto p = power(w.bin);
        whole += w.part * (p[0] + p[1]);
        half_.ll[w.band] += w.part * p[0];
        half_.rr[w.band] += w.part * p[1];
        half_.re[w.band] += w.part * p[2];
        half_.im[w.band] += w.part * p[3];
    }
    loudness_.push_back(10.0f * std::log10(whole / static_cast<float>(size_) + 1e-20f));
    ++frame_;
    if (half == 0) return;
    stereo_.push_back(half_);
    Raw &raw = raw_.emplace_back();
    for (int band = 0; band < SharesNet::kInBands; ++band) {
        const float l = halves_[0][0][band] + halves_[1][0][band], r = halves_[0][1][band] + halves_[1][1][band], lr = halves_[0][2][band] + halves_[1][2][band], both = l + r;
        const float before = halves_[0][0][band] + halves_[0][1][band], after = halves_[1][0][band] + halves_[1][1][band];
        raw.value[0][band] = decibels(std::max(both + 2.0f * lr, 0.0f) / 2.0f);
        raw.value[1][band] = decibels(std::max(both - 2.0f * lr, 0.0f) / 2.0f);
        raw.value[2][band] = (l - r) / (both + kTiny);
        raw.value[3][band] = 2.0f * lr / (both + kTiny);
        raw.value[4][band] = (after - before) / (both + kTiny);
    }
    double nearby = 0.0;
    for (int band = 0; band < SharesNet::kInBands; ++band) nearby += std::pow(10.0, raw.value[0][band] / 10.0) + std::pow(10.0, raw.value[1][band] / 10.0);
    energy_.push_back(energy_.back() + nearby);
}

int SpatialSong::settled() const { return finished_ ? cells() : std::max(0, cells() - SharesNet::kContext - kAround); }

void SpatialSong::drop(int cell) {
    const int count = std::clamp(cell - kept_, 0, static_cast<int>(raw_.size()));
    raw_.erase(raw_.begin(), raw_.begin() + count);
    stereo_.erase(stereo_.begin(), stereo_.begin() + count);
    kept_ += count;
}

/** 这一格附近约 7 秒有多响，单位 dB；开头和结尾也凑满同样长的一段 */
float SpatialSong::loudAround(int cell) const {
    const int n = cells(), from = std::clamp(cell - kAround, 0, std::max(0, n - 2 * kAround)), to = std::min(n, from + 2 * kAround);
    return decibels(static_cast<float>((energy_[to] - energy_[from]) / (to - from)));
}

void SpatialSong::features(int from, int count, float *out) const {
    for (int t = 0; t < count; ++t) {
        const int cell = from + t;
        const Raw *raw = cell >= 0 && cell < cells() ? &raw_[static_cast<size_t>(cell - kept_)] : nullptr;
        const float loud = raw != nullptr ? loudAround(cell) : 0.0f;
        for (int kind = 0; kind < SharesNet::kInputs; ++kind) {
            float *row = out + static_cast<size_t>(kind) * SharesNet::kInBands * count + t;
            for (int band = 0; band < SharesNet::kInBands; ++band, row += count) {
                if (raw == nullptr) *row = 0.0f;
                else if (kind >= 2) *row = raw->value[kind][band];
                else *row = std::max((std::max(raw->value[kind][band], raw->value[1 - kind][band] - kFar) - loud + 45.0f) / 30.0f, -1.5f);
            }
        }
    }
}

std::vector<float> SpatialSong::shares(const SharesNet &net, int from, int to, int lanes, const std::function<bool()> &keepGoing) const {
    constexpr int bands = SharesNet::kOutBands, stems = SharesNet::kStems, margin = SharesNet::kContext;
    // 别的线可能把活都领走，所以先问一次
    if (!keepGoing()) return {};
    const int total = cells();
    std::vector<float> out(static_cast<size_t>(to - from) * stems * bands);
    std::atomic<int> next{from};
    std::atomic<bool> going{true}, full{false};
    const auto pieces = [&](bool asks) {
#if defined(__ARM_FEATURE_FP16_VECTOR_ARITHMETIC)
        SharesNet::Work<_Float16> room;
#else
        SharesNet::Work<float> room;
#endif
        std::vector<float> in, logits;
        for (int at = next.fetch_add(kPiece); at < to && going; at = next.fetch_add(kPiece)) {
            if (asks && !keepGoing()) {
                going = false;
                return;
            }
            // 第一块前面、最后一块后面没有东西，和训练时一样按边上是零处理
            const int first = std::max(0, at - margin), last = std::min(total, at + kPiece + margin), count = last - first;
            in.resize(static_cast<size_t>(SharesNet::kInputs) * SharesNet::kInBands * count);
            logits.resize(static_cast<size_t>(stems) * bands * count);
            features(first, count, in.data());
            net.run(in.data(), count, logits.data(), room);
            for (int cell = at; cell < std::min(to, at + kPiece); ++cell) {
                float *row = out.data() + static_cast<size_t>(cell - from) * stems * bands;
                for (int band = 0; band < bands; ++band) {
                    std::array<float, SharesNet::kStems> value{};
                    float top = -1e9f, sum = 0.0f;
                    for (int stem = 0; stem < stems; ++stem) top = std::max(top, value[stem] = logits[(static_cast<size_t>(stem) * bands + band) * count + (cell - first)]);
                    for (float &v : value) sum += v = std::exp(v - top);
                    for (int stem = 0; stem < stems; ++stem) row[stem * bands + band] = value[stem] / sum;
                }
            }
        }
    };
    // 异常离开线程会让整个应用退出，记下来回到调用的线上再抛
    const auto work = [&](bool asks) {
        try {
            pieces(asks);
        } catch (const std::bad_alloc &) {
            full = true;
            going = false;
        }
    };
    {
        Crew crew;
        crew.threads.reserve(static_cast<size_t>(std::max(0, lanes - 1)));
        try {
            for (int lane = 1; lane < lanes; ++lane) crew.threads.emplace_back(work, false);
        } catch (const std::system_error &) {
            // 开不出更多线程，已有的几条慢一点也能做完
        }
        work(true);
    }
    if (full) throw std::bad_alloc();
    if (!going) out.clear();
    return out;
}

} // namespace neri::spatial
