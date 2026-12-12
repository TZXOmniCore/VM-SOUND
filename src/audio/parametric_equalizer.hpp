#pragma once

#include "core/result.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>

namespace vmsound::audio {

struct ParametricEqBandSettings final {
    bool enabled{false};
    float frequency_hz{1000.0F};
    float gain_db{0.0F};
    float q{0.70710678F};
};

// Stereo eight-band peaking equalizer. Coefficients are calculated and
// published on the control thread; process() performs bounded, allocation-free
// filtering and never acquires the writer mutex.
class ParametricEqualizer final {
public:
    static constexpr std::size_t band_count = 8U;

    ParametricEqualizer() = default;
    ParametricEqualizer(const ParametricEqualizer&) = delete;
    ParametricEqualizer& operator=(const ParametricEqualizer&) = delete;

    [[nodiscard]] core::Result<void> prepare(double sample_rate);
    void release() noexcept;

    // Safe to call from the UI/control thread while audio is running.
    [[nodiscard]] core::Result<void> set_band(
        std::size_t index, const ParametricEqBandSettings& settings);
    [[nodiscard]] std::optional<ParametricEqBandSettings> band(
        std::size_t index) const noexcept;

    // In-place planar stereo processing. Invalid/aliased channel pointers and
    // calls made before prepare() are safe no-ops.
    void process(float* left, float* right, std::uint32_t frame_count) noexcept;

private:
    struct Coefficients final {
        bool enabled{false};
        float b0{1.0F};
        float b1{0.0F};
        float b2{0.0F};
        float a1{0.0F};
        float a2{0.0F};
    };

    struct AtomicBand final {
        std::atomic<bool> enabled{false};
        std::atomic<float> frequency_hz{1000.0F};
        std::atomic<float> gain_db{0.0F};
        std::atomic<float> q{0.70710678F};
        std::atomic<bool> coefficient_enabled{false};
        std::atomic<float> b0{1.0F};
        std::atomic<float> b1{0.0F};
        std::atomic<float> b2{0.0F};
        std::atomic<float> a1{0.0F};
        std::atomic<float> a2{0.0F};
    };

    struct BiquadState final {
        float z1{0.0F};
        float z2{0.0F};
    };

    [[nodiscard]] static bool calculate_coefficients(
        const ParametricEqBandSettings& settings,
        double sample_rate,
        Coefficients& coefficients) noexcept;
    [[nodiscard]] static float process_sample(
        float input,
        const Coefficients& coefficients,
        BiquadState& state) noexcept;
    [[nodiscard]] static bool same_coefficients(
        const Coefficients& left,
        const Coefficients& right) noexcept;
    [[nodiscard]] ParametricEqBandSettings load_settings(
        std::size_t index) const noexcept;
    void store_coefficients(
        std::size_t index, const Coefficients& coefficients) noexcept;

    std::array<AtomicBand, band_count> bands_{};
    static constexpr std::uint32_t coefficient_transition_frames = 128U;

    std::array<Coefficients, band_count> active_coefficients_{};
    std::array<Coefficients, band_count> previous_coefficients_{};
    std::array<std::array<BiquadState, 2U>, band_count> states_{};
    std::array<std::array<BiquadState, 2U>, band_count> previous_states_{};
    std::array<std::uint32_t, band_count> transition_remaining_{};
    mutable std::mutex writer_mutex_;
    std::atomic<std::uint64_t> publication_sequence_{0U};
    std::uint64_t applied_sequence_{0U}; // Audio-thread-owned after prepare().
    double sample_rate_{48000.0}; // Last prepared rate; retained after release for stopped-state validation.
    bool prepared_{false}; // Changed only while callback delivery is quiescent.
};

} // namespace vmsound::audio
