#include "audio/waveform_analysis_service.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <Windows.h>
#else
#include <stdlib.h>
#endif

using namespace vmsound::audio;

TEST_CASE("Waveform service processes asynchronously and applies backpressure") {
    WaveformAnalysisService service(1U);
    auto clip = std::make_shared<const DecodedAudioClip>(
        DecodedAudioClip{48000U, 1U, 8U,
            {0.0F, 0.1F, -0.2F, 0.3F, -0.4F, 0.5F, -0.6F, 0.7F}});

    const auto submitted = service.submit(clip, {2U, 8U, 1024U});
    REQUIRE(submitted);
    REQUIRE(service.outstanding_job_count() == 1U);

    // Results retain their outstanding slot until the consumer takes them.
    const auto blocked = service.submit(clip);
    REQUIRE_FALSE(blocked);

    const auto completion = service.wait_take_completed(
        std::chrono::seconds(5));
    REQUIRE(completion.has_value());
    REQUIRE(completion->id == submitted.value());
    REQUIRE(completion->asset_id.empty());
    REQUIRE(completion->project_generation == 0U);
    REQUIRE(completion->state == WaveformAnalysisJobState::Completed);
    REQUIRE(completion->waveform.has_value());
    REQUIRE(completion->waveform->levels.size() == 3U);
    REQUIRE_FALSE(completion->error.has_value());
    REQUIRE(service.outstanding_job_count() == 0U);

    const auto accepted_after_consumption = service.submit(clip);
    REQUIRE(accepted_after_consumption);
}

TEST_CASE("Waveform service cancellation produces a terminal cancelled result") {
    WaveformAnalysisService service(2U);
    std::vector<float> samples(4U * 1024U * 1024U, 0.125F);
    auto large_clip = std::make_shared<const DecodedAudioClip>(
        DecodedAudioClip{48000U, 1U, samples.size(), std::move(samples)});

    const auto first = service.submit(large_clip, {1U, 24U, 16U * 1024U * 1024U});
    REQUIRE(first);
    REQUIRE(service.cancel(first.value()));

    const auto completion = service.wait_take_completed(
        std::chrono::seconds(10));
    REQUIRE(completion.has_value());
    REQUIRE(completion->id == first.value());
    REQUIRE(completion->state == WaveformAnalysisJobState::Cancelled);
    REQUIRE_FALSE(completion->waveform.has_value());
    REQUIRE_FALSE(completion->error.has_value());
}

TEST_CASE("Waveform analysis observes an already requested cancellation token") {
    const DecodedAudioClip clip{48000U, 1U, 4U, {0.1F, 0.2F, 0.3F, 0.4F}};
    std::stop_source cancellation;
    cancellation.request_stop();

    const auto result = build_waveform_pyramid(
        clip, WaveformBuildOptions{}, cancellation.get_token());
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == core::ErrorCode::InvalidState);
}


TEST_CASE("Waveform service preserves successful analysis when persistent cache I/O fails") {
    std::filesystem::path private_root;
#ifdef _WIN32
    std::array<wchar_t, MAX_PATH + 1U> temp_directory{};
    const auto directory_length = GetTempPathW(
        static_cast<DWORD>(temp_directory.size()), temp_directory.data());
    REQUIRE(directory_length > 0U);
    REQUIRE(directory_length < temp_directory.size());
    std::array<wchar_t, MAX_PATH + 1U> marker{};
    REQUIRE(GetTempFileNameW(temp_directory.data(), L"vwc", 0U, marker.data()) != 0U);
    private_root = std::filesystem::path(marker.data());
    private_root += L".dir";
    REQUIRE(CreateDirectoryW(private_root.c_str(), nullptr) != 0);
    REQUIRE(DeleteFileW(marker.data()) != 0);
#else
    auto pattern = (std::filesystem::temp_directory_path() /
        "vmsound-cache-blocker-XXXXXX").string();
    std::vector<char> writable_pattern(pattern.begin(), pattern.end());
    writable_pattern.push_back('\\0');
    const auto* created = ::mkdtemp(writable_pattern.data());
    REQUIRE(created != nullptr);
    private_root = std::filesystem::path(created);
#endif
    const auto cache_root = private_root / "not-a-directory";
    {
        std::ofstream blocker(cache_root, std::ios::binary | std::ios::out);
        REQUIRE(blocker.good());
        blocker << "not a directory";
        REQUIRE(blocker.good());
    }

    auto clip = std::make_shared<const DecodedAudioClip>(
        DecodedAudioClip{48000U, 1U, 4U, {0.1F, -0.2F, 0.3F, -0.4F}});
    WaveformAnalysisService service(cache_root, 2U, 42U);
    const auto submitted = service.submit("asset-cache-warning", clip, {1U, 8U, 1024U});
    REQUIRE(submitted);

    const auto completion = service.wait_take_completed(std::chrono::seconds(5));
    REQUIRE(completion.has_value());
    REQUIRE(completion->id == submitted.value());
    REQUIRE(completion->asset_id == "asset-cache-warning");
    REQUIRE(completion->project_generation == 42U);
    REQUIRE(completion->state == WaveformAnalysisJobState::Completed);
    REQUIRE(completion->waveform.has_value());
    REQUIRE_FALSE(completion->cache_hit);
    REQUIRE(completion->cache_warning.has_value());

    std::error_code ignored;
    std::filesystem::remove_all(private_root, ignored);
}
