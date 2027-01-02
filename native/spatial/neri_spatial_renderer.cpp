#include "spatial/neri_spatial_renderer.h"

#include "spatial/neri_spatial_head.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace neri::spatial {

namespace {

constexpr float kRoot2 = 1.41421356237f;
constexpr double kPi = 3.14159265358979323846;
/** 汉宁窗用两次、步长四分之一，叠起来正好是 1.5 */
constexpr float kOverlap = 1.5f;
/** 对得上和对不上之间，半秒走完 */
constexpr float kTrustStep = 1.0f / 22.0f;

/** 反射里 250 Hz 以下不要，再低就糊；高音几乎不削，听得出在一间屋子里主要靠它 */
constexpr double kWallLow = 250.0;
constexpr double kWallHigh = 30000.0;
/** 低音听不出方向，左右相反的从音箱的位置放出来还会互相抵消：这以下照原曲，到 kPlacedFull 才全部摆位 */
constexpr double kPlacedFrom = 120.0;
constexpr double kPlacedFull = 250.0;
/** 左右一样的声音每隔三分之一个八度换一边，合起来音色不变；低音不散 */
constexpr double kOpenPerOctave = 1.5;
constexpr double kOpenAt = 300.0;
constexpr double kOpenFrom = 250.0;
constexpr double kOpenFull = 500.0;
/**
 * 自己调得更开阔或者更收拢时，乐器左右不同的部分和相同的部分，到头时各差这么多 dB。按歌算出来的散开只管挤在正中的，
 * 本来就宽的歌算出来是零，乘多少都没有用
 */
constexpr float kMostWider = 3.5f;
constexpr float kMostNarrower = 6.0f;
/** 自己要更多声音在身后时，就算按歌算出来一点都不放，到头时也放这么多 */
constexpr float kMoreBehind = 0.5f;
/** 再大的话，认错的地方就听得出来了 */
constexpr float kMostStrength = 6.0f;
/** 自动平衡再加上自己调的，人声和伴奏之间一共最多差出这么多 dB */
constexpr float kMostApart = 9.0f;
/** 推算的最高点留到这么多 dB，再加上整体的 2 dB 余量就是 −0.5。零星超出来的由限幅器收；定高了会发破，定低了白白变小声 */
constexpr float kHottest = 1.5f;
/** 自己渲染时要和原曲一样响。没动过强弱的歌几乎都不到这里，调高了什么才往下让 */
constexpr float kOwnHottest = 2.0f;
/** 限幅器多久跟上最近的平均、尖峰过后多久回到平均、多久全部放开，单位秒 */
constexpr double kSettle = 0.2;
constexpr double kQuickRelease = 0.1;
constexpr double kSlowRelease = 1.5;

/** 房间声：直达声过后先空这么多毫秒再开始，到多久为止，多密，轻 60 dB 要多久。紧贴着直达声会混成一个，音色就变了 */
constexpr double kRoomFrom = 13.0;
constexpr double kRoomTo = 90.0;
constexpr double kRoomStep = 0.5;
constexpr double kRoomFades = 170.0;
constexpr uint32_t kRoomSeed = 20270102;
/** 各比直达声小这么多 dB。人声再大就远了，鼓再大就软了 */
constexpr float kOthersRoom = -8.5f;
constexpr float kVoiceRoom = -15.5f;
constexpr float kDrumsRoom = -12.0f;
/** 还没有摆法、分不出谁是谁的时候 */
constexpr float kWholeRoom = -18.0f;

float gainOf(float db) { return std::pow(10.0f, db / 20.0f); }

float wallAt(double hz) {
    const double low = kWallLow / std::max(hz, 1.0);
    const double high = hz / kWallHigh;
    return static_cast<float>(1.0 / std::sqrt((1.0 + low * low * low * low) * (1.0 + high * high)));
}

float risingBetween(double hz, double from, double to) { return static_cast<float>(std::clamp((hz - from) / (to - from), 0.0, 1.0)); }

/** 散开时左边多多少，-1 到 1 */
float openAt(double hz) {
    const double turn = std::sin(2.0 * kPi * kOpenPerOctave * std::log2(std::max(hz, 1.0) / kOpenAt));
    return static_cast<float>(turn) * risingBetween(hz, kOpenFrom, kOpenFull);
}

/** 左右分别乘 g 和 1/g 以后，两边的能量平均变成多少倍 */
float openPower(double hz, float depth) {
    const float one = gainOf(2.0f * depth * openAt(hz));
    return (one + 1.0f / one) / 2.0f;
}

/** 两只耳朵平均收到多少能量，进去的声音总能量是 1。front、back 是左右两路各有多少到前面和环绕，open 见 openPower */
float pairPower(const Ear& ear, float same, float front, float back, float open) {
    return front * front * (open * ear.front + same * ear.frontPair) + back * back * (open * ear.side + same * ear.sidePair) +
           2.0f * front * back * (open * ear.sameRe + same * ear.acrossRe);
}

/** 正中那一处：左右相同的部分有 centred 进中置，其余的和不同的部分留在前面两侧 */
float middlePower(const Ear& ear, float same, float centred) {
    const float left = 1.0f - centred;
    const float shared = centred * centred * ear.centre + left * left * (ear.front + ear.frontPair) + 2.0f * kRoot2 * centred * left * ear.centreFrontRe;
    return ((1.0f + same) * shared + (1.0f - same) * (ear.front - ear.frontPair)) / 2.0f;
}

/** 左右不同的部分和相同的部分各乘多少。一共还是原来那么多能量，same 是左右原来有多像 */
struct Widened {
    float middle, sides;
    /** 乘过以后左右有多像 */
    float same;
};
Widened widened(float open, double hz, float same) {
    const float wanted = open - 1.0f;
    const float apart = wanted * (wanted > 0.0f ? kMostWider : kMostNarrower) * risingBetween(hz, kOpenFrom, kOpenFull);
    const float middles = (1.0f + same) / 2.0f * gainOf(-2.0f * apart);
    const float sides = (1.0f - same) / 2.0f * gainOf(2.0f * apart);
    const float whole = std::sqrt(std::max(middles + sides, 1e-6f));
    return {gainOf(-apart) / whole, gainOf(apart) / whole, (middles - sides) / (whole * whole)};
}

/** 有几成放到身后。1 按歌算，再往上就算歌里一点都没有，也放过去一些 */
float behindOf(float song, float wanted) { return std::min(kMostBehind, song * wanted + std::max(0.0f, wanted - 1.0f) * kMoreBehind); }

float between(float value, float least, float most, float otherwise) { return std::isfinite(value) ? std::clamp(value, least, most) : otherwise; }

} // namespace

bool Taste::operator==(const Taste& other) const {
    const auto all = [](const Taste& it) { return std::tie(it.way, it.calibrate, it.voice, it.drums, it.bass, it.others, it.low, it.high, it.centre, it.behind, it.drumsBehind, it.open, it.tone, it.balance, it.room, it.head, it.ear, it.shape); };
    return all(*this) == all(other);
}

Taste Taste::sane() const {
    Taste out = *this;
    for (float Taste::*strength : {&Taste::voice, &Taste::drums, &Taste::bass, &Taste::others, &Taste::low, &Taste::high, &Taste::balance}) {
        out.*strength = between(this->*strength, -kMostStrength, kMostStrength, 0.0f);
    }
    const Taste usual;
    out.centre = between(centre, 0.0f, 1.0f, usual.centre);
    out.behind = between(behind, 0.0f, 2.0f, usual.behind);
    out.drumsBehind = between(drumsBehind, 0.0f, 1.0f, usual.drumsBehind);
    out.open = between(open, 0.0f, 2.0f, usual.open);
    out.tone = between(tone, 0.0f, 1.0f, usual.tone);
    out.room = between(room, 0.0f, 2.0f, usual.room);
    out.head = between(head, 1.0f - kHeadApart, 1.0f + kHeadApart, usual.head);
    out.ear = between(ear, 1.0f / kEarMost, kEarMost, usual.ear);
    out.shape = between(shape, 0.0f, 2.0f, usual.shape);
    return out;
}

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
    } else if (r[best] > 0.75) {
        matches_ = true;
        double part = 0.0;
        // 最边上的没有左右邻居，只能取整格
        if (best > 0 && best < kLags - 1) {
            const double bend = r[best - 1] - 2.0 * r[best] + r[best + 1];
            part = bend < -1e-9 ? std::clamp(0.5 * (r[best - 1] - r[best + 1]) / bend, -0.5, 0.5) : 0.0;
        }
        shift_ = best - kReach + part;
    }
}

SpatialLimiter::SpatialLimiter(double sampleRate)
    : step_(64 * static_cast<int>(std::clamp(std::lround(sampleRate / 48000.0), 1l, 8l))) {
    const auto within = [&](double seconds) { return static_cast<float>(1.0 - std::exp(-step_ / (seconds * sampleRate))); };
    settle_ = within(kSettle);
    quick_ = within(kQuickRelease);
    slow_ = within(kSlowRelease);
}

void SpatialLimiter::reset() { gain_ = usual_ = 1.0f; }

float SpatialLimiter::next(const float* peaks) {
    usual_ += gain_ < usual_ ? (gain_ - usual_) * settle_ : (1.0f - usual_) * slow_;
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
        const float freed = gain_ + std::max(0.0f, usual_ - gain_) * quick_ + (1.0f - gain_) * slow_;
        gain_ = std::min(freed, std::max(gain_, ceiling));
    }
    return gain_;
}

SpatialRoom::SpatialRoom(double sampleRate, int maxCount) {
    if (maxCount <= 0) {
        return;
    }
    uint32_t dice = kRoomSeed;
    const auto roll = [&] {
        dice ^= dice << 13;
        dice ^= dice >> 17;
        dice ^= dice << 5;
        return static_cast<double>(dice) / 4294967296.0;
    };
    for (auto& taps : taps_) {
        float power = 0.0f;
        for (int ear = 0; ear < 2; ++ear) {
            for (double from = kRoomFrom; from < kRoomTo; from += kRoomStep) {
                const double at = from + roll() * kRoomStep;
                const auto gain = static_cast<float>((roll() < 0.5 ? -1.0 : 1.0) * std::pow(10.0, -3.0 * at / kRoomFades));
                const auto delay = static_cast<int>(std::lround(at * sampleRate / 1000.0));
                taps.push_back({delay, ear, gain});
                longest_ = std::max(longest_, delay);
                power += gain * gain;
            }
        }
        for (Tap& tap : taps) {
            tap.gain /= std::sqrt(power);
        }
    }
    for (auto& source : history_) {
        source.resize(static_cast<size_t>(longest_ + maxCount));
    }
}

void SpatialRoom::reset() {
    for (auto& source : history_) {
        std::fill(source.begin(), source.end(), 0.0f);
    }
}

void SpatialRoom::add(Source source, const float* send, int count, SpatialChannels& channels, int at) {
    float* held = history_[source].data();
    std::copy_n(send, count, held + longest_);
    for (const Tap& tap : taps_[source]) {
        float* to = channels[static_cast<size_t>(tap.ear)].data() + at;
        const float* from = held + longest_ - tap.delay;
        for (int i = 0; i < count; ++i) {
            to[i] += tap.gain * from[i];
        }
    }
    std::copy_n(held + count, longest_, held);
}

SpatialRenderer::SpatialRenderer(std::shared_ptr<const SpatialMap> map, double sampleRate, int maxBlock, Room room)
    : SpatialRenderer(map, map != nullptr && map->cells() > 0, sampleRate, maxBlock, room) {}

SpatialRenderer::SpatialRenderer(double sampleRate, int maxBlock, Room room) : SpatialRenderer(nullptr, true, sampleRate, maxBlock, room) {}

SpatialRenderer::SpatialRenderer(std::shared_ptr<const SpatialMap> map, bool usable, double sampleRate, int maxBlock, Room room)
    : map_(std::move(map)), sampleRate_(sampleRate), maxBlock_(std::max(1, maxBlock)), size_(windowSizeFor(sampleRate)), hop_(size_ / 4),
      fft_(size_), valid_(usable && sampleRate >= 8000.0 && sampleRate <= 384000.0 && fft_.valid()),
      direct_(room == Room::kOwn), bands_(bandsOfBins(size_, sampleRate)), window_(static_cast<size_t>(size_)),
      reflections_(sampleRate, valid_ && direct_ ? hop_ : 0),
      limiter_(sampleRate) {
    const int bins = size_ / 2 + 1;
    for (int i = 0; i < size_; ++i) {
        window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / size_));
    }
    const double hz = sampleRate / size_;
    for (int bin = 0; bin < bins; ++bin) {
        const double left = std::clamp((bin - 0.5) * hz, fineEdges().front(), fineEdges().back() - hz);
        for (int band = 0; band < kFineBands; ++band) {
            const double part = (std::min(fineEdges()[band + 1], left + hz) - std::max(fineEdges()[band], left)) / hz;
            if (part > 0.0) {
                spread_.push_back({bin, band, static_cast<float>(part)});
            }
        }
    }
    for (int channel = 0; channel < 2; ++channel) {
        input_[channel].resize(static_cast<size_t>(size_));
        re_[channel].resize(static_cast<size_t>(bins));
        im_[channel].resize(static_cast<size_t>(bins));
    }
    for (auto& send : send_) {
        send.resize(static_cast<size_t>(size_));
    }
    scratch_.resize(static_cast<size_t>(size_));
    outRe_.resize(static_cast<size_t>(bins));
    outIm_.resize(static_cast<size_t>(bins));
    for (auto& place : gain_) {
        place.resize(static_cast<size_t>(bins));
    }
    const int held = size_ + hop_ + limiter_.step() * (SpatialLimiter::kAhead + 2);
    for (auto& channel : mixed_) {
        channel.resize(static_cast<size_t>(held));
    }
    peaks_.resize(static_cast<size_t>(held / limiter_.step() + 1));
    queue_.resize(static_cast<size_t>(maxBlock_ + 4 * size_) * static_cast<size_t>(channels()));
    if (valid_) {
        if (direct_) {
            prepareHead();
        }
        prepareTone();
    }
    start(0.0);
}

void SpatialRenderer::prepareHead() {
    const auto bins = static_cast<size_t>(size_ / 2 + 1);
    ownEars_ = ownEarTable(taste_.head);
    for (size_t ear = 0; ear < 2; ++ear) {
        earRe_[ear].resize(bins);
        earIm_[ear].resize(bins);
    }
    for (size_t speaker = 0; speaker < head_.size(); ++speaker) {
        for (HeadSpectrum& one : head_[speaker]) {
            one.re.resize(bins);
            one.im.resize(bins);
        }
        for (size_t bin = 0; bin < bins; ++bin) {
            const double hz = static_cast<double>(bin) * sampleRate_ / size_;
            const ToEars ears = toEars(static_cast<Speaker>(speaker), hz, taste_.head);
            // 补音色的时候不算这一份，不然刚加上又被补平了
            const float turned = turnedTone(static_cast<Speaker>(speaker), hz, {taste_.ear, taste_.shape});
            head_[speaker][0].re[bin] = turned * ears.close.real();
            head_[speaker][0].im[bin] = turned * ears.close.imag();
            head_[speaker][1].re[bin] = turned * ears.far.real();
            head_[speaker][1].im[bin] = turned * ears.far.imag();
        }
    }
}

void SpatialRenderer::season(const Taste& taste) {
    const Taste next = taste.sane();
    if (next == taste_) {
        return;
    }
    const bool refit = direct_ && valid_ && (next.head != taste_.head || next.ear != taste_.ear || next.shape != taste_.shape);
    taste_ = next;
    if (refit) {
        prepareHead();
    }
    if (valid_) {
        prepareTone();
    }
}

void SpatialRenderer::hear(const std::optional<MeasuredEars>& ears) {
    if (direct_) {
        return;
    }
    measured_ = ears;
    if (valid_) {
        prepareTone();
    }
}

bool SpatialRenderer::place(std::shared_ptr<const SpatialMap> map) {
    if (!valid_ || map_ != nullptr || map == nullptr || map->cells() == 0) {
        return false;
    }
    map_ = std::move(map);
    prepareTone();
    return true;
}

float SpatialRenderer::roomLeft() const {
    if (map_ == nullptr) {
        return 1.0f;
    }
    const Recipe& recipe = map_->recipe();
    const float lift = taste_.calibrate ? recipe.lift : 0.0f;
    const Balance usual = balanceOf(recipe.lift, recipe.sung);
    const Balance now = balanceOf(std::clamp(taste_.voice + lift, -kMostApart, kMostApart), recipe.sung);
    const auto power = [](float decibels) { return std::pow(10.0f, decibels / 10.0f); };
    const float voice = now.voice * now.voice / (usual.voice * usual.voice);
    const float backing = now.backing * now.backing / (usual.backing * usual.backing);
    // 凭耳朵调响的那几段也要留出余地，不然会破音
    const float deep = measured_ ? taste_.tone * measured_->bass : 0.0f;
    const float bright = measured_ ? taste_.tone * std::max({0.0f, measured_->presence, measured_->treble}) : 0.0f;
    const Rises more{voice, backing * power(taste_.drums), backing * power(taste_.bass), backing * power(taste_.others), power(taste_.low + deep), power(taste_.high + bright)};
    const float ear = recipe.topEar + riseOf(recipe.earRises, more);
    // 正中那个声道只有交给系统时才有，自己渲染的一开始就合到了耳朵里
    const float top = direct_ ? ear : std::max(ear, recipe.topMiddle + riseOf(recipe.middleRises, more));
    return gainOf(std::min(0.0f, (direct_ ? kOwnHottest : kHottest) - top));
}

bool SpatialRenderer::places() const { return map_ != nullptr && (taste_.way == Taste::Way::kPlaced || (taste_.way == Taste::Way::kAuto && !map_->recipe().plain)); }

/** 声音换了地方，到耳边会变响变亮，人声就显得远。按这首歌里每处声音自己的左右关系补回来 */
void SpatialRenderer::prepareTone() {
    const Recipe recipe = map_ != nullptr ? map_->recipe() : Recipe{};
    const float deeper = taste_.low + (taste_.calibrate ? recipe.low : 0.0f) + (measured_ ? taste_.tone * measured_->bass : 0.0f);
    const float brighter = taste_.high + (taste_.calibrate ? recipe.high : 0.0f);
    hold_ = roomLeft();
    const std::array<float, 2> depth{recipe.openFront * taste_.open, recipe.openAround * taste_.open};
    const float limit = gainOf(kToneLimit);
    if (direct_) {
        sent_.others = taste_.room * gainOf(kOthersRoom);
        sent_.voice = taste_.room * gainOf(kVoiceRoom);
        sent_.drums = taste_.room * gainOf(kDrumsRoom);
        sent_.whole = taste_.room * gainOf(kWholeRoom);
    }
    const auto drumsBack = [&](double hz) { return taste_.drumsBehind * risingBetween(hz, kPlacedFrom, kPlacedFull); };
    const auto centred = [&](double hz) { return direct_ ? 1.0f : taste_.centre * centredAt(hz); };
    const auto& ears = direct_ ? ownEars_ : measured_ ? measured_->bands : earTable();
    // 量得准的地方才按量出来的补，交界处慢慢过渡
    const auto known = [&](double hz) { return measured_ ? risingBetween(hz, measured_->from, measured_->from * 1.4) : 1.0f; };
    const auto tuned = [&](double hz) { return measured_ ? gainOf(taste_.tone * measured_->tunedAt(hz)) : 1.0f; };
    std::array<float, kGroups> middle{};
    std::array<float, kGroups> front{};
    std::array<float, kGroups> plain{};
    std::array<float, kGroups> flat{};
    std::array<float, kGroups> most{};
    std::array<Around, kGroups> around{};
    std::array<float, kGroups> own{};
    std::array<float, kGroups> cross{};
    for (int group = 0; group < kGroups; ++group) {
        const auto sound = [&](Place place) { return map_ != nullptr ? map_->sounds()[place][group] : PlaceSound{}; };
        // 三处加起来就是原曲的左右关系
        float same = 0.0f;
        float all = 0.0f;
        for (int place = 0; place < kPlaces; ++place) {
            const PlaceSound part = sound(static_cast<Place>(place));
            same += part.part * part.same;
            all += part.part;
        }
        const float alike = all > 0.0f ? same / all : usualSame(group);
        float wholes = 0.0f;
        float middles = 0.0f;
        float fronts = 0.0f;
        Around sum{0.0f, 0.0f, 0.0f, 0.0f};
        int members = 0;
        for (int band = 0; band < kFineBands; ++band) {
            if (groupOf(band) != group) {
                continue;
            }
            const Ear& ear = ears[static_cast<size_t>(band)];
            const double hz = fineCentre(band);
            const float wall = wallAt(hz);
            const float back = drumsBack(hz);
            const Widened others = widened(taste_.open, hz, sound(kAround).same);
            const float open = openPower(hz, depth[1]);
            ++members;
            wholes += pairPower(ear, alike, 1.0f, 0.0f, 1.0f);
            middles += middlePower(ear, sound(kMiddle).same, centred(hz));
            fronts += pairPower(ear, sound(kFront).same, std::sqrt(1.0f - back), std::sqrt(back), openPower(hz, depth[0]));
            sum.front += pairPower(ear, others.same, 1.0f, 0.0f, open);
            sum.back += pairPower(ear, others.same, 0.0f, 1.0f, open);
            sum.cross += 2.0f * (open * ear.sameRe + others.same * ear.acrossRe);
            own[group] += (others.middle + others.sides) / 2.0f;
            cross[group] += (others.middle - others.sides) / 2.0f;
            sum.room += wall * wall * sent_.others * sent_.others;
        }
        const auto count = static_cast<float>(members);
        own[group] /= count;
        cross[group] /= count;
        const float sure = known(groupCentre(group));
        most[group] = measured_ ? gainOf(kToneLimit + (kMeasuredLift - kToneLimit) * sure) : limit;
        const auto backTo = [&](float power) { return std::clamp(std::sqrt(count / std::max(power, 1e-6f)), 1.0f / limit, most[group]); };
        const float whole = backTo(wholes);
        // 不补音色时，各处之间的比例还是要对，只去掉共同的那一份
        flat[group] = std::pow(whole, taste_.tone * sure - 1.0f) * tuned(groupCentre(group));
        plain[group] = whole * flat[group];
        const auto toneFor = [&](Place place, float power) { return sound(place).part > 0.0f ? flat[group] * backTo(power) : plain[group]; };
        front[group] = toneFor(kFront, fronts);
        middle[group] = direct_ ? 1.0f : toneFor(kMiddle, middles);
        around[group] = {sum.front / count, sum.back / count, sum.cross / count, sum.room / count};
        if (sound(kAround).part <= 0.0f) {
            around[group] = {1.0f / (whole * whole), 1.0f / (whole * whole), 0.0f, 0.0f};
        }
    }
    struct Between {
        int low, high;
        float weight;
        float operator()(const std::array<float, kGroups>& from) const { return from[low] + (from[high] - from[low]) * weight; }
    };
    const auto placeOf = [](double hz) {
        int high = 0;
        while (high < kGroups - 1 && groupCentre(high) < hz) {
            ++high;
        }
        const int low = std::max(0, high - 1);
        const double width = groupCentre(high) - groupCentre(low);
        return Between{low, high, static_cast<float>(width > 0.0 ? std::clamp((hz - groupCentre(low)) / width, 0.0, 1.0) : 0.0)};
    };
    for (int band = 0; band < kFineBands; ++band) {
        const Between at = placeOf(fineCentre(band));
        const auto mix = [&](float Around::*part) { return around[at.low].*part + (around[at.high].*part - around[at.low].*part) * at.weight; };
        around_[band] = {mix(&Around::front), mix(&Around::back), mix(&Around::cross), mix(&Around::room)};
        flat_[band] = at(flat);
        most_[band] = at(most);
    }
    const auto bins = static_cast<size_t>(size_ / 2 + 1);
    for (std::vector<float>* each : {&wall_, &plain_, &past_, &clear_, &shelf_, &tone_, &centred_, &drumsFront_, &drumsBack_, &lean_[0][0], &lean_[0][1], &lean_[1][0], &lean_[1][1], &wide_[0], &wide_[1]}) {
        each->resize(bins);
    }
    for (size_t bin = 0; bin < bins; ++bin) {
        const double hz = static_cast<double>(bin) * sampleRate_ / size_;
        const Between at = placeOf(hz);
        const float back = drumsBack(hz);
        wall_[bin] = wallAt(hz);
        const float through = direct_ ? risingBetween(hz, kPlacedFrom, kPlacedFull) : 1.0f;
        plain_[bin] = at(plain) * through;
        past_[bin] = 1.0f - through;
        tone_[bin] = at(middle);
        shelf_[bin] = gainOf(shelfAt(hz, deeper, brighter));
        centred_[bin] = centred(hz);
        wide_[0][bin] = at(own);
        wide_[1][bin] = at(cross);
        drumsFront_[bin] = at(front) * std::sqrt(1.0f - back);
        drumsBack_[bin] = at(front) * std::sqrt(back);
        for (size_t place = 0; place < lean_.size(); ++place) {
            const float gain = gainOf(depth[place] * openAt(hz));
            lean_[place][0][bin] = gain;
            lean_[place][1][bin] = 1.0f / gain;
        }
    }
    balance_ = {gainOf(-taste_.balance / 2.0f), gainOf(taste_.balance / 2.0f)};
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
    quietRoom();
    ready_ = 0;
    queued_ = 0;
    queueStart_ = 0;
    blocks_ = 0;
    pushed_ = 0;
    emitted_ = 0;
    skip_ = size_ - hop_;
    finished_ = false;
    shift_ = alignment_.shift();
    trust_ = places() && alignment_.matches() ? 1.0f : 0.0f;
    limiter_.reset();
}

int SpatialRenderer::available() const { return queued_; }

int SpatialRenderer::push(const float* left, const float* right, int count) {
    if (!valid_ || finished_) {
        return 0;
    }
    int taken = 0;
    while (taken < count) {
        const int room = static_cast<int>(queue_.size()) / channels() - queued_;
        // 总给结尾留着位置：finish 一次会放进来一个窗口多一点，那时调用方不一定来得及取
        if (filled_ + (count - taken) >= size_ && room < latency() + 2 * hop_) {
            break;
        }
        const int part = std::min(count - taken, size_ - filled_);
        std::transform(left + taken, left + taken + part, input_[0].begin() + filled_, sane);
        std::transform(right + taken, right + taken + part, input_[1].begin() + filled_, sane);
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
    int rest = latency();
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
    const int capacity = static_cast<int>(queue_.size()) / channels();
    for (int done = 0; done < part;) {
        const int run = std::min(part - done, capacity - queueStart_);
        std::copy_n(queue_.begin() + static_cast<ptrdiff_t>(queueStart_) * channels(), run * channels(), out + static_cast<ptrdiff_t>(done) * channels());
        queueStart_ = (queueStart_ + run) % capacity;
        done += run;
    }
    queued_ -= part;
    return part;
}

/** 取出某一刻的摆法，展开到每个频点。at 按响度的格子数 */
void SpatialRenderer::shape(double at) {
    const bool covered = map_ != nullptr && at > -2.0 - kFrameDelay && at < map_->frames() + 1.0;
    const float wanted = covered && places() && alignment_.matches() ? 1.0f : 0.0f;
    trust_ = std::clamp(wanted, trust_ - kTrustStep, trust_ + kTrustStep);
    level_ = (direct_ ? kOwnHeadroom : kHeadroom) / kOverlap * (1.0f + trust_ * (hold_ - 1.0f));
    for (auto& gain : gain_) {
        std::fill(gain.begin(), gain.end(), 0.0f);
    }
    if (trust_ > 0.0f) {
        shapePlaces(at);
    }
}

void SpatialRenderer::shapePlaces(double at) {
    // 一格管两个响度格，时间算在两格正中
    const double position = std::clamp((at - 0.5) / kFramesPerCell, 0.0, static_cast<double>(map_->cells() - 1));
    const int low = static_cast<int>(position);
    const int high = std::min(low + 1, map_->cells() - 1);
    const auto part = static_cast<float>(position - low);
    const auto now = [&](auto value) { return value(low) + (value(high) - value(low)) * part; };
    // 整首歌里人声和伴奏各加多少都不变，开口唱、停下来时伴奏也不会跟着起伏
    const float lift = taste_.calibrate ? map_->recipe().lift : 0.0f;
    const auto [voice, backing] = balanceOf(std::clamp(taste_.voice + lift, -kMostApart, kMostApart), map_->recipe().sung);
    const float bass = backing * gainOf(taste_.bass);
    const float drums = backing * gainOf(taste_.drums);
    const float others = backing * gainOf(taste_.others);
    const float limit = gainOf(kToneLimit);
    std::array<std::array<float, kFineBands>, kLanes> shares{};
    for (int band = 0; band < kFineBands; ++band) {
        const float middle = now([&](int cell) { return map_->middle(cell, band); });
        const float around = now([&](int cell) { return map_->around(cell, band); });
        const float behind = behindOf(now([&](int cell) { return map_->behind(cell, band); }), taste_.behind);
        const Around& ear = around_[band];
        const float power = (1.0f - behind) * ear.front + behind * ear.back + std::sqrt(behind * (1.0f - behind)) * ear.cross + ear.room;
        const float tone = others * flat_[band] * std::clamp(1.0f / std::sqrt(std::max(power, 1e-6f)), 1.0f / limit, most_[band]);
        shares[kCentreLane][band] = middle * (fineCentre(band) > kLiftFrom ? voice * gainOf(-calmAt(fineCentre(band), lift)) : bass);
        shares[kFrontLane][band] = (1.0f - middle - around) * drums;
        shares[kRestLane][band] = shares[kFrontLane][band] + around * others;
        shares[kNearbyLane][band] = around * tone * std::sqrt(1.0f - behind);
        shares[kBehindLane][band] = around * tone * std::sqrt(behind);
        shares[kSendLane][band] = around * tone;
    }
    for (const Spread& one : spread_) {
        for (size_t lane = 0; lane < kLanes; ++lane) {
            gain_[lane][static_cast<size_t>(one.bin)] += one.part * shares[lane][one.band];
        }
    }
    for (size_t bin = 0; bin < clear_.size(); ++bin) {
        const float rest = gain_[kRestLane][bin];
        clear_[bin] = std::min(1.0f, rest * rest);
        gain_[kCentreLane][bin] *= tone_[bin] * trust_;
        for (const Lane lane : {kFrontLane, kNearbyLane, kBehindLane, kSendLane}) {
            gain_[lane][bin] *= trust_ * (1.0f - (direct_ ? past_[bin] : 0.0f));
        }
        if (direct_) {
            gain_[kCentreLane][bin] += rest * trust_ * past_[bin];
        }
    }
}

/** 频谱变回声音，加窗叠到 to 的 at 处 */
void SpatialRenderer::transform(std::vector<float>& to, int at, float gain) {
    fft_.inverse(outRe_.data(), outIm_.data(), scratch_.data());
    for (int i = 0; i < size_; ++i) {
        to[static_cast<size_t>(at + i)] += scratch_[i] * window_[i] * gain;
    }
}

void SpatialRenderer::block() {
    const auto bins = re_[0].size();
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
            re_[channel][bin] *= shelf_[bin];
            im_[channel][bin] *= shelf_[bin];
        }
        std::copy(input_[channel].begin() + hop_, input_[channel].end(), input_[channel].begin());
    }
    filled_ = size_ - hop_;

    const double middle = static_cast<double>(blocks_ * hop_ - (size_ - hop_)) + size_ / 2.0;
    ++blocks_;
    const double at = (origin_ + middle / sampleRate_) / kFrameSeconds - kFrameDelay;
    const double scale = 1.0 / (static_cast<double>(size_) * size_);
    if (map_ != nullptr && middle >= 0.0 && !finished_) {
        alignment_.add(*map_, at, static_cast<float>(10.0 * std::log10(power * scale + 1e-20)));
        strayed_ = alignment_.matches() ? 0 : strayed_ + 1;
    }
    shift_ += std::clamp(alignment_.shift() - shift_, -0.05, 0.05);
    shape(at + shift_);

    if (direct_) {
        spreadToEars();
    } else {
        spread();
    }
    ready_ += hop_;
    emit();
}

void SpatialRenderer::spread() {
    const auto bins = re_[0].size();
    const float asIs = 1.0f - trust_;
    const float* centre = gain_[kCentreLane].data();
    for (size_t bin = 0; bin < bins; ++bin) {
        const float gain = centre[bin] * centred_[bin] / kRoot2;
        outRe_[bin] = gain * (re_[0][bin] + re_[1][bin]);
        outIm_[bin] = gain * (im_[0][bin] + im_[1][bin]);
    }
    transform(mixed_[2], ready_, level_);
    for (size_t side = 0; side < 2; ++side) {
        const float* xr = re_[side].data();
        const float* xi = im_[side].data();
        const float* yr = re_[1 - side].data();
        const float* yi = im_[1 - side].data();
        const float* front = gain_[kFrontLane].data();
        const float* nearby = gain_[kNearbyLane].data();
        const float* behind = gain_[kBehindLane].data();
        const float* drums = lean_[0][side].data();
        const float* others = lean_[1][side].data();
        const float level = level_ * balance_[side];
        for (size_t bin = 0; bin < bins; ++bin) {
            const float other = centre[bin] * centred_[bin] / 2.0f;
            const float around = nearby[bin] * others[bin];
            const float own = centre[bin] - other + asIs * plain_[bin] + front[bin] * drumsFront_[bin] * drums[bin] + around * wide_[0][bin];
            const float across = around * wide_[1][bin] - other;
            outRe_[bin] = own * xr[bin] + across * yr[bin];
            outIm_[bin] = own * xi[bin] + across * yi[bin];
        }
        transform(mixed_[side], ready_, level);
        for (size_t bin = 0; bin < bins; ++bin) {
            const float around = behind[bin] * others[bin];
            const float own = front[bin] * drumsBack_[bin] * drums[bin] + around * wide_[0][bin];
            const float across = around * wide_[1][bin];
            outRe_[bin] = own * xr[bin] + across * yr[bin];
            outIm_[bin] = own * xi[bin] + across * yi[bin];
        }
        transform(mixed_[side + 4], ready_, level);
    }
}

/** 头部响应不到 3 毫秒，比窗短得多，直接在频谱里乘；两边加好再变回声音，只用变两次 */
void SpatialRenderer::spreadToEars() {
    const auto bins = re_[0].size();
    const float asIs = 1.0f - trust_;
    const float* centre = gain_[kCentreLane].data();
    for (size_t ear = 0; ear < 2; ++ear) {
        for (size_t bin = 0; bin < bins; ++bin) {
            const float straight = centre[bin] + asIs * past_[bin];
            earRe_[ear][bin] = straight * re_[ear][bin];
            earIm_[ear][bin] = straight * im_[ear][bin];
        }
    }
    for (size_t side = 0; side < 2; ++side) {
        const float* front = gain_[kFrontLane].data();
        const float* nearby = gain_[kNearbyLane].data();
        const float* behind = gain_[kBehindLane].data();
        const float* drums = lean_[0][side].data();
        const float* others = lean_[1][side].data();
        for (size_t speaker = 0; speaker < head_.size(); ++speaker) {
            const bool ahead = speaker == kFrontSpeaker;
            const float* drumsPart = ahead ? drumsFront_.data() : drumsBack_.data();
            const float* othersPart = ahead ? nearby : behind;
            for (size_t bin = 0; bin < bins; ++bin) {
                const float whole = ahead ? asIs * plain_[bin] : 0.0f;
                const float around = othersPart[bin] * others[bin];
                const float own = whole + front[bin] * drumsPart[bin] * drums[bin] + around * wide_[0][bin];
                const float across = around * wide_[1][bin];
                outRe_[bin] = own * re_[side][bin] + across * re_[1 - side][bin];
                outIm_[bin] = own * im_[side][bin] + across * im_[1 - side][bin];
            }
            for (size_t which = 0; which < 2; ++which) {
                const HeadSpectrum& head = head_[speaker][which];
                const size_t ear = which == 0 ? side : 1 - side;
                for (size_t bin = 0; bin < bins; ++bin) {
                    earRe_[ear][bin] += outRe_[bin] * head.re[bin] - outIm_[bin] * head.im[bin];
                    earIm_[ear][bin] += outRe_[bin] * head.im[bin] + outIm_[bin] * head.re[bin];
                }
            }
        }
    }
    for (size_t ear = 0; ear < 2; ++ear) {
        outRe_.swap(earRe_[ear]);
        outIm_.swap(earIm_[ear]);
        transform(mixed_[ear], ready_, level_ * balance_[ear]);
        outRe_.swap(earRe_[ear]);
        outIm_.swap(earIm_[ear]);
    }
    reflect();
}

void SpatialRenderer::reflect() {
    if (taste_.room <= 0.0f) {
        quietRoom();
        return;
    }
    const auto bins = re_[0].size();
    for (size_t side = 0; side < 2; ++side) {
        const float* others = gain_[kSendLane].data();
        for (size_t bin = 0; bin < bins; ++bin) {
            const float send = sent_.others * wall_[bin] * clear_[bin] * others[bin];
            outRe_[bin] = send * re_[side][bin];
            outIm_[bin] = send * im_[side][bin];
        }
        sendToRoom(side == 0 ? SpatialRoom::kLeft : SpatialRoom::kRight, level_ * balance_[side]);
    }
    const float whole = (1.0f - trust_) * sent_.whole;
    const float* drums = gain_[kFrontLane].data();
    const float* voice = gain_[kCentreLane].data();
    for (size_t bin = 0; bin < bins; ++bin) {
        const float send = wall_[bin] * (sent_.drums * drums[bin] + sent_.voice * voice[bin] + whole) / kRoot2;
        outRe_[bin] = send * (balance_[0] * re_[0][bin] + balance_[1] * re_[1][bin]);
        outIm_[bin] = send * (balance_[0] * im_[0][bin] + balance_[1] * im_[1][bin]);
    }
    sendToRoom(SpatialRoom::kRest, level_);
}

void SpatialRenderer::quietRoom() {
    // 送去反射的声音前后几窗重叠，不清掉的话，再打开时会冒出关掉以前的声音
    for (auto& send : send_) {
        std::fill(send.begin(), send.end(), 0.0f);
    }
    reflections_.reset();
}

void SpatialRenderer::sendToRoom(SpatialRoom::Source source, float gain) {
    auto& send = send_[source];
    transform(send, 0, gain);
    reflections_.add(source, send.data(), hop_, mixed_, ready_);
    std::copy(send.begin() + hop_, send.end(), send.begin());
    std::fill(send.end() - hop_, send.end(), 0.0f);
}

/** 把已经叠完的声音过限幅器，送进输出队列 */
void SpatialRenderer::emit() {
    const int step = limiter_.step();
    constexpr int kAhead = SpatialLimiter::kAhead;
    const int steps = ready_ / step;
    for (int at = 0; at < steps; ++at) {
        float peak = 0.0f;
        for (const auto& channel : mixed_) {
            for (int i = at * step; i < (at + 1) * step; ++i) {
                peak = std::max(peak, std::fabs(channel[i]));
            }
        }
        peaks_[at] = peak;
    }
    const int usable = std::max(0, steps - kAhead);
    const int count = channels();
    const int capacity = static_cast<int>(queue_.size()) / count;
    for (int part = 0; part < usable; ++part) {
        const float from = limiter_.gain();
        const float to = limiter_.next(&peaks_[part]);
        lowestGain_ = std::min(lowestGain_, to);
        for (int i = 0; i < step; ++i) {
            if (skip_ > 0) {
                --skip_;
                continue;
            }
            const float gain = from + (to - from) * static_cast<float>(i + 1) / static_cast<float>(step);
            const int at = (queueStart_ + queued_) % capacity;
            float* frame = &queue_[static_cast<size_t>(at * count)];
            const int source = part * step + i;
            const auto value = [&](int channel) { return std::clamp(mixed_[channel][source] * gain, -1.0f, 1.0f); };
            for (int channel = 0; channel < count; ++channel) {
                frame[channel] = value(channel);
            }
            ++queued_;
            ++emitted_;
        }
    }
    const int done = usable * step;
    for (auto& channel : mixed_) {
        std::copy(channel.begin() + done, channel.end(), channel.begin());
        std::fill(channel.end() - done, channel.end(), 0.0f);
    }
    ready_ -= done;
}

} // namespace neri::spatial
