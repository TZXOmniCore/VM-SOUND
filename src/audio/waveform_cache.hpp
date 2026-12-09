#pragma once

#include "audio/waveform_analysis.hpp"
#include "core/result.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>
#include <stop_token>

namespace vmsound::audio {

struct WaveformCacheLimits final {
    std::size_t max_cache_file_bytes{256U * 1024U * 1024U};
    std::size_t max_total_cache_bytes{1024U * 1024U * 1024U};
};

// Stores waveform analysis keyed by the decoded source content, asset ID,
// format version and analysis options. Cache files live below
// <project>/.vmsound/cache/waveforms and never contain source audio.
class WaveformCacheStore final {
public:
    [[nodiscard]] static core::Result<std::optional<WaveformPyramid>> load(
        const std::filesystem::path& project_root,
        std::string_view asset_id,
        const DecodedAudioClip& clip,
        WaveformBuildOptions options = {},
        WaveformCacheLimits limits = {},
        std::stop_token cancellation = {});

    [[nodiscard]] static core::Result<void> store(
        const std::filesystem::path& project_root,
        std::string_view asset_id,
        const DecodedAudioClip& clip,
        const WaveformPyramid& waveform,
        WaveformBuildOptions options = {},
        WaveformCacheLimits limits = {},
        std::stop_token cancellation = {});
};

} // namespace vmsound::audio
