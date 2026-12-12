#pragma once

#include "core/result.hpp"

#include <cstddef>
#include <vector>

namespace vmsound::audio {

// Precomputed polyphase windowed-sinc coefficient table. Preparation is a
// control-thread operation; coefficient lookup is allocation-free and suitable
// for a real-time callback. The caller owns sample history and FIR accumulation.
class PolyphaseSincResampler final {
public:
    static constexpr std::size_t phase_count = 1024U;
    static constexpr std::size_t base_tap_count = 64U;
    static constexpr std::size_t maximum_tap_count = 2048U;
    static constexpr double minimum_sample_rate = 8000.0;
    static constexpr double maximum_sample_rate = 384000.0;

    PolyphaseSincResampler() = default;

    [[nodiscard]] core::Result<void> prepare(
        double source_sample_rate,
        double output_sample_rate);

    void reset() noexcept;

    [[nodiscard]] bool is_prepared() const noexcept {
        return tap_count_ != 0U &&
            coefficients_.size() == phase_count * tap_count_;
    }

    [[nodiscard]] std::size_t tap_count() const noexcept { return tap_count_; }
    [[nodiscard]] std::size_t left_taps() const noexcept { return left_taps_; }
    [[nodiscard]] std::size_t right_taps() const noexcept {
        return tap_count_ - left_taps_ - 1U;
    }

    // Number of source frames consumed for each output frame before clock-drift
    // correction. A caller may apply a small bounded FIFO occupancy servo.
    [[nodiscard]] double source_frames_per_output_frame() const noexcept {
        return source_frames_per_output_frame_;
    }

    [[nodiscard]] double source_sample_rate() const noexcept {
        return source_sample_rate_;
    }
    [[nodiscard]] double output_sample_rate() const noexcept {
        return output_sample_rate_;
    }

    [[nodiscard]] std::size_t phase_index(double fractional_position) const noexcept;
    [[nodiscard]] const float* coefficients_for_phase(
        std::size_t phase_index) const noexcept;

private:
    std::vector<float> coefficients_;
    std::size_t tap_count_{0U};
    std::size_t left_taps_{0U};
    double source_sample_rate_{0.0};
    double output_sample_rate_{0.0};
    double source_frames_per_output_frame_{0.0};
};

} // namespace vmsound::audio
