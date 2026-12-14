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

    const auto container_bits = format.bytes_per_sample * 8U;
    const auto valid_bits = format.valid_bits == 0U ? container_bits : format.valid_bits;
    const double sample = static_cast<double>(clip_integer_sample(input));
    const auto sign_bit = std::uint64_t{1} << (valid_bits - 1U);
    const auto positive_max = static_cast<std::int64_t>(sign_bit - 1U);
    const auto negative_min = -static_cast<std::int64_t>(sign_bit);
    const std::int64_t value = sample <= -1.0
        ? negative_min
        : static_cast<std::int64_t>(std::llround(
              sample * static_cast<double>(positive_max)));

    const auto valid_mask = (std::uint64_t{1} << valid_bits) - 1U;
    const auto encoded = (static_cast<std::uint64_t>(value) & valid_mask)
        << (container_bits - valid_bits);
    const auto bits = static_cast<std::uint32_t>(encoded);
    output[0] = static_cast<std::byte>(bits & 0xFFU);
    output[1] = static_cast<std::byte>((bits >> 8U) & 0xFFU);
    if (format.bytes_per_sample >= 3U) output[2] = static_cast<std::byte>((bits >> 16U) & 0xFFU);
    if (format.bytes_per_sample == 4U) output[3] = static_cast<std::byte>((bits >> 24U) & 0xFFU);
}

[[nodiscard]] bool is_valid_format(PcmSampleFormat format) noexcept {
    const auto bytes = expected_bytes(format.encoding);
    if (bytes == 0U || format.bytes_per_sample != bytes) return false;

    const auto container_bits = bytes * 8U;
    const auto valid_bits =
        format.valid_bits == 0U ? container_bits : format.valid_bits;
    if (format.encoding == PcmEncoding::Float32) {
        return valid_bits == 32U;
    }
    return valid_bits > 0U && valid_bits <= container_bits;
}

[[nodiscard]] float decode_sample(
    const std::byte* source,
    PcmSampleFormat format) noexcept {
    if (format.encoding == PcmEncoding::Float32) {
        const auto bits =
            static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[0])) |
            (static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[1])) << 8U) |
            (static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[2])) << 16U) |
            (static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[3])) << 24U);
        return finite_or_zero(std::bit_cast<float>(bits));
    }

    const auto container_bits = format.bytes_per_sample * 8U;
    const auto valid_bits =
        format.valid_bits == 0U ? container_bits : format.valid_bits;
    std::int64_t signed_value = 0;

    if (format.encoding == PcmEncoding::Signed16) {
        const std::uint16_t bits = static_cast<std::uint16_t>(
            static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[0])) |
            (static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[1])) << 8U));
        signed_value = std::bit_cast<std::int16_t>(bits);
    } else if (format.encoding == PcmEncoding::Signed24) {
        std::int32_t value =
            static_cast<std::int32_t>(std::to_integer<unsigned char>(source[0])) |
            (static_cast<std::int32_t>(std::to_integer<unsigned char>(source[1])) << 8U) |
            (static_cast<std::int32_t>(std::to_integer<unsigned char>(source[2])) << 16U);
        if ((value & 0x00800000) != 0) {
            value |= static_cast<std::int32_t>(0xFF000000U);
        }
        signed_value = value;
    } else {
        const auto bits =
            static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[0])) |
            (static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[1])) << 8U) |
            (static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[2])) << 16U) |
            (static_cast<std::uint32_t>(std::to_integer<unsigned char>(source[3])) << 24U);
        signed_value = std::bit_cast<std::int32_t>(bits);
    }

    const auto alignment_shift = container_bits - valid_bits;
    if (alignment_shift != 0U) {
        signed_value >>= alignment_shift;
    }
    const double scale =
        static_cast<double>(std::uint64_t{1} << (valid_bits - 1U));
    return static_cast<float>(static_cast<double>(signed_value) / scale);
}
} // namespace

bool convert_planar_float_to_interleaved(
    const float* const* input_channels,
    std::uint32_t channel_count,
    std::uint32_t frame_count,
    PcmSampleFormat format,
    std::byte* destination,
    std::size_t destination_capacity) noexcept {

    if (!is_valid_format(format) || channel_count == 0U) return false;
    if (frame_count == 0U) return true;
    if (input_channels == nullptr || destination == nullptr) return false;

    const auto bytes_per_sample = static_cast<std::size_t>(format.bytes_per_sample);
    if (static_cast<std::size_t>(channel_count) >
        std::numeric_limits<std::size_t>::max() / bytes_per_sample) {
        return false;
    }

    const auto bytes_per_frame =
        static_cast<std::size_t>(channel_count) * bytes_per_sample;
    if (static_cast<std::size_t>(frame_count) >
        std::numeric_limits<std::size_t>::max() / bytes_per_frame) {
        return false;
    }
    const auto required =
        static_cast<std::size_t>(frame_count) * bytes_per_frame;
    if (destination_capacity < required) return false;

    for (std::uint32_t channel = 0U; channel < channel_count; ++channel) {
        if (input_channels[channel] == nullptr) return false;
    }

    for (std::uint32_t frame = 0U; frame < frame_count; ++frame) {
        for (std::uint32_t channel = 0U; channel < channel_count; ++channel) {
            const auto offset =
                (static_cast<std::size_t>(frame) * channel_count + channel) *
                bytes_per_sample;
            write_sample(
                input_channels[channel][frame],
                format,
                destination + offset);
        }
    }
    return true;
}

bool convert_interleaved_to_planar_float(
    const std::byte* source,
    std::uint32_t channel_count,
    std::uint32_t frame_count,
    PcmSampleFormat format,
    float* const* destination_channels,
    std::size_t destination_capacity_frames) noexcept {
    if (!is_valid_format(format) || channel_count == 0U) return false;
    if (frame_count == 0U) return true;
    if (source == nullptr || destination_channels == nullptr ||
        destination_capacity_frames < frame_count) {
        return false;
    }

    const auto bytes_per_sample = static_cast<std::size_t>(format.bytes_per_sample);
    if (static_cast<std::size_t>(channel_count) >
        std::numeric_limits<std::size_t>::max() / bytes_per_sample) {
        return false;
    }
    const auto bytes_per_frame =
        static_cast<std::size_t>(channel_count) * bytes_per_sample;
    if (static_cast<std::size_t>(frame_count) >
        std::numeric_limits<std::size_t>::max() / bytes_per_frame) {
        return false;
    }

    for (std::uint32_t channel = 0U; channel < channel_count; ++channel) {
        if (destination_channels[channel] == nullptr) return false;
    }

    for (std::uint32_t frame = 0U; frame < frame_count; ++frame) {
        for (std::uint32_t channel = 0U; channel < channel_count; ++channel) {
            const auto sample_index =
                static_cast<std::size_t>(frame) * channel_count + channel;
            const auto byte_offset = sample_index * bytes_per_sample;
            destination_channels[channel][frame] =
                decode_sample(source + byte_offset, format);
        }
    }
    return true;
}

} // namespace vmsound::audio
