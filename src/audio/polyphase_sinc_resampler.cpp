#include "audio/polyphase_sinc_resampler.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <new>
#include <numbers>
#include <string>

namespace vmsound::audio {

core::Result<void> PolyphaseSincResampler::prepare(
    double source_sample_rate,
    double output_sample_rate) {
    using core::ErrorCode;
    using core::Result;

    if (!std::isfinite(source_sample_rate) ||
        !std::isfinite(output_sample_rate) ||
        source_sample_rate < minimum_sample_rate ||
        source_sample_rate > maximum_sample_rate ||
        output_sample_rate < minimum_sample_rate ||
        output_sample_rate > maximum_sample_rate) {
        reset();
        return Result<void>::failure(
            ErrorCode::Validation,
            "Polyphase resampling requires finite source and output sample rates within 8000..384000 Hz.");
    }

    try {
        const double decimation_ratio =
            std::max(1.0, source_sample_rate / output_sample_rate);
        const auto requested_groups = static_cast<std::size_t>(
            std::ceil(decimation_ratio / 1.5));
        const auto tap_groups = std::clamp(
            requested_groups,
            std::size_t{1U},
            maximum_tap_count / base_tap_count);
        const auto tap_count = tap_groups * base_tap_count;
        const auto left_taps = (tap_count / 2U) - 1U;
        const double window_radius = static_cast<double>(tap_count / 2U);
        const double cutoff = 0.5 * std::min(
            1.0, output_sample_rate / source_sample_rate);

        std::vector<float> coefficients(phase_count * tap_count, 0.0F);
        std::array<double, maximum_tap_count> phase_coefficients{};
        constexpr double pi = std::numbers::pi_v<double>;

        for (std::size_t phase = 0U; phase < phase_count; ++phase) {
            const auto phase_offset = phase * tap_count;

            // Preserve unity-rate, integer-position samples exactly.
            if (source_sample_rate == output_sample_rate && phase == 0U) {
                coefficients[phase_offset + left_taps] = 1.0F;
                continue;
            }

            const double fractional_position =
                static_cast<double>(phase) / static_cast<double>(phase_count);
            double coefficient_sum = 0.0;

            for (std::size_t tap = 0U; tap < tap_count; ++tap) {
                const double tap_offset =
                    static_cast<double>(tap) - static_cast<double>(left_taps);
                const double distance = tap_offset - fractional_position;
                const double window_position = distance / window_radius;

                double window = 0.0;
                if (std::fabs(window_position) < 1.0) {
                    window =
                        0.42 +
                        0.5 * std::cos(pi * window_position) +
                        0.08 * std::cos(2.0 * pi * window_position);
                }

                const double argument = 2.0 * cutoff * distance;
                const double sinc = argument == 0.0
                    ? 1.0
                    : std::sin(pi * argument) / (pi * argument);
                const double coefficient =
                    2.0 * cutoff * sinc * window;
                phase_coefficients[tap] = coefficient;
                coefficient_sum += coefficient;
            }

            if (!std::isfinite(coefficient_sum) ||
                std::fabs(coefficient_sum) < 1.0e-12) {
                return Result<void>::failure(
                    ErrorCode::Internal,
                    "Unable to normalize the polyphase sinc coefficient table.");
            }

            const double inverse_sum = 1.0 / coefficient_sum;
            for (std::size_t tap = 0U; tap < tap_count; ++tap) {
                coefficients[phase_offset + tap] =
                    static_cast<float>(phase_coefficients[tap] * inverse_sum);
            }
        }

        coefficients_.swap(coefficients);
        tap_count_ = tap_count;
        left_taps_ = left_taps;
        source_sample_rate_ = source_sample_rate;
        output_sample_rate_ = output_sample_rate;
        source_frames_per_output_frame_ =
            source_sample_rate / output_sample_rate;
        return Result<void>::success();
    } catch (const std::bad_alloc&) {
        reset();
        return Result<void>::failure(
            ErrorCode::Internal,
            "Insufficient memory to prepare the polyphase sinc coefficient table.");
    } catch (const std::exception& exception) {
        reset();
        return Result<void>::failure(
            ErrorCode::Internal,
            std::string("Unable to prepare the polyphase sinc resampler: ") +
                exception.what());
    } catch (...) {
        reset();
        return Result<void>::failure(
            ErrorCode::Internal,
            "Unable to prepare the polyphase sinc resampler due to an unknown exception.");
    }
}

void PolyphaseSincResampler::reset() noexcept {
    std::vector<float>().swap(coefficients_);
    tap_count_ = 0U;
    left_taps_ = 0U;
    source_sample_rate_ = 0.0;
    output_sample_rate_ = 0.0;
    source_frames_per_output_frame_ = 0.0;
}

std::size_t PolyphaseSincResampler::phase_index(
    double fractional_position) const noexcept {
    if (!std::isfinite(fractional_position) || fractional_position <= 0.0) {
        return 0U;
    }
    if (fractional_position >= 1.0) return phase_count - 1U;
    return std::min(
        static_cast<std::size_t>(
            fractional_position * static_cast<double>(phase_count)),
        phase_count - 1U);
}

const float* PolyphaseSincResampler::coefficients_for_phase(
    std::size_t phase) const noexcept {
    if (!is_prepared() || phase >= phase_count) return nullptr;
    return coefficients_.data() + phase * tap_count_;
}

} // namespace vmsound::audio
