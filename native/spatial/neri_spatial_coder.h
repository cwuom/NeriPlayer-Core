#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace neri::spatial {

/** 自适应二进制算术编码：每个小整数按位走一棵树，概率跟着数据变 */
constexpr uint32_t kProbabilityBits = 12;
constexpr uint16_t kHalf = 1u << (kProbabilityBits - 1);
constexpr int kAdapt = 5;

class RangeEncoder {
public:
    explicit RangeEncoder(std::vector<uint8_t>& out) : out_(out) {}

    void bit(uint16_t& probability, int value) {
        const uint32_t bound = (range_ >> kProbabilityBits) * probability;
        if (value == 0) {
            range_ = bound;
            probability = static_cast<uint16_t>(probability + (((1u << kProbabilityBits) - probability) >> kAdapt));
        } else {
            low_ += bound;
            range_ -= bound;
            probability = static_cast<uint16_t>(probability - (probability >> kAdapt));
        }
        while (range_ < (1u << 24)) {
            range_ <<= 8;
            shift();
        }
    }

    void finish() {
        for (int i = 0; i < 5; ++i) {
            shift();
        }
    }

private:
    void shift() {
        if (static_cast<uint32_t>(low_) < 0xFF000000u || (low_ >> 32) != 0) {
            const auto carry = static_cast<uint8_t>(low_ >> 32);
            if (started_) {
                out_.push_back(static_cast<uint8_t>(cache_ + carry));
            }
            started_ = true;
            for (; pending_ > 0; --pending_) {
                out_.push_back(static_cast<uint8_t>(0xFF + carry));
            }
            cache_ = static_cast<uint8_t>(low_ >> 24);
        } else {
            ++pending_;
        }
        low_ = (low_ & 0x00FFFFFFu) << 8;
    }

    std::vector<uint8_t>& out_;
    uint64_t low_ = 0;
    uint32_t range_ = 0xFFFFFFFFu;
    uint64_t pending_ = 0;
    uint8_t cache_ = 0;
    bool started_ = false;
};

/** 数据断在半路时后面都当 0 读，读过头以后 overrun() 为 true */
class RangeDecoder {
public:
    RangeDecoder(const uint8_t* data, size_t size) : data_(data), size_(size) {
        for (int i = 0; i < 4; ++i) {
            code_ = (code_ << 8) | next();
        }
    }

    int bit(uint16_t& probability) {
        const uint32_t bound = (range_ >> kProbabilityBits) * probability;
        int value = 0;
        if (code_ < bound) {
            range_ = bound;
            probability = static_cast<uint16_t>(probability + (((1u << kProbabilityBits) - probability) >> kAdapt));
        } else {
            code_ -= bound;
            range_ -= bound;
            probability = static_cast<uint16_t>(probability - (probability >> kAdapt));
            value = 1;
        }
        while (range_ < (1u << 24)) {
            range_ <<= 8;
            code_ = (code_ << 8) | next();
        }
        return value;
    }

    bool overrun() const { return at_ > size_; }
    /** 编码和解码每一步进出的字节一样多，个数对得上时正好读完，也没有剩下的数 */
    bool finished() const { return at_ == size_ && code_ == 0; }

private:
    uint32_t next() {
        const uint32_t byte = at_ < size_ ? data_[at_] : 0u;
        ++at_;
        return byte;
    }

    const uint8_t* data_;
    size_t size_;
    size_t at_ = 0;
    uint32_t range_ = 0xFFFFFFFFu;
    uint32_t code_ = 0;
};

/** contexts 组互相独立的概率，每组能编 0 到 2^Bits − 1 */
template <int Bits>
class SymbolModel {
public:
    explicit SymbolModel(int contexts) : probabilities_(static_cast<size_t>(contexts) << Bits, kHalf) {}

    void encode(RangeEncoder& coder, int context, int symbol) {
        uint16_t* tree = &probabilities_[static_cast<size_t>(context) << Bits];
        int node = 1;
        for (int shift = Bits - 1; shift >= 0; --shift) {
            const int value = (symbol >> shift) & 1;
            coder.bit(tree[node], value);
            node = node * 2 + value;
        }
    }

    int decode(RangeDecoder& coder, int context) {
        uint16_t* tree = &probabilities_[static_cast<size_t>(context) << Bits];
        int node = 1;
        for (int i = 0; i < Bits; ++i) {
            node = node * 2 + coder.bit(tree[node]);
        }
        return node - (1 << Bits);
    }

private:
    std::vector<uint16_t> probabilities_;
};

} // namespace neri::spatial
