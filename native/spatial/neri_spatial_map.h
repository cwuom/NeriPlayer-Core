#pragma once

#include "spatial/neri_spatial_bands.h"
#include "spatial/neri_spatial_coder.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace neri::spatial {

/** 摆法或音色的算法改了就加一，以前存的不再使用 */
constexpr uint32_t kAlgorithmRevision = 1;

constexpr int kGainLevels = 8;
/** 送往环绕的比例最多这么大，8 级都用在这个范围里 */
constexpr float kSideScale = 0.5f;
constexpr int kToneLevels = 32;
constexpr float kToneStep = 0.75f;
constexpr int kToneZero = 16;
constexpr float kLoudStep = 2.0f;
constexpr float kLoudFloor = -70.0f;

/** 一个时间格里存的内容；环绕和音色每两格才有新的 */
struct MapFrame {
    std::array<uint8_t, kHighBands> centre{};
    std::array<std::array<uint8_t, kSideGroups>, 2> side{};
    /** 中置、其余 */
    std::array<std::array<uint8_t, kGroups>, 2> tone{};
    uint8_t loud = 0;
};

/** 一首歌的摆法：每个频段送多少到中置和环绕，各补多少音色。不含任何声音，解开以后只读，可以跨线程用 */
class SpatialMap {
public:
    /** 数据损坏或者不是这一版算法算的，返回空 */
    static std::shared_ptr<const SpatialMap> decode(const uint8_t* data, size_t size);

    int frames() const { return static_cast<int>(loud_.size()); }
    double seconds() const { return frames() * kFrameSeconds; }

    const uint8_t* centre(int frame) const { return &centre_[static_cast<size_t>(frame) * kHighBands]; }
    const uint8_t* side(int half, int channel) const { return &side_[(static_cast<size_t>(half) * 2 + channel) * kSideGroups]; }
    const uint8_t* tone(int half, int part) const { return &tone_[(static_cast<size_t>(half) * 2 + part) * kGroups]; }
    /** 这一格原曲有多响，单位 dB */
    float loudness(int frame) const { return static_cast<float>(loud_[static_cast<size_t>(frame)]) * kLoudStep + kLoudFloor; }
    int halves() const { return (frames() + 1) / 2; }

private:
    std::vector<uint8_t> centre_;
    std::vector<uint8_t> side_;
    std::vector<uint8_t> tone_;
    std::vector<uint8_t> loud_;
};

/** 编码和解码用同一套上下文，顺序必须一致 */
class MapModels {
public:
    MapModels();

    template <class Coder>
    void frame(Coder& coder, int index, MapFrame& now);

private:
    SymbolModel<3> centre_;
    SymbolModel<3> side_;
    SymbolModel<5> tone_;
    SymbolModel<5> loud_;
    MapFrame before_;
};

/** 按时间顺序一格一格写，最后给出整份数据 */
class MapWriter {
public:
    MapWriter();

    void add(const MapFrame& frame);
    std::vector<uint8_t> finish();

private:
    std::vector<uint8_t> payload_;
    RangeEncoder coder_;
    MapModels models_;
    int frames_ = 0;
};

} // namespace neri::spatial
