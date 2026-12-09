#include "audio/aiff_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace vmsound::audio {
namespace {

using core::ErrorCode;
using core::Result;

struct ChunkView final {
    std::size_t offset{0U};
    std::size_t size{0U};
};

[[nodiscard]] std::uint8_t read_u8(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    if (offset >= bytes.size()) return 0U;
    return std::to_integer<std::uint8_t>(bytes[offset]);
}

[[nodiscard]] std::uint16_t read_be_u16(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 2U) return 0U;
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(read_u8(bytes, offset)) << 8U) |
        static_cast<std::uint16_t>(read_u8(bytes, offset + 1U)));
}

[[nodiscard]] std::uint32_t read_be_u32(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 4U) return 0U;
    return (static_cast<std::uint32_t>(read_u8(bytes, offset)) << 24U) |
        (static_cast<std::uint32_t>(read_u8(bytes, offset + 1U)) << 16U) |
        (static_cast<std::uint32_t>(read_u8(bytes, offset + 2U)) << 8U) |
        static_cast<std::uint32_t>(read_u8(bytes, offset + 3U));
}

[[nodiscard]] std::uint64_t read_be_u64(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 8U) return 0U;
    std::uint64_t value = 0U;
    for (std::size_t index = 0U; index < 8U; ++index) {
        value = (value << 8U) | read_u8(bytes, offset + index);
    }
    return value;
}

[[nodiscard]] bool has_tag(
    std::span<const std::byte> bytes,
    std::size_t offset,
    const char* tag) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 4U) return false;
    for (std::size_t index = 0U; index < 4U; ++index) {
        if (read_u8(bytes, offset + index) !=
            static_cast<std::uint8_t>(tag[index])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<DecodedAudioClip> parse_error(const char* message) {
    return Result<DecodedAudioClip>::failure(ErrorCode::Parse, message);
}

[[nodiscard]] Result<DecodedAudioClip> validation_error(const char* message) {
    return Result<DecodedAudioClip>::failure(ErrorCode::Validation, message);
}

[[nodiscard]] Result<std::uint32_t> decode_extended_sample_rate(
    std::span<const std::byte> bytes,
    std::size_t offset) {
    const auto sign_exponent = read_be_u16(bytes, offset);
    const bool negative = (sign_exponent & 0x8000U) != 0U;
    const auto exponent = static_cast<std::uint16_t>(sign_exponent & 0x7FFFU);
    const auto mantissa = read_be_u64(bytes, offset + 2U);

    if (negative || exponent == 0U || exponent == 0x7FFFU ||
        (mantissa & (std::uint64_t{1U} << 63U)) == 0U) {
        return Result<std::uint32_t>::failure(
            ErrorCode::Validation,
            "AIFF sample rate is not a positive normalized 80-bit extended value.");
    }

    const auto fraction = static_cast<long double>(mantissa) /
        std::ldexp(1.0L, 63);
    const auto value = std::ldexp(
        fraction,
        static_cast<int>(exponent) - 16383);
    if (!std::isfinite(value) || value < 8000.0L || value > 384000.0L) {
        return Result<std::uint32_t>::failure(
            ErrorCode::Validation,
            "AIFF sample rate must be between 8 kHz and 384 kHz.");
    }

    const auto rounded = std::round(value);
    if (std::fabs(value - rounded) > 0.001L) {
        return Result<std::uint32_t>::failure(
            ErrorCode::Validation,
            "Fractional AIFF sample rates are not supported by the project clock.");
    }

    return Result<std::uint32_t>::success(
        static_cast<std::uint32_t>(rounded));
}

[[nodiscard]] float decode_signed_pcm(
    std::uint32_t raw,
    std::uint16_t significant_bits,
    std::uint32_t container_bits) noexcept {
    const auto padding_bits = container_bits -
        static_cast<std::uint32_t>(significant_bits);
    const auto sample = static_cast<std::uint64_t>(raw) >> padding_bits;
    const auto sign_bit = std::uint64_t{1U} << (significant_bits - 1U);
    const auto modulus = std::uint64_t{1U} << significant_bits;

    auto signed_sample = static_cast<std::int64_t>(sample);
    if ((sample & sign_bit) != 0U) {
        signed_sample -= static_cast<std::int64_t>(modulus);
    }

    const auto divisor = static_cast<double>(sign_bit);
    return static_cast<float>(
        static_cast<double>(signed_sample) / divisor);
}

[[nodiscard]] std::uint32_t read_sample_be(
    std::span<const std::byte> bytes,
    std::size_t offset,
    std::uint32_t sample_bytes) noexcept {
    std::uint32_t raw = 0U;
    for (std::uint32_t index = 0U; index < sample_bytes; ++index) {
        raw = (raw << 8U) | read_u8(
            bytes, offset + static_cast<std::size_t>(index));
    }
    return raw;
}

} // namespace

Result<DecodedAudioClip> decode_aiff(
    std::span<const std::byte> file_bytes,
    AudioDecodeOptions options) {
    if (options.max_file_bytes == 0U ||
        options.max_decoded_bytes == 0U ||
        options.max_channels == 0U || options.max_channels > 64U) {
        return validation_error(
            "AIFF decoder limits must be non-zero and max_channels cannot exceed 64.");
    }
    if (file_bytes.size() > options.max_file_bytes) {
        return validation_error("AIFF file exceeds the configured input-size limit.");
    }
    if (file_bytes.size() < 12U) {
        return parse_error("AIFF file is shorter than its FORM header.");
    }
    if (!has_tag(file_bytes, 0U, "FORM")) {
        return validation_error("File is not an IFF FORM container.");
    }
    if (has_tag(file_bytes, 8U, "AIFC")) {
        return validation_error(
            "AIFF-C is not supported; only uncompressed AIFF PCM is accepted.");
    }
    if (!has_tag(file_bytes, 8U, "AIFF")) {
        return parse_error("IFF FORM container is not an AIFF file.");
    }

    const auto form_size = static_cast<std::size_t>(
        read_be_u32(file_bytes, 4U));
    if (form_size < 4U ||
        form_size > std::numeric_limits<std::size_t>::max() - 8U) {
        return parse_error("AIFF FORM size is invalid.");
    }
    const auto form_end = 8U + form_size;
    if (form_end > file_bytes.size() || form_end < 12U) {
        return parse_error("AIFF FORM boundary exceeds the available file data.");
    }

    std::optional<ChunkView> common_chunk;
    std::optional<ChunkView> sound_chunk;
    std::size_t cursor = 12U;
    while (cursor < form_end) {
        if (form_end - cursor < 8U) {
            return parse_error("AIFF chunk header is truncated.");
        }

        const auto payload_offset = cursor + 8U;
        const auto chunk_size = static_cast<std::size_t>(
            read_be_u32(file_bytes, cursor + 4U));
        if (chunk_size > form_end - payload_offset) {
            return parse_error("AIFF chunk exceeds the declared FORM boundary.");
        }

        if (has_tag(file_bytes, cursor, "COMM")) {
            if (common_chunk.has_value()) {
                return parse_error("AIFF contains multiple COMM chunks.");
            }
            common_chunk = ChunkView{payload_offset, chunk_size};
        } else if (has_tag(file_bytes, cursor, "SSND")) {
            if (sound_chunk.has_value()) {
                return parse_error("AIFF contains multiple SSND chunks.");
            }
            sound_chunk = ChunkView{payload_offset, chunk_size};
        }

        const auto chunk_end = payload_offset + chunk_size;
        const auto padded_end = chunk_end + (chunk_size & 1U);
        if (padded_end > form_end) {
            return parse_error("AIFF odd-sized chunk is missing its pad byte.");
        }
        cursor = padded_end;
    }

    if (!common_chunk.has_value()) return parse_error("AIFF COMM chunk is missing.");
    if (!sound_chunk.has_value()) return parse_error("AIFF SSND chunk is missing.");
    if (common_chunk->size < 18U) {
        return parse_error("AIFF COMM chunk is shorter than 18 bytes.");
    }
    if (sound_chunk->size < 8U) {
        return parse_error("AIFF SSND chunk is shorter than its offset and block-size fields.");
    }

    const auto channels = read_be_u16(file_bytes, common_chunk->offset);
    const auto declared_frames = read_be_u32(file_bytes, common_chunk->offset + 2U);
    const auto significant_bits = read_be_u16(file_bytes, common_chunk->offset + 6U);
    const auto decoded_rate = decode_extended_sample_rate(
        file_bytes, common_chunk->offset + 8U);
    if (!decoded_rate) {
        return Result<DecodedAudioClip>::failure(
            decoded_rate.error().code, decoded_rate.error().message);
    }
    if (channels == 0U || channels > options.max_channels || channels > 64U) {
        return validation_error("AIFF channel count is outside the configured limit.");
    }
    if (declared_frames == 0U) {
        return validation_error("AIFF COMM chunk declares zero audio frames.");
    }
    if (significant_bits < 8U || significant_bits > 32U) {
        return validation_error(
            "Uncompressed AIFF PCM must contain between 8 and 32 significant bits per sample.");
    }

    const auto ssnd_offset = read_be_u32(file_bytes, sound_chunk->offset);
    const auto block_size = read_be_u32(file_bytes, sound_chunk->offset + 4U);
    if (block_size != 0U) {
        return validation_error(
            "Blocked AIFF sound data is not supported by the uncompressed PCM decoder.");
    }
    if (static_cast<std::size_t>(ssnd_offset) > sound_chunk->size - 8U) {
        return parse_error("AIFF SSND offset exceeds its chunk boundary.");
    }

    const auto sample_bytes = static_cast<std::uint32_t>(
        (static_cast<std::uint32_t>(significant_bits) + 7U) / 8U);
    const auto container_bits = sample_bytes * 8U;
    const auto block_align = static_cast<std::size_t>(channels) *
        static_cast<std::size_t>(sample_bytes);
    const auto frames = static_cast<std::size_t>(declared_frames);
    if (block_align == 0U ||
        frames > std::numeric_limits<std::size_t>::max() / block_align) {
        return validation_error("AIFF decoded sample payload size overflows this platform.");
    }
    const auto required_data_bytes = frames * block_align;
    const auto available_data_bytes =
        sound_chunk->size - 8U - static_cast<std::size_t>(ssnd_offset);
    if (required_data_bytes > available_data_bytes) {
        return parse_error("AIFF SSND payload is shorter than its declared frame count.");
    }

    const auto channels_size = static_cast<std::size_t>(channels);
    if (frames > std::numeric_limits<std::size_t>::max() / channels_size) {
        return validation_error("AIFF sample count overflows this platform.");
    }
    const auto sample_count = frames * channels_size;
    if (sample_count > std::numeric_limits<std::size_t>::max() / sizeof(float)) {
        return validation_error("AIFF decoded allocation size overflows this platform.");
    }
    const auto decoded_bytes = sample_count * sizeof(float);
    if (decoded_bytes > options.max_decoded_bytes) {
        return validation_error("Decoded AIFF exceeds the configured memory limit.");
    }

    const auto sound_data_offset = sound_chunk->offset + 8U +
        static_cast<std::size_t>(ssnd_offset);
    DecodedAudioClip clip;
    clip.sample_rate = decoded_rate.value();
    clip.channel_count = channels;
    clip.frame_count = frames;

    try {
        clip.interleaved_samples.resize(sample_count);
    } catch (const std::bad_alloc&) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Internal, "Insufficient memory to decode AIFF audio.");
    } catch (const std::length_error&) {
        return validation_error("Decoded AIFF exceeds the maximum vector size.");
    }

    for (std::size_t sample_index = 0U; sample_index < sample_count; ++sample_index) {
        const auto source_offset = sound_data_offset +
            sample_index * static_cast<std::size_t>(sample_bytes);
        const auto raw = read_sample_be(
            file_bytes, source_offset, sample_bytes);
        clip.interleaved_samples[sample_index] = decode_signed_pcm(
            raw, significant_bits, container_bits);
    }

    return Result<DecodedAudioClip>::success(std::move(clip));
}

Result<DecodedAudioClip> decode_aiff_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options) {
    if (options.max_file_bytes == 0U ||
        options.max_decoded_bytes == 0U ||
        options.max_channels == 0U || options.max_channels > 64U) {
        return validation_error(
            "AIFF decoder limits must be non-zero and max_channels cannot exceed 64.");
    }

    std::error_code size_error;
    const auto file_size = std::filesystem::file_size(path, size_error);
    if (size_error) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Io,
            "Unable to determine AIFF file size: " + size_error.message());
    }
    if (file_size > options.max_file_bytes ||
        file_size > std::numeric_limits<std::size_t>::max() ||
        file_size > static_cast<std::uintmax_t>(
            std::numeric_limits<std::streamsize>::max())) {
        return validation_error("AIFF file exceeds the configured input-size limit.");
    }

    try {
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            return Result<DecodedAudioClip>::failure(
                ErrorCode::Io, "Unable to open AIFF file.");
        }
        std::vector<std::byte> bytes(static_cast<std::size_t>(file_size));
        if (!bytes.empty()) {
            stream.read(
                reinterpret_cast<char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
            if (stream.gcount() != static_cast<std::streamsize>(bytes.size())) {
                return Result<DecodedAudioClip>::failure(
                    ErrorCode::Io,
                    "AIFF file changed or ended while it was being read.");
            }
        }
        return decode_aiff(
            std::span<const std::byte>(bytes.data(), bytes.size()), options);
    } catch (const std::bad_alloc&) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Internal, "Insufficient memory to read AIFF file.");
    } catch (const std::exception& exception) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Io,
            std::string("Unable to read AIFF file: ") + exception.what());
    }
}

} // namespace vmsound::audio
