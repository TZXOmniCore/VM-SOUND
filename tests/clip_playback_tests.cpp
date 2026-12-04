#include "audio/clip_playback_processor.hpp"
#include "audio/wav_decoder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

[[nodiscard]] vmsound::audio::DecodedAudioClip make_audio_clip(
    std::uint32_t sample_rate,
    std::uint32_t channel_count,
    std::vector<float> interleaved_samples) {
    const auto frame_count = channel_count == 0U
        ? 0U
        : interleaved_samples.size() / channel_count;
    return {sample_rate, channel_count, frame_count, std::move(interleaved_samples)};
}

[[nodiscard]] std::unique_ptr<vmsound::audio::AudioClipPlaybackProcessor>
make_playback_processor(vmsound::audio::DecodedAudioClip clip) {
    auto result = vmsound::audio::AudioClipPlaybackProcessor::create(std::move(clip));
    if (!result) return {};
    return std::move(result).value();
}

} // namespace

TEST_CASE("Clip playback rejects multichannel clips until layout-aware downmix is implemented") {
    using namespace vmsound::audio;

    auto clip = make_audio_clip(
        48000U,
        6U,
        {0.1F, 0.2F, 0.3F, 0.4F, 0.5F, 0.6F});
    const auto result = AudioClipPlaybackProcessor::create(std::move(clip));

    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(result.error().message.find("mono and stereo") != std::string::npos);
}

TEST_CASE("Clip playback renders mono to stereo and advances position") {
    using namespace vmsound::audio;

    auto clip = make_audio_clip(48000U, 1U, {0.25F, 0.5F, -0.5F, -1.0F});
    auto processor = make_playback_processor(std::move(clip));
    REQUIRE(processor != nullptr);

    REQUIRE(processor->state() == ClipPlaybackState::Stopped);
    REQUIRE(processor->duration_frames() == 4U);
    REQUIRE(std::fabs(processor->duration_seconds() - (4.0 / 48000.0)) < 1.0e-12);
    REQUIRE_FALSE(processor->pause());
    REQUIRE_FALSE(processor->seek_to_frame(1U));
    REQUIRE(processor->play());
    REQUIRE_FALSE(processor->play());

    std::array<float, 3> left{};
    std::array<float, 3> right{};
    float* outputs[] = {left.data(), right.data()};
    const AudioProcessContext context{nullptr, outputs, 0U, 2U, 3U, 48000.0};
    processor->process(context);

    const std::array<float, 3> expected{0.25F, 0.5F, -0.5F};
    REQUIRE(left == expected);
    REQUIRE(right == expected);
    REQUIRE(processor->position_frames() == 3U);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
}

TEST_CASE("Clip playback pauses to silence and applies seek when resumed") {
    using namespace vmsound::audio;

    auto clip = make_audio_clip(48000U, 1U, {0.25F, 0.5F, -0.5F, -1.0F});
    auto processor = make_playback_processor(std::move(clip));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 3> initial_output{};
    float* initial_channels[] = {initial_output.data()};
    const AudioProcessContext initial_context{nullptr, initial_channels, 0U, 1U, 3U, 48000.0};
    processor->process(initial_context);
    REQUIRE(processor->position_frames() == 3U);

    REQUIRE(processor->pause());
    std::array<float, 2> paused_output{9.0F, 9.0F};
    float* paused_channels[] = {paused_output.data()};
    const AudioProcessContext paused_context{nullptr, paused_channels, 0U, 1U, 2U, 48000.0};
    processor->process(paused_context);
    REQUIRE(paused_output[0] == 0.0F);
    REQUIRE(paused_output[1] == 0.0F);
    REQUIRE(processor->position_frames() == 3U);
    REQUIRE(processor->state() == ClipPlaybackState::Paused);

    REQUIRE(processor->seek_to_frame(1U));
    REQUIRE(processor->play());
    std::array<float, 2> seek_output{};
    float* seek_channels[] = {seek_output.data()};
    const AudioProcessContext seek_context{nullptr, seek_channels, 0U, 1U, 2U, 48000.0};
    processor->process(seek_context);
    REQUIRE(seek_output[0] == 0.5F);
    REQUIRE(seek_output[1] == -0.5F);
    REQUIRE(processor->position_frames() == 3U);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
}

TEST_CASE("Clip playback finishes at EOF and stop resets transport") {
    using namespace vmsound::audio;

    auto clip = make_audio_clip(48000U, 1U, {0.25F, 0.5F, -0.5F, -1.0F});
    auto processor = make_playback_processor(std::move(clip));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 5> output{};
    float* channels[] = {output.data()};
    const AudioProcessContext context{nullptr, channels, 0U, 1U, 5U, 48000.0};
    processor->process(context);

    REQUIRE(output[0] == 0.25F);
    REQUIRE(output[1] == 0.5F);
    REQUIRE(output[2] == -0.5F);
    REQUIRE(output[3] == -1.0F);
    REQUIRE(output[4] == 0.0F);
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
    REQUIRE(processor->position_frames() == 4U);

    REQUIRE(processor->play());
    std::array<float, 1> restarted_output{};
    float* restarted_channels[] = {restarted_output.data()};
    const AudioProcessContext restarted_context{
        nullptr, restarted_channels, 0U, 1U, 1U, 48000.0};
    processor->process(restarted_context);
    REQUIRE(restarted_output[0] == 0.25F);

    processor->stop();
    REQUIRE(processor->state() == ClipPlaybackState::Stopped);
    REQUIRE(processor->position_frames() == 0U);
}

TEST_CASE("Clip playback processor linearly resamples and downmixes to mono") {
    using namespace vmsound::audio;

    auto clip = make_audio_clip(24000U, 2U, {
        0.0F, 0.0F,
        1.0F, 0.0F,
        0.0F, 1.0F
    });

    auto processor = make_playback_processor(std::move(clip));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 4> mono{};
    float* outputs[] = {mono.data()};
    const AudioProcessContext context{nullptr, outputs, 0U, 1U, 4U, 48000.0};
    processor->process(context);

    REQUIRE(mono[0] == 0.0F);
    REQUIRE(std::fabs(mono[1] - 0.25F) < 1.0e-6F);
    REQUIRE(std::fabs(mono[2] - 0.5F) < 1.0e-6F);
    REQUIRE(std::fabs(mono[3] - 0.5F) < 1.0e-6F);
    REQUIRE(processor->position_frames() == 2U);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
}

TEST_CASE("Clip playback interpolation stays finite for opposite-sign Float32 extremes") {
    using namespace vmsound::audio;

    const float maximum = std::numeric_limits<float>::max();
    auto clip = make_audio_clip(48000U, 1U, {maximum, -maximum});

    auto processor = make_playback_processor(std::move(clip));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 4> output{};
    float* outputs[] = {output.data()};
    const AudioProcessContext context{nullptr, outputs, 0U, 1U, 4U, 96000.0};
    processor->process(context);

    REQUIRE(output[0] == maximum);
    REQUIRE(output[1] == 0.0F);
    REQUIRE(output[2] == -maximum);
    REQUIRE(output[3] == -maximum);
    for (const float sample : output) REQUIRE(std::isfinite(sample));
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
}

TEST_CASE("Clip playback processor rejects invalid clips, seek ranges and sample contexts") {
    using namespace vmsound::audio;

    DecodedAudioClip invalid;
    const auto invalid_result = AudioClipPlaybackProcessor::create(std::move(invalid));
    REQUIRE_FALSE(invalid_result);
    REQUIRE(invalid_result.error().code == vmsound::core::ErrorCode::Validation);

    auto clip = make_audio_clip(48000U, 1U, {0.25F, 0.5F});

    auto processor = make_playback_processor(std::move(clip));
    REQUIRE(processor != nullptr);
    REQUIRE_FALSE(processor->seek_to_frame(3U));
    REQUIRE(processor->play());

    std::array<float, 2> output{7.0F, 7.0F};
    float* outputs[] = {output.data()};
    const AudioProcessContext invalid_context{nullptr, outputs, 0U, 1U, 2U, 0.0};
    processor->process(invalid_context);
    REQUIRE(output[0] == 0.0F);
    REQUIRE(output[1] == 0.0F);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
    REQUIRE(processor->position_frames() == 0U);
}


TEST_CASE("Clip playback seek exactly to EOF finishes cleanly and replay restarts at frame zero") {
    using namespace vmsound::audio;

    auto processor = make_playback_processor(
        make_audio_clip(48000U, 1U, {0.125F, 0.25F, 0.5F}));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 1> first_output{};
    float* first_channels[] = {first_output.data()};
    const AudioProcessContext first_context{
        nullptr, first_channels, 0U, 1U, 1U, 48000.0};
    processor->process(first_context);
    REQUIRE(first_output[0] == 0.125F);
    REQUIRE(processor->position_frames() == 1U);

    REQUIRE(processor->seek_to_frame(processor->duration_frames()));
    std::array<float, 1> eof_output{1.0F};
    float* eof_channels[] = {eof_output.data()};
    const AudioProcessContext eof_context{
        nullptr, eof_channels, 0U, 1U, 1U, 48000.0};
    processor->process(eof_context);

    REQUIRE(eof_output[0] == 0.0F);
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
    REQUIRE(processor->position_frames() == processor->duration_frames());

    REQUIRE(processor->play());
    std::array<float, 1> replay_output{};
    float* replay_channels[] = {replay_output.data()};
    const AudioProcessContext replay_context{
        nullptr, replay_channels, 0U, 1U, 1U, 48000.0};
    processor->process(replay_context);

    REQUIRE(replay_output[0] == 0.125F);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
    REQUIRE(processor->position_frames() == 1U);
}

TEST_CASE("Clip playback rejects non-finite output sample rates without advancing transport") {
    using namespace vmsound::audio;

    auto processor = make_playback_processor(
        make_audio_clip(48000U, 1U, {0.25F, 0.5F}));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    const std::array<double, 2> invalid_sample_rates{
        std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity()
    };
    for (const double sample_rate : invalid_sample_rates) {
        std::array<float, 2> output{9.0F, 9.0F};
        float* channels[] = {output.data()};
        const AudioProcessContext context{
            nullptr, channels, 0U, 1U, 2U, sample_rate};
        processor->process(context);

        REQUIRE(output[0] == 0.0F);
        REQUIRE(output[1] == 0.0F);
        REQUIRE(processor->state() == ClipPlaybackState::Playing);
        REQUIRE(processor->position_frames() == 0U);
    }
}

TEST_CASE("Clip playback publishes an accepted seek while an invalid callback rate emits silence") {
    using namespace vmsound::audio;

    auto processor = make_playback_processor(
        make_audio_clip(48000U, 1U, {0.125F, 0.25F, 0.5F, 0.75F}));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 1> initial_output{};
    float* initial_channels[] = {initial_output.data()};
    const AudioProcessContext initial_context{
        nullptr, initial_channels, 0U, 1U, 1U, 48000.0};
    processor->process(initial_context);
    REQUIRE(initial_output[0] == 0.125F);
    REQUIRE(processor->position_frames() == 1U);

    REQUIRE(processor->seek_to_frame(3U));

    std::array<float, 2> silent_output{9.0F, 9.0F};
    float* silent_channels[] = {silent_output.data()};
    const AudioProcessContext invalid_context{
        nullptr, silent_channels, 0U, 1U, 2U, 0.0};
    processor->process(invalid_context);

    REQUIRE(silent_output[0] == 0.0F);
    REQUIRE(silent_output[1] == 0.0F);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
    REQUIRE(processor->position_frames() == 3U);

    // The first valid callback after recovery must resume from the accepted seek.
    std::array<float, 1> resumed_output{};
    float* resumed_channels[] = {resumed_output.data()};
    const AudioProcessContext resumed_context{
        nullptr, resumed_channels, 0U, 1U, 1U, 48000.0};
    processor->process(resumed_context);

    REQUIRE(resumed_output[0] == 0.75F);
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
    REQUIRE(processor->position_frames() == 4U);
}

