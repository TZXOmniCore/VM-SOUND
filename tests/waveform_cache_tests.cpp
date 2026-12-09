#include "audio/waveform_cache.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <stop_token>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#else
#include <stdlib.h>
#endif

namespace {

class TemporaryCacheProject final {
public:
    TemporaryCacheProject() {
#ifdef _WIN32
        std::array<wchar_t, MAX_PATH + 1U> directory{};
        const auto length = GetTempPathW(
            static_cast<DWORD>(directory.size()), directory.data());
        if (length == 0U || length >= directory.size()) {
            throw std::runtime_error("Unable to resolve Windows temp directory.");
        }
        std::array<wchar_t, MAX_PATH + 1U> marker{};
        if (GetTempFileNameW(directory.data(), L"vmw", 0U, marker.data()) == 0U) {
            throw std::runtime_error("Unable to reserve a unique temp path.");
        }
        root_ = std::filesystem::path(marker.data());
        root_ += L".dir";
        if (CreateDirectoryW(root_.c_str(), nullptr) == 0) {
            (void)DeleteFileW(marker.data());
            throw std::runtime_error("Unable to create private cache test directory.");
        }
        (void)DeleteFileW(marker.data());
#else
        auto pattern = (std::filesystem::temp_directory_path() /
            "vmsound-waveform-cache-XXXXXX").string();
        std::vector<char> writable(pattern.begin(), pattern.end());
        writable.push_back('\0');
        const auto* created = ::mkdtemp(writable.data());
        if (created == nullptr) {
            throw std::runtime_error("Unable to create private cache test directory.");
        }
        root_ = std::filesystem::path(created);
#endif
    }

    ~TemporaryCacheProject() {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    [[nodiscard]] const std::filesystem::path& root() const noexcept {
        return root_;
    }

    [[nodiscard]] std::filesystem::path cache_directory() const {
        return root_ / ".vmsound" / "cache" / "waveforms";
    }

private:
    std::filesystem::path root_;
};

[[nodiscard]] vmsound::audio::DecodedAudioClip make_clip(
    std::array<float, 10U> samples = {
        0.1F, -0.8F, 0.7F, 0.2F, -0.4F,
        0.9F, 0.3F, -0.1F, -0.6F, 0.5F}) {
    return {48000U, 2U, 5U,
        std::vector<float>(samples.begin(), samples.end())};
}

[[nodiscard]] std::size_t cache_file_count(
    const std::filesystem::path& directory) {
    if (!std::filesystem::exists(directory)) return 0U;
    std::size_t count = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() == ".vmwf") ++count;
    }
    return count;
}

} // namespace

TEST_CASE("Waveform cache round-trips validated per-channel peak pyramids") {
    TemporaryCacheProject project;
    const auto clip = make_clip();
    constexpr vmsound::audio::WaveformBuildOptions options{2U, 8U, 1024U};
    constexpr vmsound::audio::WaveformCacheLimits limits{4096U, 8192U};

    const auto waveform = vmsound::audio::build_waveform_pyramid(clip, options);
    REQUIRE(waveform);
    REQUIRE(vmsound::audio::WaveformCacheStore::store(
        project.root(), "asset-main", clip, waveform.value(), options, limits));

    const auto loaded = vmsound::audio::WaveformCacheStore::load(
        project.root(), "asset-main", clip, options, limits);
    REQUIRE(loaded);
    REQUIRE(loaded.value().has_value());
    REQUIRE(loaded.value()->sample_rate == waveform.value().sample_rate);
    REQUIRE(loaded.value()->channel_count == waveform.value().channel_count);
    REQUIRE(loaded.value()->frame_count == waveform.value().frame_count);
    REQUIRE(loaded.value()->levels.size() == waveform.value().levels.size());
    for (std::size_t level = 0U; level < waveform.value().levels.size(); ++level) {
        REQUIRE(loaded.value()->levels[level].frames_per_peak ==
            waveform.value().levels[level].frames_per_peak);
        REQUIRE(loaded.value()->levels[level].peak_count ==
            waveform.value().levels[level].peak_count);
        REQUIRE(loaded.value()->levels[level].peaks.size() ==
            waveform.value().levels[level].peaks.size());
        for (std::size_t peak = 0U;
             peak < waveform.value().levels[level].peaks.size(); ++peak) {
            REQUIRE(loaded.value()->levels[level].peaks[peak].minimum ==
                waveform.value().levels[level].peaks[peak].minimum);
            REQUIRE(loaded.value()->levels[level].peaks[peak].maximum ==
                waveform.value().levels[level].peaks[peak].maximum);
        }
    }
    REQUIRE(cache_file_count(project.cache_directory()) == 1U);
}

TEST_CASE("Waveform cache key changes when source PCM or analysis options change") {
    TemporaryCacheProject project;
    const auto original = make_clip();
    auto changed = make_clip();
    changed.interleaved_samples[0] = 0.25F;
    constexpr vmsound::audio::WaveformBuildOptions options{2U, 8U, 1024U};
    constexpr vmsound::audio::WaveformCacheLimits limits{4096U, 8192U};

    const auto waveform = vmsound::audio::build_waveform_pyramid(original, options);
    REQUIRE(waveform);
    REQUIRE(vmsound::audio::WaveformCacheStore::store(
        project.root(), "asset-main", original, waveform.value(), options, limits));

    const auto changed_source = vmsound::audio::WaveformCacheStore::load(
        project.root(), "asset-main", changed, options, limits);
    REQUIRE(changed_source);
    REQUIRE_FALSE(changed_source.value().has_value());

    const auto changed_options = vmsound::audio::WaveformCacheStore::load(
        project.root(), "asset-main", original,
        vmsound::audio::WaveformBuildOptions{1U, 8U, 1024U}, limits);
    REQUIRE(changed_options);
    REQUIRE_FALSE(changed_options.value().has_value());
}

TEST_CASE("Waveform cache rejects and removes entries with a damaged checksum") {
    TemporaryCacheProject project;
    const auto clip = make_clip();
    constexpr vmsound::audio::WaveformBuildOptions options{2U, 8U, 1024U};
    constexpr vmsound::audio::WaveformCacheLimits limits{4096U, 8192U};
    const auto waveform = vmsound::audio::build_waveform_pyramid(clip, options);
    REQUIRE(waveform);
    REQUIRE(vmsound::audio::WaveformCacheStore::store(
        project.root(), "asset-main", clip, waveform.value(), options, limits));

    std::filesystem::path cache_file;
    for (const auto& entry : std::filesystem::directory_iterator(
             project.cache_directory())) {
        if (entry.path().extension() == ".vmwf") cache_file = entry.path();
    }
    REQUIRE_FALSE(cache_file.empty());

    std::fstream stream(cache_file, std::ios::binary | std::ios::in | std::ios::out);
    REQUIRE(stream.good());
    stream.seekg(20, std::ios::beg);
    char byte = 0;
    stream.read(&byte, 1);
    REQUIRE(stream.good());
    byte = static_cast<char>(byte ^ 0x40);
    stream.seekp(20, std::ios::beg);
    stream.write(&byte, 1);
    stream.flush();
    REQUIRE(stream.good());
    stream.close();

    const auto loaded = vmsound::audio::WaveformCacheStore::load(
        project.root(), "asset-main", clip, options, limits);
    REQUIRE(loaded);
    REQUIRE_FALSE(loaded.value().has_value());
    REQUIRE_FALSE(std::filesystem::exists(cache_file));
}

TEST_CASE("Waveform cache prunes oldest entries to enforce the project disk budget") {
    TemporaryCacheProject project;
    const auto first_clip = make_clip();
    auto second_clip = make_clip();
    second_clip.interleaved_samples[0] = 0.33F;
    constexpr vmsound::audio::WaveformBuildOptions options{2U, 8U, 1024U};
    vmsound::audio::WaveformCacheLimits limits{4096U, 8192U};

    const auto first_waveform = vmsound::audio::build_waveform_pyramid(first_clip, options);
    const auto second_waveform = vmsound::audio::build_waveform_pyramid(second_clip, options);
    REQUIRE(first_waveform);
    REQUIRE(second_waveform);
    REQUIRE(vmsound::audio::WaveformCacheStore::store(
        project.root(), "asset-one", first_clip, first_waveform.value(), options, limits));

    std::uintmax_t first_size = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(
             project.cache_directory())) {
        if (entry.path().extension() == ".vmwf") first_size = entry.file_size();
    }
    REQUIRE(first_size > 0U);
    limits.max_total_cache_bytes = static_cast<std::size_t>(first_size);

    REQUIRE(vmsound::audio::WaveformCacheStore::store(
        project.root(), "asset-two", second_clip, second_waveform.value(), options, limits));
    REQUIRE(cache_file_count(project.cache_directory()) == 1U);

    const auto second_loaded = vmsound::audio::WaveformCacheStore::load(
        project.root(), "asset-two", second_clip, options, limits);
    REQUIRE(second_loaded);
    REQUIRE(second_loaded.value().has_value());
}


TEST_CASE("Waveform cache load and store honor cancellation before filesystem work") {
    TemporaryCacheProject project;
    const auto clip = make_clip();
    constexpr vmsound::audio::WaveformBuildOptions options{2U, 8U, 1024U};
    constexpr vmsound::audio::WaveformCacheLimits limits{4096U, 8192U};
    const auto waveform = vmsound::audio::build_waveform_pyramid(clip, options);
    REQUIRE(waveform);

    std::stop_source cancellation;
    cancellation.request_stop();
    const auto loaded = vmsound::audio::WaveformCacheStore::load(
        project.root(), "asset-cancel", clip, options, limits,
        cancellation.get_token());
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::InvalidState);

    const auto stored = vmsound::audio::WaveformCacheStore::store(
        project.root(), "asset-cancel", clip, waveform.value(), options, limits,
        cancellation.get_token());
    REQUIRE_FALSE(stored);
    REQUIRE(stored.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE_FALSE(std::filesystem::exists(project.root() / ".vmsound"));
}
