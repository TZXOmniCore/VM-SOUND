#pragma once

#include <cstddef>
#include <cstdint>

namespace vmsound::audio {

enum class PcmEncoding {
    Float32,
    Signed16,
    Signed24,
    Signed32
};

struct PcmSampleFormat {
    PcmEncoding encoding{PcmEncoding::Float32};
    std::uint32_t bytes_per_sample{4};
    // Zero means all container bits are valid. Extensible PCM may carry fewer
    // valid bits, left-aligned in the byte-sized container.
    std::uint32_t valid_bits{0};
};

// Converts planar float channels to interleaved little-endian PCM without
// allocating memory. Returns false for invalid pointers, sample formats or
// insufficient destination capacity. Suitable for a preallocated audio thread.
[[nodiscard]] bool convert_planar_float_to_interleaved(
    const float* const* input_channels,
    std::uint32_t channel_count,
    std::uint32_t frame_count,
    PcmSampleFormat format,
    std::byte* destination,
    std::size_t destination_capacity) noexcept;

// Converts interleaved little-endian Float32/PCM capture data into planar float
// buffers. The caller owns and preallocates every destination channel.
[[nodiscard]] bool convert_interleaved_to_planar_float(
    const std::byte* source,
    std::uint32_t channel_count,
    std::uint32_t frame_count,
    PcmSampleFormat format,
    float* const* destination_channels,
    std::size_t destination_capacity_frames) noexcept;

} // namespace vmsound::audio
