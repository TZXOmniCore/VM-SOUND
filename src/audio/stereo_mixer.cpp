#include "audio/stereo_mixer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace vmsound::audio {
namespace {

constexpr float minimum_gain_db = -90.0F;
constexpr float maximum_gain_db = 12.0F;
constexpr float decibels_to_nepers = 0.1151292546497022842F;

[[nodiscard]] float finite_or_zero(float value) noexcept {
    return std::isfinite(value) ? value : 0.0F;
}

[[nodiscard]] float clamp_pan(float value) noexcept {
    return std::clamp(finite_or_zero(value), -1.0F, 1.0F);
}

} // namespace

std::uint32_t MixerChannel::encode_float(float value) noexcept {
    return std::bit_cast<std::uint32_t>(value);
}

float MixerChannel::decode_float(std::uint32_t value) noexcept {
    return std::bit_cast<float>(value);
}

void MixerChannel::set_gain_db(float decibels) noexcept {
    const float bounded = std::clamp(finite_or_zero(decibels), minimum_gain_db, maximum_gain_db);
    gain_bits_.store(encode_float(std::exp(bounded * decibels_to_nepers)),
                     std::memory_order_relaxed);
}

void MixerChannel::set_pan(float pan_value) noexcept {
    pan_bits_.store(encode_float(clamp_pan(pan_value)), std::memory_order_relaxed);
}

void MixerChannel::set_muted(bool muted_value) noexcept {
    muted_.store(muted_value, std::memory_order_relaxed);
}

void MixerChannel::set_solo(bool solo_value) noexcept {
    solo_.store(solo_value, std::memory_order_relaxed);
}

float MixerChannel::gain_db() const noexcept {
    const float linear = decode_float(gain_bits_.load(std::memory_order_relaxed));
    return linear > 0.0F ? 20.0F * std::log10(linear) : minimum_gain_db;
}

float MixerChannel::pan() const noexcept {
    return decode_float(pan_bits_.load(std::memory_order_relaxed));
}

bool MixerChannel::muted() const noexcept {
    return muted_.load(std::memory_order_relaxed);
}

bool MixerChannel::solo() const noexcept {
    return solo_.load(std::memory_order_relaxed);
}

float MixerChannel::peak_level() const noexcept {
    return decode_float(peak_bits_.load(std::memory_order_relaxed));
}

float MixerChannel::rms_level() const noexcept {
    return decode_float(rms_bits_.load(std::memory_order_relaxed));
}

MixerChannel& StereoMixer::channel(std::size_t index) noexcept {
    return channels_[std::min(index, maximum_mixer_channels - 1U)];
}

const MixerChannel& StereoMixer::channel(std::size_t index) const noexcept {
    return channels_[std::min(index, maximum_mixer_channels - 1U)];
}

void StereoMixer::process(
    const MixerChannelInput* inputs,
    std::size_t input_count,
    float* output_left,
    float* output_right,
    std::size_t frame_count) noexcept {
    if (output_left == nullptr || output_right == nullptr) {
        // Clear any writable output and invalidate stale meters on a malformed
        // render request instead of leaving samples from a previous callback.
        if (output_left != nullptr) {
            std::fill_n(output_left, frame_count, 0.0F);
        }
        if (output_right != nullptr) {
            std::fill_n(output_right, frame_count, 0.0F);
        }
        for (auto& channel_state : channels_) {
            channel_state.peak_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
            channel_state.rms_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
        }
        return;
    }

    std::fill_n(output_left, frame_count, 0.0F);
    std::fill_n(output_right, frame_count, 0.0F);

    const std::size_t count = std::min(input_count, maximum_mixer_channels);
    if (inputs == nullptr || count == 0U || frame_count == 0U) {
        for (auto& channel_state : channels_) {
            channel_state.peak_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
            channel_state.rms_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
        }
        return;
    }

    bool any_solo = false;
    for (std::size_t index = 0U; index < count; ++index) {
        any_solo = any_solo || channels_[index].solo_.load(std::memory_order_relaxed);
    }

    constexpr float half_pi = std::numbers::pi_v<float> * 0.5F;
    for (std::size_t index = 0U; index < count; ++index) {
        auto& strip = channels_[index];
        const auto& input = inputs[index];
        if (input.left == nullptr || (!input.mono && input.right == nullptr)) {
            strip.peak_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
            strip.rms_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
            continue;
        }

        const bool muted = strip.muted_.load(std::memory_order_relaxed);
        const bool solo = strip.solo_.load(std::memory_order_relaxed);
        if (muted || (any_solo && !solo)) {
            strip.peak_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
            strip.rms_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
            continue;
        }

        const float gain = MixerChannel::decode_float(
            strip.gain_bits_.load(std::memory_order_relaxed));
        const float pan = MixerChannel::decode_float(
            strip.pan_bits_.load(std::memory_order_relaxed));

        // Mono uses constant-power panning. Stereo uses balance attenuation so
        // a centered stereo source retains its original image and level.
        const float left_pan_gain = input.mono
            ? std::cos((pan + 1.0F) * 0.25F * std::numbers::pi_v<float>)
            : (pan > 0.0F ? std::cos(pan * half_pi) : 1.0F);
        const float right_pan_gain = input.mono
            ? std::sin((pan + 1.0F) * 0.25F * std::numbers::pi_v<float>)
            : (pan < 0.0F ? std::cos(-pan * half_pi) : 1.0F);
        const float left_gain = gain * left_pan_gain;
        const float right_gain = gain * right_pan_gain;

        float peak = 0.0F;
        double square_sum = 0.0;
        for (std::size_t frame = 0U; frame < frame_count; ++frame) {
            const float source_left = finite_or_zero(input.left[frame]);
            const float source_right = input.mono
                ? source_left
                : finite_or_zero(input.right[frame]);
            const float rendered_left = source_left * left_gain;
            const float rendered_right = source_right * right_gain;
            output_left[frame] += rendered_left;
            output_right[frame] += rendered_right;

            const float channel_peak = std::max(std::fabs(rendered_left), std::fabs(rendered_right));
            peak = std::max(peak, channel_peak);
            square_sum += (static_cast<double>(rendered_left) * rendered_left +
                           static_cast<double>(rendered_right) * rendered_right) * 0.5;
        }

        const float rms = static_cast<float>(std::sqrt(square_sum / static_cast<double>(frame_count)));
        strip.peak_bits_.store(MixerChannel::encode_float(peak), std::memory_order_relaxed);
        strip.rms_bits_.store(MixerChannel::encode_float(rms), std::memory_order_relaxed);
    }

    for (std::size_t index = count; index < maximum_mixer_channels; ++index) {
        channels_[index].peak_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
        channels_[index].rms_bits_.store(MixerChannel::encode_float(0.0F), std::memory_order_relaxed);
    }
}

} // namespace vmsound::audio
