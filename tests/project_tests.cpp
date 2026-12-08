#include "projects/project_codec.hpp"
#include "projects/project_store.hpp"
#include <catch2/catch_test_macros.hpp>
#include <chrono>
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
std::filesystem::path make_test_directory() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() / ("vmsound-foundation-" + std::to_string(stamp));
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
    const auto directory = make_test_directory();
    const auto path = directory / "Session.vmsproj";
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
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}

TEST_CASE("ProjectStore rejects missing files") {
    const auto missing = vmsound::projects::ProjectStore::load(
        std::filesystem::temp_directory_path() / "vmsound-no-such-project.vmsproj");
    REQUIRE_FALSE(missing);
    REQUIRE(missing.error().code == vmsound::core::ErrorCode::Io);
}


TEST_CASE("Project codec round-trips frame-addressed clip regions") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.tracks.front().regions.push_back({
        "region-1", "asset-1", 96000U, 24000U, 48000U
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
}

TEST_CASE("Project codec migrates schema 1 documents to empty schema 2 timelines") {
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
    REQUIRE(migrated.value().schema_version == 2U);
    REQUIRE(migrated.value().tracks.size() == 1U);
    REQUIRE(migrated.value().tracks.front().regions.empty());

    const auto saved_again = vmsound::projects::ProjectCodec::encode(migrated.value());
    REQUIRE(saved_again);
    REQUIRE(saved_again.value().find("\"regions\"") != std::string::npos);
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
