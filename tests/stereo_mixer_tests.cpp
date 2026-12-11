#include "audio/stereo_mixer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

using vmsound::audio::MixerChannelInput;
using vmsound::audio::MixerProcessResult;
using vmsound::audio::StereoMixer;

TEST_CASE("Stereo mixer sums mono sources with constant-power center pan") {
    StereoMixer mixer;
    const std::array<float, 4U> source{0.25F, -0.25F, 0.5F, -0.5F};
    const MixerChannelInput inputs[]{{source.data(), nullptr, true}};
    std::array<float, 4U> left{};
    std::array<float, 4U> right{};

    REQUIRE(mixer.process(inputs, 1U, left.data(), right.data(), left.size()) == MixerProcessResult::Processed);

    constexpr float center_gain = 0.70710678F;
    for (std::size_t frame = 0U; frame < source.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - source[frame] * center_gain) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame] - source[frame] * center_gain) < 1.0e-6F);
    }
    REQUIRE(std::fabs(mixer.channel(0U).peak_level() - 0.5F * center_gain) < 1.0e-6F);
}

TEST_CASE("Stereo mixer applies gain and stereo balance without altering centered image") {
    StereoMixer mixer;
    mixer.channel(0U).set_gain_db(-6.0205999F);
    const std::array<float, 2U> source_left{0.8F, -0.4F};
    const std::array<float, 2U> source_right{0.2F, -0.1F};
    const MixerChannelInput inputs[]{{source_left.data(), source_right.data(), false}};
    std::array<float, 2U> left{};
    std::array<float, 2U> right{};

    REQUIRE(mixer.process(inputs, 1U, left.data(), right.data(), left.size()) == MixerProcessResult::Processed);

    REQUIRE(std::fabs(left[0] - 0.4F) < 1.0e-5F);
    REQUIRE(std::fabs(right[0] - 0.1F) < 1.0e-5F);
    REQUIRE(std::fabs(left[1] + 0.2F) < 1.0e-5F);
    REQUIRE(std::fabs(right[1] + 0.05F) < 1.0e-5F);
}

TEST_CASE("Stereo mixer applies hard-left and hard-right pan to mono sources") {
    StereoMixer mixer;
    const std::array<float, 1U> source{0.5F};
    const MixerChannelInput input[]{{source.data(), nullptr, true}};
    std::array<float, 1U> left{};
    std::array<float, 1U> right{};

    mixer.channel(0U).set_pan(-1.0F);
    REQUIRE(mixer.process(input, 1U, left.data(), right.data(), 1U) == MixerProcessResult::Processed);
    REQUIRE(std::fabs(left[0] - 0.5F) < 1.0e-6F);
    REQUIRE(std::fabs(right[0]) < 1.0e-6F);

    mixer.channel(0U).set_pan(1.0F);
    REQUIRE(mixer.process(input, 1U, left.data(), right.data(), 1U) == MixerProcessResult::Processed);
    REQUIRE(std::fabs(left[0]) < 1.0e-6F);
    REQUIRE(std::fabs(right[0] - 0.5F) < 1.0e-6F);
}

TEST_CASE("Stereo mixer applies mute and solo precedence") {
    StereoMixer mixer;
    const std::array<float, 2U> a{0.25F, 0.25F};
    const std::array<float, 2U> b{0.5F, 0.5F};
    const MixerChannelInput inputs[]{{a.data(), nullptr, true}, {b.data(), nullptr, true}};
    std::array<float, 2U> left{};
    std::array<float, 2U> right{};

    mixer.channel(0U).set_muted(true);
    REQUIRE(mixer.process(inputs, 2U, left.data(), right.data(), 2U) == MixerProcessResult::Processed);
    REQUIRE(std::fabs(left[0] - 0.35355339F) < 1.0e-6F);

    mixer.channel(0U).set_muted(false);
    mixer.channel(0U).set_solo(true);
    REQUIRE(mixer.process(inputs, 2U, left.data(), right.data(), 2U) == MixerProcessResult::Processed);
    REQUIRE(std::fabs(left[0] - 0.17677669F) < 1.0e-6F);
    REQUIRE(mixer.channel(1U).peak_level() == 0.0F);
}

TEST_CASE("Stereo mixer sanitizes non-finite samples and retains float headroom") {
    StereoMixer mixer;
    const std::array<float, 3U> a{
        1.5F, std::numeric_limits<float>::quiet_NaN(), 1.5F};
    const MixerChannelInput inputs[]{{a.data(), nullptr, true}, {a.data(), nullptr, true}};
    std::array<float, 3U> left{};
    std::array<float, 3U> right{};

    REQUIRE(mixer.process(inputs, 2U, left.data(), right.data(), 3U) == MixerProcessResult::Processed);

    REQUIRE(left[0] > 2.0F);
    REQUIRE(std::isfinite(left[1]));
    REQUIRE(left[1] == 0.0F);
    REQUIRE(left[2] > 2.0F);
}

TEST_CASE("Stereo mixer clears the available output and meters when one output is missing") {
    StereoMixer mixer;
    const std::array<float, 2U> source{0.5F, 0.5F};
    const MixerChannelInput inputs[]{{source.data(), nullptr, true}};
    std::array<float, 2U> output{9.0F, 9.0F};

    REQUIRE(mixer.process(inputs, 1U, output.data(), nullptr, output.size()) == MixerProcessResult::InvalidOutputBuffers);
    REQUIRE(output[0] == 0.0F);
    REQUIRE(output[1] == 0.0F);
    REQUIRE(mixer.channel(0U).peak_level() == 0.0F);
    REQUIRE(mixer.channel(0U).rms_level() == 0.0F);
}

TEST_CASE("Muted solo strips do not silence other audible channels") {
    StereoMixer mixer;
    const std::array<float, 1U> first{0.25F};
    const std::array<float, 1U> second{0.5F};
    const MixerChannelInput inputs[]{{first.data(), nullptr, true},
                                     {second.data(), nullptr, true}};
    std::array<float, 1U> left{};
    std::array<float, 1U> right{};

    mixer.channel(0U).set_muted(true);
    mixer.channel(0U).set_solo(true);
    REQUIRE(mixer.process(inputs, 2U, left.data(), right.data(), 1U) == MixerProcessResult::Processed);

    constexpr float center_gain = 0.70710678F;
    REQUIRE(std::fabs(left[0] - second[0] * center_gain) < 1.0e-6F);
    REQUIRE(mixer.channel(0U).peak_level() == 0.0F);
}

TEST_CASE("Stereo mixer clamps numeric overflow and keeps output and meters finite") {
    StereoMixer mixer;
    mixer.channel(0U).set_gain_db(12.0F);
    mixer.channel(1U).set_gain_db(12.0F);

    const float maximum = std::numeric_limits<float>::max();
    const std::array<float, 1U> source{maximum};
    const MixerChannelInput inputs[]{{source.data(), nullptr, true},
                                     {source.data(), nullptr, true}};
    std::array<float, 1U> left{};
    std::array<float, 1U> right{};

    REQUIRE(mixer.process(inputs, 2U, left.data(), right.data(), 1U) == MixerProcessResult::Processed);

    REQUIRE(std::isfinite(left[0]));
    REQUIRE(std::isfinite(right[0]));
    REQUIRE(left[0] == maximum);
    REQUIRE(right[0] == maximum);
    REQUIRE(std::isfinite(mixer.channel(0U).peak_level()));
    REQUIRE(std::isfinite(mixer.channel(0U).rms_level()));
}

TEST_CASE("Stereo mixer rejects invalid channel indices instead of aliasing channel 31") {
    StereoMixer mixer;
    REQUIRE_THROWS_AS(mixer.channel(vmsound::audio::maximum_mixer_channels),
                      std::out_of_range);

    const StereoMixer& const_mixer = mixer;
    REQUIRE_THROWS_AS(const_mixer.channel(vmsound::audio::maximum_mixer_channels),
                      std::out_of_range);
}

TEST_CASE("Stereo mixer reports malformed input arrays and skips malformed channels") {
    StereoMixer mixer;
    const std::array<float, 1U> source{0.5F};
    std::array<float, 1U> left{2.0F};
    std::array<float, 1U> right{2.0F};

    REQUIRE(mixer.process(nullptr, 1U, left.data(), right.data(), 1U) ==
            MixerProcessResult::NullInputArray);
    REQUIRE(left[0] == 0.0F);
    REQUIRE(right[0] == 0.0F);

    const MixerChannelInput mixed_inputs[]{{source.data(), nullptr, true},
                                           {nullptr, nullptr, true}};
    REQUIRE(mixer.process(mixed_inputs, 2U, left.data(), right.data(), 1U) ==
            MixerProcessResult::InvalidChannelInput);
    REQUIRE(std::fabs(left[0] - source[0] * 0.70710678F) < 1.0e-6F);
}

TEST_CASE("Stereo mixer normalizes non-finite control values") {
    StereoMixer mixer;
    mixer.channel(0U).set_gain_db(std::numeric_limits<float>::quiet_NaN());
    mixer.channel(0U).set_pan(std::numeric_limits<float>::infinity());

    REQUIRE(std::fabs(mixer.channel(0U).gain_db()) < 1.0e-5F);
    REQUIRE(mixer.channel(0U).pan() == 0.0F);
}

TEST_CASE("Stereo mixer treats identical output pointers as an invalid request") {
    StereoMixer mixer;
    std::array<float, 2U> output{7.0F, 7.0F};
    REQUIRE(mixer.process(nullptr, 0U, output.data(), output.data(), output.size()) == MixerProcessResult::InvalidOutputBuffers);

    REQUIRE(output[0] == 0.0F);
    REQUIRE(output[1] == 0.0F);
}

TEST_CASE("Stereo mixer handles empty inputs, accepts 32 channels and rejects 33") {
    StereoMixer mixer;
    std::array<float, 2U> left{1.0F, 1.0F};
    std::array<float, 2U> right{1.0F, 1.0F};

    REQUIRE(mixer.process(nullptr, 0U, left.data(), right.data(), 2U) == MixerProcessResult::Processed);
    REQUIRE(left[0] == 0.0F);
    REQUIRE(right[1] == 0.0F);

    std::array<float, 1U> mono{0.25F};
    std::array<MixerChannelInput, 32U> inputs{};
    for (auto& input : inputs) input = {mono.data(), nullptr, true};
    REQUIRE(mixer.process(inputs.data(), inputs.size(), left.data(), right.data(), 1U) ==
            MixerProcessResult::Processed);
    constexpr float expected_32_channels = 32.0F * 0.25F * 0.70710678F;
    REQUIRE(std::fabs(left[0] - expected_32_channels) < 1.0e-5F);

    std::array<MixerChannelInput, 33U> too_many_inputs{};
    for (auto& input : too_many_inputs) input = {mono.data(), nullptr, true};
    left.fill(1.0F);
    right.fill(1.0F);
    REQUIRE(mixer.process(too_many_inputs.data(), too_many_inputs.size(),
                          left.data(), right.data(), 1U) ==
            MixerProcessResult::InputCountExceeded);
    REQUIRE(left[0] == 0.0F);
    REQUIRE(right[0] == 0.0F);
}
