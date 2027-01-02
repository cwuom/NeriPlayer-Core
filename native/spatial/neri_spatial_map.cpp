#include "spatial/neri_spatial_map.h"

#include "spatial/neri_spatial_coder.h"

#include <algorithm>
#include <cmath>

namespace neri::spatial {

namespace {

constexpr std::array<uint8_t, 4> kMagic{'N', 'S', 'P', '2'};
/** 标志、版本、格数、校验和 */
constexpr size_t kHeaderSize = 16;
constexpr size_t kRecipeSize = 7;
constexpr size_t kSoundSize = 3 * kPlaces * kGroups;
constexpr float kRoomStep = 0.25f;
constexpr float kShelfStep = 0.1f;
constexpr float kOpenStep = 0.05f;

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

uint8_t byteOf(float value) { return static_cast<uint8_t>(std::clamp(std::lround(value), 0l, 255l)); }

void putSide(std::vector<uint8_t>& out, const Recipe& recipe, const PlaceSounds& sounds) {
    out.push_back(byteOf(recipe.openFront / kOpenStep));
    out.push_back(byteOf(recipe.openAround / kOpenStep));
    out.push_back(byteOf(-recipe.room / kRoomStep));
    out.push_back(byteOf(recipe.near * 200.0f));
    out.push_back(recipe.plain ? 1 : 0);
    out.push_back(byteOf(recipe.low / kShelfStep + 128.0f));
    out.push_back(byteOf(recipe.high / kShelfStep + 128.0f));
    for (const auto& place : sounds) {
        for (const PlaceSound& sound : place) {
            out.push_back(byteOf(sound.lean * 127.0f + 128.0f));
            out.push_back(byteOf(sound.same * 127.0f + 128.0f));
            out.push_back(byteOf(sound.part * 255.0f));
        }
    }
}

void getSide(const uint8_t* data, Recipe& recipe, PlaceSounds& sounds) {
    recipe.openFront = static_cast<float>(data[0]) * kOpenStep;
    recipe.openAround = static_cast<float>(data[1]) * kOpenStep;
    recipe.room = static_cast<float>(data[2]) * -kRoomStep;
    recipe.near = static_cast<float>(data[3]) / 200.0f;
    recipe.plain = data[4] != 0;
    recipe.low = (static_cast<float>(data[5]) - 128.0f) * kShelfStep;
    recipe.high = (static_cast<float>(data[6]) - 128.0f) * kShelfStep;
    data += kRecipeSize;
    for (auto& place : sounds) {
        for (PlaceSound& sound : place) {
            sound.lean = (static_cast<float>(data[0]) - 128.0f) / 127.0f;
            sound.same = (static_cast<float>(data[1]) - 128.0f) / 127.0f;
            sound.part = static_cast<float>(data[2]) / 255.0f;
            data += 3;
        }
    }
}

/** 一个频段这次是变小、没变还是变大 */
int moveOf(uint8_t before, uint8_t now) { return now < before ? 0 : (now == before ? 1 : 2); }

/** 编码和解码走同一条路，差别只在 coder 是往外写还是往里读 */
class CellCoder {
public:
    template <class Coder>
    void cell(Coder& coder, std::array<uint8_t, kFineBands>& middle, std::array<uint8_t, kFineBands>& around, std::array<uint8_t, kFineBands>& behind) {
        row(coder, middle_, 0, beforeMiddle_, middle, [](int) { return 0; });
        row(coder, around_, kSkip, beforeAround_, around, [&](int band) {
            // 整个都在正中时，剩下的怎么分没有意义
            return middle[band] == kShareLevels - 1 ? kSkip : middle[band] * 3 / (kShareLevels - 1);
        });
        // 四周没有声音时，前后怎么分也没有意义
        row(coder, behind_, kSkip, beforeBehind_, behind, [&](int band) { return middle[band] == kShareLevels - 1 || around[band] == 0 ? kSkip : 0; });
    }

    template <class Coder>
    void loud(Coder& coder, uint8_t& now) { loud_.step(coder, now); }

    template <class Coder>
    void balance(Coder& coder, uint8_t& level, uint8_t& voice) {
        balance_.step(coder, level);
        voice_.step(coder, voice);
    }

private:
    static constexpr int kSkip = 3;

    /** 0 到 63 的一条曲线，只存和前一个差多少 */
    struct Curve {
        SymbolModel<6> model{1};
        uint8_t before = 0;

        template <class Coder>
        void step(Coder& coder, uint8_t& now) {
            auto delta = static_cast<uint8_t>((now - before) & 63);
            symbol(coder, model, 0, delta);
            now = before = static_cast<uint8_t>((before + delta) & 63);
        }
    };

    template <int Bits>
    static void symbol(RangeEncoder& coder, SymbolModel<Bits>& model, int context, uint8_t& value) {
        model.encode(coder, context, value);
    }
    template <int Bits>
    static void symbol(RangeDecoder& coder, SymbolModel<Bits>& model, int context, uint8_t& value) {
        value = static_cast<uint8_t>(model.decode(coder, context));
    }

    template <class Coder, class Extra>
    static void row(Coder& coder, SymbolModel<3>& model, int skip, std::array<uint8_t, kFineBands>& before, std::array<uint8_t, kFineBands>& now,
                    Extra extra) {
        int near = 1;
        int far = 1;
        for (int band = 0; band < kFineBands; ++band) {
            const int more = extra(band);
            if (skip > 0 && more == skip) {
                now[band] = before[band];
            } else {
                symbol(coder, model, ((more * 3 + far) * 3 + near) * kShareLevels + before[band], now[band]);
            }
            far = near;
            near = moveOf(before[band], now[band]);
        }
        before = now;
    }

    SymbolModel<3> middle_{9 * kShareLevels};
    SymbolModel<3> around_{kSkip * 9 * kShareLevels};
    SymbolModel<3> behind_{9 * kShareLevels};
    Curve loud_, balance_, voice_;
    std::array<uint8_t, kFineBands> beforeMiddle_{};
    std::array<uint8_t, kFineBands> beforeAround_{};
    std::array<uint8_t, kFineBands> beforeBehind_{};
};

} // namespace

std::vector<uint8_t> Scene::encode() const {
    if (middle.empty() || around.size() != middle.size() || behind.size() != middle.size() || loud.size() != middle.size() * kFramesPerCell ||
        balance.size() != middle.size() || voice.size() != middle.size() || middle.size() > static_cast<size_t>(kMaxCells)) {
        return {};
    }
    std::vector<uint8_t> body;
    putSide(body, recipe, sounds);
    RangeEncoder coder(body);
    CellCoder cells;
    for (size_t cell = 0; cell < middle.size(); ++cell) {
        auto first = middle[cell];
        auto second = around[cell];
        auto third = behind[cell];
        cells.cell(coder, first, second, third);
        for (size_t i = 0; i < kFramesPerCell; ++i) {
            uint8_t value = loud[cell * kFramesPerCell + i];
            cells.loud(coder, value);
        }
        uint8_t level = balance[cell];
        uint8_t part = voice[cell];
        cells.balance(coder, level, part);
    }
    coder.finish();
    std::vector<uint8_t> out(kMagic.begin(), kMagic.end());
    out.reserve(kHeaderSize + body.size());
    put32(out, kAlgorithmRevision);
    put32(out, static_cast<uint32_t>(middle.size()));
    put32(out, checksum(body.data(), body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::shared_ptr<const SpatialMap> SpatialMap::decode(const uint8_t* data, size_t size) {
    constexpr size_t kFixed = kHeaderSize + kRecipeSize + kSoundSize;
    if (data == nullptr || size < kFixed || !std::equal(kMagic.begin(), kMagic.end(), data)) {
        return nullptr;
    }
    const uint32_t count = get32(data + 8);
    if (get32(data + 4) != kAlgorithmRevision || count == 0 || count > static_cast<uint32_t>(kMaxCells) ||
        get32(data + 12) != checksum(data + kHeaderSize, size - kHeaderSize)) {
        return nullptr;
    }
    auto map = std::make_shared<SpatialMap>();
    Scene& scene = map->scene_;
    getSide(data + kHeaderSize, scene.recipe, scene.sounds);
    RangeDecoder coder(data + kFixed, size - kFixed);
    CellCoder cells;
    // 一格最少也要几个比特，格数坏了时不能先占一大块内存
    const size_t expected = std::min<size_t>(count, size * 8);
    scene.middle.reserve(expected);
    scene.around.reserve(expected);
    scene.behind.reserve(expected);
    scene.loud.reserve(expected * kFramesPerCell);
    scene.balance.reserve(expected);
    scene.voice.reserve(expected);
    for (uint32_t cell = 0; cell < count; ++cell) {
        cells.cell(coder, scene.middle.emplace_back(), scene.around.emplace_back(), scene.behind.emplace_back());
        for (int i = 0; i < kFramesPerCell; ++i) {
            cells.loud(coder, scene.loud.emplace_back());
        }
        cells.balance(coder, scene.balance.emplace_back(), scene.voice.emplace_back());
        if (coder.overrun()) {
            return nullptr;
        }
    }
    // 校验和只管后面的内容，格数坏了要靠这里认出来
    return coder.finished() ? map : nullptr;
}

} // namespace neri::spatial
