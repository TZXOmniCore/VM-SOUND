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

    constexpr float centre_pan_gain = 0.7071067811865475F;
    const std::array<float, 6U> expected{
        0.5F * 0.5F * centre_pan_gain,
        -0.5F * 0.5F * centre_pan_gain,
        0.0F, 0.0F,
        0.25F * 0.5F * centre_pan_gain,
        -0.25F * 0.5F * centre_pan_gain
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


TEST_CASE("Project audio graph factory applies persisted EQ before the track mixer") {
    const auto sample_rate = 48000U;
    const auto frame_count = static_cast<std::size_t>(sample_rate);
    auto document = make_project_document();
    document.assets.front().duration_seconds = 1.0;
    document.tracks.front().gain_db = 0.0F;
    document.tracks.front().regions = {
        {"region-eq", "asset-main", 0U, 0U, frame_count}
    };
    document.tracks.front().equalizer_bands[0] = {true, 1000.0F, 12.0F, 1.0F};

    std::vector<float> source(frame_count);
    for (std::size_t frame = 0U; frame < frame_count; ++frame) {
        const double phase = 2.0 * 3.14159265358979323846 *
            1000.0 * static_cast<double>(frame) / static_cast<double>(sample_rate);
        source[frame] = static_cast<float>(0.1 * std::sin(phase));
    }
    const auto source_rms = [&source]() {
        double energy = 0.0;
        for (std::size_t frame = 2048U; frame < source.size(); ++frame) {
            const double sample = source[frame];
            energy += sample * sample;
        }
        return std::sqrt(energy / static_cast<double>(source.size() - 2048U));
    }();

    auto clip = std::make_shared<const audio::DecodedAudioClip>(
        audio::DecodedAudioClip{
            sample_rate, 1U, frame_count, std::move(source)
        });
    projects::DecodedAudioAssetMap assets{{"asset-main", clip}};

    auto built = projects::ProjectAudioGraphFactory::build(document, assets);
    REQUIRE(built);
    REQUIRE(built.value().tracks.front().equalizer != nullptr);

    const auto restored = built.value().tracks.front().equalizer->band(0U);
    REQUIRE(restored.has_value());
    REQUIRE(restored->enabled);
    REQUIRE(restored->frequency_hz == 1000.0F);
    REQUIRE(restored->gain_db == 12.0F);

    REQUIRE(built.value().processor->prepare(
        audio::AudioDeviceConfig{48000.0, 256U, 0U, 2U}));
    REQUIRE(built.value().tracks.front().timeline->play());

    std::vector<float> left(frame_count, 0.0F);
    std::vector<float> right(frame_count, 0.0F);
    std::array<float*, 2U> outputs{left.data(), right.data()};
    built.value().processor->process({
        nullptr, outputs.data(), 0U, 2U,
        static_cast<std::uint32_t>(frame_count), 48000.0
    });

    double output_energy = 0.0;
    for (std::size_t frame = 2048U; frame < left.size(); ++frame) {
        const double sample = left[frame];
        output_energy += sample * sample;
    }
    const double output_rms =
        std::sqrt(output_energy / static_cast<double>(left.size() - 2048U));
    REQUIRE(std::fabs(
        output_rms / source_rms - (3.981 * 0.7071067811865475)) < 0.2);
}


TEST_CASE("Project audio graph routes track signal through the stereo compressor") {
    const auto sample_rate = 48000U;
    const auto frame_count = static_cast<std::size_t>(12000U);
    auto document = make_project_document();
    document.assets.front().duration_seconds =
        static_cast<double>(frame_count) / static_cast<double>(sample_rate);
    document.tracks.front().gain_db = 0.0F;
    document.tracks.front().regions = {
        {"region-compressor", "asset-main", 0U, 0U, frame_count}
    };

    std::vector<float> source(frame_count,0.8F);
    auto clip = std::make_shared<const audio::DecodedAudioClip>(
        audio::DecodedAudioClip{
            sample_rate, 1U, frame_count, std::move(source)
        });
    projects::DecodedAudioAssetMap assets{{"asset-main",clip}};
    auto built = projects::ProjectAudioGraphFactory::build(document,assets);
    REQUIRE(built);
    REQUIRE(built.value().tracks.front().compressor != nullptr);

    audio::CompressorSettings settings;
    settings.enabled = true;
    settings.threshold_db = -18.0F;
    settings.ratio = 4.0F;
    settings.attack_ms = 0.1F;
    settings.release_ms = 100.0F;
    settings.knee_db = 0.0F;
    REQUIRE(built.value().tracks.front().compressor->set_settings(settings));

    REQUIRE(built.value().processor->prepare(
        audio::AudioDeviceConfig{48000.0,256U,0U,2U}));
    REQUIRE(built.value().tracks.front().timeline->play());

    std::vector<float> left(frame_count,0.0F);
    std::vector<float> right(frame_count,0.0F);
    std::array<float*,2U> outputs{left.data(),right.data()};
    built.value().processor->process({
        nullptr,outputs.data(),0U,2U,static_cast<std::uint32_t>(frame_count),48000.0
    });

    double mean=0.0;
    for(std::size_t frame=2048U;frame<left.size();++frame) {
        mean+=std::fabs(static_cast<double>(left[frame]));
    }
    mean/=static_cast<double>(left.size()-2048U);
    REQUIRE(std::fabs(mean-(0.200F * 0.7071067811865475F))<0.015F);
}


TEST_CASE("Project audio graph factory restores per-track compressor settings") {
    auto document = make_project_document();
    document.tracks.front().regions.clear();
    document.tracks.front().compressor = {
        true, -30.0F, 8.0F, 1.5F, 250.0F, 4.0F, 2.0F
    };
    const auto built = projects::ProjectAudioGraphFactory::build(document,{});
    REQUIRE(built);
    REQUIRE(built.value().tracks.front().compressor != nullptr);

    const auto settings = built.value().tracks.front().compressor->settings();
    REQUIRE(settings.enabled);
    REQUIRE(settings.threshold_db == -30.0F);
    REQUIRE(settings.ratio == 8.0F);
    REQUIRE(settings.attack_ms == 1.5F);
    REQUIRE(settings.release_ms == 250.0F);
    REQUIRE(settings.knee_db == 4.0F);
    REQUIRE(settings.makeup_gain_db == 2.0F);
}
