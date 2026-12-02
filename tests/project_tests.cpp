#include "projects/project_codec.hpp"
#include "projects/project_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <string>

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
    return std::filesystem::temp_directory_path() /
        ("vmsound-foundation-" + std::to_string(stamp));
}

} // namespace

TEST_CASE("Project codec round-trips a versioned project document") {
    const auto original = make_project();
    const auto encoded = vmsound::projects::ProjectCodec::encode(original);
    REQUIRE(encoded);

    const auto decoded = vmsound::projects::ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().schema_version == 1);
    REQUIRE(decoded.value().id == original.id);
    REQUIRE(decoded.value().name == original.name);
    REQUIRE(decoded.value().settings.sample_rate == 96000);
    REQUIRE(decoded.value().tracks.size() == 1);
    REQUIRE(decoded.value().tracks.front().pan == -0.25F);
    REQUIRE(decoded.value().assets.front().relative_path == "Media/audio/lead.wav");
}

TEST_CASE("Project codec rejects unsupported versions and unsafe media paths") {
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

TEST_CASE("Project codec reports malformed JSON rather than throwing") {
    const auto decoded = vmsound::projects::ProjectCodec::decode("{not-json");
    REQUIRE_FALSE(decoded);
    REQUIRE(decoded.error().code == vmsound::core::ErrorCode::Parse);
}

TEST_CASE("ProjectStore saves and loads an equivalent document") {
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
        std::filesystem::temp_directory_path() / "vmsound-no-such-project.vmsproj"
    );
    REQUIRE_FALSE(missing);
    REQUIRE(missing.error().code == vmsound::core::ErrorCode::Io);
}
