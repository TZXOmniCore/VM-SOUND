#include "audio/waveform_viewport.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

using namespace vmsound::audio;

namespace {

[[nodiscard]] DecodedAudioClip make_clip(
    std::uint32_t channels,
    std::vector<float> samples) {
    const auto frames = channels == 0U ? 0U : samples.size() / channels;
    return DecodedAudioClip{48000U, channels, frames, std::move(samples)};
}

} // namespace

TEST_CASE("Waveform viewport chooses the coarsest level at or below pixel density") {
    std::vector<float> samples(1024U, 0.0F);
    const auto clip = make_clip(1U, std::move(samples));
    const auto analysis = build_waveform_pyramid(clip, {1U, 16U, 4096U});
    REQUIRE(analysis);

    const auto viewport = build_waveform_viewport(
        analysis.value(), {0U, 1024U, 4U});
    REQUIRE(viewport);
    REQUIRE(viewport.value().source_level_index == 8U);
    REQUIRE(viewport.value().frames_per_peak == 256U);
    REQUIRE(viewport.value().column_count == 4U);
    REQUIRE(viewport.value().peaks.size() == 4U);
}

TEST_CASE("Waveform viewport aggregates source buckets for each visible column") {
    const auto clip = make_clip(1U, {
        0.1F, -0.8F, 0.2F, 0.7F, -0.4F, 0.9F, 0.3F, -0.1F
    });
    const auto analysis = build_waveform_pyramid(clip, {1U, 8U, 128U});
    REQUIRE(analysis);

    const auto viewport = build_waveform_viewport(
        analysis.value(), {1U, 7U, 3U});
    REQUIRE(viewport);
    REQUIRE(viewport.value().frames_per_peak == 2U);
    REQUIRE(viewport.value().peaks.size() == 3U);

    // The selected two-frame buckets straddle some pixel boundaries. Their
    // complete min/max envelopes are retained rather than under-reporting peaks.
    REQUIRE(viewport.value().peaks[0].minimum == -0.8F);
    REQUIRE(viewport.value().peaks[0].maximum == 0.7F);
    REQUIRE(viewport.value().peaks[1].minimum == -0.4F);
    REQUIRE(viewport.value().peaks[1].maximum == 0.9F);
    REQUIRE(viewport.value().peaks[2].minimum == -0.4F);
    REQUIRE(viewport.value().peaks[2].maximum == 0.9F);
}

TEST_CASE("Waveform viewport preserves independent stereo channel envelopes") {
    const auto clip = make_clip(2U, {
        0.1F, -0.9F, 0.7F, 0.2F, -0.4F, 0.8F, 0.3F, -0.1F
    });
    const auto analysis = build_waveform_pyramid(clip, {1U, 8U, 128U});
    REQUIRE(analysis);

    const auto viewport = build_waveform_viewport(
        analysis.value(), {0U, 4U, 2U});
    REQUIRE(viewport);
    REQUIRE(viewport.value().channel_count == 2U);
    REQUIRE(viewport.value().peaks.size() == 4U);
    REQUIRE(viewport.value().peaks[0].minimum == 0.1F);
    REQUIRE(viewport.value().peaks[0].maximum == 0.7F);
    REQUIRE(viewport.value().peaks[1].minimum == -0.9F);
    REQUIRE(viewport.value().peaks[1].maximum == 0.2F);
    REQUIRE(viewport.value().peaks[2].minimum == -0.4F);
    REQUIRE(viewport.value().peaks[2].maximum == 0.3F);
    REQUIRE(viewport.value().peaks[3].minimum == -0.1F);
    REQUIRE(viewport.value().peaks[3].maximum == 0.8F);
}

TEST_CASE("Waveform viewport repeats source buckets at extreme zoom-in") {
    const auto clip = make_clip(1U, {0.25F, -0.5F});
    const auto analysis = build_waveform_pyramid(clip, {1U, 4U, 32U});
    REQUIRE(analysis);

    const auto viewport = build_waveform_viewport(
        analysis.value(), {0U, 2U, 8U});
    REQUIRE(viewport);
    REQUIRE(viewport.value().column_count == 8U);
    REQUIRE(viewport.value().peaks.size() == 8U);
    for (const auto& peak : viewport.value().peaks) {
        REQUIRE(peak.minimum <= peak.maximum);
    }
}

TEST_CASE("Waveform viewport rejects malformed pyramids and invalid ranges") {
    WaveformPyramid empty;
    REQUIRE_FALSE(build_waveform_viewport(empty, {0U, 1U, 1U}));

    const auto clip = make_clip(1U, {0.0F, 0.1F, 0.2F, 0.3F});
    const auto analysis = build_waveform_pyramid(clip, {1U, 4U, 64U});
    REQUIRE(analysis);
    REQUIRE_FALSE(build_waveform_viewport(analysis.value(), {2U, 2U, 1U}));
    REQUIRE_FALSE(build_waveform_viewport(analysis.value(), {0U, 5U, 1U}));
    REQUIRE_FALSE(build_waveform_viewport(analysis.value(), {0U, 4U, 0U}));
    REQUIRE_FALSE(build_waveform_viewport(
        analysis.value(), {0U, 4U, WaveformViewport::maximum_columns + 1U}));

    auto malformed = analysis.value();
    malformed.levels.front().peaks.clear();
    REQUIRE_FALSE(build_waveform_viewport(malformed, {0U, 4U, 2U}));
}
