#pragma once

#include "audio/waveform_viewport.hpp"
#include "core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace vmsound::audio {

struct WaveformRenderRect final {
    float left{0.0F};
    float top{0.0F};
    float right{0.0F};
    float bottom{0.0F};
};

struct WaveformRenderOptions final {
    // Destination bounds and an additional painter clip, in the same
    // coordinate space. The clip is intersected with bounds and channel lanes.
    WaveformRenderRect bounds;
    WaveformRenderRect clip;
    float vertical_scale{1.0F};
};

struct WaveformDrawSegment final {
    float x{0.0F};
    float y_top{0.0F};
    float y_bottom{0.0F};
    std::uint32_t channel_index{0U};
    std::size_t column_index{0U};
};

// One vertical draw segment per visible source column and channel.
// Mono uses the full destination height; stereo uses stacked L/R lanes.
// Segments are clipped before they reach a renderer/painter.
struct WaveformGeometry final {
    std::uint32_t channel_count{0U};
    std::size_t source_column_count{0U};
    std::vector<WaveformDrawSegment> segments;
};

// Converts normalized min/max envelopes into draw-ready vertical segments.
// This is a control/UI-thread operation; it allocates and must not run in the
// real-time audio callback.
[[nodiscard]] core::Result<WaveformGeometry> build_waveform_geometry(
    const WaveformViewport& viewport,
    WaveformRenderOptions options);

} // namespace vmsound::audio
