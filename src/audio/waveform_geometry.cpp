#include "audio/waveform_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace vmsound::audio {
namespace {

[[nodiscard]] core::Result<WaveformGeometry> invalid_geometry(std::string message) {
    return core::Result<WaveformGeometry>::failure(
        core::ErrorCode::Validation, std::move(message));
}

[[nodiscard]] bool valid_rect(const WaveformRenderRect& rect) noexcept {
    return std::isfinite(rect.left) &&
        std::isfinite(rect.top) &&
        std::isfinite(rect.right) &&
        std::isfinite(rect.bottom) &&
        rect.right > rect.left &&
        rect.bottom > rect.top;
}

[[nodiscard]] bool to_finite_float(double value, float& result) noexcept {
    if (!std::isfinite(value) ||
        value > static_cast<double>(std::numeric_limits<float>::max()) ||
        value < -static_cast<double>(std::numeric_limits<float>::max())) {
        return false;
    }
    result = static_cast<float>(value);
    return std::isfinite(result);
}

[[nodiscard]] std::size_t first_column_at_or_after(
    double target_x,
    double bounds_left,
    double column_width,
    std::size_t column_count) noexcept {
    std::size_t first = 0U;
    std::size_t last = column_count;
    while (first < last) {
        const auto middle = first + (last - first) / 2U;
        const double center = bounds_left +
            (static_cast<double>(middle) + 0.5) * column_width;
        if (center < target_x) {
            first = middle + 1U;
        } else {
            last = middle;
        }
    }
    return first;
}

} // namespace

core::Result<WaveformGeometry> build_waveform_geometry(
    const WaveformViewport& viewport,
    WaveformRenderOptions options) {
    if (viewport.channel_count == 0U || viewport.channel_count > 2U) {
        return invalid_geometry(
            "Waveform geometry supports mono or stereo viewport data only.");
    }
    if (viewport.column_count == 0U ||
        viewport.column_count > WaveformViewport::maximum_columns ||
        viewport.column_count >
            std::numeric_limits<std::size_t>::max() /
                static_cast<std::size_t>(viewport.channel_count) ||
        viewport.peaks.size() != viewport.column_count *
            static_cast<std::size_t>(viewport.channel_count)) {
        return invalid_geometry(
            "Waveform viewport column count does not match its channel peak storage.");
    }
    if (!valid_rect(options.bounds) || !valid_rect(options.clip)) {
        return invalid_geometry(
            "Waveform destination bounds and clip rectangle must be finite and non-empty.");
    }
    if (!std::isfinite(options.vertical_scale) ||
        options.vertical_scale <= 0.0F ||
        options.vertical_scale > 16.0F) {
        return invalid_geometry(
            "Waveform vertical scale must be finite and within (0, 16].");
    }

    const double bounds_left = static_cast<double>(options.bounds.left);
    const double bounds_top = static_cast<double>(options.bounds.top);
    const double bounds_right = static_cast<double>(options.bounds.right);
    const double bounds_bottom = static_cast<double>(options.bounds.bottom);
    const double clip_left = std::max(
        bounds_left, static_cast<double>(options.clip.left));
    const double clip_top = std::max(
        bounds_top, static_cast<double>(options.clip.top));
    const double clip_right = std::min(
        bounds_right, static_cast<double>(options.clip.right));
    const double clip_bottom = std::min(
        bounds_bottom, static_cast<double>(options.clip.bottom));

    try {
        WaveformGeometry geometry;
        geometry.channel_count = viewport.channel_count;
        geometry.source_column_count = viewport.column_count;

        if (clip_right <= clip_left || clip_bottom <= clip_top) {
            return core::Result<WaveformGeometry>::success(std::move(geometry));
        }

        const double destination_width = bounds_right - bounds_left;
        const double destination_height = bounds_bottom - bounds_top;
        const double column_width =
            destination_width / static_cast<double>(viewport.column_count);
        const double lane_height =
            destination_height / static_cast<double>(viewport.channel_count);
        const double scale = static_cast<double>(options.vertical_scale);

        const auto first_visible_column = first_column_at_or_after(
            clip_left, bounds_left, column_width, viewport.column_count);
        const auto end_visible_column = first_column_at_or_after(
            clip_right, bounds_left, column_width, viewport.column_count);
        const auto visible_column_count =
            end_visible_column - first_visible_column;
        const auto channel_count =
            static_cast<std::size_t>(viewport.channel_count);
        if (visible_column_count >
            std::numeric_limits<std::size_t>::max() / channel_count) {
            return invalid_geometry(
                "Visible waveform geometry segment count exceeds container limits.");
        }
        geometry.segments.reserve(visible_column_count * channel_count);

        for (std::size_t column = first_visible_column;
             column < end_visible_column; ++column) {
            const double x = bounds_left +
                (static_cast<double>(column) + 0.5) * column_width;

            for (std::uint32_t channel = 0U;
                 channel < viewport.channel_count; ++channel) {
                const auto peak_index =
                    column * static_cast<std::size_t>(viewport.channel_count) + channel;
                const auto& peak = viewport.peaks[peak_index];
                if (!std::isfinite(peak.minimum) ||
                    !std::isfinite(peak.maximum) ||
                    peak.minimum > peak.maximum) {
                    return invalid_geometry(
                        "Waveform geometry encountered an invalid channel min/max envelope.");
                }

                const double lane_top = bounds_top +
                    static_cast<double>(channel) * lane_height;
                const double lane_bottom = lane_top + lane_height;
                const double visible_top = std::max(lane_top, clip_top);
                const double visible_bottom = std::min(lane_bottom, clip_bottom);
                if (visible_bottom <= visible_top) {
                    continue;
                }

                const double center = lane_top + lane_height * 0.5;
                const double amplitude_radius = lane_height * 0.5 * scale;
                const double raw_top = center -
                    static_cast<double>(peak.maximum) * amplitude_radius;
                const double raw_bottom = center -
                    static_cast<double>(peak.minimum) * amplitude_radius;
                const double clipped_top = std::max(raw_top, visible_top);
                const double clipped_bottom = std::min(raw_bottom, visible_bottom);
                if (clipped_bottom < clipped_top) {
                    continue;
                }

                WaveformDrawSegment segment;
                if (!to_finite_float(x, segment.x) ||
                    !to_finite_float(clipped_top, segment.y_top) ||
                    !to_finite_float(clipped_bottom, segment.y_bottom)) {
                    return invalid_geometry(
                        "Waveform geometry coordinates exceed the renderer numeric range.");
                }
                segment.channel_index = channel;
                segment.column_index = column;
                geometry.segments.push_back(segment);
            }
        }

        return core::Result<WaveformGeometry>::success(std::move(geometry));
    } catch (const std::bad_alloc&) {
        return core::Result<WaveformGeometry>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to prepare waveform draw geometry.");
    } catch (const std::length_error&) {
        return invalid_geometry(
            "Waveform draw geometry exceeds the platform container limits.");
    }
}

} // namespace vmsound::audio
