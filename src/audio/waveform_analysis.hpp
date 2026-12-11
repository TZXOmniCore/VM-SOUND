#pragma once
#include "audio/wav_decoder.hpp"
#include "core/result.hpp"
#include <cstddef>
#include <cstdint>
#include <stop_token>
#include <vector>
namespace vmsound::audio {
struct WaveformPeak final { float minimum{0.0F}; float maximum{0.0F}; };
struct WaveformLevel final {
    std::uint64_t frames_per_peak{1U};
    std::uint64_t peak_count{0U};
    std::uint32_t channel_count{0U};
    // Peak-major, channel-minor: peaks[peak * channel_count + channel].
    std::vector<WaveformPeak> peaks;
};
struct WaveformPyramid final {
    std::uint32_t sample_rate{0U};
    std::uint32_t channel_count{0U};
    std::uint64_t frame_count{0U};
    std::vector<WaveformLevel> levels;
};
struct WaveformBuildOptions final {
    std::uint64_t base_frames_per_peak{64U};
    std::uint32_t max_levels{24U};
    std::size_t max_peak_values{16U * 1024U * 1024U};
};
// Offline/control-worker analysis only. Never call from an audio callback.
[[nodiscard]] core::Result<WaveformPyramid> build_waveform_pyramid(
    const DecodedAudioClip& clip,
    WaveformBuildOptions options = {},
    std::stop_token cancellation = {});
} // namespace vmsound::audio
