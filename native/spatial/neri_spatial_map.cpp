#include "spatial/neri_spatial_map.h"

#include <algorithm>

namespace neri::spatial {

namespace {

constexpr std::array<uint8_t, 4> kMagic{'N', 'S', 'P', '1'};
constexpr size_t kHeaderSize = 16;
/** 六个小时，再长的不是歌 */
constexpr uint32_t kMaxFrames = 930'000;

void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

uint32_t get32(const uint8_t* data) {
    return static_cast<uint32_t>(data[0]) | static_cast<uint32_t>(data[1]) << 8 | static_cast<uint32_t>(data[2]) << 16 |
           static_cast<uint32_t>(data[3]) << 24;
}

uint32_t checksum(const uint8_t* data, size_t size) {
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return b << 16 | a;
}

template <int Bits>
void code(SymbolModel<Bits>& model, RangeEncoder& coder, int context, uint8_t& symbol) {
    model.encode(coder, context, symbol);
}

template <int Bits>
void code(SymbolModel<Bits>& model, RangeDecoder& coder, int context, uint8_t& symbol) {
    symbol = static_cast<uint8_t>(model.decode(coder, context));
}

/** 只编和前一格的差，绕回来的差也能还原 */
template <class Coder>
int codeDelta(SymbolModel<5>& model, Coder& coder, int context, uint8_t before, uint8_t& now) {
    auto delta = static_cast<uint8_t>((now - before) & 31);
    code(model, coder, context, delta);
    now = static_cast<uint8_t>((before + delta) & 31);
    return delta;
}

} // namespace

MapModels::MapModels() : centre_(64), side_(64), tone_(6), loud_(1) {
    before_.tone[0].fill(kToneZero);
    before_.tone[1].fill(kToneZero);
}

template <class Coder>
void MapModels::frame(Coder& coder, int index, MapFrame& now) {
    uint8_t left = 0;
    for (int band = 0; band < kHighBands; ++band) {
        code(centre_, coder, before_.centre[band] * 8 + left, now.centre[band]);
        left = now.centre[band];
    }
    if (index % 2 == 0) {
        for (int channel = 0; channel < 2; ++channel) {
            left = 0;
            for (int group = 0; group < kSideGroups; ++group) {
                code(side_, coder, before_.side[channel][group] * 8 + left, now.side[channel][group]);
                left = now.side[channel][group];
            }
        }
        for (int part = 0; part < 2; ++part) {
            int near = 0;
            for (int group = 0; group < kGroups; ++group) {
                const int delta = codeDelta(tone_, coder, part * 3 + near, before_.tone[part][group], now.tone[part][group]);
                near = delta == 0 ? 0 : (delta <= 2 || delta >= 30 ? 1 : 2);
            }
        }
    } else {
        now.side = before_.side;
        now.tone = before_.tone;
    }
    codeDelta(loud_, coder, 0, before_.loud, now.loud);
    before_ = now;
}

template void MapModels::frame<RangeEncoder>(RangeEncoder&, int, MapFrame&);
template void MapModels::frame<RangeDecoder>(RangeDecoder&, int, MapFrame&);

MapWriter::MapWriter() : coder_(payload_) {}

void MapWriter::add(const MapFrame& frame) {
    MapFrame copy = frame;
    models_.frame(coder_, frames_, copy);
    ++frames_;
}

std::vector<uint8_t> MapWriter::finish() {
    coder_.finish();
    std::vector<uint8_t> out;
    out.reserve(kHeaderSize + payload_.size());
    out.insert(out.end(), kMagic.begin(), kMagic.end());
    put32(out, kAlgorithmRevision);
    put32(out, static_cast<uint32_t>(frames_));
    put32(out, checksum(payload_.data(), payload_.size()));
    out.insert(out.end(), payload_.begin(), payload_.end());
    return out;
}

std::shared_ptr<const SpatialMap> SpatialMap::decode(const uint8_t* data, size_t size) {
    if (data == nullptr || size < kHeaderSize || !std::equal(kMagic.begin(), kMagic.end(), data)) {
        return nullptr;
    }
    const uint32_t frames = get32(data + 8);
    const uint8_t* payload = data + kHeaderSize;
    const size_t payloadSize = size - kHeaderSize;
    if (get32(data + 4) != kAlgorithmRevision || frames == 0 || frames > kMaxFrames || get32(data + 12) != checksum(payload, payloadSize)) {
        return nullptr;
    }
    auto map = std::make_shared<SpatialMap>();
    const size_t halves = (static_cast<size_t>(frames) + 1) / 2;
    map->centre_.reserve(static_cast<size_t>(frames) * kHighBands);
    map->side_.reserve(halves * 2 * kSideGroups);
    map->tone_.reserve(halves * 2 * kGroups);
    map->loud_.reserve(frames);
    RangeDecoder coder(payload, payloadSize);
    MapModels models;
    MapFrame now;
    for (uint32_t index = 0; index < frames; ++index) {
        models.frame(coder, static_cast<int>(index), now);
        if (coder.overrun()) {
            return nullptr;
        }
        map->centre_.insert(map->centre_.end(), now.centre.begin(), now.centre.end());
        map->loud_.push_back(now.loud);
        if (index % 2 != 0) {
            continue;
        }
        for (int part = 0; part < 2; ++part) {
            map->side_.insert(map->side_.end(), now.side[part].begin(), now.side[part].end());
            map->tone_.insert(map->tone_.end(), now.tone[part].begin(), now.tone[part].end());
        }
    }
    // 校验和只管后面的内容，格数坏了要靠这里认出来
    return coder.finished() ? map : nullptr;
}

} // namespace neri::spatial
