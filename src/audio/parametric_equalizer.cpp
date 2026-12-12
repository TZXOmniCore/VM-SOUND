#include "audio/parametric_equalizer.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vmsound::audio {
namespace {

static_assert(std::atomic<float>::is_always_lock_free,
              "Parametric EQ coefficient publication requires lock-free float atomics.");
static_assert(std::atomic<bool>::is_always_lock_free,
              "Parametric EQ enable publication requires lock-free boolean atomics.");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Parametric EQ publication requires lock-free 64-bit atomics.");

constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double minimum_sample_rate = 8000.0;
constexpr double maximum_sample_rate = 384000.0;
constexpr double minimum_frequency_hz = 20.0;
constexpr double maximum_frequency_hz = 20000.0;
constexpr double maximum_frequency_nyquist_ratio = 0.45;
constexpr float minimum_gain_db = -24.0F;
constexpr float maximum_gain_db = 24.0F;
constexpr float minimum_q = 0.1F;
constexpr float maximum_q = 18.0F;
constexpr float denormal_threshold = 1.0e-20F;

} // namespace

bool ParametricEqualizer::calculate_coefficients(
    const ParametricEqBandSettings& settings,
    double sample_rate,
    Coefficients& coefficients) noexcept {
    coefficients = Coefficients{};
    if (!settings.enabled) return true;

    const auto frequency = static_cast<double>(settings.frequency_hz);
    const auto gain = static_cast<double>(settings.gain_db);
    const auto quality = static_cast<double>(settings.q);
    const auto maximum_frequency = std::min(
        maximum_frequency_hz, sample_rate * maximum_frequency_nyquist_ratio);
    if (!std::isfinite(frequency) || !std::isfinite(gain) ||
        !std::isfinite(quality) || frequency < minimum_frequency_hz ||
        frequency > maximum_frequency || gain < minimum_gain_db ||
        gain > maximum_gain_db || quality < minimum_q || quality > maximum_q) {
        return false;
    }

    // RBJ peaking-EQ biquad coefficients, normalized by a0.
    const double amplitude = std::pow(10.0, gain / 40.0);
    const double omega = 2.0 * pi * frequency / sample_rate;
    const double cosine = std::cos(omega);
    const double alpha = std::sin(omega) / (2.0 * quality);
    const double a0 = 1.0 + alpha / amplitude;
    if (!std::isfinite(a0) || a0 <= std::numeric_limits<double>::epsilon()) {
        return false;
    }

    const double inverse_a0 = 1.0 / a0;
    coefficients.enabled = true;
    coefficients.b0 = static_cast<float>((1.0 + alpha * amplitude) * inverse_a0);
    coefficients.b1 = static_cast<float>((-2.0 * cosine) * inverse_a0);
    coefficients.b2 = static_cast<float>((1.0 - alpha * amplitude) * inverse_a0);
    coefficients.a1 = static_cast<float>((-2.0 * cosine) * inverse_a0);
    coefficients.a2 = static_cast<float>((1.0 - alpha / amplitude) * inverse_a0);

    return std::isfinite(coefficients.b0) &&
        std::isfinite(coefficients.b1) &&
        std::isfinite(coefficients.b2) &&
        std::isfinite(coefficients.a1) &&
        std::isfinite(coefficients.a2);
}

float ParametricEqualizer::process_sample(
    float input,
    const Coefficients& coefficients,
    BiquadState& state) noexcept {
    const float finite_input = std::isfinite(input) ? input : 0.0F;
    const float output = coefficients.b0 * finite_input + state.z1;
    const float next_z1 =
        coefficients.b1 * finite_input - coefficients.a1 * output + state.z2;
    const float next_z2 =
        coefficients.b2 * finite_input - coefficients.a2 * output;

    if (!std::isfinite(output) ||
        !std::isfinite(next_z1) ||
        !std::isfinite(next_z2)) {
        state = {};
        return 0.0F;
    }

    state.z1 = std::fabs(next_z1) < denormal_threshold ? 0.0F : next_z1;
    state.z2 = std::fabs(next_z2) < denormal_threshold ? 0.0F : next_z2;
    return output;
}

bool ParametricEqualizer::same_coefficients(
    const Coefficients& left,
    const Coefficients& right) noexcept {
    return left.enabled == right.enabled &&
        left.b0 == right.b0 &&
        left.b1 == right.b1 &&
        left.b2 == right.b2 &&
        left.a1 == right.a1 &&
        left.a2 == right.a2;
}

ParametricEqBandSettings ParametricEqualizer::load_settings(
    std::size_t index) const noexcept {
    const auto& band = bands_[index];
    return {
        band.enabled.load(std::memory_order_relaxed),
        band.frequency_hz.load(std::memory_order_relaxed),
        band.gain_db.load(std::memory_order_relaxed),
        band.q.load(std::memory_order_relaxed)
    };
}

void ParametricEqualizer::store_coefficients(
    std::size_t index,
    const Coefficients& coefficients) noexcept {
    auto& band = bands_[index];
    band.coefficient_enabled.store(coefficients.enabled, std::memory_order_relaxed);
    band.b0.store(coefficients.b0, std::memory_order_relaxed);
    band.b1.store(coefficients.b1, std::memory_order_relaxed);
    band.b2.store(coefficients.b2, std::memory_order_relaxed);
    band.a1.store(coefficients.a1, std::memory_order_relaxed);
    band.a2.store(coefficients.a2, std::memory_order_relaxed);
}

core::Result<void> ParametricEqualizer::prepare(double sample_rate) {
    if (!std::isfinite(sample_rate) ||
        sample_rate < minimum_sample_rate ||
        sample_rate > maximum_sample_rate) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Parametric EQ sample rate must be within 8 to 384 kHz.");
    }

    std::lock_guard<std::mutex> lock(writer_mutex_);
    std::array<Coefficients, band_count> next_coefficients{};
    for (std::size_t index = 0U; index < band_count; ++index) {
        if (!calculate_coefficients(
                load_settings(index), sample_rate, next_coefficients[index])) {
            return core::Result<void>::failure(
                core::ErrorCode::Validation,
                "An enabled EQ band exceeds the valid frequency range for this sample rate.");
        }
    }

    sample_rate_ = sample_rate;
    publication_sequence_.fetch_add(1U, std::memory_order_acq_rel);
    for (std::size_t index = 0U; index < band_count; ++index) {
        store_coefficients(index, next_coefficients[index]);
    }
    const auto published_sequence =
        publication_sequence_.fetch_add(1U, std::memory_order_release) + 1U;

    active_coefficients_ = next_coefficients;
    previous_coefficients_ = next_coefficients;
    applied_sequence_ = published_sequence;
    states_ = {};
    previous_states_ = {};
    transition_remaining_ = {};
    prepared_ = true;
    return core::Result<void>::success();
}

void ParametricEqualizer::release() noexcept {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    prepared_ = false;
    sample_rate_ = 48000.0;
    states_ = {};
    previous_states_ = {};
    active_coefficients_ = {};
    previous_coefficients_ = {};
    transition_remaining_ = {};
    applied_sequence_ = publication_sequence_.load(std::memory_order_acquire);
}

core::Result<void> ParametricEqualizer::set_band(
    std::size_t index,
    const ParametricEqBandSettings& settings) {
    if (index >= band_count) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Parametric EQ band index is out of range.");
    }
    if (!std::isfinite(settings.frequency_hz) ||
        !std::isfinite(settings.gain_db) ||
        !std::isfinite(settings.q) ||
        settings.frequency_hz < minimum_frequency_hz ||
        settings.frequency_hz > maximum_frequency_hz ||
        settings.gain_db < minimum_gain_db ||
        settings.gain_db > maximum_gain_db ||
        settings.q < minimum_q ||
        settings.q > maximum_q) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "EQ frequency must be 20-20000 Hz, gain -24 to +24 dB and Q 0.1 to 18.");
    }

    std::lock_guard<std::mutex> lock(writer_mutex_);
    Coefficients coefficients;
    if (!calculate_coefficients(settings, sample_rate_, coefficients)) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "The EQ band frequency is outside the valid range for the active sample rate.");
    }

    publication_sequence_.fetch_add(1U, std::memory_order_acq_rel);
    auto& band = bands_[index];
    band.enabled.store(settings.enabled, std::memory_order_relaxed);
    band.frequency_hz.store(settings.frequency_hz, std::memory_order_relaxed);
    band.gain_db.store(settings.gain_db, std::memory_order_relaxed);
    band.q.store(settings.q, std::memory_order_relaxed);
    store_coefficients(index, coefficients);
    publication_sequence_.fetch_add(1U, std::memory_order_release);
    return core::Result<void>::success();
}

std::optional<ParametricEqBandSettings> ParametricEqualizer::band(
    std::size_t index) const noexcept {
    if (index >= band_count) return std::nullopt;

    for (unsigned attempt = 0U; attempt < 3U; ++attempt) {
        const auto before = publication_sequence_.load(std::memory_order_acquire);
        if ((before & 1U) != 0U) continue;
        const auto settings = load_settings(index);
        const auto after = publication_sequence_.load(std::memory_order_acquire);
        if (before == after) return settings;
    }
    return std::nullopt;
}

void ParametricEqualizer::process(
    float* left,
    float* right,
    std::uint32_t frame_count) noexcept {
    if (!prepared_ || left == nullptr || right == nullptr || left == right ||
        frame_count == 0U) {
        return;
    }

    const auto before = publication_sequence_.load(std::memory_order_acquire);
    if (before != applied_sequence_ && (before & 1U) == 0U) {
        std::array<Coefficients, band_count> snapshot{};
        for (std::size_t index = 0U; index < band_count; ++index) {
            const auto& band = bands_[index];
            snapshot[index] = {
                band.coefficient_enabled.load(std::memory_order_relaxed),
                band.b0.load(std::memory_order_relaxed),
                band.b1.load(std::memory_order_relaxed),
                band.b2.load(std::memory_order_relaxed),
                band.a1.load(std::memory_order_relaxed),
                band.a2.load(std::memory_order_relaxed)
            };
        }
        const auto after = publication_sequence_.load(std::memory_order_acquire);
        if (before == after) {
            for (std::size_t index = 0U; index < band_count; ++index) {
                if (!same_coefficients(active_coefficients_[index], snapshot[index])) {
                    previous_coefficients_[index] = active_coefficients_[index];
                    previous_states_[index] = states_[index];
                    if (!active_coefficients_[index].enabled &&
                        snapshot[index].enabled) {
                        states_[index] = {};
                    }
                    active_coefficients_[index] = snapshot[index];
                    transition_remaining_[index] = coefficient_transition_frames;
                }
            }
            applied_sequence_ = after;
        }
    }

    for (std::size_t band_index = 0U; band_index < band_count; ++band_index) {
        const auto& coefficients = active_coefficients_[band_index];
        const auto& previous = previous_coefficients_[band_index];
        auto remaining = transition_remaining_[band_index];
        if (!coefficients.enabled && remaining == 0U) continue;

        auto& left_state = states_[band_index][0U];
        auto& right_state = states_[band_index][1U];
        auto& previous_left_state = previous_states_[band_index][0U];
        auto& previous_right_state = previous_states_[band_index][1U];

        for (std::uint32_t frame = 0U; frame < frame_count; ++frame) {
            const float input_left = left[frame];
            const float input_right = right[frame];
            const float new_left = coefficients.enabled
                ? process_sample(input_left, coefficients, left_state)
                : input_left;
            const float new_right = coefficients.enabled
                ? process_sample(input_right, coefficients, right_state)
                : input_right;

            if (remaining > 0U) {
                const float old_left = previous.enabled
                    ? process_sample(input_left, previous, previous_left_state)
                    : input_left;
                const float old_right = previous.enabled
                    ? process_sample(input_right, previous, previous_right_state)
                    : input_right;
                const float progress =
                    static_cast<float>(coefficient_transition_frames - remaining + 1U) /
                    static_cast<float>(coefficient_transition_frames);
                left[frame] = old_left + (new_left - old_left) * progress;
                right[frame] = old_right + (new_right - old_right) * progress;
                --remaining;
            } else {
                left[frame] = new_left;
                right[frame] = new_right;
            }
        }
        transition_remaining_[band_index] = remaining;
    }
}

} // namespace vmsound::audio
