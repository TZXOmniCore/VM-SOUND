#include "audio/waveform_analysis.hpp"
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <vector>
using namespace vmsound::audio;
TEST_CASE("Waveform analysis builds channel-separated min max peaks") {
    const DecodedAudioClip clip{48000U, 2U, 5U,
        {0.1F,-0.8F,0.7F,0.2F,-0.4F,0.9F,0.3F,-0.1F,-0.6F,0.5F}};
    const auto result = build_waveform_pyramid(clip, {2U,8U,1024U});
    REQUIRE(result);
    REQUIRE(result.value().levels.size() == 3U);
    const auto& base = result.value().levels[0];
    REQUIRE(base.frames_per_peak == 2U);
    REQUIRE(base.peak_count == 3U);
    REQUIRE(base.peaks[0].minimum == 0.1F);
    REQUIRE(base.peaks[0].maximum == 0.7F);
    REQUIRE(base.peaks[1].minimum == -0.8F);
    REQUIRE(base.peaks[1].maximum == 0.2F);
    REQUIRE(base.peaks[2].minimum == -0.4F);
    REQUIRE(base.peaks[2].maximum == 0.3F);
    REQUIRE(base.peaks[3].minimum == -0.1F);
    REQUIRE(base.peaks[3].maximum == 0.9F);
    REQUIRE(base.peaks[4].minimum == -0.6F);
    REQUIRE(base.peaks[4].maximum == -0.6F);
    REQUIRE(base.peaks[5].minimum == 0.5F);
    REQUIRE(base.peaks[5].maximum == 0.5F);
}
TEST_CASE("Waveform pyramid preserves extrema through coarser levels") {
    const DecodedAudioClip clip{44100U,1U,9U,{0.0F,0.1F,-0.9F,0.2F,0.3F,0.8F,0.4F,0.5F,-0.2F}};
    const auto result = build_waveform_pyramid(clip, {1U,8U,1024U});
    REQUIRE(result);
    REQUIRE(result.value().levels.size() == 5U);
    const auto& coarse = result.value().levels.back();
    REQUIRE(coarse.peak_count == 1U);
    REQUIRE(coarse.peaks[0].minimum == -0.9F);
    REQUIRE(coarse.peaks[0].maximum == 0.8F);
}
TEST_CASE("Waveform analysis rejects invalid limits non-finite samples and over-budget data") {
    const DecodedAudioClip clip{48000U,1U,4U,{0.0F,0.1F,0.2F,0.3F}};
    REQUIRE_FALSE(build_waveform_pyramid(clip, {0U,8U,1024U}));
    REQUIRE_FALSE(build_waveform_pyramid(clip, {1U,0U,1024U}));
    REQUIRE_FALSE(build_waveform_pyramid(clip, {1U,8U,2U}));
    const DecodedAudioClip invalid{48000U,1U,2U,{0.0F,std::numeric_limits<float>::quiet_NaN()}};
    REQUIRE_FALSE(build_waveform_pyramid(invalid));
}
TEST_CASE("Waveform analysis does not modify decoded source samples") {
    const std::vector<float> samples{0.25F,-0.5F,0.75F,-1.0F};
    const DecodedAudioClip clip{48000U,1U,4U,samples};
    const auto result = build_waveform_pyramid(clip, {2U,8U,1024U});
    REQUIRE(result);
    REQUIRE(clip.interleaved_samples == samples);
}
