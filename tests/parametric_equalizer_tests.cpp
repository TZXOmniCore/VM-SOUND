#include "audio/parametric_equalizer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

constexpr double pi = 3.141592653589793238462643383279502884;

[[nodiscard]] double signal_rms(const std::vector<float>& samples, std::size_t start) {
    double sum = 0.0;
    const auto count = samples.size() - start;
    for (std::size_t i = start; i < samples.size(); ++i) {
        const double value = samples[i];
        sum += value * value;
    }
    return count == 0U ? 0.0 : std::sqrt(sum / static_cast<double>(count));
}

[[nodiscard]] std::vector<float> sine(
    double frequency, double sample_rate, std::size_t frames, double amplitude) {
    std::vector<float> values(frames);
    for (std::size_t i = 0U; i < frames; ++i) {
        const double phase = 2.0 * pi * frequency * static_cast<double>(i) / sample_rate;
        values[i] = static_cast<float>(amplitude * std::sin(phase));
    }
    return values;
}

} // namespace

TEST_CASE("Parametric EQ bypass is bit-exact and isolates stereo channels") {
    using namespace vmsound::audio;
    ParametricEqualizer eq;
    REQUIRE(eq.prepare(48000.0));

    std::array<float, 8U> left{0.1F,-0.2F,0.3F,-0.4F,0.5F,-0.6F,0.7F,-0.8F};
    std::array<float, 8U> right{-0.8F,0.7F,-0.6F,0.5F,-0.4F,0.3F,-0.2F,0.1F};
    const auto before_left = left;
    const auto before_right = right;
    eq.process(left.data(), right.data(), static_cast<std::uint32_t>(left.size()));
    REQUIRE(left == before_left);
    REQUIRE(right == before_right);
}

TEST_CASE("Parametric EQ bell band boosts its centre frequency") {
    using namespace vmsound::audio;
    ParametricEqualizer eq;
    REQUIRE(eq.prepare(48000.0));
    REQUIRE(eq.set_band(0U, {true,1000.0F,12.0F,1.0F}));

    auto left = sine(1000.0,48000.0,48000U,0.1);
    std::vector<float> right(left.size(),0.0F);
    const double before = signal_rms(left,2000U);
    eq.process(left.data(),right.data(),static_cast<std::uint32_t>(left.size()));
    const double after = signal_rms(left,2000U);
    REQUIRE(std::fabs(after / before - 3.981) < 0.18);
    REQUIRE(signal_rms(right,0U) == 0.0);
}

TEST_CASE("Parametric EQ bell band attenuates its centre frequency") {
    using namespace vmsound::audio;
    ParametricEqualizer eq;
    REQUIRE(eq.prepare(48000.0));
    REQUIRE(eq.set_band(2U, {true,1000.0F,-12.0F,1.0F}));

    auto left = sine(1000.0,48000.0,48000U,0.1);
    std::vector<float> right(left.size(),0.0F);
    const double before = signal_rms(left,2000U);
    eq.process(left.data(),right.data(),static_cast<std::uint32_t>(left.size()));
    const double after = signal_rms(left,2000U);
    REQUIRE(std::fabs(after / before - 0.251) < 0.025);
}

TEST_CASE("Parametric EQ validates band index frequency gain and Q") {
    using namespace vmsound::audio;
    ParametricEqualizer eq;
    REQUIRE(eq.prepare(8000.0));
    REQUIRE_FALSE(eq.set_band(ParametricEqualizer::band_count, {}));
    REQUIRE_FALSE(eq.set_band(0U, {true,4000.0F,0.0F,1.0F}));
    REQUIRE_FALSE(eq.set_band(0U, {true,1000.0F,25.0F,1.0F}));
    REQUIRE_FALSE(eq.set_band(0U, {true,1000.0F,0.0F,0.0F}));
    REQUIRE_FALSE(eq.set_band(0U, {
        true,std::numeric_limits<float>::quiet_NaN(),0.0F,1.0F}));
}

TEST_CASE("Parametric EQ preserves filter state across processing block boundaries") {
    using namespace vmsound::audio;
    ParametricEqualizer one;
    ParametricEqualizer split;
    REQUIRE(one.prepare(48000.0));
    REQUIRE(split.prepare(48000.0));
    const ParametricEqBandSettings settings{true,1800.0F,7.5F,0.85F};
    REQUIRE(one.set_band(1U,settings));
    REQUIRE(split.set_band(1U,settings));

    auto whole = sine(1800.0,48000.0,4096U,0.25);
    auto chunked = whole;
    std::vector<float> whole_right(whole.size(),0.0F);
    std::vector<float> chunked_right(whole.size(),0.0F);
    one.process(whole.data(),whole_right.data(),static_cast<std::uint32_t>(whole.size()));
    for (std::size_t offset=0U; offset<chunked.size();) {
        const auto count=std::min<std::size_t>(137U,chunked.size()-offset);
        split.process(chunked.data()+offset,chunked_right.data()+offset,
                      static_cast<std::uint32_t>(count));
        offset+=count;
    }
    for (std::size_t i=0U;i<whole.size();++i) {
        REQUIRE(std::fabs(chunked[i]-whole[i]) < 1.0e-6F);
    }
}

TEST_CASE("Parametric EQ exposes atomically published band settings") {
    using namespace vmsound::audio;
    ParametricEqualizer eq;
    REQUIRE(eq.prepare(48000.0));
    const ParametricEqBandSettings settings{true,250.0F,-6.0F,1.4F};
    REQUIRE(eq.set_band(7U,settings));
    const auto actual=eq.band(7U);
    REQUIRE(actual.has_value());
    REQUIRE(actual->enabled);
    REQUIRE(actual->frequency_hz == 250.0F);
    REQUIRE(actual->gain_db == -6.0F);
    REQUIRE(actual->q == 1.4F);
    REQUIRE_FALSE(eq.band(8U).has_value());
}


TEST_CASE("Parametric EQ crossfades live coefficient changes without an output step") {
    using namespace vmsound::audio;
    ParametricEqualizer eq;
    REQUIRE(eq.prepare(48000.0));
    REQUIRE(eq.set_band(0U, {true,1000.0F,12.0F,1.0F}));

    constexpr std::size_t total_frames = 2048U;
    constexpr std::size_t transition_start = 512U;
    std::vector<float> left(total_frames);
    std::vector<float> right(total_frames,0.0F);
    for (std::size_t frame = 0U; frame < total_frames; ++frame) {
        const double phase = 2.0 * 3.14159265358979323846 *
            1000.0 * static_cast<double>(frame) / 48000.0;
        left[frame] = static_cast<float>(0.1 * std::sin(phase));
    }

    eq.process(left.data(),right.data(),static_cast<std::uint32_t>(transition_start));
    const auto previous_sample = left[transition_start-1U];
    REQUIRE(eq.set_band(0U, {false,1000.0F,0.0F,1.0F}));
    eq.process(left.data()+transition_start,right.data()+transition_start,256U);

    REQUIRE(std::fabs(left[transition_start]-previous_sample) < 0.1F);
    for (std::size_t frame = transition_start+1U;
         frame < transition_start+128U;
         ++frame) {
        REQUIRE(std::fabs(left[frame]-left[frame-1U]) < 0.1F);
    }
    REQUIRE(std::fabs(left[transition_start+127U] -
                      0.1F * std::sin(
                          2.0 * 3.14159265358979323846 * 1000.0 *
                          static_cast<double>(transition_start+127U) / 48000.0)) < 0.01F);
}


TEST_CASE("Parametric EQ retains the last prepared Nyquist limit after release") {
    using namespace vmsound::audio;
    ParametricEqualizer eq;
    REQUIRE(eq.prepare(8000.0));
    eq.release();

    REQUIRE_FALSE(eq.set_band(0U, {true,4000.0F,0.0F,1.0F}));
    REQUIRE(eq.set_band(0U, {true,3600.0F,0.0F,1.0F}));
}
