#include "audio/wav_decoder.hpp"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vmsound::audio {
namespace {

using core::ErrorCode;
using core::Result;

constexpr std::uint16_t wave_format_pcm = 0x0001U;
constexpr std::uint16_t wave_format_ieee_float = 0x0003U;
constexpr std::uint16_t wave_format_extensible = 0xFFFEU;
constexpr std::uint32_t minimum_sample_rate = 8000U;
constexpr std::uint32_t maximum_sample_rate = 384000U;
constexpr std::uint32_t absolute_max_channels = 64U;

struct WaveFormat final {
    std::uint16_t tag{0};
    std::uint16_t channels{0};
    std::uint32_t sample_rate{0};
    std::uint32_t byte_rate{0};
    std::uint16_t block_align{0};
    std::uint16_t container_bits{0};
    std::uint16_t valid_bits{0};
};

struct ChunkView final {
    std::size_t offset{0};
    std::size_t size{0};
};

[[nodiscard]] Result<DecodedAudioClip> parse_error(const char* message) {
    return Result<DecodedAudioClip>::failure(ErrorCode::Parse, message);
}

[[nodiscard]] Result<DecodedAudioClip> validation_error(const char* message) {
    return Result<DecodedAudioClip>::failure(ErrorCode::Validation, message);
}

[[nodiscard]] std::uint8_t read_u8(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    if (offset >= bytes.size()) return 0U;
    return std::to_integer<std::uint8_t>(bytes[offset]);
}

[[nodiscard]] std::uint16_t read_u16(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 2U) return 0U;
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(read_u8(bytes, offset)) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(read_u8(bytes, offset + 1U)) << 8U));
}

[[nodiscard]] std::uint32_t read_u32(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 4U) return 0U;
    return static_cast<std::uint32_t>(read_u8(bytes, offset)) |
        (static_cast<std::uint32_t>(read_u8(bytes, offset + 1U)) << 8U) |
        (static_cast<std::uint32_t>(read_u8(bytes, offset + 2U)) << 16U) |
        (static_cast<std::uint32_t>(read_u8(bytes, offset + 3U)) << 24U);
}

[[nodiscard]] bool has_tag(
    std::span<const std::byte> bytes, std::size_t offset, const char* tag) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 4U) return false;
    for (std::size_t index = 0; index < 4U; ++index) {
        if (read_u8(bytes, offset + index) != static_cast<std::uint8_t>(tag[index])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool has_pcm_subformat(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    constexpr std::uint8_t guid[16]{
        0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x10U, 0x00U,
        0x80U, 0x00U, 0x00U, 0xAAU, 0x00U, 0x38U, 0x9BU, 0x71U
    };
    for (std::size_t index = 0; index < 16U; ++index) {
        if (read_u8(bytes, offset + index) != guid[index]) return false;
    }
    return true;
}

[[nodiscard]] bool has_float_subformat(
    std::span<const std::byte> bytes, std::size_t offset) noexcept {
    constexpr std::uint8_t guid[16]{
        0x03U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x10U, 0x00U,
        0x80U, 0x00U, 0x00U, 0xAAU, 0x00U, 0x38U, 0x9BU, 0x71U
    };
    for (std::size_t index = 0; index < 16U; ++index) {
        if (read_u8(bytes, offset + index) != guid[index]) return false;
    }
    return true;
}

[[nodiscard]] bool valid_pcm_container_bits(std::uint16_t bits) noexcept {
    return bits == 8U || bits == 16U || bits == 24U || bits == 32U;
}

[[nodiscard]] Result<WaveFormat> parse_format(
    std::span<const std::byte> bytes,
    const ChunkView& chunk,
    const WavDecodeOptions& options) {
    if (chunk.size < 16U) {
        return Result<WaveFormat>::failure(ErrorCode::Parse, "WAV fmt chunk is shorter than 16 bytes.");
    }

    const auto offset = chunk.offset;
    WaveFormat format;
    format.tag = read_u16(bytes, offset);
    format.channels = read_u16(bytes, offset + 2U);
    format.sample_rate = read_u32(bytes, offset + 4U);
    format.byte_rate = read_u32(bytes, offset + 8U);
    format.block_align = read_u16(bytes, offset + 12U);
    format.container_bits = read_u16(bytes, offset + 14U);
    format.valid_bits = format.container_bits;

    if (chunk.size == 17U) {
        return Result<WaveFormat>::failure(
            ErrorCode::Parse, "WAV fmt chunk has an incomplete extension-size field.");
    }

    if (chunk.size >= 18U) {
        const auto extension_size = read_u16(bytes, offset + 16U);
        if (static_cast<std::size_t>(extension_size) > chunk.size - 18U) {
            return Result<WaveFormat>::failure(
                ErrorCode::Parse, "WAV fmt extension exceeds its chunk boundary.");
        }
    }

    if (format.tag == wave_format_extensible) {
        if (chunk.size < 40U || read_u16(bytes, offset + 16U) < 22U) {
            return Result<WaveFormat>::failure(
                ErrorCode::Parse, "WAVE_FORMAT_EXTENSIBLE requires a complete 22-byte extension.");
        }

        format.valid_bits = read_u16(bytes, offset + 18U);
        if (has_pcm_subformat(bytes, offset + 24U)) {
            format.tag = wave_format_pcm;
        } else if (has_float_subformat(bytes, offset + 24U)) {
            format.tag = wave_format_ieee_float;
        } else {
            return Result<WaveFormat>::failure(
                ErrorCode::Validation, "WAV extensible subtype is not PCM or IEEE Float.");
        }
    } else if (format.tag != wave_format_pcm && format.tag != wave_format_ieee_float) {
        return Result<WaveFormat>::failure(
            ErrorCode::Validation, "Compressed or unknown WAV encoding is not supported.");
    }

    if (format.channels == 0U ||
        format.channels > options.max_channels ||
        format.channels > absolute_max_channels) {
        return Result<WaveFormat>::failure(
            ErrorCode::Validation, "WAV channel count is outside the configured limit.");
    }
    if (format.sample_rate < minimum_sample_rate || format.sample_rate > maximum_sample_rate) {
        return Result<WaveFormat>::failure(
            ErrorCode::Validation, "WAV sample rate must be between 8 kHz and 384 kHz.");
    }
    if (format.valid_bits == 0U || format.valid_bits > format.container_bits) {
        return Result<WaveFormat>::failure(
            ErrorCode::Validation, "WAV valid-bits count is inconsistent with its sample container.");
    }

    if (format.tag == wave_format_pcm) {
        if (!valid_pcm_container_bits(format.container_bits)) {
            return Result<WaveFormat>::failure(
                ErrorCode::Validation, "WAV PCM must use an 8, 16, 24 or 32-bit container.");
        }
    } else if (format.container_bits != 32U || format.valid_bits != 32U) {
        return Result<WaveFormat>::failure(
            ErrorCode::Validation, "WAV IEEE Float must use 32-bit samples.");
    }

    const auto bytes_per_sample = static_cast<std::uint32_t>(format.container_bits / 8U);
    const auto expected_block_align =
        static_cast<std::uint32_t>(format.channels) * bytes_per_sample;
    if (bytes_per_sample == 0U ||
        expected_block_align > std::numeric_limits<std::uint16_t>::max() ||
        format.block_align != expected_block_align) {
        return Result<WaveFormat>::failure(
            ErrorCode::Validation, "WAV block-align value does not match channels and sample size.");
    }

    const auto expected_byte_rate =
        static_cast<std::uint64_t>(format.sample_rate) * format.block_align;
    if (expected_byte_rate > std::numeric_limits<std::uint32_t>::max() ||
        format.byte_rate != expected_byte_rate) {
        return Result<WaveFormat>::failure(
            ErrorCode::Validation, "WAV byte-rate value does not match its format.");
    }

    return Result<WaveFormat>::success(format);
}

[[nodiscard]] std::uint32_t read_sample_bits(
    std::span<const std::byte> bytes,
    std::size_t offset,
    std::uint32_t bytes_per_sample) noexcept {
    if (offset > bytes.size() ||
        static_cast<std::size_t>(bytes_per_sample) > bytes.size() - offset) {
        return 0U;
    }
    std::uint32_t bits = 0;
    for (std::uint32_t index = 0; index < bytes_per_sample; ++index) {
        bits |= static_cast<std::uint32_t>(read_u8(bytes, offset + index)) << (index * 8U);
    }
    return bits;
}

[[nodiscard]] float decode_pcm_sample(
    std::uint32_t raw,
    std::uint16_t container_bits,
    std::uint16_t valid_bits) noexcept {
    const auto shift = static_cast<std::uint32_t>(container_bits - valid_bits);
    const std::uint64_t mask = (std::uint64_t{1} << valid_bits) - 1U;
    const std::uint64_t value = (static_cast<std::uint64_t>(raw) >> shift) & mask;
    const std::uint64_t midpoint = std::uint64_t{1} << (valid_bits - 1U);

    if (container_bits == 8U) {
        const auto signed_value = static_cast<std::int64_t>(value) -
            static_cast<std::int64_t>(midpoint);
        return static_cast<float>(
            static_cast<double>(signed_value) / static_cast<double>(midpoint));
    }

    std::int64_t signed_value = static_cast<std::int64_t>(value);
    if ((value & midpoint) != 0U) {
        signed_value -= static_cast<std::int64_t>(std::uint64_t{1} << valid_bits);
    }
    return static_cast<float>(
        static_cast<double>(signed_value) / static_cast<double>(midpoint));
}

[[nodiscard]] Result<DecodedAudioClip> decode_parsed(
    std::span<const std::byte> bytes,
    const WaveFormat& format,
    const ChunkView& data,
    const WavDecodeOptions& options) {
    if (data.size == 0U) return parse_error("WAV data chunk is empty.");
    if (format.block_align == 0U || data.size % format.block_align != 0U) {
        return parse_error("WAV data chunk ends in the middle of an audio frame.");
    }

    const auto frames = data.size / format.block_align;
    const auto channels = static_cast<std::size_t>(format.channels);
    if (frames > std::numeric_limits<std::size_t>::max() / channels) {
        return validation_error("Decoded WAV sample count overflows this platform.");
    }
    const auto sample_count = frames * channels;
    if (sample_count > std::numeric_limits<std::size_t>::max() / sizeof(float)) {
        return validation_error("Decoded WAV allocation size overflows this platform.");
    }
    const auto decoded_bytes = sample_count * sizeof(float);
    if (decoded_bytes > options.max_decoded_bytes) {
        return validation_error("Decoded WAV exceeds the configured memory limit.");
    }

    DecodedAudioClip clip;
    clip.sample_rate = format.sample_rate;
    clip.channel_count = format.channels;
    clip.frame_count = frames;

    try {
        clip.interleaved_samples.resize(sample_count);
    } catch (const std::bad_alloc&) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Internal, "Insufficient memory to decode WAV audio.");
    } catch (const std::length_error&) {
        return validation_error("Decoded WAV exceeds the maximum vector size.");
    }

    const auto bytes_per_sample = static_cast<std::uint32_t>(format.container_bits / 8U);
    for (std::size_t sample = 0; sample < sample_count; ++sample) {
        const auto input_offset = data.offset + sample * bytes_per_sample;
        const auto raw = read_sample_bits(bytes, input_offset, bytes_per_sample);
        float decoded = 0.0F;

        if (format.tag == wave_format_ieee_float) {
            decoded = std::bit_cast<float>(raw);
            if (!std::isfinite(decoded)) decoded = 0.0F;
        } else {
            decoded = decode_pcm_sample(raw, format.container_bits, format.valid_bits);
        }
        clip.interleaved_samples[sample] = decoded;
    }

    return Result<DecodedAudioClip>::success(std::move(clip));
}

} // namespace

bool DecodedAudioClip::is_valid() const noexcept {
    if (sample_rate < minimum_sample_rate || sample_rate > maximum_sample_rate ||
        channel_count == 0U || channel_count > absolute_max_channels || frame_count == 0U) {
        return false;
    }
    const auto channels = static_cast<std::size_t>(channel_count);
    if (frame_count > std::numeric_limits<std::size_t>::max() / channels) return false;
    return interleaved_samples.size() == frame_count * channels;
}

Result<DecodedAudioClip> decode_wav(
    std::span<const std::byte> file_bytes,
    WavDecodeOptions options) {
    if (options.max_channels == 0U || options.max_channels > absolute_max_channels) {
        return validation_error("WAV max_channels must be between 1 and 64.");
    }
    if (file_bytes.size() > options.max_file_bytes) {
        return validation_error("WAV file exceeds the configured input-size limit.");
    }
    if (file_bytes.size() < 12U) return parse_error("WAV file is shorter than its RIFF header.");
    if (!has_tag(file_bytes, 0U, "RIFF")) {
        return validation_error("Only little-endian RIFF/WAVE files are supported.");
    }
    if (!has_tag(file_bytes, 8U, "WAVE")) return parse_error("RIFF file is not a WAVE container.");

    const auto riff_size = static_cast<std::size_t>(read_u32(file_bytes, 4U));
    if (riff_size < 4U || riff_size > std::numeric_limits<std::size_t>::max() - 8U) {
        return parse_error("WAV RIFF size is invalid.");
    }
    const auto riff_end = 8U + riff_size;
    if (riff_end > file_bytes.size() || riff_end < 12U) {
        return parse_error("WAV RIFF boundary exceeds the available file data.");
    }

    std::optional<ChunkView> format_chunk;
    std::optional<ChunkView> data_chunk;
    std::size_t cursor = 12U;

    while (cursor < riff_end) {
        if (riff_end - cursor < 8U) {
            return parse_error("WAV chunk header is truncated.");
        }

        const auto chunk_size_u32 = read_u32(file_bytes, cursor + 4U);
        const auto payload_offset = cursor + 8U;
        const auto chunk_size = static_cast<std::size_t>(chunk_size_u32);
        if (chunk_size > riff_end - payload_offset) {
            return parse_error("WAV chunk exceeds the declared RIFF boundary.");
        }

        const ChunkView view{payload_offset, chunk_size};
        if (has_tag(file_bytes, cursor, "fmt ")) {
            if (format_chunk.has_value()) return parse_error("WAV contains multiple fmt chunks.");
            format_chunk = view;
        } else if (has_tag(file_bytes, cursor, "data")) {
            if (data_chunk.has_value()) return parse_error("WAV contains multiple data chunks.");
            data_chunk = view;
        }

        const auto chunk_end = payload_offset + chunk_size;
        const auto padded_end = chunk_end + (chunk_size & 1U);
        if (padded_end > riff_end) {
            return parse_error("WAV odd-sized chunk is missing its pad byte.");
        }
        cursor = padded_end;
    }

    if (!format_chunk.has_value()) return parse_error("WAV fmt chunk is missing.");
    if (!data_chunk.has_value()) return parse_error("WAV data chunk is missing.");

    auto parsed_format = parse_format(file_bytes, *format_chunk, options);
    if (!parsed_format) {
        return Result<DecodedAudioClip>::failure(
            parsed_format.error().code, parsed_format.error().message);
    }

    return decode_parsed(file_bytes, parsed_format.value(), *data_chunk, options);
}

Result<DecodedAudioClip> decode_wav_file(
    const std::filesystem::path& path,
    WavDecodeOptions options) {
    if (options.max_channels == 0U || options.max_channels > absolute_max_channels) {
        return validation_error("WAV max_channels must be between 1 and 64.");
    }

    // Filesystem paths can contain embedded NUL code units even though the
    // underlying OS APIs treat NUL as the end of the path. Reject them before
    // opening so the file actually accessed cannot differ from the supplied
    // path value.
    const auto& native_path = path.native();
    if (native_path.find(std::filesystem::path::value_type{}) !=
        std::filesystem::path::string_type::npos) {
        return validation_error("WAV path must not contain embedded NUL characters.");
    }

#ifdef _WIN32
    try {
        // Determine the size and read the contents through the same open
        // stream. A separate filesystem::file_size(path) lookup could race
        // with path replacement and describe a different file than the one read.
        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        if (!stream) {
            return Result<DecodedAudioClip>::failure(ErrorCode::Io, "Unable to open WAV file.");
        }

        const auto end_position = stream.tellg();
        if (end_position == std::streampos(-1)) {
            return Result<DecodedAudioClip>::failure(
                ErrorCode::Io, "Unable to determine the opened WAV file size.");
        }
        const auto signed_file_size = static_cast<std::streamoff>(end_position);
        if (signed_file_size < 0) {
            return validation_error("WAV file reports an invalid size.");
        }
        const auto file_size = static_cast<std::uintmax_t>(signed_file_size);
        if (file_size > static_cast<std::uintmax_t>(options.max_file_bytes)) {
            return validation_error("WAV file exceeds the configured input-size limit.");
        }
        if (file_size > static_cast<std::uintmax_t>(
                std::numeric_limits<std::size_t>::max()) ||
            file_size > static_cast<std::uintmax_t>(
                std::numeric_limits<std::streamsize>::max())) {
            return validation_error("WAV file is too large for this platform to read.");
        }

        stream.seekg(0, std::ios::beg);
        if (!stream) {
            return Result<DecodedAudioClip>::failure(
                ErrorCode::Io, "Unable to rewind the opened WAV file.");
        }

        std::vector<std::byte> bytes(static_cast<std::size_t>(file_size));
        if (!bytes.empty()) {
            stream.read(
                reinterpret_cast<char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
            if (stream.gcount() != static_cast<std::streamsize>(bytes.size())) {
                return Result<DecodedAudioClip>::failure(
                    ErrorCode::Io, "WAV file changed or ended while it was being read.");
            }
        }

        return decode_wav(std::span<const std::byte>(bytes.data(), bytes.size()), options);
    } catch (const std::bad_alloc&) {
        return Result<DecodedAudioClip>::failure(ErrorCode::Internal, "Insufficient memory to read WAV file.");
    } catch (const std::length_error&) {
        return validation_error("WAV file exceeds the maximum vector size.");
    } catch (const std::exception& exception) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Io, std::string("Unable to read WAV file: ") + exception.what());
    }
#else
    // Open first, then inspect the opened object. O_NONBLOCK prevents a FIFO
    // supplied as a WAV path from hanging before fstat can reject it.
    int open_flags = O_RDONLY | O_NONBLOCK;
#ifdef O_CLOEXEC
    open_flags |= O_CLOEXEC;
#endif
    const int descriptor = ::open(path.c_str(), open_flags);
    if (descriptor < 0) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Io, "Unable to open WAV file: " + std::string(std::strerror(errno)));
    }

    struct DescriptorGuard final {
        int value;
        ~DescriptorGuard() {
            if (value >= 0) (void)::close(value);
        }
    } descriptor_guard{descriptor};

    struct stat information {};
    if (::fstat(descriptor, &information) != 0) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Io, "Unable to inspect WAV file: " + std::string(std::strerror(errno)));
    }
    if (!S_ISREG(information.st_mode)) {
        return validation_error("WAV input must be a regular file.");
    }
    if (information.st_size < 0) {
        return validation_error("WAV file reports an invalid size.");
    }

    const auto file_size = static_cast<std::uintmax_t>(information.st_size);
    if (file_size > options.max_file_bytes) {
        return validation_error("WAV file exceeds the configured input-size limit.");
    }
    if (file_size > std::numeric_limits<std::size_t>::max()) {
        return validation_error("WAV file is too large for this platform to read.");
    }

    try {
        std::vector<std::byte> bytes(static_cast<std::size_t>(file_size));
        std::size_t offset = 0U;
        while (offset < bytes.size()) {
            const auto remaining = bytes.size() - offset;
            const auto maximum_read = static_cast<std::size_t>(
                std::numeric_limits<ssize_t>::max());
            const auto read_size = std::min(remaining, maximum_read);
            const auto count = ::read(descriptor, bytes.data() + offset, read_size);
            if (count < 0) {
                if (errno == EINTR) continue;
                return Result<DecodedAudioClip>::failure(
                    ErrorCode::Io, "Unable to read WAV file: " + std::string(std::strerror(errno)));
            }
            if (count == 0) {
                return Result<DecodedAudioClip>::failure(
                    ErrorCode::Io, "WAV file changed or ended while it was being read.");
            }
            offset += static_cast<std::size_t>(count);
        }

        return decode_wav(std::span<const std::byte>(bytes.data(), bytes.size()), options);
    } catch (const std::bad_alloc&) {
        return Result<DecodedAudioClip>::failure(ErrorCode::Internal, "Insufficient memory to read WAV file.");
    } catch (const std::length_error&) {
        return validation_error("WAV file exceeds the maximum vector size.");
    } catch (const std::exception& exception) {
        return Result<DecodedAudioClip>::failure(
            ErrorCode::Io, std::string("Unable to read WAV file: ") + exception.what());
    }
#endif
}

} // namespace vmsound::audio
