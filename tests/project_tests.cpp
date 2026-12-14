#include "projects/project_codec.hpp"
#include "projects/project_store.hpp"
#include "support/temporary_directory.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <string>
#include <string_view>

namespace {
vmsound::projects::ProjectDocument make_project() {
    using namespace vmsound::projects;
    ProjectDocument document;
    document.id = "vm-project-001";
    document.name = "Foundation Test";
    document.settings.sample_rate = 96000;
    document.settings.tempo_bpm = 128.0;
    document.tracks.push_back({"track-1", "Lead", -3.0F, -0.25F, false, true});
    document.assets.push_back({"asset-1", "Media/audio/lead.wav", 48000, 2, 12.5});
    return document;
}
} // namespace

TEST_CASE("Project codec round-trips a versioned document") {
    const auto original = make_project();
    const auto encoded = vmsound::projects::ProjectCodec::encode(original);
    REQUIRE(encoded);
    const auto decoded = vmsound::projects::ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().schema_version == vmsound::projects::kCurrentProjectSchemaVersion);
    REQUIRE(decoded.value().id == original.id);
    REQUIRE(decoded.value().name == original.name);
    REQUIRE(decoded.value().settings.sample_rate == 96000);
    REQUIRE(decoded.value().tracks.size() == 1);
    REQUIRE(decoded.value().tracks.front().pan == -0.25F);
    REQUIRE(decoded.value().assets.front().relative_path == "Media/audio/lead.wav");
}

TEST_CASE("Project codec rejects unsupported versions and unsafe paths") {
    auto document = make_project();
    document.schema_version = 99;
    const auto wrong_version = vmsound::projects::ProjectCodec::encode(document);
    REQUIRE_FALSE(wrong_version);
    REQUIRE(wrong_version.error().code == vmsound::core::ErrorCode::UnsupportedVersion);
    document = make_project();
    document.assets.front().relative_path = "../outside.wav";
    const auto unsafe_path = vmsound::projects::ProjectCodec::validate(document);
    REQUIRE_FALSE(unsafe_path);
    REQUIRE(unsafe_path.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project codec reports malformed JSON without throwing") {
    const auto decoded = vmsound::projects::ProjectCodec::decode("{not-json");
    REQUIRE_FALSE(decoded);
    REQUIRE(decoded.error().code == vmsound::core::ErrorCode::Parse);
}

TEST_CASE("ProjectStore saves, atomically replaces and loads project data") {
    using namespace vmsound::projects;
    const vmsound::test::TemporaryDirectory directory("vmsound-foundation");
    const auto path = directory.path() / "Session.vmsproj";
    const auto original = make_project();
    REQUIRE(ProjectStore::save(path, original));
    REQUIRE(std::filesystem::exists(path));
    auto replacement = original;
    replacement.name = "Updated Session";
    REQUIRE(ProjectStore::save(path, replacement));
    const auto loaded = ProjectStore::load(path);
    REQUIRE(loaded);
    REQUIRE(loaded.value().name == "Updated Session");
    REQUIRE(loaded.value().tracks.size() == 1);
}

TEST_CASE("ProjectStore rejects missing files") {
    const vmsound::test::TemporaryDirectory directory("vmsound-missing-project");
    const auto missing = vmsound::projects::ProjectStore::load(
        directory.path() / "missing-project.vmsproj");
    REQUIRE_FALSE(missing);
    REQUIRE(missing.error().code == vmsound::core::ErrorCode::Io);
}


TEST_CASE("Project codec round-trips frame-addressed clip regions") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.tracks.front().regions.push_back({
        "region-1", "asset-1", 96000U, 24000U, 48000U,
        -6.0F, 1200U, 2400U
    });
    const auto encoded = ProjectCodec::encode(document);
    REQUIRE(encoded);

    const auto decoded = ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().schema_version == kCurrentProjectSchemaVersion);
    REQUIRE(decoded.value().tracks.front().regions.size() == 1U);
    const auto& region = decoded.value().tracks.front().regions.front();
    REQUIRE(region.id == "region-1");
    REQUIRE(region.asset_id == "asset-1");
    REQUIRE(region.timeline_start_frame == 96000U);
    REQUIRE(region.source_start_frame == 24000U);
    REQUIRE(region.length_frames == 48000U);
    REQUIRE(region.gain_db == -6.0F);
    REQUIRE(region.fade_in_frames == 1200U);
    REQUIRE(region.fade_out_frames == 2400U);
}

TEST_CASE("Project codec migrates schema 1 documents to schema 6 with empty timelines") {
    constexpr std::string_view legacy = R"json({
      "schema_version": 1,
      "project": {"id": "legacy-project", "name": "Legacy Session"},
      "settings": {"sample_rate": 48000, "tempo_bpm": 120.0},
      "tracks": [
        {"id": "track-1", "name": "Audio", "gain_db": 0.0,
         "pan": 0.0, "muted": false, "solo": false}
      ],
      "assets": [
        {"id": "asset-1", "relative_path": "Media/clip.wav",
         "source_sample_rate": 48000, "channels": 1, "duration_seconds": 2.0}
      ]
    })json";

    const auto migrated = vmsound::projects::ProjectCodec::decode(legacy);
    REQUIRE(migrated);
    REQUIRE(migrated.value().schema_version == 6U);
    REQUIRE(migrated.value().tracks.size() == 1U);
    REQUIRE(migrated.value().tracks.front().regions.empty());

    const auto saved_again = vmsound::projects::ProjectCodec::encode(migrated.value());
    REQUIRE(saved_again);
    REQUIRE(saved_again.value().find("\"regions\"") != std::string::npos);
}

TEST_CASE("Project codec migrates schema 2 timelines to schema 6 neutral clip processing") {
    constexpr std::string_view schema_two = R"json({
      "schema_version": 2,
      "project": {"id": "schema-two-project", "name": "Schema Two Session"},
      "settings": {"sample_rate": 48000, "tempo_bpm": 123.0},
      "tracks": [
        {"id": "track-1", "name": "Audio", "gain_db": -3.0,
         "pan": 0.25, "muted": false, "solo": true,
         "regions": [
           {"id": "region-1", "asset_id": "asset-1",
            "timeline_start_frame": 10, "source_start_frame": 2,
            "length_frames": 4}
         ]}
      ],
      "assets": [
        {"id": "asset-1", "relative_path": "Media/clip.wav",
         "source_sample_rate": 48000, "channels": 1,
         "duration_seconds": 0.01}
      ]
    })json";

    const auto migrated = vmsound::projects::ProjectCodec::decode(schema_two);
    REQUIRE(migrated);
    REQUIRE(migrated.value().schema_version == 6U);
    REQUIRE(migrated.value().tracks.size() == 1U);
    REQUIRE(migrated.value().tracks.front().regions.size() == 1U);
    REQUIRE(migrated.value().tracks.front().regions.front().timeline_start_frame == 10U);
    REQUIRE(migrated.value().tracks.front().regions.front().source_start_frame == 2U);
    REQUIRE(migrated.value().tracks.front().regions.front().length_frames == 4U);
    REQUIRE(migrated.value().tracks.front().regions.front().gain_db == 0.0F);
    REQUIRE(migrated.value().tracks.front().regions.front().fade_in_frames == 0U);
    REQUIRE(migrated.value().tracks.front().regions.front().fade_out_frames == 0U);
    REQUIRE(migrated.value().master_mix.gain_db == 0.0F);
    REQUIRE(migrated.value().master_mix.pan == 0.0F);
    REQUIRE_FALSE(migrated.value().master_mix.muted);
}

TEST_CASE("Project codec round-trips and validates schema 6 master mix settings") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.master_mix.gain_db = -4.5F;
    document.master_mix.pan = 0.35F;
    document.master_mix.muted = true;

    const auto encoded = ProjectCodec::encode(document);
    REQUIRE(encoded);
    REQUIRE(encoded.value().find("\\"master\\"") != std::string::npos);

    const auto decoded = ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().schema_version == 6U);
    REQUIRE(std::fabs(decoded.value().master_mix.gain_db + 4.5F) < 1.0e-6F);
    REQUIRE(std::fabs(decoded.value().master_mix.pan - 0.35F) < 1.0e-6F);
    REQUIRE(decoded.value().master_mix.muted);

    document.master_mix.gain_db = 12.01F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
    document.master_mix.gain_db = 0.0F;
    document.master_mix.pan = -1.01F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
}



TEST_CASE("Project codec migrates schema 3 master mix while defaulting new region processing") {
    constexpr std::string_view schema_three = R"json({
      "schema_version": 3,
      "project": {"id": "schema-three-project", "name": "Schema Three Session"},
      "settings": {"sample_rate": 48000, "tempo_bpm": 123.0},
      "master": {"gain_db": -2.0, "pan": 0.1, "muted": false},
      "tracks": [
        {"id": "track-1", "name": "Audio", "gain_db": 0.0,
         "pan": 0.0, "muted": false, "solo": false,
         "regions": [
           {"id": "region-1", "asset_id": "asset-1",
            "timeline_start_frame": 0, "source_start_frame": 0,
            "length_frames": 4}
         ]}
      ],
      "assets": [
        {"id": "asset-1", "relative_path": "Media/clip.wav",
         "source_sample_rate": 48000, "channels": 1,
         "duration_seconds": 0.01}
      ]
    })json";

    const auto migrated = vmsound::projects::ProjectCodec::decode(schema_three);
    REQUIRE(migrated);
    REQUIRE(migrated.value().schema_version == 6U);
    REQUIRE(migrated.value().master_mix.gain_db == -2.0F);
    const auto& region = migrated.value().tracks.front().regions.front();
    REQUIRE(region.gain_db == 0.0F);
    REQUIRE(region.fade_in_frames == 0U);
    REQUIRE(region.fade_out_frames == 0U);
}

TEST_CASE("Project codec rejects invalid clip region references and ranges") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.tracks.front().regions.push_back({
        "region-1", "missing-asset", 0U, 0U, 100U
    });
    const auto missing_asset = ProjectCodec::validate(document);
    REQUIRE_FALSE(missing_asset);
    REQUIRE(missing_asset.error().code == vmsound::core::ErrorCode::Validation);

    document = make_project();
    document.tracks.front().regions.push_back({
        "region-1", "asset-1", kMaximumProjectTimelineFrame, 0U, 1U
    });
    const auto timeline_overflow = ProjectCodec::validate(document);
    REQUIRE_FALSE(timeline_overflow);

    document = make_project();
    document.tracks.front().regions.push_back({
        "region-1", "asset-1", 0U, 580000U, 48000U
    });
    const auto source_overflow = ProjectCodec::validate(document);
    REQUIRE_FALSE(source_overflow);

    document = make_project();
    document.tracks.front().regions.push_back({
        "region-fades", "asset-1", 0U, 0U, 48000U, 0.0F, 30000U, 20000U
    });
    const auto overlapping_fades = ProjectCodec::validate(document);
    REQUIRE_FALSE(overlapping_fades);

    document.tracks.front().regions.front().fade_in_frames = 1200U;
    document.tracks.front().regions.front().fade_out_frames = 1200U;
    REQUIRE(ProjectCodec::validate(document));

    document.tracks.front().regions.front().gain_db = 12.01F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
}


TEST_CASE("Project codec rejects track gain outside the actual mixer range") {
    using namespace vmsound::projects;
    auto document = make_project();

    document.tracks.front().gain_db = -90.0F;
    REQUIRE(ProjectCodec::validate(document));

    document.tracks.front().gain_db = 12.0F;
    REQUIRE(ProjectCodec::validate(document));

    document.tracks.front().gain_db = -90.01F;
    REQUIRE_FALSE(ProjectCodec::validate(document));

    document.tracks.front().gain_db = 12.01F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
}


TEST_CASE("Project codec persists all eight parametric EQ bands per track") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.tracks.front().equalizer_bands[0] = {true, 80.0F, 4.5F, 0.72F};
    document.tracks.front().equalizer_bands[3] = {true, 2400.0F, -7.0F, 1.8F};
    document.tracks.front().equalizer_bands[7] = {false, 16000.0F, 0.0F, 0.70710678F};

    const auto encoded = ProjectCodec::encode(document);
    REQUIRE(encoded);
    const auto decoded = ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().schema_version == 6U);

    const auto& bands = decoded.value().tracks.front().equalizer_bands;
    REQUIRE(bands.size() == 8U);
    REQUIRE(bands[0].enabled);
    REQUIRE(bands[0].frequency_hz == 80.0F);
    REQUIRE(bands[0].gain_db == 4.5F);
    REQUIRE(bands[0].q == 0.72F);
    REQUIRE(bands[3].enabled);
    REQUIRE(bands[3].frequency_hz == 2400.0F);
    REQUIRE(bands[3].gain_db == -7.0F);
    REQUIRE(bands[3].q == 1.8F);
    REQUIRE_FALSE(bands[7].enabled);
    REQUIRE(bands[7].frequency_hz == 16000.0F);
}

TEST_CASE("Project codec migrates schema 4 with neutral disabled EQ bands") {
    constexpr std::string_view schema_four = R"json({
      "schema_version": 4,
      "project": {"id": "schema-four-project", "name": "Schema Four"},
      "settings": {"sample_rate": 48000, "tempo_bpm": 120.0},
      "master": {"gain_db": 0.0, "pan": 0.0, "muted": false},
      "tracks": [
        {"id": "track-1", "name": "Audio", "gain_db": 0.0,
         "pan": 0.0, "muted": false, "solo": false, "regions": []}
      ],
      "assets": []
    })json";

    const auto migrated = vmsound::projects::ProjectCodec::decode(schema_four);
    REQUIRE(migrated);
    REQUIRE(migrated.value().schema_version == 6U);
    const auto& bands = migrated.value().tracks.front().equalizer_bands;
    REQUIRE(bands.size() == 8U);
    for (const auto& band : bands) {
        REQUIRE_FALSE(band.enabled);
        REQUIRE(band.gain_db == 0.0F);
        REQUIRE(band.frequency_hz == 1000.0F);
    }
}

TEST_CASE("Project codec rejects EQ bands outside the project Nyquist and parameter limits") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.settings.sample_rate = 8000U;
    document.tracks.front().equalizer_bands[0] = {true, 3601.0F, 0.0F, 1.0F};
    REQUIRE_FALSE(ProjectCodec::validate(document));

    document.settings.sample_rate = 48000U;
    document.tracks.front().equalizer_bands[0] = {true, 1000.0F, 24.1F, 1.0F};
    REQUIRE_FALSE(ProjectCodec::validate(document));

    document.tracks.front().equalizer_bands[0] = {true, 1000.0F, 0.0F, 18.1F};
    REQUIRE_FALSE(ProjectCodec::validate(document));
}


TEST_CASE("Project codec persists all compressor settings per track in schema 6") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.tracks.front().compressor = {
        true, -24.0F, 6.0F, 2.5F, 175.0F, 8.0F, 3.0F
    };

    const auto encoded = ProjectCodec::encode(document);
    REQUIRE(encoded);
    const auto decoded = ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().schema_version == 6U);
    const auto& compressor = decoded.value().tracks.front().compressor;
    REQUIRE(compressor.enabled);
    REQUIRE(compressor.threshold_db == -24.0F);
    REQUIRE(compressor.ratio == 6.0F);
    REQUIRE(compressor.attack_ms == 2.5F);
    REQUIRE(compressor.release_ms == 175.0F);
    REQUIRE(compressor.knee_db == 8.0F);
    REQUIRE(compressor.makeup_gain_db == 3.0F);
}

TEST_CASE("Project codec migrates schema 5 with a neutral disabled compressor") {
    constexpr std::string_view schema_five = R"json({
      "schema_version": 5,
      "project": {"id": "schema-five-project", "name": "Schema Five"},
      "settings": {"sample_rate": 48000, "tempo_bpm": 120.0},
      "master": {"gain_db": 0.0, "pan": 0.0, "muted": false},
      "tracks": [
        {"id": "track-1", "name": "Audio", "gain_db": 0.0,
         "pan": 0.0, "muted": false, "solo": false, "regions": [],
         "eq_bands": [
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678},
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678},
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678},
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678},
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678},
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678},
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678},
           {"enabled": false, "frequency_hz": 1000.0, "gain_db": 0.0, "q": 0.70710678}
         ]}
      ],
      "assets": []
    })json";

    const auto migrated = vmsound::projects::ProjectCodec::decode(schema_five);
    REQUIRE(migrated);
    REQUIRE(migrated.value().schema_version == 6U);
    const auto& compressor = migrated.value().tracks.front().compressor;
    REQUIRE_FALSE(compressor.enabled);
    REQUIRE(compressor.threshold_db == -18.0F);
    REQUIRE(compressor.ratio == 4.0F);
    REQUIRE(compressor.attack_ms == 10.0F);
    REQUIRE(compressor.release_ms == 100.0F);
    REQUIRE(compressor.knee_db == 6.0F);
    REQUIRE(compressor.makeup_gain_db == 0.0F);
}

TEST_CASE("Project codec rejects compressor settings outside supported limits") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.tracks.front().compressor.threshold_db = -60.1F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
    document.tracks.front().compressor = {};
    document.tracks.front().compressor.ratio = 20.1F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
    document.tracks.front().compressor = {};
    document.tracks.front().compressor.attack_ms = 0.09F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
    document.tracks.front().compressor = {};
    document.tracks.front().compressor.release_ms = 1001.0F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
    document.tracks.front().compressor = {};
    document.tracks.front().compressor.knee_db = 24.1F;
    REQUIRE_FALSE(ProjectCodec::validate(document));
    document.tracks.front().compressor = {};
    document.tracks.front().compressor.makeup_gain_db =
        std::numeric_limits<float>::quiet_NaN();
    REQUIRE_FALSE(ProjectCodec::validate(document));
}
