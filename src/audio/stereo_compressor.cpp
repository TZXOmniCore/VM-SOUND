#include "audio/stereo_compressor.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace vmsound::audio {
namespace {

static_assert(std::atomic<float>::is_always_lock_free,
              "Compressor settings require lock-free float atomics.");
static_assert(std::atomic<bool>::is_always_lock_free,
              "Compressor enable state requires lock-free boolean atomics.");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Compressor publication requires lock-free 64-bit atomics.");

constexpr float minimum_threshold_db = -60.0F;
constexpr float maximum_threshold_db = 0.0F;
constexpr float minimum_ratio = 1.0F;
constexpr float maximum_ratio = 20.0F;
constexpr float minimum_attack_ms = 0.1F;
constexpr float maximum_attack_ms = 100.0F;
constexpr float minimum_release_ms = 10.0F;
constexpr float maximum_release_ms = 1000.0F;
constexpr float maximum_knee_db = 24.0F;
constexpr float minimum_makeup_db = -24.0F;
constexpr float maximum_makeup_db = 24.0F;
constexpr float minimum_detectable_amplitude = 1.0e-6F;
constexpr float maximum_detector_db = 24.0F;
constexpr float decibels_per_octave = 6.020599913279624F;
constexpr float inverse_decibels_per_octave = 1.0F / decibels_per_octave;
constexpr float ln2 = 0.6931471805599453F;
constexpr float two_over_ln2 = 2.0F / ln2;

} // namespace

bool StereoCompressor::validate(const CompressorSettings& settings) noexcept {
    return std::isfinite(settings.threshold_db) &&
        settings.threshold_db >= minimum_threshold_db &&
        settings.threshold_db <= maximum_threshold_db &&
        std::isfinite(settings.ratio) &&
        settings.ratio >= minimum_ratio &&
        settings.ratio <= maximum_ratio &&
        std::isfinite(settings.attack_ms) &&
        settings.attack_ms >= minimum_attack_ms &&
        settings.attack_ms <= maximum_attack_ms &&
        std::isfinite(settings.release_ms) &&
        settings.release_ms >= minimum_release_ms &&
        settings.release_ms <= maximum_release_ms &&
        std::isfinite(settings.knee_db) &&
        settings.knee_db >= 0.0F &&
        settings.knee_db <= maximum_knee_db &&
        std::isfinite(settings.makeup_gain_db) &&
        settings.makeup_gain_db >= minimum_makeup_db &&
        settings.makeup_gain_db <= maximum_makeup_db;
}

bool StereoCompressor::make_runtime_settings(
    const CompressorSettings& settings,
    double sample_rate,
    RuntimeSettings& runtime) noexcept {
    if (!validate(settings) || !std::isfinite(sample_rate) ||
        sample_rate < 8000.0 || sample_rate > 384000.0) {
        return false;
    }

    const double attack_seconds =
        static_cast<double>(settings.attack_ms) * 0.001;
    const double release_seconds =
        static_cast<double>(settings.release_ms) * 0.001;
    runtime = {
        settings.enabled,
        settings.threshold_db,
        1.0F / settings.ratio,
        static_cast<float>(std::exp(-1.0 / (attack_seconds * sample_rate))),
        static_cast<float>(std::exp(-1.0 / (release_seconds * sample_rate))),
        settings.knee_db,
        settings.makeup_gain_db
    };
    return std::isfinite(runtime.attack_coefficient) &&
        std::isfinite(runtime.release_coefficient);
}

void StereoCompressor::store_settings(
    AtomicSettings& destination,
    const CompressorSettings& settings,
    const RuntimeSettings& runtime) noexcept {
    destination.enabled.store(settings.enabled, std::memory_order_relaxed);
    destination.threshold_db.store(settings.threshold_db, std::memory_order_relaxed);
    destination.ratio.store(settings.ratio, std::memory_order_relaxed);
    destination.attack_ms.store(settings.attack_ms, std::memory_order_relaxed);
    destination.release_ms.store(settings.release_ms, std::memory_order_relaxed);
    destination.knee_db.store(settings.knee_db, std::memory_order_relaxed);
    destination.makeup_gain_db.store(settings.makeup_gain_db, std::memory_order_relaxed);
    destination.inverse_ratio.store(runtime.inverse_ratio, std::memory_order_relaxed);
    destination.attack_coefficient.store(
        runtime.attack_coefficient, std::memory_order_relaxed);
    destination.release_coefficient.store(
        runtime.release_coefficient, std::memory_order_relaxed);
}

CompressorSettings StereoCompressor::load_control_settings() const noexcept {
    return {
        published_.enabled.load(std::memory_order_relaxed),
        published_.threshold_db.load(std::memory_order_relaxed),
        published_.ratio.load(std::memory_order_relaxed),
        published_.attack_ms.load(std::memory_order_relaxed),
        published_.release_ms.load(std::memory_order_relaxed),
        published_.knee_db.load(std::memory_order_relaxed),
        published_.makeup_gain_db.load(std::memory_order_relaxed)
    };
}

StereoCompressor::RuntimeSettings
StereoCompressor::load_runtime_settings() const noexcept {
    return {
        published_.enabled.load(std::memory_order_relaxed),
        published_.threshold_db.load(std::memory_order_relaxed),
        published_.inverse_ratio.load(std::memory_order_relaxed),
        published_.attack_coefficient.load(std::memory_order_relaxed),
        published_.release_coefficient.load(std::memory_order_relaxed),
        published_.knee_db.load(std::memory_order_relaxed),
        published_.makeup_gain_db.load(std::memory_order_relaxed)
    };
}

float StereoCompressor::amplitude_to_db(float amplitude) noexcept {
    if (!std::isfinite(amplitude) || amplitude <= minimum_detectable_amplitude) {
        return -120.0F;
    }

    const auto bits = std::bit_cast<std::uint32_t>(amplitude);
    const auto exponent_bits = static_cast<int>((bits >> 23U) & 0xFFU);
    if (exponent_bits == 0 || exponent_bits == 0xFF) return -120.0F;

    const int exponent = exponent_bits - 127;
    const auto mantissa_bits = bits & 0x007FFFFFU;
    const float mantissa = 1.0F +
        static_cast<float>(mantissa_bits) * (1.0F / 8388608.0F);
    const float y = (mantissa - 1.0F) / (mantissa + 1.0F);
    const float y2 = y * y;
    // atanh(y) = y * (1 + y^2/3 + y^4/5 + ...).
    // Horner form keeps the fixed-cost approximation readable and auditable.
    float series = 1.0F / 11.0F;
    series = (1.0F / 9.0F) + y2 * series;
    series = (1.0F / 7.0F) + y2 * series;
    series = (1.0F / 5.0F) + y2 * series;
    series = (1.0F / 3.0F) + y2 * series;
    series = 1.0F + y2 * series;
    const float logarithm = two_over_ln2 * y * series;
    return std::clamp(
        (static_cast<float>(exponent) + logarithm) * decibels_per_octave,
        -120.0F,
        maximum_detector_db);
}

float StereoCompressor::db_to_linear_gain(float decibels) noexcept {
    const float log2_gain = decibels * inverse_decibels_per_octave;
    int exponent = static_cast<int>(log2_gain);
    if (log2_gain < static_cast<float>(exponent)) --exponent;
    const float fraction = log2_gain - static_cast<float>(exponent);
    const float x = fraction * ln2;
    const float x2 = x * x;
    const float mantissa = 1.0F + x + x2 * (0.5F + x * (
        1.0F / 6.0F + x * (1.0F / 24.0F + x * (
        1.0F / 120.0F + x * (1.0F / 720.0F)))));
    if (exponent < -126) return 0.0F;
    if (exponent > 127) return std::numeric_limits<float>::max();
    const auto exponent_field = static_cast<std::uint32_t>(exponent + 127);
    const float scale = std::bit_cast<float>(exponent_field << 23U);
    return mantissa * scale;
}

float StereoCompressor::gain_reduction_db(
    float level_db,
    const RuntimeSettings& settings) noexcept {
    const float over_threshold = level_db - settings.threshold_db;
    const float slope = settings.inverse_ratio - 1.0F;
    if (settings.knee_db <= 0.0F) {
        return over_threshold > 0.0F ? slope * over_threshold : 0.0F;
    }

    const float half_knee = settings.knee_db * 0.5F;
    if (over_threshold <= -half_knee) return 0.0F;
    if (over_threshold >= half_knee) return slope * over_threshold;

    const float knee_position = over_threshold + half_knee;
    return slope * knee_position * knee_position / (2.0F * settings.knee_db);
}

core::Result<void> StereoCompressor::prepare(double sample_rate) {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    const auto control = load_control_settings();
    RuntimeSettings runtime;
    if (!make_runtime_settings(control, sample_rate, runtime)) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Compressor parameters or sample rate are outside the supported range.");
    }

    sample_rate_ = sample_rate;
    publication_sequence_.fetch_add(1U, std::memory_order_acq_rel);
    store_settings(published_, control, runtime);
    applied_sequence_ =
        publication_sequence_.fetch_add(1U, std::memory_order_release) + 1U;
    active_ = runtime;
    envelope_ = 0.0F;
    prepared_ = true;
    return core::Result<void>::success();
}

void StereoCompressor::release() noexcept {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    prepared_ = false;
    active_ = {};
    envelope_ = 0.0F;
    applied_sequence_ = publication_sequence_.load(std::memory_order_acquire);
}

core::Result<void> StereoCompressor::set_settings(
    const CompressorSettings& settings) {
    if (!validate(settings)) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Compressor threshold, ratio, attack, release, knee or makeup gain is out of range.");
    }

    std::lock_guard<std::mutex> lock(writer_mutex_);
    RuntimeSettings runtime;
    if (!make_runtime_settings(settings, sample_rate_, runtime)) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Compressor settings are incompatible with the last prepared sample rate.");
    }

    publication_sequence_.fetch_add(1U, std::memory_order_acq_rel);
    store_settings(published_, settings, runtime);
    publication_sequence_.fetch_add(1U, std::memory_order_release);
    return core::Result<void>::success();
}

CompressorSettings StereoCompressor::settings() const noexcept {
    for (unsigned attempt = 0U; attempt < 3U; ++attempt) {
        const auto before = publication_sequence_.load(std::memory_order_acquire);
        if ((before & 1U) != 0U) continue;
        const auto result = load_control_settings();
        const auto after = publication_sequence_.load(std::memory_order_acquire);
        if (before == after) return result;
    }
    return {};
}

void StereoCompressor::process(
    float* left,
    float* right,
    std::uint32_t frame_count) noexcept {
    if (!prepared_ || left == nullptr || right == nullptr || left == right ||
        frame_count == 0U) {
        return;
    }

    const auto before = publication_sequence_.load(std::memory_order_acquire);
    if (before != applied_sequence_ && (before & 1U) == 0U) {
        const auto after_snapshot = load_runtime_settings();
        const auto after = publication_sequence_.load(std::memory_order_acquire);
        if (before == after) {
            active_ = after_snapshot;
            applied_sequence_ = after;
        }
    }

    for (std::uint32_t frame = 0U; frame < frame_count; ++frame) {
        const float input_left = std::isfinite(left[frame]) ? left[frame] : 0.0F;
        const float input_right = std::isfinite(right[frame]) ? right[frame] : 0.0F;
        const float detector = std::max(
            std::fabs(input_left), std::fabs(input_right));
        const float coefficient = detector > envelope_
            ? active_.attack_coefficient
            : active_.release_coefficient;
        envelope_ = detector + coefficient * (envelope_ - detector);
        if (!std::isfinite(envelope_) || envelope_ < 0.0F) envelope_ = 0.0F;

        if (!active_.enabled) {
            left[frame] = input_left;
            right[frame] = input_right;
            continue;
        }

        const float level_db = amplitude_to_db(envelope_);
        const float total_gain_db =
            gain_reduction_db(level_db, active_) + active_.makeup_gain_db;
        const float gain = db_to_linear_gain(total_gain_db);
        left[frame] = input_left * gain;
        right[frame] = input_right * gain;
        if (!std::isfinite(left[frame])) left[frame] = 0.0F;
        if (!std::isfinite(right[frame])) right[frame] = 0.0F;
    }
}

} // namespace vmsound::audio
