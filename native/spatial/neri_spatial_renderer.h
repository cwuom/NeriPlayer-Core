#pragma once

#include "spatial/neri_spatial_map.h"
#include "vocalsep/neri_vocalsep_fft.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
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
    static constexpr int kAhead = 8;
    static constexpr float kCeiling = 0.98f;

    explicit SpatialLimiter(double sampleRate);
    void reset();
    /** peaks[0] 是马上要输出的一小段，后面是接下来的几段；返回这一小段末尾的增益 */
    float next(const float* peaks);
    float gain() const { return gain_; }
    /** 一小段有多少帧，不管采样率都约 1.4 毫秒。采样率高时不跟着加长，收得太快会发破 */
    int step() const { return step_; }

private:
    int step_;
    float gain_ = 1.0f;
    /** 最近平均压到多少。零星的尖峰过后很快回到这里，再慢慢放开：一直很响的歌才不会跟着鼓点忽大忽小 */
    float usual_ = 1.0f;
    float settle_, quick_, slow_;
};

/** 由谁变成耳机里的两个声道：自己算的放出来就能听，交给系统的是 5.1。反射只有自己算时才加，系统有它自己的房间 */
enum class Room { kOwn, kFromSystem };

/** 每个人自己调的，和歌无关，随时可以改；默认值是盲听用的摆法 */
struct Taste {
    /** 自动按歌决定；拆开摆和原样铺开不管什么歌都一样。顺序不能变，应用按数字传 */
    enum class Way : uint8_t { kAuto, kPlaced, kPlain };
    Way way = Way::kPlaced;
    /** 自动平衡人声和伴奏，校准低音和高音；下面几个在这个基础上加减 */
    bool calibrate = true;
    /** 人声相对伴奏加多少 dB：抬一边就压另一边，总响度不变。下面这四个只在拆开摆时起作用，原样铺开就是一点都不拆 */
    float voice = 0.0f;
    /** 各种声音分别加多少 dB，负的是减 */
    float drums = 0.0f;
    float bass = 0.0f;
    float others = 0.0f;
    /** 整首歌的低音和高音加多少 dB */
    float low = 0.0f;
    float high = 0.0f;
    /** 人声有多居中：1 全在正中，0 照原曲的左右 */
    float centre = 1.0f;
    /** 乐器往身后放多少：1 按歌算，0 全在前面，2 最多，歌里本来一点都不放的也会放 */
    float behind = 1.0f;
    /** 鼓有几成放到身后 */
    float drumsBehind = 0.0f;
    /** 有多开阔：1 按歌算，把挤在中间的鼓和乐器散开；往大调再把乐器的左右拉宽，往小调收拢，0 最窄，2 最宽 */
    float open = 1.0f;
    /** 补回多少经过头部以后变掉的音色：1 全补，0 不补 */
    float tone = 1.0f;
    /** 右边比左边大多少 dB */
    float balance = 0.0f;
    /** 自己渲染时的房间感：1 按歌算，0 没有，2 最多。交给系统时用不上，系统有它自己的 */
    float room = 1.0f;
    /** 自己渲染时的头有多大，越大两侧的声音越靠外：1 是普通大小，差不出 kHeadApart。也是交给系统时用不上 */
    float head = 1.0f;
    static constexpr float kHeadApart = 0.15f;
    /** 自己渲染时的耳朵有多大、前后的音色差得有多明显，见 EarShape。耳朵差不出 kEarMost 倍 */
    float ear = 1.0f;
    float shape = 1.0f;
    static constexpr float kEarMost = 1.25f;

    bool operator==(const Taste& other) const;
    /** 超出范围或者不是数的换成能用的 */
    Taste sane() const;
};

/** 依次是左前、右前、中置、低音、左环绕、右环绕；自己算时只用前两个，就是左右耳 */
using SpatialChannels = std::array<std::vector<float>, 6>;

/**
 * 一间很小的屋子，让声音听起来在头外面，而不是在脑袋里。送进来三路：四周乐器的左、右，和其余声音合成的一路
 *
 * 直达声过后先静一小会儿，再来一串越来越轻的碎反射，有正有负，两只耳朵各听各的，到 90 毫秒为止。
 * 不模拟墙面在哪里，那样音色会一段一段地空掉
 */
class SpatialRoom {
public:
    /** maxCount：一次最多送进来多少个采样 */
    SpatialRoom(double sampleRate, int maxCount);

    enum Source : size_t { kLeft, kRight, kRest, kSources };

    void reset();
    /** 送进来 count 个采样，反射加到 channels 的左右耳，从 at 处开始。送进来多少能量，两只耳朵一共就收到多少 */
    void add(Source source, const float* send, int count, SpatialChannels& channels, int at);

private:
    struct Tap {
        int delay, ear;
        float gain;
    };
    std::array<std::vector<Tap>, kSources> taps_;
    /** 前面 longest_ 个是以前送来的，后面接着放这一次的 */
    std::array<std::vector<float>, kSources> history_;
    int longest_ = 0;
};

/**
 * 把双声道的歌按摆法数据铺开；没有摆法数据时左右原样放在前面两侧，只补音色
 *
 * 交给系统渲染时是 5.1：左前、右前、中置、低音（恒为 0）、左环绕、右环绕。自己渲染时是耳机的左右两个声道
 *
 * 输出第 n 帧对应输入第 n 帧，不提前也不推后；代价是要多喂 latency() 帧才能取到同样多的输出。
 * 构造以后不再分配内存，可以在实时音频线程里用；同一个实例不能被多个线程同时使用
 */
class SpatialRenderer {
public:
    static constexpr int kChannels = 6;
    static constexpr int kEars = 2;
    /** 交给系统时整体留 2 dB 余量。拆开摆还会更高的歌，再按它最响的地方多留，见 Recipe::topMiddle */
    static constexpr float kHeadroom = 0.794f;
    /** 自己渲染时不留：到耳边本来就和原曲一样响，留了就会变小声。零星的尖峰由限幅器收 */
    static constexpr float kOwnHeadroom = 1.0f;

    /** maxBlock：一次最多喂多少帧。map 是空的就不能用 */
    SpatialRenderer(std::shared_ptr<const SpatialMap> map, double sampleRate, int maxBlock, Room room = Room::kOwn);
    /** 没有摆法数据，左右原样放在前面两侧 */
    SpatialRenderer(double sampleRate, int maxBlock, Room room);

    bool valid() const { return valid_; }
    /**
     * 放到一半才算好的摆法，从下一小段开始半秒内慢慢换上，声音不断。和 push 在同一条线上调用，不分配内存
     *
     * 只能在还没有摆法时给一次，给不了时返回 false
     */
    bool place(std::shared_ptr<const SpatialMap> map);
    /** 取出来的一帧有几个声道：交给系统的 6 个，自己渲染的 2 个 */
    int channels() const { return direct_ ? kEars : kChannels; }
    /** 换一套个人设置，从下一小段开始生效，不会断音。和 push 在同一条线上调用 */
    void season(const Taste& taste);
    /** 交给系统渲染时，按量出来的音色补；给空的就换回苹果的。自己渲染时用不上。和 push 在同一条线上调用，不分配内存 */
    void hear(const std::optional<MeasuredEars>& ears);
    /** 多喂这么多，以后每喂 n 帧就一定取得到 n 帧；限幅器凑满一步才出声，所以要多算一步 */
    int latency() const { return size_ + limiter_.step() * (SpatialLimiter::kAhead + 1); }

    /** 从歌的这个位置重新开始，已经核对出来的时间差留着 */
    void start(double songSeconds);
    /** 再喂 count 帧，最多 maxBlock；返回实际收下的帧数，放不下时先取走一些输出 */
    int push(const float* left, const float* right, int count);
    /** 后面没有了：把剩下的都算完 */
    void finish();
    /** 现在能取多少帧 */
    int available() const;
    /** 取出最多 count 帧，各声道交错；返回实际帧数 */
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
    /** 一个频点分给一条频带的那一份；一个频点各份加起来是 1 */
    struct Spread {
        int bin, band;
        float part;
    };
    /** 一格 1024/44100 秒，430 格约 10 秒。中间短暂对不上的会自己恢复，不算 */
    static constexpr int kStrayLimit = 430;
    SpatialRenderer(std::shared_ptr<const SpatialMap> map, bool usable, double sampleRate, int maxBlock, Room room);
    void block();
    void prepareHead();
    void prepareTone();
    void shapePlaces(double at);
    /** 这首歌现在该不该拆开摆 */
    bool places() const;
    /** 拆开摆时整首歌统一乘多少，最响的地方才不会超出上限；自己调高了什么，也一起算进来 */
    float roomLeft() const;
    void shape(double at);
    /** 这一小段变成 5.1，或者直接变成两只耳朵听到的 */
    void spread();
    void spreadToEars();
    void reflect();
    void quietRoom();
    /** outRe_ 和 outIm_ 里的送去反射 */
    void sendToRoom(SpatialRoom::Source source, float gain);
    void transform(std::vector<float>& to, int at, float gain);
    void emit();

    /** 乐器分前后两份；另外还有乐器送去反射的那一份，和除了正中以外的全部 */
    enum Lane : int { kCentreLane, kFrontLane, kNearbyLane, kBehindLane, kSendLane, kRestLane, kLanes };
    /** 四周的声音在一个频带里到耳边有多响：全在前面、全在身后、前后同时有时多出来的，和反射带来的 */
    struct Around {
        float front = 1.0f, back = 1.0f, cross = 0.0f, room = 0.0f;
    };

    std::shared_ptr<const SpatialMap> map_;
    Taste taste_;
    double sampleRate_;
    int maxBlock_;
    int size_;
    int hop_;
    vocalsep::RealFft fft_;
    bool valid_;
    /** 自己渲染成左右耳。人声不经过头部数据，直接送进两只耳朵：这样一定在正中，音色也不变 */
    bool direct_;

    std::vector<int> bands_;
    std::vector<float> window_;
    std::vector<Spread> spread_;
    /** 每处声音在每个频点补多少，到了耳边才和原曲一样响、一样的音色 */
    std::vector<float> tone_;
    std::array<Around, kFineBands> around_{};
    /** 个人设置里少补一些音色时，每个频带统一去掉多少 */
    std::array<float, kFineBands> flat_{};
    /** 每个频带最多抬高多少倍 */
    std::array<float, kFineBands> most_{};
    std::optional<MeasuredEars> measured_;
    /** 自己渲染时用的，跟着头的大小变 */
    std::array<Ear, kFineBands> ownEars_{};
    /** 没有摆法可用时放在前面两侧，补这么多 */
    std::vector<float> plain_;
    /** 自己渲染时这么多不经过头部：低音听不出方向 */
    std::vector<float> past_;
    /** 正中的声音在每个频点有多少进中置，剩下的照原曲放在前面两侧：低音听不出方向，不用挤到一个音箱里 */
    std::vector<float> centred_;
    /** 鼓在每个频点往前、往后各放多少 */
    std::vector<float> drumsFront_, drumsBack_;
    /** [鼓、乐器][左、右]：散开时每个频点各乘多少，两边互为倒数 */
    std::array<std::array<std::vector<float>, 2>, 2> lean_;
    /** 乐器的左右调宽或者收拢：每个频点留多少自己这边的、加多少另一边的 */
    std::array<std::vector<float>, 2> wide_;
    /** 每个频点的乐器能送多少去反射：混着人声的少送，不然人声的位置会晃 */
    std::vector<float> clear_;
    /** 送去反射的多少：低频不送，不然低音发糊；高频削掉一些，墙会吸 */
    std::vector<float> wall_;
    SpatialRoom reflections_;
    /** 乐器、鼓、人声、没拆开的整首歌各送多大去反射 */
    struct Sent {
        float others = 0.0f, drums = 0.0f, voice = 0.0f, whole = 0.0f;
    } sent_;
    /** 每个频点从前方、环绕的音箱到近的、远的那只耳朵；交给系统时是空的 */
    struct HeadSpectrum {
        std::vector<float> re, im;
    };
    std::array<std::array<HeadSpectrum, 2>, 2> head_;
    /** 两只耳朵还在加的频谱 */
    std::array<std::vector<float>, 2> earRe_, earIm_;
    std::array<float, 2> balance_{1.0f, 1.0f};
    /** 整首歌每个频点乘多少：低音和高音 */
    std::vector<float> shelf_;

    std::array<std::vector<float>, 2> input_;
    int filled_ = 0;
    std::array<std::vector<float>, 2> re_, im_;
    std::vector<float> scratch_, outRe_, outIm_;
    /** 这一刻各处的增益，已经乘过音色 */
    std::array<std::vector<float>, kLanes> gain_;
    /** 还在叠加的反射原料 */
    std::array<std::vector<float>, SpatialRoom::kSources> send_;

    /** 前面是已经完整的，后面还在叠加 */
    SpatialChannels mixed_;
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
    /** 拆开摆的有几成 */
    float trust_ = 1.0f;
    /** 拆开摆的时候整首歌统一乘多少，和这一刻实际乘多少 */
    float hold_ = 1.0f;
    float level_ = 1.0f;
    double shift_ = 0.0;
    float lowestGain_ = 1.0f;

    SpatialAlignment alignment_;
    SpatialLimiter limiter_;
};

} // namespace neri::spatial
