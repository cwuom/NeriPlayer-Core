#include "spatial/neri_spatial_analyzer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace neri::spatial {

namespace {

enum Stem { kVoice, kDrums, kBass, kGuitar, kPiano, kOther };

/** 人声放错地方最刺耳，拿不准时多算一些给它 */
constexpr float kVoiceCare = 3.0f;
/** 低音留在前面：环绕音箱的低音在耳边会发虚 */
constexpr double kAroundFrom = 120.0;
constexpr double kAroundFull = 250.0;
constexpr float kTiny = 1e-12f;
/** 能量一样时，频率越高的声音波峰越尖：推算最高点时，按频率的这么多次方加权。26 首流行歌上，五样各加 6 dB，推算的和真实的中间差都在 0.6 dB 以内 */
constexpr double kPeakySlope = 0.4;
/** 加 kRiseStep dB 是乘多少，这里等于 6 dB；按能量是它的平方 */
constexpr float kRisen = 1.9952623f;
/** 四周的乐器占整首歌不到这么多，铺开听不出来 */
constexpr double kLeastAround = 0.02;
/** 乐器左右像不到这么多，就是原曲已经够宽：盲听里重新摆不比原曲的左右更受欢迎 */
constexpr float kWidest = 0.4f;
constexpr float kRoomMiddle = -17.0f;
constexpr float kRoomSlope = 18.0f;
/** 音色只补差距的一半，原来怎么混的还听得出来 */
constexpr float kHalfway = 0.5f;
constexpr float kMostShelf = 1.5f;
/** 自动加高音只加这么多：加得再多，镲和齿音就刺耳了 */
constexpr float kMostBright = 0.75f;
/**
 * 人声要比伴奏大这么多 dB：1975 年以后的流行歌平均大 1 dB，让人自己调，多数人还要更大；
 * 网络认出来的比真的高 0.9 dB（49 首有真分轨的歌），一起算进来
 *
 * 出处：Gerdes 和 Siedenburg 2023，JASA Express Letters；欧洲声学大会 2025，论文 716
 */
constexpr float kBalanced = 2.0f;
/** 人声最多抬、最多压多少 dB。抬得再多，高音会刺耳，认错的乐器也会跟着冒出来 */
constexpr float kMostLift = 3.0f;
constexpr float kMostPress = 6.0f;
/**
 * 把握不到前一个就不抬，到后一个才全抬，中间按比例
 *
 * 把握是认出来的人声按响度平均的占比。50 首有真分轨的歌上，它和真的有几成是人声几乎一致（排序相关 0.91）；
 * 去掉人声的伴奏，认错的那些把握一半在 0.2 以下
 */
constexpr double kUnsure = 0.5;
constexpr double kSure = 0.8;
/** 人声占不到这么多的格子当成没在唱；唱着的格子不到这么多，当成没有人声的歌 */
constexpr float kSinging = 0.1f;
constexpr double kLeastSung = 0.05;
/** 留余量时看到这么多的格子为止，再高的极少 */
constexpr double kNearlyAll = 0.999;
/** 换了地方的乐器补过音色，到耳边比按能量推算的再高这么多 dB（26 首流行歌平均） */
constexpr float kEarMore = 0.7f;
constexpr float kNearFrom = 0.75f;
constexpr float kNearSlope = 1.2f;
constexpr float kMostNear = 0.5f;
constexpr float kLeastRoom = -24.0f;
constexpr float kMostRoom = -10.0f;
/** 反射主要落在这一段，只看这里有多窄 */
constexpr double kRoomFrom = 300.0;
constexpr double kRoomTo = 7000.0;

/** 方向主要靠这一段听出来，前后各放多少也在这一段里算 */
constexpr double kPlacedFrom = 300.0;
constexpr double kPlacedTo = 8000.0;
/**
 * 身后最多占多少：有人唱时少，没人唱时多
 *
 * 让人自己调的实验里，有人声的音乐身后比前方小约 10 dB，没有人声的只小约 6 dB
 */
constexpr float kBehindSung = 0.28f;
constexpr float kBehindFree = 0.60f;
/** 人声占到 −14 dB 算开始唱，再大 6 dB 算在唱 */
constexpr float kSungFrom = -14.0f;
constexpr float kSungRange = 6.0f;
/** 正中的主奏往后放的是最宽的乐器的几成：多数人不喜欢主角偏离正中 */
constexpr float kCentred = 0.35f;
/** 响度、上限和人声各按多长时间平均，免得声音忽前忽后 */
constexpr double kSteadySeconds = 1.0;
constexpr double kSungSeconds = 2.0;
constexpr int kSearchSteps = 24;
constexpr float kMostPush = 20.0f;
/** 左右一样的声音最多散开多少 dB */
constexpr float kOpenDrums = 3.5f;
constexpr float kOpenOthers = 7.0f;
/** 响度每级半分贝，从 −60 dB 起；0 留给没有声音 */
constexpr float kLoudFrom = -60.0f;
constexpr float kLoudPerLevel = 0.5f;

/** 左右一样时是 1，互不相干时是 0，相反的也按不相干算 */
float likeness(double ll, double rr, double re) { return ll > 0.0 && rr > 0.0 ? static_cast<float>(std::clamp(re / std::sqrt(ll * rr), 0.0, 1.0)) : 0.0f; }

/** 按汉宁窗平均，两头用最边上的值补 */
std::vector<float> steady(const std::vector<float>& values, double seconds) {
    const int count = static_cast<int>(values.size());
    const int reach = std::max(1, static_cast<int>(seconds / SpatialSong::kCellSeconds)) / 2;
    std::vector<float> window;
    float whole = 0.0f;
    for (int i = -reach; i <= reach; ++i) {
        whole += window.emplace_back(0.5f + 0.5f * std::cos(3.14159265f * static_cast<float>(i) / static_cast<float>(reach + 1)));
    }
    std::vector<float> out(values.size());
    for (int at = 0; at < count; ++at) {
        float sum = 0.0f;
        for (int i = -reach; i <= reach; ++i) {
            sum += window[static_cast<size_t>(i + reach)] * values[static_cast<size_t>(std::clamp(at + i, 0, count - 1))];
        }
        out[static_cast<size_t>(at)] = sum / whole;
    }
    return out;
}

float loudOf(uint8_t level) { return level == 0 ? 0.0f : std::pow(10.0f, (kLoudFrom + kLoudPerLevel * static_cast<float>(level)) / 10.0f); }

/** 耳朵对不同频率有多灵敏，照着 BS.1770 简化：低音少算，1.5 kHz 以上多算 */
double loudnessOf(double hz) {
    const double square = hz * hz;
    return square / (square + 60.0 * 60.0) * (1.0 + 1.5 * square / (square + 1500.0 * 1500.0));
}

uint8_t levelOf(float share) { return static_cast<uint8_t>(std::clamp(std::lround(share * (kShareLevels - 1)), 0l, static_cast<long>(kShareLevels - 1))); }

} // namespace

/** 四周的乐器左右有多像，-1 到 1，越小越宽；没有声音时当成完全一样 */
std::optional<float> SceneMaker::sameOf(const Groups& sums) {
    double same = 0.0;
    double all = 0.0;
    for (int group = 0; group < kGroups; ++group) {
        if (groupCentre(group) < kRoomFrom || groupCentre(group) > kRoomTo) {
            continue;
        }
        same += 2.0 * sums[group].re;
        all += sums[group].ll + sums[group].rr;
    }
    return all > 0.0 ? std::optional(static_cast<float>(same / all)) : std::nullopt;
}

/** 低音或者高音比多数歌偏出去的，往回拉一半；在多数歌的范围里就不动 */
float SceneMaker::backToUsual(const Range& range, const Range& usual) const {
    const double part = heardIn(range);
    const double body = heardIn(kBody);
    if (part <= 0.0 || body <= 0.0) {
        return 0.0f;
    }
    const auto over = static_cast<float>(10.0 * std::log10(part / body));
    return std::clamp(kHalfway * (std::clamp(over, usual.from, usual.to) - over), -kMostShelf, kMostShelf);
}

double SceneMaker::heardIn(const Range& range) const {
    double sum = 0.0;
    for (int band = 0; band < kFineBands; ++band) {
        if (fineCentre(band) > range.from && fineCentre(band) < range.to) {
            sum += energy_[static_cast<size_t>(band)];
        }
    }
    return sum;
}

SceneMaker::SceneMaker() {
    for (int band = 0; band < kFineBands; ++band) {
        high_[band] = static_cast<float>(std::clamp((fineCentre(band) - kAroundFrom) / (kAroundFull - kAroundFrom), 0.0, 1.0));
        peaky_[band] = static_cast<float>(std::pow(fineCentre(band) / 1000.0, kPeakySlope));
        shelves_[band] = {std::pow(10.0f, shelfAt(fineCentre(band), kRiseStep, 0.0f) / 10.0f), std::pow(10.0f, shelfAt(fineCentre(band), 0.0f, kRiseStep) / 10.0f)};
    }
}

void SceneMaker::hearSinging(const SpatialSong& song, const float* shares) {
    const auto& stereo = song.stereo(cells());
    double voice = 0.0;
    double heard = 0.0;
    double sure = 0.0;
    for (int band = 0; band < kFineBands; ++band) {
        const double whole = static_cast<double>(stereo.ll[band]) + stereo.rr[band];
        const double energy = loudnessOf(fineCentre(band)) * whole;
        energy_[static_cast<size_t>(band)] += whole;
        const double part = shares[static_cast<size_t>(kVoice) * kFineBands + static_cast<size_t>(band)];
        voice += energy * part;
        sure += energy * part * part;
        heard += energy;
    }
    voice_.push_back(static_cast<float>(voice));
    rest_.push_back(static_cast<float>(heard - voice));
    sure_.push_back(static_cast<float>(sure));
}

/**
 * 人声太小的歌往上抬，太大的往下压，整首歌只用这一个值，从头到尾不变
 *
 * 只看有人唱的地方两边差多少。认得越没把握，动得越少；没有人唱的歌不动，不然抬的是认错的乐器
 */
void SceneMaker::balanceVoice() {
    double voice = 0.0;
    double rest = 0.0;
    double sungVoice = 0.0;
    double sungRest = 0.0;
    double sure = 0.0;
    size_t sung = 0;
    for (size_t at = 0; at < voice_.size(); ++at) {
        voice += voice_[at];
        rest += rest_[at];
        if (voice_[at] > kSinging * (voice_[at] + rest_[at])) {
            sungVoice += voice_[at];
            sungRest += rest_[at];
            sure += sure_[at];
            ++sung;
        }
    }
    scene_.recipe.sung = voice + rest > 0.0 ? static_cast<float>(std::clamp(voice / (voice + rest), 0.0, 1.0)) : 0.0f;
    if (static_cast<double>(sung) >= kLeastSung * static_cast<double>(voice_.size()) && sungVoice > 0.0 && sungRest > 0.0) {
        const float lift = std::clamp(kBalanced - static_cast<float>(10.0 * std::log10(sungVoice / sungRest)), -kMostPress, kMostLift);
        scene_.recipe.lift = lift * static_cast<float>(std::clamp((sure / sungVoice - kUnsure) / (kSure - kUnsure), 0.0, 1.0));
    }
}

/**
 * 算拆开摆以后最响的地方会到多高：人声抬起来、集中到一个声道，峰值比原曲高得多
 *
 * 每一格按能量变了多少倍，推算波形的最高点也变多少倍；极少数特别高的留给限幅器
 */
void SceneMaker::findTops() {
    if (tops_.empty()) {
        return;
    }
    const Recipe& recipe = scene_.recipe;
    const Balance gain = balanceOf(recipe.lift, recipe.sung);
    const float deep = gain.backing * std::pow(10.0f, recipe.low / 20.0f);
    const float voice = gain.voice * gain.voice;
    const float bass = deep * deep;
    const float rest = gain.backing * gain.backing;
    // 每一格变成多高，取几乎最高的那个。只加大一样时，最响的地方会换到别处，所以每一样都要从头找
    std::vector<float> values(tops_.size());
    const auto topOf = [&](const auto& heightOf) {
        std::transform(tops_.begin(), tops_.end(), values.begin(), heightOf);
        const auto at = values.begin() + static_cast<ptrdiff_t>(static_cast<double>(values.size() - 1) * kNearlyAll);
        std::nth_element(values.begin(), at, values.end());
        return 20.0f * std::log10(std::max(*at, 1e-4f));
    };
    const auto middleOf = [&](int strength) {
        const float sung = strength == kVoiceStrength ? voice * kRisen * kRisen : voice;
        const float low = strength == kBassStrength ? bass * kRisen * kRisen : bass;
        return topOf([=](const Top& top) {
            const float shelf = strength == kLowStrength || strength == kHighStrength ? top.middleShelf[strength - kLowStrength] : 1.0f;
            return top.middle * std::sqrt(shelf * (sung * top.voice + low * top.bass) / (top.together + kTiny));
        });
    };
    const auto earOf = [&](int strength) {
        const float sung = strength == kVoiceStrength ? voice * kRisen * kRisen : voice;
        const float low = strength == kBassStrength ? bass * kRisen * kRisen : bass;
        return topOf([=](const Top& top) {
            const float shelf = strength == kLowStrength || strength == kHighStrength ? top.earShelf[strength - kLowStrength] : 1.0f;
            const float others = strength == kDrumsStrength ? top.drummed : strength == kOthersStrength ? top.played : top.rest;
            return top.side * std::sqrt(shelf * (sung * top.sung + low * top.deep + rest * others) / (top.all + kTiny));
        });
    };
    const float middle = middleOf(kStrengths);
    const float ear = earOf(kStrengths);
    scene_.recipe.topMiddle = middle;
    scene_.recipe.topEar = ear + kEarMore;
    for (int strength = 0; strength < kStrengths; ++strength) {
        scene_.recipe.middleRises[strength] = std::clamp(middleOf(strength) - middle, 0.0f, kRiseStep);
        scene_.recipe.earRises[strength] = std::clamp(earOf(strength) - ear, 0.0f, kRiseStep);
    }
}

/** 本来就宽的乐器（双吉他、铺底、混响）先去身后，正中的主奏和混着人声的地方留在前面 */
SceneMaker::Moment SceneMaker::momentOf(const SpatialSong& song, const float* shares) const {
    const int cell = cells();
    const auto& now = song.stereo(cell);
    const auto& before = song.stereo(std::max(cell - 1, song.firstKept()));
    const auto& after = song.stereo(std::min(cell + 1, song.cells() - 1));
    Moment out;
    for (int band = 0; band < kFineBands; ++band) {
        const auto of = [&](Stem stem) { return shares[static_cast<size_t>(stem) * kFineBands + static_cast<size_t>(band)]; };
        const auto both = [&](const SpatialSong::Stereo& at) { return at.ll[band] + at.rr[band]; };
        const float voice = kVoiceCare * of(kVoice);
        const float others = of(kGuitar) + of(kPiano) + of(kOther);
        const float whole = voice + of(kDrums) + of(kBass) + others;
        const float around = both(before) + 2.0f * both(now) + both(after);
        const float wide = around > 0.0f ? std::clamp(1.0f - 2.0f * (before.re[band] + 2.0f * now.re[band] + after.re[band]) / around, 0.0f, 1.0f) : 0.0f;
        const float sure = others / (others + voice + kTiny);
        out.want[band] = static_cast<uint8_t>(std::lround((kCentred + (1.0f - kCentred) * wide) * sure * sure * sure * sure * 255.0f));
        if (fineCentre(band) < kPlacedFrom || fineCentre(band) > kPlacedTo) {
            continue;
        }
        const float energy = both(now) * static_cast<float>(fineCentre(band)) / (whole + kTiny);
        out.voice += voice * energy;
        out.others += (whole - others) * energy;
        out.loud[band] = static_cast<uint8_t>(std::clamp(std::lround((10.0f * std::log10(others * energy + 1e-20f) - kLoudFrom) / kLoudPerLevel), 0l, 255l));
    }
    return out;
}

void SceneMaker::add(const SpatialSong& song, const std::vector<float>& shares) {
    constexpr size_t kRow = static_cast<size_t>(SharesNet::kStems) * kFineBands;
    constexpr int kTop = kShareLevels - 1;
    const auto count = [](Sum& sum, float part, const SpatialSong::Stereo& stereo, int band) {
        sum.ll += static_cast<double>(part) * stereo.ll[band];
        sum.rr += static_cast<double>(part) * stereo.rr[band];
        sum.re += static_cast<double>(part) * stereo.re[band];
    };
    for (size_t row = 0; row + kRow <= shares.size(); row += kRow) {
        hearSinging(song, &shares[row]);
        moments_.push_back(momentOf(song, &shares[row]));
        const auto& stereo = song.stereo(cells());
        auto& middles = scene_.middle.emplace_back();
        auto& arounds = scene_.around.emplace_back();
        Top& top = tops_.emplace_back();
        top.middle = stereo.middle;
        top.side = stereo.side;
        float inMiddle = 0.0f;
        float atEar = 0.0f;
        for (int band = 0; band < kFineBands; ++band) {
            const auto of = [&](Stem stem) { return shares[row + static_cast<size_t>(stem) * kFineBands + band]; };
            const float others = of(kGuitar) + of(kPiano) + of(kOther);
            const float around = others * high_[band];
            const float front = of(kDrums) + others - around;
            const float cared = kVoiceCare * of(kVoice) + of(kBass);
            middles[band] = levelOf(cared / (cared + front + around + kTiny));
            arounds[band] = levelOf(around / (front + around + kTiny));
            const float whole = (stereo.ll[band] + stereo.rr[band]) * peaky_[band];
            const float share = static_cast<float>(middles[band]) / kTop;
            const float together = std::max(0.0f, whole + 2.0f * stereo.re[band] * peaky_[band]) / 2.0f;
            top.all += whole;
            top.together += together;
            const float centred = share * share * together * centredAt(fineCentre(band)) * centredAt(fineCentre(band));
            (fineCentre(band) > kLiftFrom ? top.voice : top.bass) += centred;
            (fineCentre(band) > kLiftFrom ? top.sung : top.deep) += share * share * whole;
            const float aside = static_cast<float>(arounds[band]) / kTop;
            const float left = (1.0f - share) * (1.0f - share) * whole;
            const float drummed = (1.0f - aside) * kRisen + aside;
            const float played = 1.0f - aside + aside * kRisen;
            top.rest += left;
            top.drummed += drummed * drummed * left;
            top.played += played * played * left;
            const float heard = share * share * whole + left;
            inMiddle += centred;
            atEar += heard;
            for (size_t shelf = 0; shelf < 2; ++shelf) {
                top.middleShelf[shelf] += shelves_[band][shelf] * centred;
                top.earShelf[shelf] += shelves_[band][shelf] * heard;
            }
            const float parts[kPlaces] = {of(kVoice) + of(kBass), front, around};
            for (int place = 0; place < kPlaces; ++place) {
                count(sums_[place][groupOf(band)], parts[place], stereo, band);
            }
            count(drums_, of(kDrums), stereo, band);
            count(others_, others, stereo, band);
            const double power = std::sqrt(static_cast<double>(stereo.ll[band]) + stereo.rr[band]);
            all_ += power;
            around_ += power * (kTop - middles[band]) * arounds[band] / (kTop * kTop);
        }
        for (size_t shelf = 0; shelf < 2; ++shelf) {
            top.middleShelf[shelf] = inMiddle > 0.0f ? top.middleShelf[shelf] / inMiddle : 1.0f;
            top.earShelf[shelf] = atEar > 0.0f ? top.earShelf[shelf] / atEar : 1.0f;
        }
    }
}

void SceneMaker::placeBehind() {
    const size_t count = moments_.size();
    std::array<float, 256> loud{};
    for (int level = 0; level < 256; ++level) {
        loud[static_cast<size_t>(level)] = loudOf(static_cast<uint8_t>(level));
    }
    std::vector<float> voice(count), others(count), whole(count);
    for (size_t at = 0; at < count; ++at) {
        voice[at] = moments_[at].voice;
        others[at] = moments_[at].others;
        for (const uint8_t level : moments_[at].loud) {
            whole[at] += loud[level];
        }
    }
    voice = steady(voice, kSteadySeconds);
    others = steady(others, kSteadySeconds);
    whole = steady(whole, kSteadySeconds);
    std::vector<float> cap(count);
    for (size_t at = 0; at < count; ++at) {
        const float part = 10.0f * std::log10(voice[at] / (others[at] + whole[at] + kTiny) + 1e-9f);
        cap[at] = std::clamp((part - kSungFrom) / kSungRange, 0.0f, 1.0f);
    }
    cap = steady(cap, kSungSeconds);
    for (float& most : cap) {
        most = kBehindFree + (kBehindSung - kBehindFree) * most;
    }
    // 每一刻找一个推多少的系数，让身后刚好不超过上限；前后两刻要平均，所以整首一起试
    std::vector<float> low(count, 0.0f), high(count, kMostPush), behind(count), kept(count);
    const auto partOf = [&](const Moment& moment, int band, float push) { return std::min(kMostBehind, push * static_cast<float>(moment.want[band]) / 255.0f); };
    for (int step = 0; step < kSearchSteps; ++step) {
        for (size_t at = 0; at < count; ++at) {
            behind[at] = kept[at] = 0.0f;
            for (int band = 0; band < kFineBands; ++band) {
                if (moments_[at].loud[band] == 0) {
                    continue;
                }
                const float part = partOf(moments_[at], band, (low[at] + high[at]) / 2.0f);
                // 前后两份到耳边会叠起来，调回原来的大小以后各自变小
                const float one = loud[moments_[at].loud[band]] / (1.0f + 2.0f * std::sqrt(part * (1.0f - part)));
                behind[at] += part * one;
                kept[at] += one;
            }
        }
        behind = steady(behind, kSteadySeconds);
        kept = steady(kept, kSteadySeconds);
        for (size_t at = 0; at < count; ++at) {
            (behind[at] > cap[at] * (others[at] + kept[at]) ? high : low)[at] = (low[at] + high[at]) / 2.0f;
        }
    }
    low = steady(low, kSteadySeconds);
    scene_.behind.resize(count);
    for (size_t at = 0; at < count; ++at) {
        for (int band = 0; band < kFineBands; ++band) {
            scene_.behind[at][band] = levelOf(std::sqrt(partOf(moments_[at], band, low[at]) / kMostBehind));
        }
    }
}

Scene SceneMaker::finish(const std::vector<float>& loudness) {
    for (int group = 0; group < kGroups; ++group) {
        double all = 0.0;
        for (const auto& place : sums_) {
            all += place[group].ll + place[group].rr;
        }
        for (int place = 0; place < kPlaces; ++place) {
            const Sum& sum = sums_[place][group];
            const double own = sum.ll + sum.rr;
            if (own > 0.0) {
                scene_.sounds[place][group] = {static_cast<float>((sum.ll - sum.rr) / own), static_cast<float>(2.0 * sum.re / own), static_cast<float>(own / all)};
            }
        }
    }
    const std::optional<float> same = sameOf(sums_[kAround]);
    // 左右越像听着越窄，反射的好处越大；本来就宽的再加只会忽强忽弱。在 50 首有真分轨的歌上一半挑、另一半验过
    scene_.recipe.room = same ? std::clamp(kRoomMiddle + kRoomSlope * (*same - 0.5f), kLeastRoom, kMostRoom) : kLeastRoom;
    scene_.recipe.near = same ? std::clamp(kNearSlope * (kNearFrom - *same), 0.0f, kMostNear) : 0.0f;
    scene_.recipe.low = backToUsual(kDeep, kUsualDeep);
    scene_.recipe.high = std::min(backToUsual(kBright, kUsualBright), kMostBright);
    scene_.recipe.plain = around_ <= kLeastAround * all_ || same.value_or(0.0f) < kWidest;
    scene_.recipe.openFront = kOpenDrums * likeness(drums_.ll, drums_.rr, drums_.re);
    scene_.recipe.openAround = kOpenOthers * likeness(others_.ll, others_.rr, others_.re);
    placeBehind();
    balanceVoice();
    findTops();
    scene_.loud.reserve(loudness.size());
    for (const float value : loudness) {
        scene_.loud.push_back(static_cast<uint8_t>(std::clamp(std::lround((value - kLoudFloor) / kLoudStep), 0l, 63l)));
    }
    return std::move(scene_);
}

/** 算到第 to 格，用完的丢掉 */
bool SpatialAnalyzer::place(int to, const std::function<bool()>& keepGoing) {
    const std::vector<float> shares = song_.shares(net_, maker_.cells(), to, lanes_, keepGoing);
    if (shares.empty()) {
        return false;
    }
    maker_.add(song_, shares);
    song_.drop(to - SharesNet::kContext);
    return true;
}

void SpatialAnalyzer::push(const float* left, const float* right, int count) {
    // 一次喂得再多也分开记，不然攒下来的还是整首
    constexpr int kOnce = 1 << 16;
    const int batch = lanes_ * SpatialSong::kPiece;
    for (int at = 0; at < count && song_.cells() <= kMaxCells; at += kOnce) {
        song_.push(left + at, right + at, std::min(kOnce, count - at));
        while (song_.settled() - maker_.cells() >= batch) {
            place(maker_.cells() + batch, [] { return true; });
        }
    }
}

std::vector<uint8_t> SpatialAnalyzer::finish(const std::function<bool()>& keepGoing) {
    song_.finish();
    if (song_.cells() == 0 || song_.cells() > kMaxCells) {
        return {};
    }
    const int batch = lanes_ * SpatialSong::kPiece;
    while (maker_.cells() < song_.cells()) {
        if (!place(std::min(song_.cells(), maker_.cells() + batch), keepGoing)) {
            return {};
        }
    }
    return keepGoing() ? maker_.finish(song_.loudness()).encode() : std::vector<uint8_t>{};
}

} // namespace neri::spatial
