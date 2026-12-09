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

[[nodiscard]] bool scaled_frame_count(
    std::uint64_t frames,
    std::uint32_t numerator_rate,
    std::uint32_t denominator_rate,
    bool round_up,
    std::uint64_t& result) noexcept {
    if (denominator_rate == 0U) return false;
    const auto divisor = static_cast<std::uint64_t>(denominator_rate);
    const auto multiplier = static_cast<std::uint64_t>(numerator_rate);
    const auto whole = frames / divisor;
    const auto remainder = frames % divisor;
    if (multiplier != 0U &&
        whole > std::numeric_limits<std::uint64_t>::max() / multiplier) {
        return false;
    }
    const auto whole_product = whole * multiplier;
    // remainder and multiplier are both bounded by valid audio sample rates.
    const auto partial_product = remainder * multiplier;
    const auto partial_quotient = partial_product / divisor;
    const bool has_fraction = (partial_product % divisor) != 0U;
    const auto rounded_partial = partial_quotient +
        ((round_up && has_fraction) ? 1U : 0U);
    if (whole_product >
        std::numeric_limits<std::uint64_t>::max() - rounded_partial) {
        return false;
    }
    result = whole_product + rounded_partial;
    return true;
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

core::Result<WaveformViewport> build_timeline_region_waveform_viewport(
    const WaveformPyramid& pyramid,
    WaveformTimelineRegionRequest request) {
    constexpr std::uint32_t minimum_sample_rate = 8000U;
    constexpr std::uint32_t maximum_sample_rate = 384000U;

    if (request.project_sample_rate < minimum_sample_rate ||
        request.project_sample_rate > maximum_sample_rate ||
        pyramid.sample_rate < minimum_sample_rate ||
        pyramid.sample_rate > maximum_sample_rate) {
        return invalid_viewport(
            "Timeline waveform mapping requires project and source rates from 8000 to 384000 Hz.");
    }
    if (request.region_length_frames == 0U ||
        request.region_timeline_start_frame >
            WaveformTimelineRegionRequest::maximum_timeline_frame ||
        request.region_length_frames >
            WaveformTimelineRegionRequest::maximum_timeline_frame -
                request.region_timeline_start_frame) {
        return invalid_viewport("Timeline waveform region frame range is invalid.");
    }

    const auto region_end_frame = request.region_timeline_start_frame +
        request.region_length_frames;
    if (request.visible_timeline_start_frame <
            request.region_timeline_start_frame ||
        request.visible_timeline_start_frame >=
            request.visible_timeline_end_frame ||
        request.visible_timeline_end_frame > region_end_frame) {
        return invalid_viewport(
            "Visible timeline range must be a non-empty interval inside the region.");
    }
    if (request.region_source_start_frame >= pyramid.frame_count) {
        return invalid_viewport("Timeline waveform source offset is outside the media asset.");
    }

    std::uint64_t full_source_length = 0U;
    if (!scaled_frame_count(
            request.region_length_frames,
            pyramid.sample_rate,
            request.project_sample_rate,
            true,
            full_source_length) ||
        full_source_length > pyramid.frame_count -
            request.region_source_start_frame) {
        return invalid_viewport(
            "Timeline waveform region exceeds the decoded source media.");
    }

    const auto visible_start_offset =
        request.visible_timeline_start_frame -
        request.region_timeline_start_frame;
    const auto visible_end_offset =
        request.visible_timeline_end_frame -
        request.region_timeline_start_frame;
    std::uint64_t source_start_offset = 0U;
    std::uint64_t source_end_offset = 0U;
    if (!scaled_frame_count(
            visible_start_offset,
            pyramid.sample_rate,
            request.project_sample_rate,
            false,
            source_start_offset) ||
        !scaled_frame_count(
            visible_end_offset,
            pyramid.sample_rate,
            request.project_sample_rate,
            true,
            source_end_offset) ||
        source_start_offset > full_source_length ||
        source_end_offset > full_source_length) {
        return invalid_viewport(
            "Visible timeline range cannot be mapped safely to source frames.");
    }

    const auto source_start_frame =
        request.region_source_start_frame + source_start_offset;
    const auto source_end_frame =
        request.region_source_start_frame + source_end_offset;
    if (source_start_frame >= source_end_frame ||
        source_end_frame > pyramid.frame_count) {
        return invalid_viewport(
            "Visible timeline range maps to an empty or out-of-range source interval.");
    }

    auto viewport = build_waveform_viewport(
        pyramid,
        {source_start_frame, source_end_frame, request.pixel_width});
    if (!viewport) return viewport;

    viewport.value().timeline_start_frame =
        request.visible_timeline_start_frame;
    viewport.value().timeline_end_frame =
        request.visible_timeline_end_frame;
    return viewport;
}

} // namespace vmsound::audio
