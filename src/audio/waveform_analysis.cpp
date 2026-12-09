#include "audio/waveform_analysis.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <stop_token>
#include <utility>
namespace vmsound::audio {
namespace {
[[nodiscard]] core::Result<WaveformPyramid> invalid_waveform(std::string message) {
    return core::Result<WaveformPyramid>::failure(
        core::ErrorCode::Validation, std::move(message));
}
[[nodiscard]] bool peak_storage_fits(
    std::uint64_t peak_count, std::uint32_t channels,
    std::size_t remaining_values) noexcept {
    if (channels == 0U || peak_count > static_cast<std::uint64_t>(
            std::numeric_limits<std::size_t>::max() / channels)) return false;
    return static_cast<std::size_t>(peak_count) * channels <= remaining_values;
}
} // namespace
core::Result<WaveformPyramid> build_waveform_pyramid(
    const DecodedAudioClip& clip,
    WaveformBuildOptions options,
    std::stop_token cancellation) {
    const auto cancelled = [] {
        return core::Result<WaveformPyramid>::failure(
            core::ErrorCode::InvalidState, "Waveform analysis was cancelled.");
    };
    if (cancellation.stop_requested()) return cancelled();
    if (!clip.is_valid() || clip.frame_count == 0U ||
        clip.channel_count == 0U || clip.sample_rate == 0U)
        return invalid_waveform("Waveform analysis requires a valid, non-empty decoded clip.");
    if (options.base_frames_per_peak == 0U || options.max_levels == 0U ||
        options.max_levels > 64U || options.max_peak_values == 0U)
        return invalid_waveform("Waveform analysis limits must be non-zero and max_levels cannot exceed 64.");
    if (clip.frame_count > static_cast<std::size_t>(
            std::numeric_limits<std::uint64_t>::max()))
        return invalid_waveform("Audio frame count exceeds the waveform index range.");
    std::size_t validation_index = 0U;
    for (const float sample : clip.interleaved_samples) {
        if ((validation_index++ & 0xFFFU) == 0U && cancellation.stop_requested())
            return cancelled();
        if (!std::isfinite(sample))
            return invalid_waveform("Waveform source contains a non-finite sample.");
    }
    try {
        WaveformPyramid result;
        result.sample_rate = clip.sample_rate;
        result.channel_count = clip.channel_count;
        result.frame_count = static_cast<std::uint64_t>(clip.frame_count);
        auto peak_count = 1U + (result.frame_count - 1U) / options.base_frames_per_peak;
        auto frames_per_peak = options.base_frames_per_peak;
        std::size_t used_peak_values = 0U;
        for (std::uint32_t level_index = 0U;
             level_index < options.max_levels && peak_count > 0U; ++level_index) {
            if (!peak_storage_fits(peak_count, clip.channel_count,
                    options.max_peak_values - used_peak_values))
                return invalid_waveform("Waveform peak cache exceeds the configured storage limit.");
            WaveformLevel level;
            level.frames_per_peak = frames_per_peak;
            level.peak_count = peak_count;
            level.channel_count = clip.channel_count;
            const auto value_count = static_cast<std::size_t>(peak_count) * clip.channel_count;
            level.peaks.resize(value_count);
            if (level_index == 0U) {
                for (std::uint64_t peak_index = 0U; peak_index < peak_count; ++peak_index) {
                    if ((peak_index & 0xFFU) == 0U && cancellation.stop_requested())
                        return cancelled();
                    const auto first_frame = peak_index * frames_per_peak;
                    const auto bucket_frames = std::min(
                        frames_per_peak, result.frame_count - first_frame);
                    for (std::uint32_t channel = 0U; channel < clip.channel_count; ++channel) {
                        auto minimum = std::numeric_limits<float>::max();
                        auto maximum = std::numeric_limits<float>::lowest();
                        for (std::uint64_t offset = 0U; offset < bucket_frames; ++offset) {
                            if ((offset & 0x3FFU) == 0U && cancellation.stop_requested())
                                return cancelled();
                            const auto frame = first_frame + offset;
                            const auto sample_index = static_cast<std::size_t>(frame) *
                                clip.channel_count + channel;
                            const auto sample = clip.interleaved_samples[sample_index];
                            minimum = std::min(minimum, sample);
                            maximum = std::max(maximum, sample);
                        }
                        level.peaks[static_cast<std::size_t>(peak_index) *
                            clip.channel_count + channel] = {minimum, maximum};
                    }
                }
            } else {
                const auto& finer = result.levels.back();
                for (std::uint64_t peak_index = 0U; peak_index < peak_count; ++peak_index) {
                    if ((peak_index & 0xFFU) == 0U && cancellation.stop_requested())
                        return cancelled();
                    const auto first_child = peak_index * 2U;
                    const auto second_child = first_child + 1U;
                    for (std::uint32_t channel = 0U; channel < clip.channel_count; ++channel) {
                        auto aggregate = finer.peaks[static_cast<std::size_t>(first_child) *
                            clip.channel_count + channel];
                        if (second_child < finer.peak_count) {
                            const auto& second = finer.peaks[static_cast<std::size_t>(second_child) *
                                clip.channel_count + channel];
                            aggregate.minimum = std::min(aggregate.minimum, second.minimum);
                            aggregate.maximum = std::max(aggregate.maximum, second.maximum);
                        }
                        level.peaks[static_cast<std::size_t>(peak_index) *
                            clip.channel_count + channel] = aggregate;
                    }
                }
            }
            used_peak_values += value_count;
            result.levels.push_back(std::move(level));
            if (peak_count == 1U) break;
            if (frames_per_peak > std::numeric_limits<std::uint64_t>::max() / 2U) break;
            peak_count = 1U + (peak_count - 1U) / 2U;
            frames_per_peak *= 2U;
        }
        if (cancellation.stop_requested()) return cancelled();
        return core::Result<WaveformPyramid>::success(std::move(result));
    } catch (const std::bad_alloc&) {
        return core::Result<WaveformPyramid>::failure(
            core::ErrorCode::Internal, "Insufficient memory to build waveform peak data.");
    } catch (const std::length_error&) {
        return invalid_waveform("Waveform peak data exceeds the platform container limits.");
    }
}
} // namespace vmsound::audio
