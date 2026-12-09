#pragma once

#include "audio/waveform_analysis.hpp"
#include "core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace vmsound::audio {

// A frame-addressed, pixel-column representation ready for a timeline renderer.
// Storage is column-major, channel-minor: peaks[column * channel_count + channel].
struct WaveformViewport final {
    static constexpr std::size_t maximum_columns = 32768U;

    std::uint32_t sample_rate{0U};
    std::uint32_t channel_count{0U};
    std::uint64_t source_frame_count{0U};
    std::uint64_t start_frame{0U};
    std::uint64_t end_frame{0U}; // Exclusive.
    std::uint64_t frames_per_peak{0U};
    std::size_t source_level_index{0U};
    std::size_t column_count{0U};
    std::vector<WaveformPeak> peaks;
};

struct WaveformViewportRequest final {
    std::uint64_t start_frame{0U};
    std::uint64_t end_frame{0U}; // Exclusive.
    std::size_t pixel_width{0U};
};

// Selects the coarsest available pyramid level that does not exceed the
// viewport's average frames-per-pixel, then reduces the visible source peaks
// into one min/max pair per output column and channel. Control/UI thread only.
[[nodiscard]] core::Result<WaveformViewport> build_waveform_viewport(
    const WaveformPyramid& pyramid,
    WaveformViewportRequest request);

} // namespace vmsound::audio
