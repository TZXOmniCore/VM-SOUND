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

inline constexpr std::size_t maximum_mixer_channels = 32U;

struct MixerChannelInput {
    const float* left{nullptr};
    const float* right{nullptr};
    bool mono{false};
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

    std::atomic<std::uint32_t> gain_bits_{encode_float(1.0F)};
    std::atomic<std::uint32_t> pan_bits_{encode_float(0.0F)};
    std::atomic<std::uint32_t> peak_bits_{encode_float(0.0F)};
    std::atomic<std::uint32_t> rms_bits_{encode_float(0.0F)};
    std::atomic<bool> muted_{false};
    std::atomic<bool> solo_{false};
};

class StereoMixer final {
public:
    [[nodiscard]] MixerChannel& channel(std::size_t index) noexcept;
    [[nodiscard]] const MixerChannel& channel(std::size_t index) const noexcept;

    // Sums up to 32 mono/stereo sources into a stereo bus. No allocation,
    // locking, I/O or exceptions occur here. Internal float headroom is retained;
    // clipping/limiting belongs to a later output/master stage.
    void process(
        const MixerChannelInput* inputs,
        std::size_t input_count,
        float* output_left,
        float* output_right,
        std::size_t frame_count) noexcept;

private:
    std::array<MixerChannel, maximum_mixer_channels> channels_{};
};

} // namespace vmsound::audio
