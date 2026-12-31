#pragma once

#include "spatial/neri_spatial_map.h"
#include "vocalsep/neri_vocalsep_fft.h"

#include <array>
#include <cstdint>
#include <vector>

namespace neri::spatial {

/** 预计放到耳边以后和原曲差多少，单位 dB */
struct SpatialQuality {
    /** 整首平均下来，各频段的响度偏差 */
    float tone = 0.0f;
    /** 每一刻的音色忽明忽暗多少 */
    float wobble = 0.0f;
    /** 人声比伴奏突出了多少，正数是更突出 */
    float voice = 0.0f;

    /** 达不到的歌放原曲：宁可没有空间感，也不能比原来难听 */
    bool keepsTheSong() const;
};

/**
 * 边喂边算一首歌的摆法，只留几百格数据，不保存声音
 *
 * 输入是原曲和它的人声，左右各一路，四路等长
 */
class SpatialAnalyzer {
public:
    explicit SpatialAnalyzer(double sampleRate);

    bool valid() const { return valid_; }

    void push(const float* mixLeft, const float* mixRight, const float* voiceLeft, const float* voiceRight, int count);

    /** 整份摆法数据；一格都没有时为空。之后不能再喂 */
    std::vector<uint8_t> finish();

    /** finish 之后有效 */
    const SpatialQuality& quality() const { return quality_; }

private:
    static constexpr int kChunk = 256;
    static constexpr int kMargin = 24;

    /** 一对左右声道在一个频段里的能量和互相关 */
    struct Pair {
        float ll = 0.0f, rr = 0.0f, re = 0.0f, im = 0.0f;
    };
    struct Cell {
        Pair mix, voice, rest;
        /** 人声的中间部分和原曲的中间部分有多一致 */
        float common = 0.0f;
    };
    using Frame = std::array<Cell, kFineBands>;
    struct Work;

    int64_t windowStart(int frame) const;
    void transform();
    void process(int from, int to, bool last);
    void smooth(Work& work) const;
    void placeCentre(Work& work) const;
    void placeSides(Work& work) const;
    void matchTone(Work& work);
    void judge(const Work& work, int from, int to);
    SpatialQuality verdict() const;

    double sampleRate_;
    int size_;
    vocalsep::RealFft fft_;
    bool valid_;
    std::vector<int> bands_;
    std::vector<float> window_;
    std::array<std::vector<float>, 4> input_;
    std::array<std::vector<float>, 4> re_;
    std::array<std::vector<float>, 4> im_;
    std::vector<float> scratch_;
    std::vector<Frame> frames_;
    /** input_ 里第一个采样在歌里的位置，开头垫的静音是负数 */
    int64_t inputStart_ = 0;
    /** frames_ 里第一格在整首歌里的序号 */
    int base_ = 0;
    int next_ = 0;

    std::array<float, kFineBands> split_{};
    std::array<float, kFineBands> air_{};
    std::array<float, kGroups> centreTone_{};
    std::array<float, kGroups> frontTone_{};

    MapWriter writer_;
    std::array<double, kGroups> want_{};
    std::array<double, kGroups> got_{};
    std::array<double, kGroups> moved_{};
    std::array<double, kGroups> movedSquare_{};
    double voiceWant_ = 0.0, voiceGot_ = 0.0, restWant_ = 0.0, restGot_ = 0.0;
    SpatialQuality quality_;
};

} // namespace neri::spatial
