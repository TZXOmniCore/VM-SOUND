#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace vmsound::audio {

static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
              "Mixer parameter publication requires lock-free 32-bit atomics.");
static_assert(std::atomic<bool>::is_always_lock_free,
              "Mixer switch publication requires lock-free boolean atomics.");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Atomic stereo pan publication requires lock-free 64-bit atomics.");

inline constexpr std::size_t maximum_mixer_channels = 32U;

struct MixerChannelInput {
    const float* left{nullptr};
    const float* right{nullptr};
    bool mono{false};
};

enum class MixerProcessResult : std::uint8_t {
    Processed,
    InvalidOutputBuffers,
    NullInputArray,
    InputCountExceeded,
    InvalidChannelInput
};

class MixerChannel final {
public:
    MixerChannel() noexcept = default;

    // Control-thread parameter writes are lock-free and may occur while rendering.
    // Gain is accepted in dB and bounded to [-90, +12] dB.
    void set_gain_db(float decibels) noexcept;
    void set_pan(float pan) noexcept;
    void set_muted(bool muted) noexcept;
    void set_solo(bool solo) noexcept;

    [[nodiscard]] float gain_db() const noexcept;
    [[nodiscard]] float pan() const noexcept;
    [[nodiscard]] bool muted() const noexcept;
    [[nodiscard]] bool solo() const noexcept;
    [[nodiscard]] float peak_level() const noexcept;
    [[nodiscard]] float rms_level() const noexcept;

private:
    friend class StereoMixer;

    static std::uint32_t encode_float(float value) noexcept;
    static float decode_float(std::uint32_t value) noexcept;
    static std::uint64_t encode_float_pair(float left, float right) noexcept;

    std::atomic<std::uint32_t> gain_bits_{encode_float(1.0F)};
    std::atomic<std::uint32_t> pan_bits_{encode_float(0.0F)};
    std::atomic<std::uint64_t> mono_pan_gains_bits_{
        encode_float_pair(0.70710678F, 0.70710678F)};
    std::atomic<std::uint64_t> stereo_pan_gains_bits_{
        encode_float_pair(1.0F, 1.0F)};
    std::atomic<std::uint32_t> peak_bits_{encode_float(0.0F)};
    std::atomic<std::uint32_t> rms_bits_{encode_float(0.0F)};
    std::atomic<bool> muted_{false};
    std::atomic<bool> solo_{false};
};

class StereoMixer final {
public:
    // Invalid indices throw std::out_of_range. These accessors are intended for
    // control/setup code, not use as work inside the real-time sample loop.
    [[nodiscard]] MixerChannel& channel(std::size_t index);
    [[nodiscard]] const MixerChannel& channel(std::size_t index) const;

    // Sums up to 32 mono/stereo sources into a stereo bus. Excess inputs fail
    // closed with InputCountExceeded; malformed individual channels are skipped
    // and reported as InvalidChannelInput. The render path does not allocate,
    // lock, perform I/O or throw. Input sample ranges must not overlap either
    // output range, and the two output buffers must be distinct. Float
    // accumulation uses double precision; final output is bounded to Float32.
    [[nodiscard]] MixerProcessResult process(
        const MixerChannelInput* inputs,
        std::size_t input_count,
        float* output_left,
        float* output_right,
        std::size_t frame_count) noexcept;

private:
    friend class AudioGraphProcessor;

    void begin_meter_window() noexcept;
    void end_meter_window() noexcept;
    void clear_meters() noexcept;

    std::array<MixerChannel, maximum_mixer_channels> channels_{};
    std::array<double, maximum_mixer_channels> meter_window_peak_{};
    std::array<double, maximum_mixer_channels> meter_window_square_sum_{};
    std::size_t meter_window_frame_count_{0U};
    bool meter_window_active_{false}; // Audio-thread-only; graph brackets each device callback.
};

} // namespace vmsound::audio
