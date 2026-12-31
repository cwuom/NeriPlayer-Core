#include "spatial/neri_spatial_analyzer.h"

#include <algorithm>
#include <cmath>

namespace neri::spatial {

namespace {

constexpr float kTiny = 1e-15f;
constexpr float kRoot2 = 1.41421356237f;
/** 低于这个能量听不见，不值得跟着补 */
constexpr float kQuiet = 1e-9f;
constexpr float kJointLimit = 3.0f;
/** 散开的声音和偏在一边的声音，最多各送这么多到环绕 */
constexpr float kLooseToSide = 0.5f;
constexpr float kOffsetToSide = 0.5f;

float ramp(float value) { return std::clamp(value, 0.0f, 1.0f); }
float decibels(double value) { return static_cast<float>(10.0 * std::log10(value + 1e-20)); }
float gainOf(float db) { return std::pow(10.0f, db / 20.0f); }

/** 0 到 1 的比例存成一级 */
uint8_t levelOf(float gain) { return static_cast<uint8_t>(std::lround(ramp(gain) * (kGainLevels - 1))); }

/** 中置、其余各占多少，和两者叠在一起时的互相影响，都是到两只耳朵的能量 */
struct EarPower {
    float centre, rest, cross;
    /** 原曲里伴奏那部分和整首的能量 */
    float restWant, allWant;
};

/** 从原曲在这一段的能量和增益，直接推出五个音箱到耳朵的能量，不用再做一遍声音 */
EarPower earPower(float ll, float rr, float re, float im, float q, float sideLeft, float sideRight, const Ear& ear) {
    const float h = q / 2.0f;
    const float k = 1.0f - h;
    const float restLeft = k * k * ll + h * h * rr - 2.0f * h * k * re;
    const float restRight = k * k * rr + h * h * ll - 2.0f * h * k * re;
    const float crossRe = (k * k + h * h) * re - h * k * (ll + rr);
    const float crossIm = (k * k - h * h) * im;
    const auto alone = [&ear](float s) {
        return (1.0f - s) * (1.0f - s) * ear.front + 2.0f * s * s * ear.side + 2.0f * kRoot2 * (1.0f - s) * s * ear.sameRe;
    };
    const float fl = 1.0f - sideLeft;
    const float fr = 1.0f - sideRight;
    const float pairRe = fl * fr * ear.frontPair + 2.0f * sideLeft * sideRight * ear.sidePair + kRoot2 * (fl * sideRight + sideLeft * fr) * ear.acrossRe;
    const float pairIm = kRoot2 * (fl * sideRight - sideLeft * fr) * ear.acrossIm;
    const float centre = q * q * (ll + rr + 2.0f * re) / 4.0f;
    const float withLeft = h * (k * ll - h * rr + (k - h) * re);
    const float withRight = h * ((k - h) * re - h * ll + k * rr);
    const float imLeft = -h * im;
    const float imRight = h * im;
    const auto towards = [&ear](float s, float real, float imaginary) {
        const float r = (1.0f - s) * ear.centreFrontRe + kRoot2 * s * ear.centreSideRe;
        const float i = (1.0f - s) * ear.centreFrontIm + kRoot2 * s * ear.centreSideIm;
        return real * r - imaginary * i;
    };
    EarPower power{};
    power.centre = 2.0f * centre * ear.centre;
    power.rest = std::max(0.0f, restLeft * alone(sideLeft) + restRight * alone(sideRight) + 2.0f * (crossRe * pairRe - crossIm * pairIm));
    power.cross = 2.0f * kRoot2 * (towards(sideLeft, withLeft, imLeft) + towards(sideRight, withRight, imRight));
    power.restWant = restLeft + restRight;
    power.allWant = ll + rr;
    return power;
}

/** 环绕每两格存一次，取某一格时在前后两次之间过渡，和播放时一样 */
struct HalfPosition {
    int low, high;
    float weight;
};

HalfPosition halfAt(int frame, int halves) {
    const float at = (static_cast<float>(frame) - 0.5f) / 2.0f;
    const int low = std::clamp(static_cast<int>(std::floor(at)), 0, halves - 1);
    return {low, std::min(low + 1, halves - 1), std::clamp(at - static_cast<float>(low), 0.0f, 1.0f)};
}

} // namespace

bool SpatialQuality::keepsTheSong() const { return tone <= 1.0f && wobble <= 1.0f && std::fabs(voice) <= 1.0f; }

/** 处理一块时用的中间结果，前后多带一点，免得接缝处不一样 */
struct SpatialAnalyzer::Work {
    /** 第一格的序号，总是偶数 */
    int start = 0;
    int count = 0;
    const Frame* raw = nullptr;
    std::vector<Frame> smooth;
    std::vector<std::array<uint8_t, kHighBands>> centre;
    std::vector<std::array<std::array<uint8_t, kSideGroups>, 2>> side;
    std::vector<std::array<std::array<uint8_t, kGroups>, 2>> tone;

    int halves() const { return (count + 1) / 2; }

    float centreAt(int frame, int fine) const {
        return fine < kLowBands ? 0.0f : static_cast<float>(centre[frame][fine - kLowBands]) / (kGainLevels - 1);
    }
    float sideAt(const HalfPosition& at, int channel, int fine) const {
        if (fine < kLowBands) {
            return 0.0f;
        }
        const int group = (fine - kLowBands) / 3;
        const float low = side[at.low][channel][group];
        const float high = side[at.high][channel][group];
        return (low + (high - low) * at.weight) * kSideScale / (kGainLevels - 1);
    }
    EarPower power(int frame, int fine, const Cell& cell) const {
        const HalfPosition at = halfAt(frame, halves());
        return earPower(cell.mix.ll, cell.mix.rr, cell.mix.re, cell.mix.im, centreAt(frame, fine), sideAt(at, 0, fine), sideAt(at, 1, fine), earTable()[fine]);
    }
};

SpatialAnalyzer::SpatialAnalyzer(double sampleRate)
    : sampleRate_(sampleRate), size_(windowSizeFor(sampleRate)), fft_(size_),
      valid_(sampleRate >= 8000.0 && sampleRate <= 384000.0 && fft_.valid()), bands_(bandsOfBins(size_, sampleRate)),
      window_(static_cast<size_t>(size_)), scratch_(static_cast<size_t>(size_)) {
    for (int i = 0; i < size_; ++i) {
        // 除以长度，能量和变换长度无关
        window_[i] = static_cast<float>((0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * i / size_)) / size_);
    }
    // 第一格的窗口正中是歌的开头，前半边是静音
    inputStart_ = windowStart(0);
    for (int part = 0; part < 4; ++part) {
        input_[part].reserve(static_cast<size_t>(size_));
        input_[part].assign(static_cast<size_t>(size_ / 2), 0.0f);
        re_[part].resize(static_cast<size_t>(size_ / 2 + 1));
        im_[part].resize(static_cast<size_t>(size_ / 2 + 1));
    }
    for (int fine = 0; fine < kFineBands; ++fine) {
        const auto hz = static_cast<float>(fineCentre(fine));
        split_[fine] = ramp(std::log2(hz / 300.0f) + 0.5f);
        air_[fine] = ramp((11000.0f - hz) / 3000.0f);
    }
    for (int group = 0; group < kGroups; ++group) {
        centreTone_[group] = centreTone(group);
        frontTone_[group] = frontTone(group);
    }
}

/** 每格的间隔固定是 [kFrameSeconds]，在别的采样率下不是整数个采样，所以按序号算，不累加 */
int64_t SpatialAnalyzer::windowStart(int frame) const { return std::llround(frame * kFrameSeconds * sampleRate_) - size_ / 2; }

void SpatialAnalyzer::push(const float* mixLeft, const float* mixRight, const float* voiceLeft, const float* voiceRight, int count) {
    if (!valid_) {
        return;
    }
    const std::array<const float*, 4> parts{mixLeft, mixRight, voiceLeft, voiceRight};
    for (int at = 0; at < count;) {
        const int room = std::min(count - at, size_ - static_cast<int>(input_[0].size()));
        for (int part = 0; part < 4; ++part) {
            input_[part].insert(input_[part].end(), parts[part] + at, parts[part] + at + room);
        }
        at += room;
        if (static_cast<int>(input_[0].size()) == size_) {
            transform();
        }
    }
}

void SpatialAnalyzer::transform() {
    const int64_t next = windowStart(base_ + static_cast<int>(frames_.size()) + 1);
    const auto step = static_cast<ptrdiff_t>(next - inputStart_);
    for (int part = 0; part < 4; ++part) {
        for (int i = 0; i < size_; ++i) {
            scratch_[i] = input_[part][i] * window_[i];
        }
        fft_.forward(scratch_.data(), re_[part].data(), im_[part].data());
        input_[part].erase(input_[part].begin(), input_[part].begin() + step);
    }
    inputStart_ = next;
    Frame& frame = frames_.emplace_back();
    const auto add = [](Pair& pair, float lr, float li, float rr, float ri) {
        pair.ll += lr * lr + li * li;
        pair.rr += rr * rr + ri * ri;
        pair.re += lr * rr + li * ri;
        pair.im += li * rr - lr * ri;
    };
    for (size_t bin = 0; bin < bands_.size(); ++bin) {
        if (bands_[bin] < 0) {
            continue;
        }
        Cell& cell = frame[bands_[bin]];
        const float xl = re_[0][bin], xli = im_[0][bin], xr = re_[1][bin], xri = im_[1][bin];
        const float vl = re_[2][bin], vli = im_[2][bin], vr = re_[3][bin], vri = im_[3][bin];
        add(cell.mix, xl, xli, xr, xri);
        add(cell.voice, vl, vli, vr, vri);
        add(cell.rest, xl - vl, xli - vli, xr - vr, xri - vri);
        cell.common += ((vl + vr) * (xl + xr) + (vli + vri) * (xli + xri)) / 4.0f;
    }
    if (base_ + static_cast<int>(frames_.size()) >= next_ + kChunk + kMargin) {
        process(next_, next_ + kChunk, false);
    }
}

std::vector<uint8_t> SpatialAnalyzer::finish() {
    if (inputStart_ + static_cast<int64_t>(input_[0].size()) <= 0) {
        return {};
    }
    const std::vector<float> silence(static_cast<size_t>(size_ / 2), 0.0f);
    push(silence.data(), silence.data(), silence.data(), silence.data(), static_cast<int>(silence.size()));
    const int end = base_ + static_cast<int>(frames_.size());
    if (end == 0) {
        return {};
    }
    process(next_, end, true);
    quality_ = verdict();
    return writer_.finish();
}

void SpatialAnalyzer::process(int from, int to, bool last) {
    if (to <= from) {
        return;
    }
    Work work;
    work.start = std::max(base_, from - kMargin);
    work.count = base_ + static_cast<int>(frames_.size()) - work.start;
    work.raw = &frames_[static_cast<size_t>(work.start - base_)];
    smooth(work);
    placeCentre(work);
    placeSides(work);
    matchTone(work);
    judge(work, from, to);
    for (int frame = from; frame < to; ++frame) {
        const int at = frame - work.start;
        MapFrame out;
        out.centre = work.centre[at];
        out.side = work.side[at / 2];
        out.tone = work.tone[at / 2];
        double total = 0.0;
        for (const Cell& cell : work.raw[at]) {
            total += cell.mix.ll + cell.mix.rr;
        }
        out.loud = static_cast<uint8_t>(std::clamp(std::lround((decibels(total) - kLoudFloor) / kLoudStep), 0L, 31L));
        writer_.add(out);
    }
    next_ = to;
    if (!last) {
        const int keep = std::max(base_, next_ - kMargin);
        frames_.erase(frames_.begin(), frames_.begin() + (keep - base_));
        base_ = keep;
    }
}

/** 前后各四格平均，首尾用最边上的一格补 */
void SpatialAnalyzer::smooth(Work& work) const {
    constexpr int kReach = 4;
    constexpr size_t kValues = sizeof(Cell) / sizeof(float);
    static_assert(kValues == 13);
    work.smooth.resize(static_cast<size_t>(work.count));
    for (int frame = 0; frame < work.count; ++frame) {
        for (int near = -kReach; near <= kReach; ++near) {
            const Frame& from = work.raw[std::clamp(frame + near, 0, work.count - 1)];
            for (int fine = 0; fine < kFineBands; ++fine) {
                Cell& to = work.smooth[frame][fine];
                const Cell& cell = from[fine];
                const auto add = [](Pair& sum, const Pair& pair) {
                    sum.ll += pair.ll;
                    sum.rr += pair.rr;
                    sum.re += pair.re;
                    sum.im += pair.im;
                };
                add(to.mix, cell.mix);
                add(to.voice, cell.voice);
                add(to.rest, cell.rest);
            }
        }
    }
}

/** 人声里左右一致的部分送到中置；左右不一致的多半是和声与混响，留在原处 */
void SpatialAnalyzer::placeCentre(Work& work) const {
    work.centre.resize(static_cast<size_t>(work.count));
    for (int frame = 0; frame < work.count; ++frame) {
        for (int band = 0; band < kHighBands; ++band) {
            const int fine = band + kLowBands;
            const Pair& voice = work.smooth[frame][fine].voice;
            const float same = 2.0f * voice.re / (voice.ll + voice.rr + kTiny);
            const Cell& cell = work.raw[frame][fine];
            const float middle = (cell.mix.ll + cell.mix.rr + 2.0f * cell.mix.re) / 4.0f;
            const float gain = split_[fine] * ramp((same - 0.3f) / 0.6f) * ramp(cell.common / (middle + kTiny));
            work.centre[frame][band] = levelOf(gain);
        }
    }
}

/** 散开的声音和明显偏在一边的声音往同侧环绕送一点；重音留在前方，不削弱冲击 */
void SpatialAnalyzer::placeSides(Work& work) const {
    const auto count = static_cast<size_t>(work.count);
    // 每个粗段里伴奏和人声各有多响，用来找重音
    std::array<std::vector<std::array<float, kGroups>>, 2> hold;
    for (int part = 0; part < 2; ++part) {
        std::vector<std::array<float, kGroups>> level(count);
        std::vector<std::array<float, kGroups>> hit(count);
        for (size_t frame = 0; frame < count; ++frame) {
            for (int fine = 0; fine < kFineBands; ++fine) {
                const Pair& pair = part == 0 ? work.raw[frame][fine].rest : work.raw[frame][fine].voice;
                level[frame][groupOf(fine)] += pair.ll + pair.rr;
            }
        }
        for (int frame = 0; frame < work.count; ++frame) {
            const int first = std::max(0, frame - 6);
            const int end = std::max(1, frame);
            for (int group = 0; group < kGroups; ++group) {
                float before = 0.0f;
                for (int past = first; past < end; ++past) {
                    before += level[past][group];
                }
                before = before / static_cast<float>(end - first) + 1e-13f;
                hit[frame][group] = ramp((decibels((level[frame][group] + 1e-13f) / before) - 3.0f) / 5.0f);
            }
        }
        hold[part].resize(count);
        for (int frame = 0; frame < work.count; ++frame) {
            for (int near = std::max(0, frame - 3); near <= std::min(work.count - 1, frame + 1); ++near) {
                for (int group = 0; group < kGroups; ++group) {
                    hold[part][frame][group] = std::max(hold[part][frame][group], hit[near][group]);
                }
            }
        }
    }
    // 伴奏、人声各送多少
    std::vector<std::array<std::array<float, 2>, kHighBands>> sent(count);
    for (int frame = 0; frame < work.count; ++frame) {
        for (int band = 0; band < kHighBands; ++band) {
            const int fine = band + kLowBands;
            const Cell& cell = work.smooth[frame][fine];
            const float p = work.centreAt(frame, fine);
            for (int part = 0; part < 2; ++part) {
                const Pair& pair = part == 0 ? cell.rest : cell.voice;
                const float sum = pair.ll + pair.rr + kTiny;
                const float apart = pair.ll - pair.rr;
                const float loose = 1.0f - std::sqrt(apart * apart + 4.0f * (pair.re * pair.re + pair.im * pair.im)) / sum;
                float left = pair.ll;
                float right = pair.rr;
                if (part == 1) {
                    // 已经送去中置的那部分不算
                    const float middle = (pair.ll + pair.rr + 2.0f * pair.re) / 4.0f;
                    left = std::max(0.0f, pair.ll - p * (pair.ll + pair.re) + p * p * middle);
                    right = std::max(0.0f, pair.rr - p * (pair.rr + pair.re) + p * p * middle);
                }
                const float offset = std::fabs(left - right) / (left + right + kTiny);
                const float hard = hold[part][frame][groupOf(fine)];
                sent[frame][band][part] = split_[fine] * air_[fine] *
                    std::max(kLooseToSide * ramp((loose - 0.05f) / 0.75f) * (1.0f - 0.8f * hard),
                             kOffsetToSide * ramp((offset - 0.3f) / 0.5f) * (1.0f - 0.4f * hard));
            }
        }
    }
    work.side.resize(static_cast<size_t>(work.halves()));
    for (int half = 0; half < work.halves(); ++half) {
        std::array<std::array<float, kSideGroups>, 2> moved{};
        std::array<std::array<float, kSideGroups>, 2> all{};
        for (int frame = half * 2; frame < std::min(half * 2 + 2, work.count); ++frame) {
            for (int band = 0; band < kHighBands; ++band) {
                std::array<float, 2> share{};
                for (int near = -2; near <= 2; ++near) {
                    const auto& from = sent[std::clamp(frame + near, 0, work.count - 1)][band];
                    share[0] += from[0] / 5.0f;
                    share[1] += from[1] / 5.0f;
                }
                const Cell& cell = work.raw[frame][band + kLowBands];
                const float p = work.centreAt(frame, band + kLowBands);
                const float middle = (cell.voice.ll + cell.voice.rr + 2.0f * cell.voice.re) / 4.0f;
                for (int channel = 0; channel < 2; ++channel) {
                    const float rest = channel == 0 ? cell.rest.ll : cell.rest.rr;
                    const float own = channel == 0 ? cell.voice.ll : cell.voice.rr;
                    const float voice = std::max(0.0f, own - p * (own + cell.voice.re) + p * p * middle);
                    moved[channel][band / 3] += share[0] * rest + share[1] * voice;
                    all[channel][band / 3] += rest + voice;
                }
            }
        }
        for (int channel = 0; channel < 2; ++channel) {
            for (int group = 0; group < kSideGroups; ++group) {
                const float gain = moved[channel][group] / (all[channel][group] + kTiny) / kSideScale;
                work.side[half][channel][group] = levelOf(gain);
            }
        }
    }
}

/** 中置用固定的补偿，其余补到和原曲的伴奏一样响，最后合起来再补一次 */
void SpatialAnalyzer::matchTone(Work& work) {
    // 时间上约 0.15 秒的平滑，补得太快会听到忽大忽小
    constexpr std::array<float, 7> kSmooth{0.0366f, 0.125f, 0.2134f, 0.25f, 0.2134f, 0.125f, 0.0366f};
    struct Sums {
        std::array<float, kGroups> centre{}, rest{}, cross{}, restWant{}, allWant{};
    };
    std::vector<Sums> frames(static_cast<size_t>(work.count));
    for (int frame = 0; frame < work.count; ++frame) {
        for (int fine = 0; fine < kFineBands; ++fine) {
            const EarPower power = work.power(frame, fine, work.raw[frame][fine]);
            const int group = groupOf(fine);
            Sums& sums = frames[frame];
            sums.centre[group] += power.centre;
            sums.rest[group] += power.rest;
            sums.cross[group] += power.cross;
            sums.restWant[group] += power.restWant;
            sums.allWant[group] += power.allWant;
        }
    }
    const auto stored = [](float db) {
        return static_cast<uint8_t>(std::clamp(std::lround(db / kToneStep) + kToneZero, 0L, static_cast<long>(kToneLevels - 1)));
    };
    work.tone.resize(static_cast<size_t>(work.halves()));
    for (int half = 0; half < work.halves(); ++half) {
        Sums sums;
        for (int near = -3; near <= 4; ++near) {
            // 一次管两格，窗口也跨两格
            const float weight = ((near >= -3 && near <= 3 ? kSmooth[near + 3] : 0.0f) + (near >= -2 ? kSmooth[near + 2] : 0.0f)) / 2.0f;
            const Sums& from = frames[std::clamp(half * 2 + near, 0, work.count - 1)];
            for (int group = 0; group < kGroups; ++group) {
                sums.centre[group] += weight * from.centre[group];
                sums.rest[group] += weight * from.rest[group];
                sums.cross[group] += weight * from.cross[group];
                sums.restWant[group] += weight * from.restWant[group];
                sums.allWant[group] += weight * from.allWant[group];
            }
        }
        for (int group = 0; group < kGroups; ++group) {
            float rest = frontTone_[group];
            if (sums.restWant[group] > kQuiet) {
                rest = std::clamp(decibels(sums.restWant[group] / (sums.rest[group] + kTiny)), -kToneLimit, kToneLimit);
            }
            float joint = 0.0f;
            if (sums.allWant[group] > kQuiet) {
                const float c = gainOf(centreTone_[group]);
                const float r = gainOf(rest);
                const float all = c * c * sums.centre[group] + r * r * sums.rest[group] + c * r * sums.cross[group];
                joint = std::clamp(decibels(sums.allWant[group] / std::max(all, kTiny)), -kJointLimit, kJointLimit);
            }
            work.tone[half][0][group] = stored(centreTone_[group] + joint);
            work.tone[half][1][group] = stored(rest + joint);
        }
    }
}

/** 按真正存下来的数值再算一遍耳边的响度，累计和原曲的差 */
void SpatialAnalyzer::judge(const Work& work, int from, int to) {
    for (int half = (from - work.start) / 2; half * 2 + work.start < to; ++half) {
        std::array<float, kGroups> want{};
        std::array<float, kGroups> got{};
        for (int near = -1; near <= 2; ++near) {
            const int frame = std::clamp(half * 2 + near, 0, work.count - 1);
            for (int fine = 0; fine < kFineBands; ++fine) {
                const int group = groupOf(fine);
                const EarPower power = work.power(frame, fine, work.raw[frame][fine]);
                const float c = gainOf((static_cast<float>(work.tone[half][0][group]) - kToneZero) * kToneStep);
                const float r = gainOf((static_cast<float>(work.tone[half][1][group]) - kToneZero) * kToneStep);
                const float centre = c * c * power.centre;
                const float rest = r * r * power.rest;
                want[group] += power.allWant;
                got[group] += std::max(0.0f, centre + rest + c * r * power.cross);
                if (near >= 0 && near <= 1 && fine >= kLowBands) {
                    voiceGot_ += centre;
                    restGot_ += rest;
                    voiceWant_ += power.centre / std::max(earTable()[fine].centre, kTiny);
                    restWant_ += power.restWant;
                }
            }
        }
        for (int group = 0; group < kGroups; ++group) {
            want_[group] += want[group];
            got_[group] += got[group];
            if (want[group] > kQuiet) {
                const double difference = decibels(got[group] / want[group]);
                moved_[group] += want[group] * difference;
                movedSquare_[group] += want[group] * difference * difference;
            }
        }
    }
}

SpatialQuality SpatialAnalyzer::verdict() const {
    double mean = 0.0;
    std::array<double, kGroups> difference{};
    int used = 0;
    double loudest = 0.0;
    for (const double want : want_) {
        loudest = std::max(loudest, want);
    }
    for (int group = 0; group < kGroups; ++group) {
        // 比最响的频段低 50 dB 的听不出来
        if (want_[group] > loudest * 1e-5) {
            difference[group] = decibels(got_[group] / want_[group]);
            mean += difference[group];
            ++used;
        }
    }
    SpatialQuality quality;
    if (used == 0) {
        return quality;
    }
    mean /= used;
    double square = 0.0;
    double movement = 0.0;
    double total = 0.0;
    for (int group = 0; group < kGroups; ++group) {
        if (want_[group] <= loudest * 1e-5) {
            continue;
        }
        square += (difference[group] - mean) * (difference[group] - mean);
        const double average = moved_[group] / want_[group];
        movement += std::max(0.0, movedSquare_[group] - want_[group] * average * average);
        total += want_[group];
    }
    quality.tone = static_cast<float>(std::sqrt(square / used));
    quality.wobble = static_cast<float>(std::sqrt(movement / total));
    // 几乎没有人声的歌谈不上突不突出
    if (voiceWant_ > restWant_ * 1e-3) {
        quality.voice = decibels(voiceGot_ / voiceWant_) - decibels(restGot_ / (restWant_ + kTiny));
    }
    return quality;
}

} // namespace neri::spatial
