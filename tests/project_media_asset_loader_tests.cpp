#include "projects/project_media_asset_loader.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace {

class ScopedProjectDirectory final {
public:
    ScopedProjectDirectory() {
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
            ("vmsound-project-media-" + std::to_string(stamp));
        std::filesystem::create_directories(path_ / "Media");
    }

    ~ScopedProjectDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    std::filesystem::path path_;
};

void append_tag(std::vector<std::byte>& bytes, const char* tag) {
    for (std::size_t index = 0U; index < 4U; ++index) {
        bytes.push_back(static_cast<std::byte>(
            static_cast<unsigned char>(tag[index])));
    }
}

void append_u16(std::vector<std::byte>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::byte>(value & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
}

void append_u32(std::vector<std::byte>& bytes, std::uint32_t value) {
    for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
    }
}

[[nodiscard]] std::vector<std::byte> make_pcm16_mono_wav(
    const std::array<std::int16_t, 2U>& samples) {
    std::vector<std::byte> data;
    for (const auto sample : samples) {
        append_u16(data, static_cast<std::uint16_t>(sample));
    }

    std::vector<std::byte> body;
    append_tag(body, "WAVE");
    append_tag(body, "fmt ");
    append_u32(body, 16U);
    append_u16(body, 1U);
    append_u16(body, 1U);
    append_u32(body, 48000U);
    append_u32(body, 96000U);
    append_u16(body, 2U);
    append_u16(body, 16U);
    append_tag(body, "data");
    append_u32(body, static_cast<std::uint32_t>(data.size()));
    body.insert(body.end(), data.begin(), data.end());

    std::vector<std::byte> file;
    append_tag(file, "RIFF");
    append_u32(file, static_cast<std::uint32_t>(body.size()));
    file.insert(file.end(), body.begin(), body.end());
    return file;
}

void write_bytes(
    const std::filesystem::path& path,
    const std::vector<std::byte>& bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    REQUIRE(stream.good());
    stream.write(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    REQUIRE(stream.good());
}

[[nodiscard]] vmsound::projects::ProjectDocument make_media_project() {
    using namespace vmsound::projects;
    ProjectDocument document;
    document.id = "media-load-project";
    document.name = "Media Load";
    document.settings.sample_rate = 48000U;
    document.assets.push_back({
        "asset-1", "Media/clip.wav", 48000U, 1U, 2.0 / 48000.0
    });
    document.tracks.push_back({
        "track-1", "Audio", 0.0F, 0.0F, false, false,
        {{"region-1", "asset-1", 0U, 0U, 2U}}
    });
    return document;
}

} // namespace

TEST_CASE("Project media loader decodes referenced WAV assets inside project root") {
    ScopedProjectDirectory directory;
    const auto samples = make_pcm16_mono_wav({0x4000, -0x4000});
    write_bytes(directory.path() / "Media" / "clip.wav", samples);

    const auto document = make_media_project();
    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document);

    REQUIRE(loaded);
    REQUIRE(loaded.value().size() == 1U);
    const auto clip = loaded.value().at("asset-1");
    REQUIRE(clip != nullptr);
    REQUIRE(clip->sample_rate == 48000U);
    REQUIRE(clip->channel_count == 1U);
    REQUIRE(clip->frame_count == 2U);
    REQUIRE(clip->interleaved_samples[0] == 0.5F);
    REQUIRE(clip->interleaved_samples[1] == -0.5F);
}

TEST_CASE("Project media loader skips unused media references") {
    ScopedProjectDirectory directory;
    auto document = make_media_project();
    document.tracks.front().regions.clear();

    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document);
    REQUIRE(loaded);
    REQUIRE(loaded.value().empty());
}

TEST_CASE("Project media loader rejects media paths that escape the project root") {
    ScopedProjectDirectory directory;
    auto document = make_media_project();
    document.assets.front().relative_path = "../outside.wav";

    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project media loader rejects missing referenced files") {
    ScopedProjectDirectory directory;
    const auto document = make_media_project();

    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Io);
}

TEST_CASE("Project media loader enforces decoder resource limits") {
    ScopedProjectDirectory directory;
    const auto samples = make_pcm16_mono_wav({0x4000, -0x4000});
    write_bytes(directory.path() / "Media" / "clip.wav", samples);

    auto document = make_media_project();
    vmsound::audio::WavDecodeOptions options;
    options.max_file_bytes = 16U;

    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document, options);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project media loader shares decoded storage for duplicate asset paths") {
    ScopedProjectDirectory directory;
    const auto samples = make_pcm16_mono_wav({0x4000, -0x4000});
    write_bytes(directory.path() / "Media" / "clip.wav", samples);

    auto document = make_media_project();
    document.assets.push_back({
        "asset-2", "Media/clip.wav", 48000U, 1U, 2.0 / 48000.0
    });
    document.tracks.front().regions.push_back({
        "region-2", "asset-2", 4U, 0U, 2U
    });

    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document, {}, 8U);
    REQUIRE(loaded);
    REQUIRE(loaded.value().size() == 2U);
    REQUIRE(loaded.value().at("asset-1") == loaded.value().at("asset-2"));
}

TEST_CASE("Project media loader validates root and decoder limits") {
    const auto document = make_media_project();
    const auto empty_root = vmsound::projects::ProjectMediaAssetLoader::load(
        {}, document);
    REQUIRE_FALSE(empty_root);
    REQUIRE(empty_root.error().code == vmsound::core::ErrorCode::InvalidArgument);

    ScopedProjectDirectory directory;
    vmsound::audio::WavDecodeOptions invalid_options;
    invalid_options.max_channels = 0U;
    const auto invalid_limit = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document, invalid_options);
    REQUIRE_FALSE(invalid_limit);
    REQUIRE(invalid_limit.error().code == vmsound::core::ErrorCode::InvalidArgument);
}


TEST_CASE("Project media loader rejects symlinks that resolve outside project root") {
    ScopedProjectDirectory directory;
    const auto outside_path = directory.path().parent_path() /
        (directory.path().filename().string() + "-outside.wav");
    const auto samples = make_pcm16_mono_wav({0x4000, -0x4000});
    write_bytes(outside_path, samples);

    std::error_code symlink_error;
    std::filesystem::create_symlink(
        outside_path,
        directory.path() / "Media" / "escape.wav",
        symlink_error);
    if (symlink_error) {
        std::error_code ignored;
        std::filesystem::remove(outside_path, ignored);
        SKIP("Symbolic-link creation is unavailable in this Windows test environment.");
    }

    auto document = make_media_project();
    document.assets.front().relative_path = "Media/escape.wav";
    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document);

    std::error_code ignored;
    std::filesystem::remove(outside_path, ignored);

    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Validation);
}


TEST_CASE("Project media loader rejects decoded duration that disagrees with asset metadata") {
    ScopedProjectDirectory directory;
    const auto samples = make_pcm16_mono_wav({0x4000, -0x4000});
    write_bytes(directory.path() / "Media" / "clip.wav", samples);

    auto document = make_media_project();
    document.assets.front().duration_seconds = 4.0 / 48000.0;

    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Validation);
}


TEST_CASE("Project media loader enforces aggregate decoded memory limit") {
    ScopedProjectDirectory directory;
    const auto samples = make_pcm16_mono_wav({0x4000, -0x4000});
    write_bytes(directory.path() / "Media" / "clip.wav", samples);

    auto document = make_media_project();
    vmsound::audio::WavDecodeOptions per_file_options;
    per_file_options.max_decoded_bytes = 1024U;

    const auto loaded = vmsound::projects::ProjectMediaAssetLoader::load(
        directory.path(), document, per_file_options, 4U);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Validation);
}

