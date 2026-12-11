#include "audio/waveform_geometry.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

using namespace vmsound::audio;

namespace {

[[nodiscard]] WaveformViewport make_viewport(
    std::uint32_t channels,
    std::vector<WaveformPeak> peaks) {
    WaveformViewport viewport;
    viewport.sample_rate = 48000U;
    viewport.channel_count = channels;
    viewport.source_frame_count = 4096U;
    viewport.start_frame = 0U;
    viewport.end_frame = 4096U;
    viewport.column_count = peaks.size() / channels;
    viewport.peaks = std::move(peaks);
    return viewport;
}

[[nodiscard]] WaveformRenderOptions render_options(
    WaveformRenderRect bounds,
    WaveformRenderRect clip,
    float vertical_scale = 1.0F) {
    return WaveformRenderOptions{bounds, clip, vertical_scale};
}

} // namespace

TEST_CASE("Mono waveform geometry maps min max around the destination center line") {
    const auto viewport = make_viewport(1U, {
        {-0.5F, 0.75F}, {-1.0F, 1.0F}
    });
    const auto geometry = build_waveform_geometry(
        viewport,
        render_options({10.0F, 20.0F, 110.0F, 60.0F},
                       {10.0F, 20.0F, 110.0F, 60.0F}));
    REQUIRE(geometry);
    REQUIRE(geometry.value().channel_count == 1U);
    REQUIRE(geometry.value().source_column_count == 2U);
    REQUIRE(geometry.value().segments.size() == 2U);

    REQUIRE(geometry.value().segments[0].x == 35.0F);
    REQUIRE(geometry.value().segments[0].y_top == 25.0F);
    REQUIRE(geometry.value().segments[0].y_bottom == 50.0F);
    REQUIRE(geometry.value().segments[1].x == 85.0F);
    REQUIRE(geometry.value().segments[1].y_top == 20.0F);
    REQUIRE(geometry.value().segments[1].y_bottom == 60.0F);
}

TEST_CASE("Stereo waveform geometry assigns independent stacked channel lanes") {
    const auto viewport = make_viewport(2U, {
        {-1.0F, 0.5F}, {-0.25F, 1.0F}
    });
    const auto geometry = build_waveform_geometry(
        viewport,
        render_options({0.0F, 0.0F, 80.0F, 100.0F},
                       {0.0F, 0.0F, 80.0F, 100.0F}));
    REQUIRE(geometry);
    REQUIRE(geometry.value().segments.size() == 2U);

    const auto& left = geometry.value().segments[0];
    const auto& right = geometry.value().segments[1];
    REQUIRE(left.channel_index == 0U);
    REQUIRE(right.channel_index == 1U);
    REQUIRE(left.y_top == 12.5F);
    REQUIRE(left.y_bottom == 50.0F);
    REQUIRE(right.y_top == 50.0F);
    REQUIRE(right.y_bottom == 81.25F);
}

TEST_CASE("Waveform geometry applies vertical scale and clips to lane and painter bounds") {
    const auto viewport = make_viewport(1U, {{-1.0F, 1.0F}});
    const auto geometry = build_waveform_geometry(
        viewport,
        render_options({0.0F, 0.0F, 20.0F, 40.0F},
                       {0.0F, 5.0F, 20.0F, 35.0F},
                       2.0F));
    REQUIRE(geometry);
    REQUIRE(geometry.value().segments.size() == 1U);
    REQUIRE(geometry.value().segments[0].y_top == 5.0F);
    REQUIRE(geometry.value().segments[0].y_bottom == 35.0F);
}

TEST_CASE("Waveform geometry omits columns outside the horizontal clip") {
    const auto viewport = make_viewport(1U, {
        {-0.1F, 0.1F}, {-0.2F, 0.2F}, {-0.3F, 0.3F}, {-0.4F, 0.4F}
    });
    const auto geometry = build_waveform_geometry(
        viewport,
        render_options({0.0F, 0.0F, 80.0F, 40.0F},
                       {21.0F, 0.0F, 59.0F, 40.0F}));
    REQUIRE(geometry);
    REQUIRE(geometry.value().segments.size() == 2U);
    REQUIRE(geometry.value().segments[0].column_index == 1U);
    REQUIRE(geometry.value().segments[1].column_index == 2U);
    REQUIRE(geometry.value().segments[0].x == 30.0F);
    REQUIRE(geometry.value().segments[1].x == 50.0F);
}

TEST_CASE("Waveform geometry returns an empty result for a clip outside the destination") {
    const auto viewport = make_viewport(1U, {{-0.5F, 0.5F}});
    const auto geometry = build_waveform_geometry(
        viewport,
        render_options({0.0F, 0.0F, 10.0F, 10.0F},
                       {20.0F, 20.0F, 30.0F, 30.0F}));
    REQUIRE(geometry);
    REQUIRE(geometry.value().segments.empty());
}

TEST_CASE("Waveform geometry rejects invalid dimensions, layouts and numeric envelopes") {
    const auto mono = make_viewport(1U, {{-0.5F, 0.5F}});
    REQUIRE_FALSE(build_waveform_geometry(
        mono, render_options({0.0F, 0.0F, 0.0F, 10.0F},
                             {0.0F, 0.0F, 10.0F, 10.0F})));
    REQUIRE_FALSE(build_waveform_geometry(
        mono, render_options({0.0F, 0.0F, 10.0F, 10.0F},
                             {0.0F, 0.0F, 10.0F, 10.0F},
                             std::numeric_limits<float>::infinity())));
    REQUIRE_FALSE(build_waveform_geometry(
        mono, render_options({0.0F, 0.0F, 10.0F, 10.0F},
                             {0.0F, 0.0F, 10.0F, 10.0F}, 17.0F)));

    auto malformed = mono;
    malformed.peaks[0] = {0.75F, -0.75F};
    REQUIRE_FALSE(build_waveform_geometry(
        malformed, render_options({0.0F, 0.0F, 10.0F, 10.0F},
                                   {0.0F, 0.0F, 10.0F, 10.0F})));

    auto unsupported = mono;
    unsupported.channel_count = 3U;
    REQUIRE_FALSE(build_waveform_geometry(
        unsupported, render_options({0.0F, 0.0F, 10.0F, 10.0F},
                                     {0.0F, 0.0F, 10.0F, 10.0F})));
}

TEST_CASE("Waveform geometry clamps over-range floating point peaks to the lane") {
    const auto viewport = make_viewport(1U, {{-2.0F, 2.0F}});
    const auto geometry = build_waveform_geometry(
        viewport,
        render_options({0.0F, 0.0F, 10.0F, 20.0F},
                       {0.0F, 0.0F, 10.0F, 20.0F}));
    REQUIRE(geometry);
    REQUIRE(geometry.value().segments.size() == 1U);
    REQUIRE(geometry.value().segments[0].y_top == 0.0F);
    REQUIRE(geometry.value().segments[0].y_bottom == 20.0F);
}

TEST_CASE("Waveform geometry selects exact visible columns in a maximum-width viewport") {
    std::vector<WaveformPeak> peaks(
        WaveformViewport::maximum_columns, WaveformPeak{0.0F, 0.0F});
    const auto viewport = make_viewport(1U, std::move(peaks));
    const auto geometry = build_waveform_geometry(
        viewport,
        render_options(
            {0.0F, 0.0F, 32768.0F, 100.0F},
            {16383.5F, 0.0F, 16384.5F, 100.0F}));
    REQUIRE(geometry);
    REQUIRE(geometry.value().source_column_count == WaveformViewport::maximum_columns);
    REQUIRE(geometry.value().segments.size() == 1U);
    REQUIRE(geometry.value().segments[0].column_index == 16383U);
    REQUIRE(geometry.value().segments[0].x == 16383.5F);
}
