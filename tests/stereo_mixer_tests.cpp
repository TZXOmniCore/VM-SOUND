#include "audio/stereo_mixer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>

using vmsound::audio::MixerChannelInput;
using vmsound::audio::StereoMixer;

TEST_CASE("Stereo mixer sums mono sources with constant-power center pan") {
    StereoMixer mixer;
    const std::array<float, 4U> source{0.25F, -0.25F, 0.5F, -0.5F};
    const MixerChannelInput inputs[]{{source.data(), nullptr, true}};
    std::array<float, 4U> left{};
    std::array<float, 4U> right{};

    mixer.process(inputs, 1U, left.data(), right.data(), left.size());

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

    mixer.process(inputs, 1U, left.data(), right.data(), left.size());

    REQUIRE(std::fabs(left[0] - 0.4F) < 1.0e-5F);
    REQUIRE(std::fabs(right[0] - 0.1F) < 1.0e-5F);
    REQUIRE(std::fabs(left[1] + 0.2F) < 1.0e-5F);
    REQUIRE(std::fabs(right[1] + 0.05F) < 1.0e-5F);
}

TEST_CASE("Stereo mixer implements mute and solo precedence") {
    StereoMixer mixer;
    const std::array<float, 2U> a{0.25F, 0.25F};
    const std::array<float, 2U> b{0.5F, 0.5F};
    const MixerChannelInput inputs[]{{a.data(), nullptr, true}, {b.data(), nullptr, true}};
    std::array<float, 2U> left{};
    std::array<float, 2U> right{};

    mixer.channel(0U).set_muted(true);
    mixer.process(inputs, 2U, left.data(), right.data(), 2U);
    REQUIRE(std::fabs(left[0] - 0.35355339F) < 1.0e-6F);

    mixer.channel(0U).set_muted(false);
    mixer.channel(0U).set_solo(true);
    mixer.process(inputs, 2U, left.data(), right.data(), 2U);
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

    mixer.process(inputs, 2U, left.data(), right.data(), 3U);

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

    mixer.process(inputs, 1U, output.data(), nullptr, output.size());
    REQUIRE(output[0] == 0.0F);
    REQUIRE(output[1] == 0.0F);
    REQUIRE(mixer.channel(0U).peak_level() == 0.0F);
    REQUIRE(mixer.channel(0U).rms_level() == 0.0F);
}

TEST_CASE("Stereo mixer handles empty inputs and rejects channel overflow safely") {
    StereoMixer mixer;
    std::array<float, 2U> left{1.0F, 1.0F};
    std::array<float, 2U> right{1.0F, 1.0F};

    mixer.process(nullptr, 0U, left.data(), right.data(), 2U);
    REQUIRE(left[0] == 0.0F);
    REQUIRE(right[1] == 0.0F);

    std::array<float, 1U> mono{0.25F};
    std::array<MixerChannelInput, 33U> inputs{};
    for (auto& input : inputs) input = {mono.data(), nullptr, true};
    mixer.process(inputs.data(), inputs.size(), left.data(), right.data(), 1U);
    REQUIRE(left[0] < 32.0F);
    REQUIRE(left[0] > 0.0F);
}
