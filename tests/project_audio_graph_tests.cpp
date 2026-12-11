#include "projects/project_audio_graph_factory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace vmsound;

namespace {

[[nodiscard]] projects::ProjectDocument make_project_document() {
    projects::ProjectDocument document;
    document.id = "runtime-project";
    document.name = "Runtime Integration";
    document.settings.sample_rate = 48000U;
    document.settings.tempo_bpm = 120.0;
    document.assets.push_back({
        "asset-main", "Media/main.wav", 48000U, 1U, 4.0 / 48000.0
    });
    document.tracks.push_back({
        "track-main", "Main", -6.0205999F, 0.0F, false, false,
        {
            {"region-a", "asset-main", 0U, 0U, 2U},
            {"region-b", "asset-main", 4U, 2U, 2U}
        }
    });
    return document;
}

[[nodiscard]] std::shared_ptr<const audio::DecodedAudioClip> make_clip() {
    return std::make_shared<const audio::DecodedAudioClip>(
        audio::DecodedAudioClip{
            48000U, 1U, 4U, {0.5F, -0.5F, 0.25F, -0.25F}
        });
}

} // namespace

TEST_CASE("Project audio graph factory builds timeline tracks from decoded assets") {
    const auto document = make_project_document();
    const auto clip = make_clip();
    projects::DecodedAudioAssetMap assets{{"asset-main", clip}};

    auto built = projects::ProjectAudioGraphFactory::build(document, assets);
    REQUIRE(built);
    REQUIRE(built.value().processor != nullptr);
    REQUIRE(built.value().processor->track_count() == 1U);
    REQUIRE(built.value().tracks.size() == 1U);
    REQUIRE(built.value().tracks.front().id == "track-main");
    REQUIRE(built.value().tracks.front().name == "Main");
    REQUIRE(built.value().tracks.front().timeline != nullptr);
    REQUIRE(built.value().tracks.front().timeline->region_count() == 2U);
    REQUIRE_FALSE(built.value().processor->is_prepared());

    const auto& channel = built.value().processor->track_channel(0U);
    REQUIRE(std::fabs(channel.gain_db() + 6.0206F) < 1.0e-3F);
    REQUIRE(channel.pan() == 0.0F);
    REQUIRE_FALSE(channel.muted());
    REQUIRE_FALSE(channel.solo());

    REQUIRE(built.value().processor->prepare(
        audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U}));
    REQUIRE(built.value().tracks.front().timeline->play());

    std::array<float, 6U> left{};
    std::array<float, 6U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    built.value().processor->process({
        nullptr, outputs.data(), 0U, 2U, 6U, 48000.0});

    const std::array<float, 6U> expected{
        0.5F * 0.5F, -0.5F * 0.5F, 0.0F, 0.0F, 0.25F * 0.5F, -0.25F * 0.5F
    };
    for (std::size_t frame = 0U; frame < expected.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - expected[frame]) < 1.0e-5F);
        REQUIRE(std::fabs(right[frame] - expected[frame]) < 1.0e-5F);
    }
}

TEST_CASE("Project audio graph factory restores master bus controls") {
    auto document = make_project_document();
    document.tracks.front().regions.clear();
    document.master_mix.gain_db = -3.5F;
    document.master_mix.pan = 0.4F;
    document.master_mix.muted = true;

    const auto built = projects::ProjectAudioGraphFactory::build(document, {});
    REQUIRE(built);
    REQUIRE(built.value().processor != nullptr);
    REQUIRE(built.value().master_mixer != nullptr);
    REQUIRE(std::fabs(built.value().master_mixer->gain_db() + 3.5F) < 1.0e-3F);
    REQUIRE(std::fabs(built.value().master_mixer->pan() - 0.4F) < 1.0e-6F);
    REQUIRE(built.value().master_mixer->muted());

    built.value().master_mixer->set_muted(false);
    REQUIRE_FALSE(built.value().processor->master_channel().muted());
}

TEST_CASE("Project audio graph factory rejects missing decoded media") {
    const auto document = make_project_document();
    const projects::DecodedAudioAssetMap assets{};

    const auto built = projects::ProjectAudioGraphFactory::build(document, assets);
    REQUIRE_FALSE(built);
    REQUIRE(built.error().code == core::ErrorCode::Io);
}

TEST_CASE("Project audio graph factory rejects mismatched decoded asset metadata") {
    const auto document = make_project_document();
    auto wrong_rate = std::make_shared<const audio::DecodedAudioClip>(
        audio::DecodedAudioClip{44100U, 1U, 4U, {0.5F, -0.5F, 0.25F, -0.25F}});
    projects::DecodedAudioAssetMap assets{{"asset-main", wrong_rate}};

    const auto built = projects::ProjectAudioGraphFactory::build(document, assets);
    REQUIRE_FALSE(built);
    REQUIRE(built.error().code == core::ErrorCode::Validation);
}

TEST_CASE("Project audio graph factory explicitly rejects more than 32 runtime tracks") {
    auto document = make_project_document();
    document.tracks.front().regions.clear();
    for (std::size_t index = 1U; index <= 33U; ++index) {
        document.tracks.push_back({
            "track-" + std::to_string(index),
            "Track " + std::to_string(index),
            0.0F, 0.0F, false, false, {}
        });
    }

    const auto built = projects::ProjectAudioGraphFactory::build(document, {});
    REQUIRE_FALSE(built);
    REQUIRE(built.error().code == core::ErrorCode::Validation);
}

TEST_CASE("Project audio graph factory constructs empty timeline tracks without decoding unused assets") {
    auto document = make_project_document();
    document.tracks.front().regions.clear();

    const auto built = projects::ProjectAudioGraphFactory::build(document, {});
    REQUIRE(built);
    REQUIRE(built.value().processor->track_count() == 1U);
    REQUIRE(built.value().tracks.front().timeline->region_count() == 0U);
    REQUIRE(built.value().processor->prepare(
        audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U}));
}


TEST_CASE("Project audio graph factory restores track mute and solo controls") {
    auto document = make_project_document();
    document.tracks.front().regions.clear();
    document.tracks.front().muted = true;
    document.tracks.front().solo = true;
    document.tracks.front().pan = -0.75F;

    const auto built = projects::ProjectAudioGraphFactory::build(document, {});
    REQUIRE(built);
    const auto& channel = built.value().processor->track_channel(0U);
    REQUIRE(channel.muted());
    REQUIRE(channel.solo());
    REQUIRE(std::fabs(channel.pan() + 0.75F) < 1.0e-6F);
    REQUIRE(std::fabs(channel.gain_db() + 6.0206F) < 1.0e-3F);
}
