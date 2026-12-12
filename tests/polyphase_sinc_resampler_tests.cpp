#include "audio/polyphase_sinc_resampler.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <vector>

namespace {

[[nodiscard]] double apply_phase(
    const vmsound::audio::PolyphaseSincResampler& resampler,
    const std::vector<float>& input,
    std::size_t center_frame,
    std::size_t phase) {
    const auto* coefficients = resampler.coefficients_for_phase(phase);
    if (coefficients == nullptr) return 0.0;

    double output = 0.0;
    const auto left = resampler.left_taps();
    for (std::size_t tap = 0U; tap < resampler.tap_count(); ++tap) {
        const auto source_frame =
            center_frame + tap - left;
        output += static_cast<double>(input[source_frame]) *
            static_cast<double>(coefficients[tap]);
    }
    return output;
}

} // namespace

TEST_CASE("Polyphase sinc resampler prepares bounded tables for supported sample rates") {
    vmsound::audio::PolyphaseSincResampler resampler;

    REQUIRE(resampler.prepare(48000.0, 48000.0));
    REQUIRE(resampler.is_prepared());
    REQUIRE(resampler.tap_count() == 64U);
    REQUIRE(resampler.left_taps() == 31U);
    REQUIRE(resampler.right_taps() == 32U);
    REQUIRE(resampler.source_frames_per_output_frame() == 1.0);

    REQUIRE(resampler.prepare(96000.0, 8000.0));
    REQUIRE(resampler.is_prepared());
    REQUIRE(resampler.tap_count() <=
        vmsound::audio::PolyphaseSincResampler::maximum_tap_count);
    REQUIRE(resampler.source_frames_per_output_frame() == 12.0);
}

TEST_CASE("Polyphase sinc coefficient phases remain finite and normalized") {
    vmsound::audio::PolyphaseSincResampler resampler;
    REQUIRE(resampler.prepare(48000.0, 44100.0));

    for (std::size_t phase = 0U;
         phase < vmsound::audio::PolyphaseSincResampler::phase_count;
         ++phase) {
        const auto* coefficients = resampler.coefficients_for_phase(phase);
        REQUIRE(coefficients != nullptr);

        double sum = 0.0;
        for (std::size_t tap = 0U; tap < resampler.tap_count(); ++tap) {
            REQUIRE(std::isfinite(coefficients[tap]));
            sum += static_cast<double>(coefficients[tap]);
        }
        REQUIRE(std::fabs(sum - 1.0) < 1.0e-5);
    }
}

TEST_CASE("Polyphase sinc resampler preserves DC for every fractional phase") {
    vmsound::audio::PolyphaseSincResampler resampler;
    REQUIRE(resampler.prepare(48000.0, 24000.0));

    std::vector<float> dc(8192U, 0.375F);
    const auto center = 4096U;
    for (std::size_t phase = 0U;
         phase < vmsound::audio::PolyphaseSincResampler::phase_count;
         phase += 17U) {
        const double output = apply_phase(resampler, dc, center, phase);
        REQUIRE(std::fabs(output - 0.375) < 1.0e-5);
    }
}

TEST_CASE("Polyphase sinc resampler attenuates frequencies above a decimated Nyquist limit") {
    vmsound::audio::PolyphaseSincResampler resampler;
    REQUIRE(resampler.prepare(48000.0, 24000.0));

    std::vector<float> high_frequency(8192U);
    constexpr double frequency_cycles_per_sample = 0.40;
    constexpr double pi = std::numbers::pi_v<double>;
    for (std::size_t frame = 0U; frame < high_frequency.size(); ++frame) {
        high_frequency[frame] = static_cast<float>(
            std::sin(2.0 * pi * frequency_cycles_per_sample *
                static_cast<double>(frame)));
    }

    double peak = 0.0;
    for (std::size_t phase = 0U;
         phase < vmsound::audio::PolyphaseSincResampler::phase_count;
         phase += 31U) {
        peak = std::max(
            peak,
            std::fabs(apply_phase(resampler, high_frequency, 4096U, phase)));
    }
    REQUIRE(peak < 0.01);
}

TEST_CASE("Polyphase sinc unity-rate phase zero preserves an exact source impulse sample") {
    vmsound::audio::PolyphaseSincResampler resampler;
    REQUIRE(resampler.prepare(48000.0, 48000.0));

    const auto* coefficients = resampler.coefficients_for_phase(0U);
    REQUIRE(coefficients != nullptr);
    for (std::size_t tap = 0U; tap < resampler.tap_count(); ++tap) {
        const float expected = tap == resampler.left_taps() ? 1.0F : 0.0F;
        REQUIRE(coefficients[tap] == expected);
    }
}

TEST_CASE("Polyphase sinc resampler rejects invalid rates and resets stale state") {
    vmsound::audio::PolyphaseSincResampler resampler;
    REQUIRE(resampler.prepare(48000.0, 44100.0));
    REQUIRE(resampler.is_prepared());

    REQUIRE_FALSE(resampler.prepare(0.0, 44100.0));
    REQUIRE_FALSE(resampler.is_prepared());
    REQUIRE(resampler.coefficients_for_phase(0U) == nullptr);

    REQUIRE_FALSE(resampler.prepare(
        std::numeric_limits<double>::infinity(), 48000.0));
    REQUIRE_FALSE(resampler.prepare(96000.0, 400000.0));
    REQUIRE(resampler.phase_index(std::numeric_limits<double>::quiet_NaN()) == 0U);
    REQUIRE(resampler.phase_index(1.0) ==
        vmsound::audio::PolyphaseSincResampler::phase_count - 1U);
}
