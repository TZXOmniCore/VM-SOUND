#include "audio/clip_playback_processor.hpp"
#include "audio/audio_graph_processor.hpp"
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
make_playback_processor(
    vmsound::audio::DecodedAudioClip clip,
    double output_sample_rate = 48000.0) {
    auto result = vmsound::audio::AudioClipPlaybackProcessor::create(std::move(clip));
    if (!result) return {};
    auto processor = std::move(result).value();
    const vmsound::audio::AudioDeviceConfig output_config{
        output_sample_rate, 256U, 0U, 2U};
    if (!processor->prepare(output_config)) return {};
    return processor;
}

} // namespace

TEST_CASE("Clip playback factory rejects malformed decoded clip metadata") {
    using namespace vmsound::audio;

    std::array<DecodedAudioClip, 3U> malformed_clips{{
        DecodedAudioClip{0U, 1U, 1U, {0.5F}},
        DecodedAudioClip{48000U, 0U, 0U, {}},
        DecodedAudioClip{48000U, 2U, 1U, {0.25F, 0.5F, -0.25F}}
    }};

    for (auto& clip : malformed_clips) {
        const auto result = AudioClipPlaybackProcessor::create(std::move(clip));
        REQUIRE_FALSE(result);
        REQUIRE(result.error().code == vmsound::core::ErrorCode::Validation);
    }
}

TEST_CASE("Clip playback factory rejects non-finite decoded sample values") {
    using namespace vmsound::audio;

    const std::array<float, 3U> non_finite_samples{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()
    };

    for (const float sample : non_finite_samples) {
        auto clip = make_audio_clip(48000U, 1U, {0.25F, sample});
        const auto result = AudioClipPlaybackProcessor::create(std::move(clip));

        REQUIRE_FALSE(result);
        REQUIRE(result.error().code == vmsound::core::ErrorCode::Validation);
        REQUIRE(result.error().message ==
            "Clip playback requires finite Float32 sample values.");
    }
}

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

TEST_CASE("Clip playback processor uses windowed-sinc resampling and downmixes to mono") {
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

    // Windowed-sinc interpolation can leave a tiny floating-point residue
    // around a mathematically zero sample.
    REQUIRE(std::fabs(mono[0]) < 1.0e-6F);
    REQUIRE(std::fabs(mono[1] - 0.25F) < 1.0e-6F);
    REQUIRE(std::fabs(mono[2] - 0.5F) < 1.0e-6F);
    // The finite sinc kernel rings slightly around this short clip's final
    // transition; the value remains bounded and converges to the held endpoint.
    REQUIRE(mono[3] > 0.54F);
    REQUIRE(mono[3] < 0.60F);
    REQUIRE(processor->position_frames() == 2U);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
}

TEST_CASE("Clip playback handles a one-frame stereo clip without FIR edge pointer overflow") {
    using namespace vmsound::audio;

    auto processor = make_playback_processor(
        make_audio_clip(48000U, 2U, {0.25F, -0.5F}), 8000.0);
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 1U> left{9.0F};
    std::array<float, 1U> right{9.0F};
    float* outputs[]{left.data(), right.data()};
    const AudioProcessContext context{
        nullptr, outputs, 0U, 2U, 1U, 8000.0};
    processor->process(context);

    REQUIRE(std::fabs(left[0] - 0.25F) < 2.0e-5F);
    REQUIRE(std::fabs(right[0] + 0.5F) < 2.0e-5F);
    REQUIRE(processor->position_frames() == 1U);
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
}

TEST_CASE("Clip playback preserves constant DC through short-clip FIR boundaries") {
    using namespace vmsound::audio;

    constexpr std::uint32_t source_rate = 48000U;
    constexpr double output_rate = 44100.0;
    constexpr std::size_t source_frames = 80U;
    constexpr std::size_t output_frames = 74U;
    constexpr float dc_value = 0.375F;

    auto processor = make_playback_processor(
        make_audio_clip(source_rate, 1U, std::vector<float>(source_frames, dc_value)),
        output_rate);
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<std::vector<float>, 4U> output_storage{
        std::vector<float>(output_frames, 0.0F),
        std::vector<float>(output_frames, 0.0F),
        std::vector<float>(output_frames, 0.0F),
        std::vector<float>(output_frames, 0.0F)
    };
    std::array<float*, 4U> outputs{
        output_storage[0].data(),
        output_storage[1].data(),
        output_storage[2].data(),
        output_storage[3].data()
    };
    const AudioProcessContext context{
        nullptr, outputs.data(), 0U, 4U,
        static_cast<std::uint32_t>(output_frames), output_rate};
    processor->process(context);

    for (std::size_t frame = 0U; frame < output_frames; ++frame) {
        for (std::size_t channel = 0U; channel < output_storage.size(); ++channel) {
            REQUIRE(std::fabs(output_storage[channel][frame] - dc_value) < 2.0e-5F);
        }
    }
    REQUIRE(processor->position_frames() == source_frames);
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
}

TEST_CASE("Clip playback resampler saturates overshoot from opposite-sign Float32 extremes") {
    using namespace vmsound::audio;

    const float maximum = std::numeric_limits<float>::max();
    auto clip = make_audio_clip(48000U, 1U, {maximum, -maximum});

    auto processor = make_playback_processor(std::move(clip), 96000.0);
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 4> output{};
    float* outputs[] = {output.data()};
    const AudioProcessContext context{nullptr, outputs, 0U, 1U, 4U, 96000.0};
    processor->process(context);

    REQUIRE(output[0] == maximum);
    REQUIRE(std::fabs(static_cast<double>(output[1])) <
        static_cast<double>(maximum) * 1.0e-6);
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

TEST_CASE("Clip playback low-pass filtering suppresses aliasing during downsampling") {
    using namespace vmsound::audio;

    constexpr std::uint32_t source_rate = 48000U;
    constexpr double output_rate = 16000.0;
    constexpr std::size_t source_frames = 6000U;
    constexpr std::size_t output_frames = 1600U;
    constexpr double pi = 3.14159265358979323846;

    const auto render_tone = [&](double frequency) {
        std::vector<float> samples(source_frames);
        for (std::size_t frame = 0U; frame < source_frames; ++frame) {
            const double time = static_cast<double>(frame) /
                static_cast<double>(source_rate);
            samples[frame] = static_cast<float>(
                std::sin(2.0 * pi * frequency * time));
        }

        auto processor = make_playback_processor(
            make_audio_clip(source_rate, 1U, std::move(samples)), output_rate);
        if (processor == nullptr || !processor->play()) {
            return std::numeric_limits<double>::quiet_NaN();
        }

        std::vector<float> output(output_frames, 0.0F);
        float* channels[] = {output.data()};
        const AudioProcessContext context{
            nullptr, channels, 0U, 1U,
            static_cast<std::uint32_t>(output.size()), output_rate};
        processor->process(context);

        double energy = 0.0;
        constexpr std::size_t measurement_start = 100U;
        constexpr std::size_t measurement_end = 1500U;
        for (std::size_t frame = measurement_start;
             frame < measurement_end;
             ++frame) {
            const double sample = static_cast<double>(output[frame]);
            energy += sample * sample;
        }
        const double measurement_count =
            static_cast<double>(measurement_end - measurement_start);
        return std::sqrt(energy / measurement_count);
    };

    // 1 kHz is in-band at the 16 kHz output rate and should retain its level.
    const double passband_rms = render_tone(1000.0);
    REQUIRE(std::isfinite(passband_rms));
    REQUIRE(passband_rms > 0.69);
    REQUIRE(passband_rms < 0.72);

    // A tone nearer the 8 kHz output Nyquist limit should also retain its passband level.
    const double upper_passband_rms = render_tone(6000.0);
    REQUIRE(std::isfinite(upper_passband_rms));
    REQUIRE(upper_passband_rms > 0.69);
    REQUIRE(upper_passband_rms < 0.72);

    // 12 kHz is above the 8 kHz output Nyquist limit and must be rejected
    // before decimation instead of folding into the audible output band.
    const double rejected_rms = render_tone(12000.0);
    REQUIRE(std::isfinite(rejected_rms));
    REQUIRE(rejected_rms < 0.001);
}

TEST_CASE("Clip playback adapts the sinc kernel for six-to-one downsampling") {
    using namespace vmsound::audio;

    constexpr std::uint32_t source_rate = 48000U;
    constexpr double output_rate = 8000.0;
    constexpr std::size_t source_frames = 24000U;
    constexpr std::size_t output_frames = 4000U;
    constexpr double pi = 3.14159265358979323846;

    const auto measure_tone = [&](double frequency) {
        std::vector<float> samples(source_frames);
        for (std::size_t frame = 0U; frame < source_frames; ++frame) {
            const double time = static_cast<double>(frame) /
                static_cast<double>(source_rate);
            samples[frame] = static_cast<float>(
                std::sin(2.0 * pi * frequency * time));
        }

        auto processor = make_playback_processor(
            make_audio_clip(source_rate, 1U, std::move(samples)), output_rate);
        if (processor == nullptr || !processor->play()) {
            return std::numeric_limits<double>::quiet_NaN();
        }

        std::vector<float> output(output_frames, 0.0F);
        float* channels[] = {output.data()};
        const AudioProcessContext context{
            nullptr, channels, 0U, 1U,
            static_cast<std::uint32_t>(output.size()), output_rate};
        processor->process(context);

        double energy = 0.0;
        constexpr std::size_t measurement_start = 100U;
        constexpr std::size_t measurement_end = 3900U;
        for (std::size_t frame = measurement_start;
             frame < measurement_end;
             ++frame) {
            const double sample = static_cast<double>(output[frame]);
            energy += sample * sample;
        }
        return std::sqrt(energy /
            static_cast<double>(measurement_end - measurement_start));
    };

    const double passband_rms = measure_tone(3500.0);
    REQUIRE(std::isfinite(passband_rms));
    REQUIRE(passband_rms > 0.69);
    REQUIRE(passband_rms < 0.72);

    const double rejected_rms = measure_tone(5000.0);
    REQUIRE(std::isfinite(rejected_rms));
    REQUIRE(rejected_rms < 0.001);
}

TEST_CASE("Clip playback supports the maximum decoder-to-device ratio without alias folding") {
    using namespace vmsound::audio;

    constexpr std::uint32_t source_rate = 384000U;
    constexpr double output_rate = 8000.0;
    constexpr std::size_t source_frames = 48000U;
    constexpr std::size_t output_frames = 1000U;
    constexpr double pi = 3.14159265358979323846;

    std::vector<float> samples(source_frames);
    for (std::size_t frame = 0U; frame < source_frames; ++frame) {
        const double time = static_cast<double>(frame) /
            static_cast<double>(source_rate);
        samples[frame] = static_cast<float>(
            0.5 * std::sin(2.0 * pi * 1000.0 * time) +
            0.5 * std::sin(2.0 * pi * 6000.0 * time));
    }

    auto processor = make_playback_processor(
        make_audio_clip(source_rate, 1U, std::move(samples)), output_rate);
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::vector<float> output(output_frames, 0.0F);
    float* channels[] = {output.data()};
    const AudioProcessContext context{
        nullptr, channels, 0U, 1U,
        static_cast<std::uint32_t>(output.size()), output_rate};
    processor->process(context);

    double energy = 0.0;
    constexpr std::size_t measurement_start = 100U;
    constexpr std::size_t measurement_end = 900U;
    for (std::size_t frame = measurement_start;
         frame < measurement_end;
         ++frame) {
        const double sample = static_cast<double>(output[frame]);
        energy += sample * sample;
    }
    const double rms = std::sqrt(
        energy / static_cast<double>(measurement_end - measurement_start));

    // The 1 kHz component remains; the 6 kHz component is removed before
    // decimation rather than folding down to a false 2 kHz output tone.
    REQUIRE(rms > 0.345);
    REQUIRE(rms < 0.36);
}

TEST_CASE("Clip playback refuses callback sample-rate changes until re-prepared") {
    using namespace vmsound::audio;

    auto processor = make_playback_processor(
        make_audio_clip(48000U, 1U, {0.25F, 0.5F, 0.75F}));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 2> output{9.0F, 9.0F};
    float* channels[] = {output.data()};
    const AudioProcessContext changed_rate_context{
        nullptr, channels, 0U, 1U, 2U, 44100.0};
    processor->process(changed_rate_context);

    REQUIRE(output[0] == 0.0F);
    REQUIRE(output[1] == 0.0F);
    REQUIRE(processor->state() == ClipPlaybackState::Playing);
    REQUIRE(processor->position_frames() == 0U);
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


TEST_CASE("Clip playback release resets transport and allows a fresh prepare cycle") {
    using namespace vmsound::audio;

    auto processor = make_playback_processor(
        make_audio_clip(48000U, 1U, {0.125F, 0.25F, 0.5F}));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 1U> first_output{};
    float* first_channels[]{first_output.data()};
    processor->process({nullptr, first_channels, 0U, 1U, 1U, 48000.0});
    REQUIRE(first_output[0] == 0.125F);
    REQUIRE(processor->position_frames() == 1U);

    processor->release();
    REQUIRE(processor->state() == ClipPlaybackState::Stopped);
    REQUIRE(processor->position_frames() == 0U);

    REQUIRE(processor->prepare(AudioDeviceConfig{48000.0, 256U, 0U, 2U}));
    REQUIRE(processor->play());

    std::array<float, 1U> replay_output{};
    float* replay_channels[]{replay_output.data()};
    processor->process({nullptr, replay_channels, 0U, 1U, 1U, 48000.0});
    REQUIRE(replay_output[0] == 0.125F);
    REQUIRE(processor->position_frames() == 1U);
}

TEST_CASE("Audio graph renders a decoded clip through a stereo track mixer") {
    using namespace vmsound::audio;

    auto created = AudioClipPlaybackProcessor::create(
        make_audio_clip(48000U, 1U, {0.125F, -0.25F, 0.5F, -0.75F}));
    REQUIRE(created);
    auto playback = std::move(created).value();
    auto* playback_view = playback.get();

    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::move(playback)));
    REQUIRE(graph.prepare(AudioDeviceConfig{48000.0, 16U, 0U, 2U}));
    REQUIRE(playback_view->play());

    std::array<float, 4U> left{};
    std::array<float, 4U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 4U, 48000.0});

    const std::array<float, 4U> expected{0.125F, -0.25F, 0.5F, -0.75F};
    for (std::size_t frame = 0U; frame < expected.size(); ++frame) {
        REQUIRE(left[frame] == expected[frame]);
        REQUIRE(right[frame] == expected[frame]);
    }
    REQUIRE(playback_view->state() == ClipPlaybackState::Finished);
    REQUIRE(playback_view->position_frames() == 4U);

    graph.release();
    REQUIRE(playback_view->state() == ClipPlaybackState::Stopped);
    REQUIRE(playback_view->position_frames() == 0U);
}


TEST_CASE("Clip playback rejects play before prepare and after release") {
    using namespace vmsound::audio;

    auto created = AudioClipPlaybackProcessor::create(
        make_audio_clip(48000U, 1U, {0.25F, 0.5F}));
    REQUIRE(created);
    auto processor = std::move(created).value();

    const auto before_prepare = processor->play();
    REQUIRE_FALSE(before_prepare);
    REQUIRE(before_prepare.error().code == vmsound::core::ErrorCode::InvalidState);

    REQUIRE(processor->prepare(AudioDeviceConfig{48000.0, 256U, 0U, 2U}));
    REQUIRE(processor->play());
    processor->release();

    const auto after_release = processor->play();
    REQUIRE_FALSE(after_release);
    REQUIRE(after_release.error().code == vmsound::core::ErrorCode::InvalidState);
}

TEST_CASE("Clip playback seek after EOF resumes from the requested frame") {
    using namespace vmsound::audio;

    auto processor = make_playback_processor(
        make_audio_clip(48000U, 1U, {0.125F, 0.25F, 0.5F, 0.75F}));
    REQUIRE(processor != nullptr);
    REQUIRE(processor->play());

    std::array<float, 4U> initial_output{};
    float* initial_channels[]{initial_output.data()};
    processor->process({nullptr, initial_channels, 0U, 1U, 4U, 48000.0});
    REQUIRE((initial_output == std::array<float, 4U>{0.125F, 0.25F, 0.5F, 0.75F}));
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
    REQUIRE(processor->position_frames() == 4U);

    REQUIRE(processor->seek_to_frame(2U));
    REQUIRE(processor->state() == ClipPlaybackState::Playing);

    std::array<float, 2U> resumed_output{};
    float* resumed_channels[]{resumed_output.data()};
    processor->process({nullptr, resumed_channels, 0U, 1U, 2U, 48000.0});

    REQUIRE((resumed_output == std::array<float, 2U>{0.5F, 0.75F}));
    REQUIRE(processor->state() == ClipPlaybackState::Finished);
    REQUIRE(processor->position_frames() == 4U);
}
