#pragma once

#include "core/result.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace vmsound::audio {

struct CompressorSettings final {
    bool enabled{false};
    float threshold_db{-18.0F};
    float ratio{4.0F};
    float attack_ms{10.0F};
    float release_ms{100.0F};
    float knee_db{6.0F};
    float makeup_gain_db{0.0F};
};

// Stereo-linked peak compressor. Timing coefficients and all settings are
// prepared on the control thread. process() contains only bounded arithmetic
// and lock-free configuration reads; it never allocates or takes a mutex.
class StereoCompressor final {
public:
    StereoCompressor() = default;
    StereoCompressor(const StereoCompressor&) = delete;
    StereoCompressor& operator=(const StereoCompressor&) = delete;

    [[nodiscard]] core::Result<void> prepare(double sample_rate);
    void release() noexcept;

    [[nodiscard]] core::Result<void> set_settings(
        const CompressorSettings& settings);
    [[nodiscard]] CompressorSettings settings() const noexcept;

    // Applies one linked gain envelope to both in-place planar channels.
    void process(float* left, float* right, std::uint32_t frame_count) noexcept;

private:
    struct RuntimeSettings final {
        bool enabled{false};
        float threshold_db{-18.0F};
        float inverse_ratio{0.25F};
        float attack_coefficient{0.0F};
        float release_coefficient{0.0F};
        float knee_db{6.0F};
        float makeup_gain_db{0.0F};
    };

    struct AtomicSettings final {
        std::atomic<bool> enabled{false};
        std::atomic<float> threshold_db{-18.0F};
        std::atomic<float> ratio{4.0F};
        std::atomic<float> attack_ms{10.0F};
        std::atomic<float> release_ms{100.0F};
        std::atomic<float> knee_db{6.0F};
        std::atomic<float> makeup_gain_db{0.0F};
        std::atomic<float> inverse_ratio{0.25F};
        std::atomic<float> attack_coefficient{0.0F};
        std::atomic<float> release_coefficient{0.0F};
    };

    [[nodiscard]] static bool validate(
        const CompressorSettings& settings) noexcept;
    [[nodiscard]] static bool make_runtime_settings(
        const CompressorSettings& settings,
        double sample_rate,
        RuntimeSettings& runtime) noexcept;
    static void store_settings(
        AtomicSettings& destination,
        const CompressorSettings& settings,
        const RuntimeSettings& runtime) noexcept;
    [[nodiscard]] CompressorSettings load_control_settings() const noexcept;
    [[nodiscard]] RuntimeSettings load_runtime_settings() const noexcept;
    [[nodiscard]] static float amplitude_to_db(float amplitude) noexcept;
    [[nodiscard]] static float db_to_linear_gain(float decibels) noexcept;
    [[nodiscard]] static float gain_reduction_db(
        float level_db, const RuntimeSettings& settings) noexcept;

    AtomicSettings published_{};
    mutable std::mutex writer_mutex_;
    std::atomic<std::uint64_t> publication_sequence_{0U};
    RuntimeSettings active_{};
    std::uint64_t applied_sequence_{0U}; // Audio-thread-owned after prepare().
    double sample_rate_{48000.0}; // Last prepared/negotiated rate.
    float envelope_{0.0F}; // Audio-thread-owned detector state.
    bool prepared_{false}; // Changed only while callback delivery is quiescent.
};

} // namespace vmsound::audio
