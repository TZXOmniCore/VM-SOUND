#include "audio/audio_graph_processor.hpp"
#include "audio/audio_timeline_track_processor.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <limits>
#include <vector>

namespace core = vmsound::core;

using namespace vmsound::audio;

namespace {

[[nodiscard]] std::shared_ptr<const DecodedAudioClip> make_shared_clip(
    std::vector<float> samples,
    std::uint32_t sample_rate = 48000U,
    std::uint32_t channels = 1U) {
    const auto frames = channels == 0U ? 0U : samples.size() / channels;
    return std::make_shared<const DecodedAudioClip>(
        DecodedAudioClip{sample_rate, channels, frames, std::move(samples)});
}

[[nodiscard]] AudioDeviceConfig stereo_config(
    std::uint32_t block_size = 16U,
    double sample_rate = 48000.0) {
    return AudioDeviceConfig{sample_rate, block_size < 16U ? 16U : block_size, 0U, 2U};
}

} // namespace

TEST_CASE("Timeline track plays multiple disjoint regions and leaves gaps silent") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F, 0.3F, 0.4F});
    REQUIRE(timeline.add_region(clip, 1U, 0U, 4U));
    REQUIRE(timeline.add_region(clip, 7U, 1U, 2U));
    REQUIRE(timeline.region_count() == 2U);
    REQUIRE(timeline.duration_frames() == 9U);
    REQUIRE(timeline.prepare(stereo_config()));

    REQUIRE(timeline.play());
    std::array<float, 10U> left{};
    std::array<float, 10U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 10U, 48000.0});

    const std::array<float, 10U> expected{
        0.0F, 0.1F, 0.2F, 0.3F, 0.4F, 0.0F, 0.0F, 0.2F, 0.3F, 0.0F
    };
    for (std::size_t frame = 0U; frame < expected.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - expected[frame]) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame] - expected[frame]) < 1.0e-6F);
    }
    REQUIRE(timeline.position_frames() == 9U);
    REQUIRE_FALSE(timeline.is_playing());
}

TEST_CASE("Timeline track sums overlapping regions without modifying their source clips") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F, 0.3F, 0.4F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 4U));
    REQUIRE(timeline.add_region(clip, 2U, 0U, 4U));
    REQUIRE(timeline.prepare(stereo_config()));
    REQUIRE(timeline.play());

    std::array<float, 6U> left{};
    std::array<float, 6U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 6U, 48000.0});

    const std::array<float, 6U> expected{
        0.1F, 0.2F, 0.4F, 0.6F, 0.3F, 0.4F
    };
    for (std::size_t frame = 0U; frame < expected.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - expected[frame]) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame] - expected[frame]) < 1.0e-6F);
    }
    REQUIRE(clip->interleaved_samples[0] == 0.1F);
    REQUIRE(clip->interleaved_samples[3] == 0.4F);
}

TEST_CASE("Timeline seek starts clips at the matching source frame") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F, 0.3F, 0.4F, 0.5F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 5U));
    REQUIRE_FALSE(timeline.seek_to_frame(2U));
    REQUIRE(timeline.prepare(stereo_config()));
    const auto out_of_range_seek = timeline.seek_to_frame(6U);
    REQUIRE_FALSE(out_of_range_seek);
    REQUIRE(out_of_range_seek.error().code == core::ErrorCode::Validation);
    REQUIRE(timeline.position_frames() == 0U);

    REQUIRE(timeline.seek_to_frame(2U));
    REQUIRE(timeline.position_frames() == 2U);
    REQUIRE(timeline.play());

    std::array<float, 2U> left{};
    std::array<float, 2U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 2U, 48000.0});

    REQUIRE(std::fabs(left[0] - 0.3F) < 1.0e-6F);
    REQUIRE(std::fabs(left[1] - 0.4F) < 1.0e-6F);
    REQUIRE(timeline.position_frames() == 4U);
}

TEST_CASE("Timeline pause preserves position and stop resets transport") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F, 0.3F, 0.4F, 0.5F, 0.6F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 6U));
    REQUIRE(timeline.prepare(stereo_config()));
    REQUIRE(timeline.play());

    std::array<float, 2U> left{};
    std::array<float, 2U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 2U, 48000.0});
    REQUIRE(timeline.position_frames() == 2U);

    REQUIRE(timeline.pause());
    timeline.process({nullptr, outputs.data(), 0U, 2U, 2U, 48000.0});
    REQUIRE(left[0] == 0.0F);
    REQUIRE(left[1] == 0.0F);
    REQUIRE(timeline.position_frames() == 2U);

    timeline.stop();
    timeline.process({nullptr, outputs.data(), 0U, 2U, 2U, 48000.0});
    REQUIRE(timeline.position_frames() == 0U);
    REQUIRE_FALSE(timeline.is_playing());
}

TEST_CASE("Timeline processor chunks callbacks larger than its prepared block") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({
        0.1F, 0.2F, 0.3F, 0.4F, 0.5F, 0.6F, 0.7F, 0.8F,
        0.9F, 1.0F, 0.9F, 0.8F, 0.7F, 0.6F, 0.5F, 0.4F,
        0.3F, 0.2F, 0.1F, 0.0F
    });
    REQUIRE(timeline.add_region(clip, 0U, 0U, 20U));
    REQUIRE(timeline.prepare(stereo_config(8U)));
    REQUIRE(timeline.play());

    std::array<float, 20U> left{};
    std::array<float, 20U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 20U, 48000.0});

    for (std::size_t frame = 0U; frame < left.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - clip->interleaved_samples[frame]) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame] - clip->interleaved_samples[frame]) < 1.0e-6F);
    }
    REQUIRE(timeline.position_frames() == 20U);
    REQUIRE_FALSE(timeline.is_playing());
}

TEST_CASE("Timeline track can be hosted in AudioGraphProcessor and reaches the master output") {
    const auto clip = make_shared_clip({0.125F, -0.25F, 0.5F, -0.75F});
    auto timeline = std::make_unique<AudioTimelineTrackProcessor>(48000U);
    auto* timeline_view = timeline.get();
    REQUIRE(timeline->add_region(clip, 0U, 0U, 4U));

    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::move(timeline)));
    REQUIRE(graph.prepare(stereo_config()));
    REQUIRE(timeline_view->play());

    std::array<float, 4U> left{};
    std::array<float, 4U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 4U, 48000.0});

    constexpr float centre_pan_gain = 0.7071067811865475F;
    for (std::size_t frame = 0U; frame < clip->frame_count; ++frame) {
        const float expected = clip->interleaved_samples[frame] * centre_pan_gain;
        REQUIRE(std::fabs(left[frame] - expected) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame] - expected) < 1.0e-6F);
    }
    graph.release();
    REQUIRE_FALSE(timeline_view->is_prepared());
}


TEST_CASE("Timeline applies per-region gain and linear fades without modifying source media") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({
        1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F
    });
    REQUIRE(timeline.add_region(clip, 0U, 0U, 8U, -6.0205999F, 2U, 2U));
    REQUIRE(timeline.prepare(stereo_config()));
    REQUIRE(timeline.play());

    std::array<float, 8U> left{};
    std::array<float, 8U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 8U, 48000.0});

    const std::array<float, 8U> expected{
        0.0F, 0.25F, 0.5F, 0.5F, 0.5F, 0.5F, 0.5F, 0.25F
    };
    for (std::size_t frame = 0U; frame < expected.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - expected[frame]) < 2.0e-5F);
        REQUIRE(std::fabs(right[frame] - expected[frame]) < 2.0e-5F);
    }
    REQUIRE(clip->interleaved_samples.front() == 1.0F);
    REQUIRE(clip->interleaved_samples.back() == 1.0F);
}

TEST_CASE("Timeline rejects invalid region ranges and excessive region counts") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F, 0.3F, 0.4F});

    const auto zero_length = timeline.add_region(clip, 0U, 0U, 0U);
    REQUIRE_FALSE(zero_length);

    const auto source_overflow = timeline.add_region(clip, 0U, 3U, 2U);
    REQUIRE_FALSE(source_overflow);

    const auto timeline_overflow = timeline.add_region(
        clip, AudioTimelineTrackProcessor::maximum_timeline_frame - 1U,
        0U, 2U);
    REQUIRE_FALSE(timeline_overflow);

    const auto overlapping_fades = timeline.add_region(
        clip, 0U, 0U, 4U, 0.0F, 3U, 2U);
    REQUIRE_FALSE(overlapping_fades);

    const auto invalid_gain = timeline.add_region(
        clip, 0U, 0U, 4U, std::numeric_limits<float>::quiet_NaN());
    REQUIRE_FALSE(invalid_gain);

    for (std::size_t index = 0U;
         index < AudioTimelineTrackProcessor::maximum_regions;
         ++index) {
        REQUIRE(timeline.add_region(clip, static_cast<std::uint64_t>(index * 4U), 0U, 4U));
    }
    const auto excess = timeline.add_region(clip, 512U, 0U, 4U);
    REQUIRE_FALSE(excess);
}

TEST_CASE("Timeline region topology cannot change while prepared") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 2U));
    REQUIRE(timeline.prepare(stereo_config()));

    const auto add_while_prepared = timeline.add_region(clip, 4U, 0U, 2U);
    REQUIRE_FALSE(add_while_prepared);
    REQUIRE(add_while_prepared.error().code == vmsound::core::ErrorCode::InvalidState);

    const auto remove_while_prepared = timeline.remove_region(0U);
    REQUIRE_FALSE(remove_while_prepared);
    REQUIRE(remove_while_prepared.error().code == vmsound::core::ErrorCode::InvalidState);

    timeline.release();
    REQUIRE(timeline.add_region(clip, 4U, 0U, 2U));
}

TEST_CASE("Timeline track releases and re-prepares all region resamplers") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F, 0.3F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 3U));
    REQUIRE(timeline.prepare(stereo_config()));
    REQUIRE(timeline.is_prepared());

    timeline.release();
    REQUIRE_FALSE(timeline.is_prepared());
    REQUIRE(timeline.position_frames() == 0U);
    REQUIRE(timeline.prepare(stereo_config()));
    REQUIRE(timeline.play());
}



TEST_CASE("Timeline sample-rate mapping matches the source playback resampler") {
    const auto clip = make_shared_clip(
        {0.125F, -0.25F, 0.5F, -0.75F, 0.25F}, 24000U);

    AudioTimelineTrackProcessor timeline(48000U);
    REQUIRE(timeline.add_region(clip, 0U, 0U, 10U));
    REQUIRE(timeline.prepare(stereo_config(8U, 96000.0)));
    REQUIRE(timeline.play());

    auto direct_result = AudioClipPlaybackProcessor::create(*clip);
    REQUIRE(direct_result);
    auto direct = std::move(direct_result).value();
    REQUIRE(direct->prepare(stereo_config(8U, 96000.0)));
    REQUIRE(direct->play());

    std::array<float, 20U> timeline_left{};
    std::array<float, 20U> timeline_right{};
    std::array<float, 20U> direct_left{};
    std::array<float, 20U> direct_right{};
    std::array<float*, 2U> timeline_outputs{
        timeline_left.data(), timeline_right.data()};
    std::array<float*, 2U> direct_outputs{
        direct_left.data(), direct_right.data()};

    timeline.process({
        nullptr, timeline_outputs.data(), 0U, 2U, 20U, 96000.0});
    direct->process({
        nullptr, direct_outputs.data(), 0U, 2U, 20U, 96000.0});

    for (std::size_t frame = 0U; frame < timeline_left.size(); ++frame) {
        REQUIRE(std::fabs(timeline_left[frame] - direct_left[frame]) < 1.0e-6F);
        REQUIRE(std::fabs(timeline_right[frame] - direct_right[frame]) < 1.0e-6F);
    }
    REQUIRE(timeline.position_frames() == 10U);
}

TEST_CASE("Timeline track removal recalculates the final region boundary") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.1F, 0.2F, 0.3F, 0.4F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 4U));
    REQUIRE(timeline.add_region(clip, 100U, 0U, 4U));
    REQUIRE(timeline.duration_frames() == 104U);

    REQUIRE(timeline.remove_region(1U));
    REQUIRE(timeline.region_count() == 1U);
    REQUIRE(timeline.duration_frames() == 4U);
    const auto invalid_remove = timeline.remove_region(1U);
    REQUIRE_FALSE(invalid_remove);
}

TEST_CASE("Timeline track rejects unsupported project sample rates") {
    AudioTimelineTrackProcessor invalid_timeline(0U);
    const auto clip = make_shared_clip({0.1F, 0.2F});
    const auto add_result = invalid_timeline.add_region(clip, 0U, 0U, 2U);
    REQUIRE_FALSE(add_result);
    REQUIRE(add_result.error().code == vmsound::core::ErrorCode::InvalidArgument);

    const auto prepare_result = invalid_timeline.prepare(stereo_config());
    REQUIRE_FALSE(prepare_result);
    REQUIRE(prepare_result.error().code == vmsound::core::ErrorCode::Validation);
}


TEST_CASE("Timeline track replay after EOF restarts from frame zero") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.25F, 0.5F, -0.25F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 3U));
    REQUIRE(timeline.prepare(stereo_config()));
    REQUIRE(timeline.play());

    std::array<float, 3U> left{};
    std::array<float, 3U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 3U, 48000.0});
    REQUIRE(timeline.state() == TimelinePlaybackState::Finished);
    REQUIRE(timeline.position_frames() == 3U);

    REQUIRE(timeline.play());
    timeline.process({nullptr, outputs.data(), 0U, 2U, 3U, 48000.0});
    REQUIRE(left[0] == 0.25F);
    REQUIRE(left[1] == 0.5F);
    REQUIRE(left[2] == -0.25F);
    REQUIRE(timeline.state() == TimelinePlaybackState::Finished);
}

TEST_CASE("Timeline seek after EOF resumes from the requested frame") {
    AudioTimelineTrackProcessor timeline(48000U);
    const auto clip = make_shared_clip({0.125F, 0.25F, 0.5F, 0.75F});
    REQUIRE(timeline.add_region(clip, 0U, 0U, 4U));
    REQUIRE(timeline.prepare(stereo_config(4U)));
    REQUIRE(timeline.play());

    std::array<float, 4U> left{};
    std::array<float, 4U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 4U, 48000.0});
    REQUIRE(timeline.state() == TimelinePlaybackState::Finished);
    REQUIRE(timeline.position_frames() == 4U);

    REQUIRE(timeline.seek_to_frame(2U));
    REQUIRE(timeline.position_frames() == 2U);
    REQUIRE(timeline.play());
    timeline.process({nullptr, outputs.data(), 0U, 2U, 2U, 48000.0});

    REQUIRE(left[0] == 0.5F);
    REQUIRE(left[1] == 0.75F);
    REQUIRE(timeline.state() == TimelinePlaybackState::Finished);
    REQUIRE(timeline.position_frames() == 4U);
}


TEST_CASE("Timeline region resampling does not read samples outside trimmed source bounds") {
    const auto clip = make_shared_clip(
        {0.25F, 0.25F, 0.0F, 0.0F, 0.25F, 0.25F}, 24000U);

    AudioTimelineTrackProcessor timeline(48000U);
    REQUIRE(timeline.add_region(clip, 0U, 2U, 4U));
    REQUIRE(timeline.prepare(stereo_config(8U, 48000.0)));
    REQUIRE(timeline.play());

    std::array<float, 4U> left{};
    std::array<float, 4U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    timeline.process({nullptr, outputs.data(), 0U, 2U, 4U, 48000.0});

    for (std::size_t frame = 0U; frame < left.size(); ++frame) {
        REQUIRE(std::fabs(left[frame]) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame]) < 1.0e-6F);
    }
    REQUIRE(timeline.state() == TimelinePlaybackState::Finished);
}
