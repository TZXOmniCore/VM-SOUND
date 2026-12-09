#include "audio/waveform_viewport.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace vmsound::audio {
namespace {

[[nodiscard]] core::Result<WaveformViewport> invalid_viewport(std::string message) {
    return core::Result<WaveformViewport>::failure(
        core::ErrorCode::Validation, std::move(message));
}

[[nodiscard]] std::uint64_t ceil_divide(
    std::uint64_t numerator, std::uint64_t denominator) noexcept {
    return 1U + (numerator - 1U) / denominator;
}

[[nodiscard]] std::uint64_t column_frame_offset(
    std::uint64_t visible_frames,
    std::size_t column,
    std::size_t column_count) noexcept {
    const auto divisor = static_cast<std::uint64_t>(column_count);
    const auto index = static_cast<std::uint64_t>(column);
    const auto whole = visible_frames / divisor;
    const auto remainder = visible_frames % divisor;
    return whole * index + (remainder * index) / divisor;
}

[[nodiscard]] bool valid_pyramid_layout(const WaveformPyramid& pyramid) noexcept {
    if (pyramid.sample_rate == 0U || pyramid.channel_count == 0U ||
        pyramid.frame_count == 0U || pyramid.levels.empty()) {
        return false;
    }

    std::uint64_t previous_frames_per_peak = 0U;
    for (const auto& level : pyramid.levels) {
        if (level.frames_per_peak == 0U ||
            level.frames_per_peak <= previous_frames_per_peak ||
            level.channel_count != pyramid.channel_count ||
            level.peak_count != ceil_divide(
                pyramid.frame_count, level.frames_per_peak) ||
            level.peak_count > static_cast<std::uint64_t>(
                std::numeric_limits<std::size_t>::max() / pyramid.channel_count)) {
            return false;
        }
        const auto expected_values =
            static_cast<std::size_t>(level.peak_count) * pyramid.channel_count;
        if (level.peaks.size() != expected_values) {
            return false;
        }
        previous_frames_per_peak = level.frames_per_peak;
    }
    return true;
}

} // namespace

core::Result<WaveformViewport> build_waveform_viewport(
    const WaveformPyramid& pyramid,
    WaveformViewportRequest request) {
    if (!valid_pyramid_layout(pyramid)) {
        return invalid_viewport("Waveform pyramid metadata or level storage is invalid.");
    }
    if (request.start_frame >= request.end_frame ||
        request.end_frame > pyramid.frame_count) {
        return invalid_viewport(
            "Waveform viewport must be a non-empty frame range inside the source clip.");
    }
    if (request.pixel_width == 0U ||
        request.pixel_width > WaveformViewport::maximum_columns) {
        return invalid_viewport(
            "Waveform viewport width must be between 1 and 32768 pixels.");
    }

    const auto visible_frames = request.end_frame - request.start_frame;
    const auto frames_per_pixel = ceil_divide(
        visible_frames, static_cast<std::uint64_t>(request.pixel_width));

    std::size_t selected_level = 0U;
    for (std::size_t index = 0U; index < pyramid.levels.size(); ++index) {
        if (pyramid.levels[index].frames_per_peak > frames_per_pixel) {
            break;
        }
        selected_level = index;
    }

    const auto& level = pyramid.levels[selected_level];
    try {
        WaveformViewport viewport;
        viewport.sample_rate = pyramid.sample_rate;
        viewport.channel_count = pyramid.channel_count;
        viewport.source_frame_count = pyramid.frame_count;
        viewport.start_frame = request.start_frame;
        viewport.end_frame = request.end_frame;
        viewport.frames_per_peak = level.frames_per_peak;
        viewport.source_level_index = selected_level;
        viewport.column_count = request.pixel_width;

        const auto channel_count = static_cast<std::size_t>(pyramid.channel_count);
        if (viewport.column_count >
            std::numeric_limits<std::size_t>::max() / channel_count) {
            return invalid_viewport("Waveform viewport output exceeds container limits.");
        }
        viewport.peaks.resize(viewport.column_count * channel_count);

        for (std::size_t column = 0U; column < viewport.column_count; ++column) {
            auto frame_begin = request.start_frame +
                column_frame_offset(visible_frames, column, viewport.column_count);
            auto frame_end = request.start_frame +
                column_frame_offset(visible_frames, column + 1U, viewport.column_count);

            // At extreme zoom-in, several display columns may address the same
            // source frame. Repeat that frame's bucket rather than emit empties.
            if (frame_end <= frame_begin) {
                frame_begin = std::min(frame_begin, request.end_frame - 1U);
                frame_end = frame_begin + 1U;
            }

            const auto first_peak = frame_begin / level.frames_per_peak;
            const auto end_peak = ceil_divide(frame_end, level.frames_per_peak);
            for (std::uint32_t channel = 0U;
                 channel < pyramid.channel_count; ++channel) {
                auto minimum = std::numeric_limits<float>::max();
                auto maximum = std::numeric_limits<float>::lowest();
                for (auto peak_index = first_peak;
                     peak_index < end_peak; ++peak_index) {
                    if (peak_index >= level.peak_count) {
                        return invalid_viewport(
                            "Waveform viewport references a peak outside the selected level.");
                    }
                    const auto& peak = level.peaks[
                        static_cast<std::size_t>(peak_index) * channel_count + channel];
                    if (!std::isfinite(peak.minimum) ||
                        !std::isfinite(peak.maximum) ||
                        peak.minimum > peak.maximum) {
                        return invalid_viewport(
                            "Waveform viewport encountered an invalid min/max peak.");
                    }
                    minimum = std::min(minimum, peak.minimum);
                    maximum = std::max(maximum, peak.maximum);
                }
                viewport.peaks[column * channel_count + channel] = {minimum, maximum};
            }
        }
        return core::Result<WaveformViewport>::success(std::move(viewport));
    } catch (const std::bad_alloc&) {
        return core::Result<WaveformViewport>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to prepare waveform viewport columns.");
    } catch (const std::length_error&) {
        return invalid_viewport(
            "Waveform viewport output exceeds the platform container limits.");
    }
}

} // namespace vmsound::audio
