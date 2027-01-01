#include "spatial/neri_spatial_renderer.h"

#include <algorithm>
#include <cmath>

namespace neri::spatial {

namespace {

constexpr float kRoot2 = 1.41421356237f;
constexpr double kPi = 3.14159265358979323846;
/** 汉宁窗用两次、步长四分之一，叠起来正好是 1.5 */
constexpr float kOverlap = 1.5f;
/** 对得上和对不上之间，半秒走完 */
constexpr float kTrustStep = 1.0f / 22.0f;

float gainOf(float db) { return std::pow(10.0f, db / 20.0f); }

} // namespace

void SpatialAlignment::reset() { *this = SpatialAlignment(); }

void SpatialAlignment::add(const SpatialMap& map, double at, float loudness) {
    // 约 8 秒的记忆
    constexpr double kKeep = 1.0 - 1.0 / 344.0;
    // 太轻的一律当成一样轻，不然一小段静音的分量比整段音乐还大
    constexpr double kFloor = -50.0;
    const double x = std::max(static_cast<double>(loudness), kFloor);
    weight_ = weight_ * kKeep + 1.0;
    x_ = x_ * kKeep + x;
    xx_ = xx_ * kKeep + x * x;
    for (int lag = 0; lag < kLags; ++lag) {
        const double position = std::clamp(at + lag - kReach, 0.0, static_cast<double>(map.frames() - 1));
        const int low = static_cast<int>(position);
        const int high = std::min(low + 1, map.frames() - 1);
        const double part = position - low;
        const double s = std::max(map.loudness(low) * (1.0 - part) + map.loudness(high) * part, kFloor);
        Sums& sums = sums_[lag];
        sums.s = sums.s * kKeep + s;
        sums.ss = sums.ss * kKeep + s * s;
        sums.xs = sums.xs * kKeep + x * s;
    }
    if (++seen_ >= 64 && seen_ % 8 == 0) {
        decide();
    }
}

void SpatialAlignment::decide() {
    const double xVar = xx_ / weight_ - (x_ / weight_) * (x_ / weight_);
    std::array<double, kLags> r{};
    int best = 0;
    for (int lag = 0; lag < kLags; ++lag) {
        const Sums& sums = sums_[lag];
        const double mean = sums.s / weight_;
        const double var = sums.ss / weight_ - mean * mean;
        const double both = sums.xs / weight_ - mean * x_ / weight_;
        r[lag] = both / std::sqrt(std::max(var, 0.1) * std::max(xVar, 0.1));
        best = r[lag] > r[best] ? lag : best;
    }
    // 响度几乎不变的段落看不出对不对，维持原来的判断
    if (xVar < 2.0) {
        return;
    }
    if (r[best] < 0.5) {
        matches_ = false;
    } else if (r[best] > 0.75 && best > 0 && best < kLags - 1) {
        matches_ = true;
        const double bend = r[best - 1] - 2.0 * r[best] + r[best + 1];
        const double part = bend < -1e-9 ? std::clamp(0.5 * (r[best - 1] - r[best + 1]) / bend, -0.5, 0.5) : 0.0;
        shift_ = best - kReach + part;
    }
}

SpatialLimiter::SpatialLimiter(double sampleRate) : release_(static_cast<float>(1.0 - std::exp(-kStep / (0.15 * sampleRate)))) {}

void SpatialLimiter::reset() { gain_ = 1.0f; }

float SpatialLimiter::next(const float* peaks) {
    float target = 1.0f;
    for (int i = 0; i <= kAhead; ++i) {
        const float allowed = peaks[i] > kCeiling ? kCeiling / peaks[i] : 1.0f;
        if (allowed >= gain_) {
            continue;
        }
        // 越远的峰值留给它的步数越多，走到那一段的开头正好够低
        const auto steps = static_cast<float>(std::max(i, 1));
        target = std::min(target, gain_ + (allowed - gain_) / steps);
    }
    if (target < gain_) {
        gain_ = target;
    } else {
        float ceiling = 1.0f;
        for (int i = 0; i <= kAhead; ++i) {
            ceiling = std::min(ceiling, peaks[i] > kCeiling ? kCeiling / peaks[i] : 1.0f);
        }
        gain_ = std::min(gain_ + (1.0f - gain_) * release_, std::max(gain_, ceiling));
    }
    return gain_;
}

SpatialRenderer::SpatialRenderer(std::shared_ptr<const SpatialMap> map, double sampleRate, int maxBlock)
    : map_(std::move(map)), sampleRate_(sampleRate), maxBlock_(std::max(1, maxBlock)), size_(windowSizeFor(sampleRate)), hop_(size_ / 4),
      fft_(size_), valid_(map_ != nullptr && map_->frames() > 0 && sampleRate >= 8000.0 && sampleRate <= 384000.0 && fft_.valid()),
      bands_(bandsOfBins(size_, sampleRate)), window_(static_cast<size_t>(size_)), limiter_(sampleRate) {
    const int bins = size_ / 2 + 1;
    for (int i = 0; i < size_; ++i) {
        window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / size_));
    }
    const auto between = [&](int count, auto centreOf) {
        std::vector<Spread> table(static_cast<size_t>(bins));
        for (int bin = 0; bin < bins; ++bin) {
            const double hz = bin * sampleRate / size_;
            int high = 0;
            while (high < count && centreOf(high) < hz) {
                ++high;
            }
            const int low = std::max(0, high - 1);
            high = std::min(high, count - 1);
            const double width = centreOf(high) - centreOf(low);
            table[bin] = {low, high, width > 0.0 ? static_cast<float>((hz - centreOf(low)) / width) : 0.0f};
        }
        return table;
    };
    centreSpread_ = between(kHighBands, [](int band) { return fineCentre(band + kLowBands); });
    sideSpread_ = between(kSideGroups, [](int group) { return groupCentre(group + kLowGroups); });
    toneSpread_ = between(kGroups, [](int group) { return groupCentre(group); });
    while (bassBins_ < static_cast<size_t>(bins) && static_cast<double>(bassBins_) * sampleRate / size_ < fineEdges()[kLowBands]) {
        ++bassBins_;
    }
    for (int group = 0; group < kGroups; ++group) {
        neutral_[group] = gainOf(frontTone(group));
    }
    for (int channel = 0; channel < 2; ++channel) {
        input_[channel].resize(static_cast<size_t>(size_));
        re_[channel].resize(static_cast<size_t>(bins));
        im_[channel].resize(static_cast<size_t>(bins));
        sideGain_[channel].resize(static_cast<size_t>(bins));
    }
    scratch_.resize(static_cast<size_t>(size_));
    outRe_.resize(static_cast<size_t>(bins));
    outIm_.resize(static_cast<size_t>(bins));
    centreGain_.resize(static_cast<size_t>(bins));
    centreTone_.resize(static_cast<size_t>(bins));
    restTone_.resize(static_cast<size_t>(bins));
    const int held = size_ + hop_ + SpatialLimiter::kStep * (SpatialLimiter::kAhead + 2);
    for (auto& channel : mixed_) {
        channel.resize(static_cast<size_t>(held));
    }
    peaks_.resize(static_cast<size_t>(held / SpatialLimiter::kStep + 1));
    queue_.resize(static_cast<size_t>(maxBlock_ + 4 * size_) * kChannels);
    start(0.0);
}

void SpatialRenderer::start(double songSeconds) {
    origin_ = songSeconds;
    // 前面垫静音，第一帧也被四个窗口完整盖住
    filled_ = size_ - hop_;
    for (int channel = 0; channel < 2; ++channel) {
        std::fill(input_[channel].begin(), input_[channel].end(), 0.0f);
    }
    for (auto& channel : mixed_) {
        std::fill(channel.begin(), channel.end(), 0.0f);
    }
    ready_ = 0;
    queued_ = 0;
    queueStart_ = 0;
    blocks_ = 0;
    pushed_ = 0;
    emitted_ = 0;
    skip_ = size_ - hop_;
    finished_ = false;
    shift_ = alignment_.shift();
    trust_ = alignment_.matches() ? 1.0f : 0.0f;
    limiter_.reset();
}

int SpatialRenderer::available() const { return queued_; }

int SpatialRenderer::push(const float* left, const float* right, int count) {
    if (!valid_ || finished_) {
        return 0;
    }
    int taken = 0;
    while (taken < count) {
        const int room = static_cast<int>(queue_.size()) / kChannels - queued_;
        // 总给结尾留着位置：finish 一次会放进来一个窗口多一点，那时调用方不一定来得及取
        if (filled_ + (count - taken) >= size_ && room < tail() + 2 * hop_) {
            break;
        }
        const int part = std::min(count - taken, size_ - filled_);
        std::copy_n(left + taken, part, input_[0].begin() + filled_);
        std::copy_n(right + taken, part, input_[1].begin() + filled_);
        filled_ += part;
        taken += part;
        if (filled_ == size_) {
            block();
        }
    }
    pushed_ += taken;
    return taken;
}

void SpatialRenderer::finish() {
    if (!valid_ || finished_) {
        return;
    }
    const int64_t total = pushed_;
    finished_ = true;
    // 尾巴一共要补一个窗口再加限幅器往前看的那一点
    int rest = tail();
    while (rest > 0) {
        const int part = std::min(rest, size_ - filled_);
        for (int channel = 0; channel < 2; ++channel) {
            std::fill_n(input_[channel].begin() + filled_, part, 0.0f);
        }
        filled_ += part;
        rest -= part;
        if (filled_ == size_) {
            block();
        }
    }
    queued_ -= static_cast<int>(std::max<int64_t>(0, emitted_ - total));
    emitted_ = std::min(emitted_, total);
}

int SpatialRenderer::pull(float* out, int count) {
    const int part = std::min(count, queued_);
    const int capacity = static_cast<int>(queue_.size()) / kChannels;
    for (int done = 0; done < part;) {
        const int run = std::min(part - done, capacity - queueStart_);
        std::copy_n(queue_.begin() + static_cast<ptrdiff_t>(queueStart_) * kChannels, run * kChannels, out + static_cast<ptrdiff_t>(done) * kChannels);
        queueStart_ = (queueStart_ + run) % capacity;
        done += run;
    }
    queued_ -= part;
    return part;
}

void SpatialRenderer::spread(const std::vector<Spread>& table, const float* bands, std::vector<float>& bins, size_t from) const {
    std::fill_n(bins.begin(), from, 0.0f);
    for (size_t bin = from; bin < bins.size(); ++bin) {
        const Spread& at = table[bin];
        bins[bin] = bands[at.low] + (bands[at.high] - bands[at.low]) * at.weight;
    }
}

/** 取出某一刻的摆法，展开到每个频点 */
void SpatialRenderer::shape(double at) {
    const int frames = map_->frames();
    const bool covered = at > -2.0 && at < frames + 1.0;
    const float target = alignment_.matches() && covered ? 1.0f : 0.0f;
    trust_ = std::clamp(target, trust_ - kTrustStep, trust_ + kTrustStep);

    const double position = std::clamp(at, 0.0, static_cast<double>(frames - 1));
    const int low = static_cast<int>(position);
    const int high = std::min(low + 1, frames - 1);
    const auto part = static_cast<float>(position - low);
    std::array<float, kHighBands> centre{};
    for (int band = 0; band < kHighBands; ++band) {
        const float from = map_->centre(low)[band];
        const float to = map_->centre(high)[band];
        centre[band] = (from + (to - from) * part) * trust_ / (kGainLevels - 1);
    }
    // 分析时低音一点也不分出去，音色也是照这个补的
    spread(centreSpread_, centre.data(), centreGain_, bassBins_);

    // 环绕和音色每两格一次，一次的时间算在两格正中
    const double half = std::clamp((at - 0.5) / 2.0, 0.0, static_cast<double>(map_->halves() - 1));
    const int first = static_cast<int>(half);
    const int second = std::min(first + 1, map_->halves() - 1);
    const auto weight = static_cast<float>(half - first);
    for (int channel = 0; channel < 2; ++channel) {
        std::array<float, kSideGroups> side{};
        for (int group = 0; group < kSideGroups; ++group) {
            const float from = map_->side(first, channel)[group];
            const float to = map_->side(second, channel)[group];
            side[group] = (from + (to - from) * weight) * trust_ * kSideScale / (kGainLevels - 1);
        }
        spread(sideSpread_, side.data(), sideGain_[channel], bassBins_);
    }
    for (int which = 0; which < 2; ++which) {
        std::array<float, kGroups> tone{};
        for (int group = 0; group < kGroups; ++group) {
            const float from = map_->tone(first, which)[group];
            const float to = map_->tone(second, which)[group];
            const float gain = gainOf((from + (to - from) * weight - kToneZero) * kToneStep);
            tone[group] = neutral_[group] + (gain - neutral_[group]) * trust_;
        }
        spread(toneSpread_, tone.data(), which == 0 ? centreTone_ : restTone_);
    }
}

void SpatialRenderer::block() {
    const auto bins = static_cast<size_t>(size_ / 2 + 1);
    double power = 0.0;
    for (int channel = 0; channel < 2; ++channel) {
        for (int i = 0; i < size_; ++i) {
            scratch_[i] = input_[channel][i] * window_[i];
        }
        fft_.forward(scratch_.data(), re_[channel].data(), im_[channel].data());
        for (size_t bin = 0; bin < bins; ++bin) {
            if (bands_[bin] >= 0) {
                power += static_cast<double>(re_[channel][bin]) * re_[channel][bin] + static_cast<double>(im_[channel][bin]) * im_[channel][bin];
            }
        }
        std::copy(input_[channel].begin() + hop_, input_[channel].end(), input_[channel].begin());
    }
    filled_ = size_ - hop_;

    const double middle = static_cast<double>(blocks_ * hop_ - (size_ - hop_)) + size_ / 2.0;
    ++blocks_;
    const double at = (origin_ + middle / sampleRate_) / kFrameSeconds;
    const double scale = 1.0 / (static_cast<double>(size_) * size_);
    if (middle >= 0.0 && !finished_) {
        alignment_.add(*map_, at, static_cast<float>(10.0 * std::log10(power * scale + 1e-20)));
        strayed_ = alignment_.matches() ? 0 : strayed_ + 1;
    }
    shift_ += std::clamp(alignment_.shift() - shift_, -0.05, 0.05);
    shape(at + shift_);

    // 0 左前 1 右前 2 中置 3 左环绕 4 右环绕
    for (int out = 0; out < 5; ++out) {
        const int own = out == 1 || out == 4 ? 1 : 0;
        const float* xr = re_[own].data();
        const float* xi = im_[own].data();
        const float* yr = re_[1 - own].data();
        const float* yi = im_[1 - own].data();
        const float* side = sideGain_[own].data();
        for (size_t bin = 0; bin < bins; ++bin) {
            const float half = centreGain_[bin] / 2.0f;
            const float middleRe = half * (xr[bin] + yr[bin]);
            const float middleIm = half * (xi[bin] + yi[bin]);
            if (out == 2) {
                const float gain = kRoot2 * centreTone_[bin];
                outRe_[bin] = gain * middleRe;
                outIm_[bin] = gain * middleIm;
            } else {
                const float gain = restTone_[bin] * (out < 2 ? 1.0f - side[bin] : kRoot2 * side[bin]);
                outRe_[bin] = gain * (xr[bin] - middleRe);
                outIm_[bin] = gain * (xi[bin] - middleIm);
            }
        }
        fft_.inverse(outRe_.data(), outIm_.data(), scratch_.data());
        float* to = mixed_[out].data() + ready_;
        for (int i = 0; i < size_; ++i) {
            to[i] += scratch_[i] * window_[i] * (kHeadroom / kOverlap);
        }
    }
    ready_ += hop_;
    emit();
}

/** 把已经叠完的声音过限幅器，送进输出队列 */
void SpatialRenderer::emit() {
    constexpr int kStep = SpatialLimiter::kStep;
    constexpr int kAhead = SpatialLimiter::kAhead;
    const int steps = ready_ / kStep;
    for (int step = 0; step < steps; ++step) {
        float peak = 0.0f;
        for (const auto& channel : mixed_) {
            for (int i = step * kStep; i < (step + 1) * kStep; ++i) {
                peak = std::max(peak, std::fabs(channel[i]));
            }
        }
        peaks_[step] = peak;
    }
    const int usable = std::max(0, steps - kAhead);
    const int capacity = static_cast<int>(queue_.size()) / kChannels;
    for (int step = 0; step < usable; ++step) {
        const float from = limiter_.gain();
        const float to = limiter_.next(&peaks_[step]);
        lowestGain_ = std::min(lowestGain_, to);
        for (int i = 0; i < kStep; ++i) {
            if (skip_ > 0) {
                --skip_;
                continue;
            }
            const float gain = from + (to - from) * static_cast<float>(i + 1) / kStep;
            const int at = (queueStart_ + queued_) % capacity;
            float* frame = &queue_[static_cast<size_t>(at) * kChannels];
            const int source = step * kStep + i;
            const auto value = [&](int channel) { return std::clamp(mixed_[channel][source] * gain, -1.0f, 1.0f); };
            frame[0] = value(0);
            frame[1] = value(1);
            frame[2] = value(2);
            frame[3] = 0.0f;
            frame[4] = value(3);
            frame[5] = value(4);
            ++queued_;
            ++emitted_;
        }
    }
    const int done = usable * kStep;
    for (auto& channel : mixed_) {
        std::copy(channel.begin() + done, channel.end(), channel.begin());
        std::fill(channel.end() - done, channel.end(), 0.0f);
    }
    ready_ -= done;
}

} // namespace neri::spatial
