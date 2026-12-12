#include "audio/stereo_compressor.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

[[nodiscard]] double average_absolute(
    const std::vector<float>& samples, std::size_t start) {
    double sum = 0.0;
    for (std::size_t index = start; index < samples.size(); ++index) {
        sum += std::fabs(static_cast<double>(samples[index]));
    }
    return sum / static_cast<double>(samples.size() - start);
}

} // namespace

TEST_CASE("Stereo compressor bypass preserves finite samples exactly") {
    using namespace vmsound::audio;
    StereoCompressor compressor;
    REQUIRE(compressor.prepare(48000.0));

    std::array<float,8U> left{0.1F,-0.2F,0.3F,-0.4F,0.5F,-0.6F,0.7F,-0.8F};
    std::array<float,8U> right{-0.8F,0.7F,-0.6F,0.5F,-0.4F,0.3F,-0.2F,0.1F};
    const auto original_left=left;
    const auto original_right=right;
    compressor.process(left.data(),right.data(),static_cast<std::uint32_t>(left.size()));
    REQUIRE(left==original_left);
    REQUIRE(right==original_right);
}

TEST_CASE("Stereo compressor applies ratio above threshold with linked stereo gain") {
    using namespace vmsound::audio;
    StereoCompressor compressor;
    REQUIRE(compressor.prepare(48000.0));
    CompressorSettings settings;
    settings.enabled=true;
    settings.threshold_db=-18.0F;
    settings.ratio=4.0F;
    settings.attack_ms=0.1F;
    settings.release_ms=100.0F;
    settings.knee_db=0.0F;
    REQUIRE(compressor.set_settings(settings));

    constexpr std::size_t frames=12000U;
    std::vector<float> left(frames,0.8F);
    std::vector<float> right(frames,0.4F);
    compressor.process(left.data(),right.data(),static_cast<std::uint32_t>(frames));

    const double left_level=average_absolute(left,2048U);
    const double right_level=average_absolute(right,2048U);
    const double threshold=std::pow(10.0,-18.0/20.0);
    const double expected=threshold*std::pow(0.8/threshold,0.25);
    REQUIRE(std::fabs(left_level-expected)<0.01);
    REQUIRE(std::fabs(right_level/left_level-0.5)<0.01);
}

TEST_CASE("Stereo compressor applies makeup gain below threshold") {
    using namespace vmsound::audio;
    StereoCompressor compressor;
    REQUIRE(compressor.prepare(48000.0));
    CompressorSettings settings;
    settings.enabled=true;
    settings.threshold_db=-12.0F;
    settings.ratio=4.0F;
    settings.attack_ms=0.1F;
    settings.release_ms=100.0F;
    settings.knee_db=0.0F;
    settings.makeup_gain_db=6.0F;
    REQUIRE(compressor.set_settings(settings));

    std::vector<float> left(4096U,0.05F);
    std::vector<float> right(4096U,0.025F);
    compressor.process(left.data(),right.data(),static_cast<std::uint32_t>(left.size()));
    const double expected=0.05*std::pow(10.0,6.0/20.0);
    REQUIRE(std::fabs(average_absolute(left,1024U)-expected)<0.001);
    REQUIRE(std::fabs(average_absolute(right,1024U)/average_absolute(left,1024U)-0.5)<0.001);
}

TEST_CASE("Stereo compressor soft knee is monotonic around the threshold") {
    using namespace vmsound::audio;
    StereoCompressor compressor;
    REQUIRE(compressor.prepare(48000.0));
    CompressorSettings settings;
    settings.enabled=true;
    settings.threshold_db=-18.0F;
    settings.ratio=6.0F;
    settings.attack_ms=0.1F;
    settings.release_ms=100.0F;
    settings.knee_db=12.0F;
    REQUIRE(compressor.set_settings(settings));

    const std::array<float,4U> amplitudes{0.08F,0.10F,0.16F,0.25F};
    std::array<double,4U> output_levels{};
    for(std::size_t index=0U;index<amplitudes.size();++index) {
        StereoCompressor independent;
        REQUIRE(independent.prepare(48000.0));
        REQUIRE(independent.set_settings(settings));
        std::vector<float> left(4096U,amplitudes[index]);
        std::vector<float> right(4096U,0.0F);
        independent.process(left.data(),right.data(),static_cast<std::uint32_t>(left.size()));
        output_levels[index]=average_absolute(left,1024U);
    }
    for(std::size_t index=1U;index<output_levels.size();++index) {
        REQUIRE(output_levels[index] > output_levels[index-1U]);
    }
}

TEST_CASE("Stereo compressor validates threshold ratio timing knee and makeup") {
    using namespace vmsound::audio;
    StereoCompressor compressor;
    REQUIRE(compressor.prepare(48000.0));

    auto invalid=CompressorSettings{};
    invalid.threshold_db=-61.0F;
    REQUIRE_FALSE(compressor.set_settings(invalid));
    invalid=CompressorSettings{};
    invalid.ratio=20.1F;
    REQUIRE_FALSE(compressor.set_settings(invalid));
    invalid=CompressorSettings{};
    invalid.attack_ms=0.0F;
    REQUIRE_FALSE(compressor.set_settings(invalid));
    invalid=CompressorSettings{};
    invalid.release_ms=1001.0F;
    REQUIRE_FALSE(compressor.set_settings(invalid));
    invalid=CompressorSettings{};
    invalid.knee_db=24.1F;
    REQUIRE_FALSE(compressor.set_settings(invalid));
    invalid=CompressorSettings{};
    invalid.makeup_gain_db=25.0F;
    REQUIRE_FALSE(compressor.set_settings(invalid));
    invalid=CompressorSettings{};
    invalid.ratio=std::numeric_limits<float>::quiet_NaN();
    REQUIRE_FALSE(compressor.set_settings(invalid));
}

TEST_CASE("Stereo compressor preserves detector state across arbitrary blocks") {
    using namespace vmsound::audio;
    StereoCompressor one;
    StereoCompressor split;
    REQUIRE(one.prepare(48000.0));
    REQUIRE(split.prepare(48000.0));
    CompressorSettings settings;
    settings.enabled=true;
    settings.threshold_db=-24.0F;
    settings.ratio=5.0F;
    settings.attack_ms=5.0F;
    settings.release_ms=120.0F;
    settings.knee_db=4.0F;
    settings.makeup_gain_db=2.0F;
    REQUIRE(one.set_settings(settings));
    REQUIRE(split.set_settings(settings));

    std::vector<float> whole(4096U);
    for(std::size_t i=0U;i<whole.size();++i) {
        whole[i]=static_cast<float>(0.75*std::sin(static_cast<double>(i)*0.04));
    }
    auto chunked=whole;
    std::vector<float> whole_right(whole.size(),0.0F);
    std::vector<float> chunked_right(whole.size(),0.0F);
    one.process(whole.data(),whole_right.data(),static_cast<std::uint32_t>(whole.size()));
    for(std::size_t offset=0U;offset<chunked.size();) {
        const auto count=std::min<std::size_t>(113U,chunked.size()-offset);
        split.process(chunked.data()+offset,chunked_right.data()+offset,
                      static_cast<std::uint32_t>(count));
        offset+=count;
    }
    for(std::size_t i=0U;i<whole.size();++i) {
        REQUIRE(std::fabs(whole[i]-chunked[i])<1.0e-6F);
    }
}

TEST_CASE("Stereo compressor updates settings live and reports a stable snapshot") {
    using namespace vmsound::audio;
    StereoCompressor compressor;
    REQUIRE(compressor.prepare(48000.0));
    CompressorSettings settings;
    settings.enabled=true;
    settings.threshold_db=-30.0F;
    settings.ratio=8.0F;
    settings.attack_ms=1.0F;
    settings.release_ms=50.0F;
    settings.knee_db=3.0F;
    settings.makeup_gain_db=4.0F;
    REQUIRE(compressor.set_settings(settings));
    const auto actual=compressor.settings();
    REQUIRE(actual.enabled);
    REQUIRE(actual.threshold_db==-30.0F);
    REQUIRE(actual.ratio==8.0F);
    REQUIRE(actual.attack_ms==1.0F);
    REQUIRE(actual.release_ms==50.0F);
    REQUIRE(actual.knee_db==3.0F);
    REQUIRE(actual.makeup_gain_db==4.0F);
}
