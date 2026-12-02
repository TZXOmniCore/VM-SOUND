#include "audio/pcm_conversion.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace vmsound::audio {
namespace {
std::uint32_t expected_bytes(PcmEncoding encoding) noexcept {
    switch (encoding) {
        case PcmEncoding::Float32: return 4U;
        case PcmEncoding::Signed16: return 2U;
        case PcmEncoding::Signed24: return 3U;
        case PcmEncoding::Signed32: return 4U;
    }
    return 0U;
}

float finite_or_zero(float sample) noexcept {
    return std::isfinite(sample) ? sample : 0.0F;
}

float clip_integer_sample(float sample) noexcept {
    return std::clamp(finite_or_zero(sample), -1.0F, 1.0F);
}

void write_sample(float input, PcmSampleFormat format, std::byte* output) noexcept {
    if (format.encoding == PcmEncoding::Float32) {
        // IEEE Float32 preserves headroom above 0 dBFS. Only non-finite values
        // are sanitized; integer PCM paths below are clipped to their ranges.
        const auto bits = std::bit_cast<std::uint32_t>(finite_or_zero(input));
        output[0] = static_cast<std::byte>(bits & 0xFFU);
        output[1] = static_cast<std::byte>((bits >> 8U) & 0xFFU);
        output[2] = static_cast<std::byte>((bits >> 16U) & 0xFFU);
        output[3] = static_cast<std::byte>((bits >> 24U) & 0xFFU);
        return;
    }

    const double sample = static_cast<double>(clip_integer_sample(input));
    std::int64_t value = 0;
    switch (format.encoding) {
        case PcmEncoding::Signed16:
            value = sample <= -1.0 ? -32768LL : static_cast<std::int64_t>(std::llround(sample * 32767.0));
            break;
        case PcmEncoding::Signed24:
            value = sample <= -1.0 ? -8388608LL : static_cast<std::int64_t>(std::llround(sample * 8388607.0));
            break;
        case PcmEncoding::Signed32:
            value = sample <= -1.0
                ? static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min())
                : static_cast<std::int64_t>(std::llround(sample * 2147483647.0));
            break;
        case PcmEncoding::Float32:
            return;
    }

    const auto bits = static_cast<std::uint32_t>(static_cast<std::int32_t>(value));
    output[0] = static_cast<std::byte>(bits & 0xFFU);
    output[1] = static_cast<std::byte>((bits >> 8U) & 0xFFU);
    if (format.bytes_per_sample >= 3U) output[2] = static_cast<std::byte>((bits >> 16U) & 0xFFU);
    if (format.bytes_per_sample == 4U) output[3] = static_cast<std::byte>((bits >> 24U) & 0xFFU);
}
} // namespace

bool convert_planar_float_to_interleaved(
    const float* const* input_channels,
    std::uint32_t channel_count,
    std::uint32_t frame_count,
    PcmSampleFormat format,
    std::byte* destination,
    std::size_t destination_capacity) noexcept {

    const auto bytes_per_sample = expected_bytes(format.encoding);
    if (bytes_per_sample == 0U || format.bytes_per_sample != bytes_per_sample || channel_count == 0U) {
        return false;
    }
    if (frame_count == 0U) return true;
    if (input_channels == nullptr || destination == nullptr) return false;
    if (channel_count > std::numeric_limits<std::size_t>::max() / bytes_per_sample) return false;

    const auto bytes_per_frame = static_cast<std::size_t>(channel_count) * bytes_per_sample;
    if (frame_count > std::numeric_limits<std::size_t>::max() / bytes_per_frame) return false;
    const auto required = static_cast<std::size_t>(frame_count) * bytes_per_frame;
    if (destination_capacity < required) return false;

    for (std::uint32_t channel = 0; channel < channel_count; ++channel) {
        if (input_channels[channel] == nullptr) return false;
    }

    for (std::uint32_t frame = 0; frame < frame_count; ++frame) {
        for (std::uint32_t channel = 0; channel < channel_count; ++channel) {
            const auto offset =
                (static_cast<std::size_t>(frame) * channel_count + channel) * bytes_per_sample;
            write_sample(input_channels[channel][frame], format, destination + offset);
        }
    }
    return true;
}
} // namespace vmsound::audio
