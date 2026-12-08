#include "audio/stereo_mixer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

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

[[nodiscard]] float to_finite_float(double value) noexcept {
    constexpr double maximum = static_cast<double>(std::numeric_limits<float>::max());
    if (std::isnan(value)) {
        return 0.0F;
    }
    if (!std::isfinite(value)) {
        return std::signbit(value)
            ? -std::numeric_limits<float>::max()
            : std::numeric_limits<float>::max();
    }
    return static_cast<float>(std::clamp(value, -maximum, maximum));
}

} // namespace

std::uint32_t MixerChannel::encode_float(float value) noexcept {
    return std::bit_cast<std::uint32_t>(value);
}

float MixerChannel::decode_float(std::uint32_t value) noexcept {
    return std::bit_cast<float>(value);
}

std::uint64_t MixerChannel::encode_float_pair(float left, float right) noexcept {
    return (static_cast<std::uint64_t>(encode_float(left)) << 32U) |
           static_cast<std::uint64_t>(encode_float(right));
}

void MixerChannel::set_gain_db(float decibels) noexcept {
    const float bounded = std::clamp(finite_or_zero(decibels), minimum_gain_db, maximum_gain_db);
    gain_bits_.store(encode_float(std::exp(bounded * decibels_to_nepers)),
                     std::memory_order_relaxed);
}

void MixerChannel::set_pan(float pan_value) noexcept {
    const float bounded = clamp_pan(pan_value);
    constexpr float half_pi = std::numbers::pi_v<float> * 0.5F;
    const float mono_angle = (bounded + 1.0F) * 0.25F * std::numbers::pi_v<float>;

    // Publish each left/right pair atomically so the callback never observes
    // mismatched coefficients while a pan control is being changed.
    pan_bits_.store(encode_float(bounded), std::memory_order_relaxed);
    mono_pan_gains_bits_.store(
        encode_float_pair(std::cos(mono_angle), std::sin(mono_angle)),
        std::memory_order_relaxed);
    stereo_pan_gains_bits_.store(
        encode_float_pair(
            bounded > 0.0F ? std::cos(bounded * half_pi) : 1.0F,
            bounded < 0.0F ? std::cos(-bounded * half_pi) : 1.0F),
        std::memory_order_relaxed);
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

MixerChannel& StereoMixer::channel(std::size_t index) {
    return channels_.at(index);
}

const MixerChannel& StereoMixer::channel(std::size_t index) const {
    return channels_.at(index);
}

void StereoMixer::clear_meters() noexcept {
    meter_window_peak_.fill(0.0);
    meter_window_square_sum_.fill(0.0);
    meter_window_frame_count_ = 0U;
    for (auto& channel_state : channels_) {
        channel_state.peak_bits_.store(MixerChannel::encode_float(0.0F),
                                       std::memory_order_relaxed);
        channel_state.rms_bits_.store(MixerChannel::encode_float(0.0F),
                                      std::memory_order_relaxed);
    }
}

void StereoMixer::begin_meter_window() noexcept {
    meter_window_active_ = true;
    clear_meters();
}

void StereoMixer::end_meter_window() noexcept {
    meter_window_active_ = false;
}

MixerProcessResult StereoMixer::process(
    const MixerChannelInput* inputs,
    std::size_t input_count,
    float* output_left,
    float* output_right,
    std::size_t frame_count) noexcept {
    const bool outputs_are_invalid = output_left == nullptr ||
                                     output_right == nullptr ||
                                     output_left == output_right;
    if (outputs_are_invalid) {
        if (output_left != nullptr) {
            std::fill_n(output_left, frame_count, 0.0F);
        }
        if (output_right != nullptr && output_right != output_left) {
            std::fill_n(output_right, frame_count, 0.0F);
        }
        clear_meters();
        return MixerProcessResult::InvalidOutputBuffers;
    }

    std::fill_n(output_left, frame_count, 0.0F);
    std::fill_n(output_right, frame_count, 0.0F);

    if (input_count > maximum_mixer_channels) {
        clear_meters();
        return MixerProcessResult::InputCountExceeded;
    }
    if (input_count > 0U && inputs == nullptr) {
        clear_meters();
        return MixerProcessResult::NullInputArray;
    }
    if (input_count == 0U || frame_count == 0U) {
        clear_meters();
        return MixerProcessResult::Processed;
    }

    const std::size_t count = input_count;

    std::array<bool, maximum_mixer_channels> valid_input{};
    std::array<bool, maximum_mixer_channels> muted{};
    std::array<bool, maximum_mixer_channels> solo{};
    std::array<bool, maximum_mixer_channels> active{};
    std::array<float, maximum_mixer_channels> left_gain{};
    std::array<float, maximum_mixer_channels> right_gain{};
    std::array<double, maximum_mixer_channels> peak{};
    std::array<double, maximum_mixer_channels> square_sum{};

    bool any_audible_solo = false;
    bool has_invalid_channel_input = false;
    for (std::size_t index = 0U; index < count; ++index) {
        const auto& input = inputs[index];
        valid_input[index] = input.left != nullptr &&
                             (input.mono || input.right != nullptr);
        has_invalid_channel_input = has_invalid_channel_input || !valid_input[index];
        muted[index] = channels_[index].muted_.load(std::memory_order_relaxed);
        solo[index] = channels_[index].solo_.load(std::memory_order_relaxed);

        // A muted or disconnected solo strip must not silence valid, audible
        // channels elsewhere in the mix.
        any_audible_solo = any_audible_solo ||
                           (valid_input[index] && !muted[index] && solo[index]);
    }

    for (std::size_t index = 0U; index < count; ++index) {
        active[index] = valid_input[index] && !muted[index] &&
                        (!any_audible_solo || solo[index]);
        if (!active[index]) {
            continue;
        }

        const float gain = MixerChannel::decode_float(
            channels_[index].gain_bits_.load(std::memory_order_relaxed));
        const bool mono = inputs[index].mono;
        const std::uint64_t pan_pair = (mono
            ? channels_[index].mono_pan_gains_bits_
            : channels_[index].stereo_pan_gains_bits_)
                .load(std::memory_order_relaxed);
        const float left_pan_gain = MixerChannel::decode_float(
            static_cast<std::uint32_t>(pan_pair >> 32U));
        const float right_pan_gain = MixerChannel::decode_float(
            static_cast<std::uint32_t>(pan_pair & 0xFFFFFFFFULL));

        left_gain[index] = gain * left_pan_gain;
        right_gain[index] = gain * right_pan_gain;
    }

    // Accumulate each output frame in double precision. This preserves useful
    // float headroom and prevents intermediate float overflow when many hot
    // channels are summed. The final float output is bounded to its finite range.
    for (std::size_t frame = 0U; frame < frame_count; ++frame) {
        double mix_left = 0.0;
        double mix_right = 0.0;

        for (std::size_t index = 0U; index < count; ++index) {
            if (!active[index]) {
                continue;
            }

            const auto& input = inputs[index];
            const double source_left = static_cast<double>(finite_or_zero(input.left[frame]));
            const double source_right = input.mono
                ? source_left
                : static_cast<double>(finite_or_zero(input.right[frame]));
            const double rendered_left = source_left * static_cast<double>(left_gain[index]);
            const double rendered_right = source_right * static_cast<double>(right_gain[index]);

            mix_left += rendered_left;
            mix_right += rendered_right;

            peak[index] = std::max(
                peak[index], std::max(std::fabs(rendered_left), std::fabs(rendered_right)));
            square_sum[index] +=
                (rendered_left * rendered_left + rendered_right * rendered_right) * 0.5;
        }

        output_left[frame] = to_finite_float(mix_left);
        output_right[frame] = to_finite_float(mix_right);
    }

    if (meter_window_active_) {
        const auto remaining_frames =
            std::numeric_limits<std::size_t>::max() - meter_window_frame_count_;
        meter_window_frame_count_ += std::min(frame_count, remaining_frames);

        for (std::size_t index = 0U; index < maximum_mixer_channels; ++index) {
            meter_window_peak_[index] = std::max(meter_window_peak_[index], peak[index]);
            meter_window_square_sum_[index] += square_sum[index];

            const double rms = meter_window_frame_count_ > 0U
                ? std::sqrt(meter_window_square_sum_[index] /
                            static_cast<double>(meter_window_frame_count_))
                : 0.0;
            channels_[index].peak_bits_.store(
                MixerChannel::encode_float(to_finite_float(meter_window_peak_[index])),
                std::memory_order_relaxed);
            channels_[index].rms_bits_.store(
                MixerChannel::encode_float(to_finite_float(rms)),
                std::memory_order_relaxed);
        }
    } else {
        for (std::size_t index = 0U; index < maximum_mixer_channels; ++index) {
            if (index < count && active[index]) {
                const double rms = std::sqrt(square_sum[index] /
                                             static_cast<double>(frame_count));
                channels_[index].peak_bits_.store(
                    MixerChannel::encode_float(to_finite_float(peak[index])),
                    std::memory_order_relaxed);
                channels_[index].rms_bits_.store(
                    MixerChannel::encode_float(to_finite_float(rms)),
                    std::memory_order_relaxed);
            } else {
                channels_[index].peak_bits_.store(MixerChannel::encode_float(0.0F),
                                                   std::memory_order_relaxed);
                channels_[index].rms_bits_.store(MixerChannel::encode_float(0.0F),
                                                  std::memory_order_relaxed);
            }
        }
    }

    return has_invalid_channel_input
        ? MixerProcessResult::InvalidChannelInput
        : MixerProcessResult::Processed;
}

} // namespace vmsound::audio
