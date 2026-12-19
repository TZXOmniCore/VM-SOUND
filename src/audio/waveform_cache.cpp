#include "audio/waveform_cache.hpp"

#include "audio/sha256.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vmsound::audio {
namespace {

constexpr std::array<std::byte, 8U> cache_magic{
    std::byte{'V'}, std::byte{'M'}, std::byte{'W'}, std::byte{'F'},
    std::byte{'C'}, std::byte{'A'}, std::byte{'C'}, std::byte{'H'}
};
constexpr std::uint32_t cache_version = 1U;
constexpr std::size_t digest_size = 32U;
constexpr std::size_t fixed_header_size = 8U + 4U + digest_size +
    4U + 4U + 8U + 8U + 4U + 8U + 4U;
std::atomic<std::uint64_t> temp_file_sequence{0U};

[[nodiscard]] core::Result<std::filesystem::path> cache_error(
    core::ErrorCode code, std::string message) {
    return core::Result<std::filesystem::path>::failure(code, std::move(message));
}

[[nodiscard]] bool path_is_within(
    const std::filesystem::path& candidate,
    const std::filesystem::path& root) {
    if (candidate == root) return true;
    const auto relative = candidate.lexically_relative(root);
    if (relative.empty() || relative.is_absolute() ||
        relative.has_root_name() || relative.has_root_directory()) return false;
    for (const auto& part : relative) {
        if (part == "..") return false;
    }
    return true;
}

[[nodiscard]] core::Result<std::filesystem::path> resolve_cache_directory(
    const std::filesystem::path& project_root) {
    std::error_code error;
    const auto root = std::filesystem::canonical(project_root, error);
    if (error || !std::filesystem::is_directory(root, error) || error) {
        return cache_error(core::ErrorCode::Io,
            "Waveform cache project root is not an accessible directory.");
    }

    auto current = root;
    for (const auto* name : {".vmsound", "cache", "waveforms"}) {
        const auto next = current / name;
        error.clear();
        const auto status = std::filesystem::symlink_status(next, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            return cache_error(core::ErrorCode::Io,
                "Unable to inspect waveform cache directory: " + error.message());
        }
        if (!error && std::filesystem::exists(status)) {
            if (std::filesystem::is_symlink(status) ||
                !std::filesystem::is_directory(status)) {
                return cache_error(core::ErrorCode::Validation,
                    "Waveform cache path must contain real directories, not symbolic links or files.");
            }
        } else {
            error.clear();
            if (!std::filesystem::create_directory(next, error) && error) {
                return cache_error(core::ErrorCode::Io,
                    "Unable to create waveform cache directory: " + error.message());
            }
        }

        error.clear();
        current = std::filesystem::canonical(next, error);
        if (error || !path_is_within(current, root) ||
            !std::filesystem::is_directory(current, error) || error) {
            return cache_error(core::ErrorCode::Validation,
                "Resolved waveform cache directory escapes the project root.");
        }
    }
    return core::Result<std::filesystem::path>::success(std::move(current));
}

void hash_u32(Sha256& hash, std::uint32_t value) noexcept {
    std::array<std::byte, 4U> bytes{};
    for (std::size_t index = 0U; index < bytes.size(); ++index) {
        bytes[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
    }
    hash.update(bytes);
}

void hash_u64(Sha256& hash, std::uint64_t value) noexcept {
    std::array<std::byte, 8U> bytes{};
    for (std::size_t index = 0U; index < bytes.size(); ++index) {
        bytes[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
    }
    hash.update(bytes);
}

[[nodiscard]] core::Result<Sha256Digest> make_cache_key(
    std::string_view asset_id,
    const DecodedAudioClip& clip,
    WaveformBuildOptions options,
    std::stop_token cancellation) {
    if (cancellation.stop_requested()) {
        return core::Result<Sha256Digest>::failure(
            core::ErrorCode::InvalidState,
            "Waveform cache key calculation was cancelled.");
    }
    Sha256 hash;
    constexpr char domain[] = "VM-SOUND-WAVEFORM-CACHE-KEY-V1";
    hash.update(std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(domain), sizeof(domain) - 1U));
    hash_u64(hash, static_cast<std::uint64_t>(asset_id.size()));
    hash.update(std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(asset_id.data()), asset_id.size()));
    hash_u32(hash, clip.sample_rate);
    hash_u32(hash, clip.channel_count);
    hash_u64(hash, static_cast<std::uint64_t>(clip.frame_count));
    hash_u64(hash, options.base_frames_per_peak);
    hash_u32(hash, options.max_levels);
    hash_u64(hash, static_cast<std::uint64_t>(options.max_peak_values));

    // Batch canonical sample bytes so large clips are not hashed through
    // millions of tiny update() calls.
    std::array<std::byte, 4096U> sample_bytes{};
    std::size_t buffered = 0U;
    std::size_t sample_index = 0U;
    for (const auto sample : clip.interleaved_samples) {
        if ((sample_index++ & 0x3FFU) == 0U && cancellation.stop_requested()) {
            return core::Result<Sha256Digest>::failure(
                core::ErrorCode::InvalidState,
                "Waveform cache key calculation was cancelled.");
        }
        const auto bits = std::bit_cast<std::uint32_t>(sample);
        for (std::size_t byte_index = 0U; byte_index < 4U; ++byte_index) {
            sample_bytes[buffered++] = static_cast<std::byte>(
                (bits >> (byte_index * 8U)) & 0xFFU);
        }
        if (buffered == sample_bytes.size()) {
            hash.update(sample_bytes);
            buffered = 0U;
        }
    }
    if (buffered != 0U) {
        hash.update(std::span<const std::byte>(sample_bytes.data(), buffered));
    }
    if (cancellation.stop_requested()) {
        return core::Result<Sha256Digest>::failure(
            core::ErrorCode::InvalidState,
            "Waveform cache key calculation was cancelled.");
    }
    return core::Result<Sha256Digest>::success(hash.finish());
}

[[nodiscard]] core::Result<Sha256Digest> checksum_with_cancellation(
    std::span<const std::byte> bytes,
    std::stop_token cancellation) {
    Sha256 hash;
    constexpr std::size_t chunk_size = 1024U * 1024U;
    std::size_t offset = 0U;
    while (offset < bytes.size()) {
        if (cancellation.stop_requested()) {
            return core::Result<Sha256Digest>::failure(
                core::ErrorCode::InvalidState,
                "Waveform cache checksum calculation was cancelled.");
        }
        const auto count = std::min(chunk_size, bytes.size() - offset);
        hash.update(bytes.subspan(offset, count));
        offset += count;
    }
    if (cancellation.stop_requested()) {
        return core::Result<Sha256Digest>::failure(
            core::ErrorCode::InvalidState,
            "Waveform cache checksum calculation was cancelled.");
    }
    return core::Result<Sha256Digest>::success(hash.finish());
}

[[nodiscard]] std::string digest_hex(const Sha256Digest& digest) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2U);
    for (const auto value : digest) {
        const auto byte = std::to_integer<std::uint8_t>(value);
        result.push_back(digits[(byte >> 4U) & 0x0FU]);
        result.push_back(digits[byte & 0x0FU]);
    }
    return result;
}

void append_u32(std::vector<std::byte>& bytes, std::uint32_t value) {
    for (std::size_t index = 0U; index < 4U; ++index) {
        bytes.push_back(static_cast<std::byte>((value >> (index * 8U)) & 0xFFU));
    }
}

void append_u64(std::vector<std::byte>& bytes, std::uint64_t value) {
    for (std::size_t index = 0U; index < 8U; ++index) {
        bytes.push_back(static_cast<std::byte>((value >> (index * 8U)) & 0xFFU));
    }
}

[[nodiscard]] bool read_u32(
    std::span<const std::byte> bytes, std::size_t& cursor,
    std::uint32_t& value) noexcept {
    if (cursor > bytes.size() || bytes.size() - cursor < 4U) return false;
    value = 0U;
    for (std::size_t index = 0U; index < 4U; ++index) {
        value |= static_cast<std::uint32_t>(
            std::to_integer<std::uint8_t>(bytes[cursor + index])) << (index * 8U);
    }
    cursor += 4U;
    return true;
}

[[nodiscard]] bool read_u64(
    std::span<const std::byte> bytes, std::size_t& cursor,
    std::uint64_t& value) noexcept {
    if (cursor > bytes.size() || bytes.size() - cursor < 8U) return false;
    value = 0U;
    for (std::size_t index = 0U; index < 8U; ++index) {
        value |= static_cast<std::uint64_t>(
            std::to_integer<std::uint8_t>(bytes[cursor + index])) << (index * 8U);
    }
    cursor += 8U;
    return true;
}

[[nodiscard]] bool digest_equal(
    std::span<const std::byte> bytes,
    const Sha256Digest& expected) noexcept {
    if (bytes.size() != expected.size()) return false;
    std::uint8_t difference = 0U;
    for (std::size_t index = 0U; index < expected.size(); ++index) {
        difference |= static_cast<std::uint8_t>(
            std::to_integer<std::uint8_t>(bytes[index]) ^
            std::to_integer<std::uint8_t>(expected[index]));
    }
    return difference == 0U;
}

[[nodiscard]] core::Result<void> validate_limits(
    WaveformBuildOptions options, WaveformCacheLimits limits) {
    if (options.base_frames_per_peak == 0U || options.max_levels == 0U ||
        options.max_levels > 64U || options.max_peak_values == 0U ||
        limits.max_cache_file_bytes < fixed_header_size ||
        limits.max_total_cache_bytes == 0U) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Waveform cache limits and analysis options are invalid.");
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> prune_cache_directory(
    const std::filesystem::path& directory,
    const std::filesystem::path& keep_file,
    std::size_t maximum_total_bytes,
    std::stop_token cancellation) {
    struct Entry final {
        std::filesystem::path path;
        std::uintmax_t size{0U};
        std::filesystem::file_time_type modified{};
    };
    std::vector<Entry> entries;
    std::uintmax_t total = 0U;
    std::error_code error;

    for (std::filesystem::directory_iterator iterator(directory, error), end;
         !error && iterator != end; iterator.increment(error)) {
        if (cancellation.stop_requested()) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState, "Waveform cache pruning was cancelled.");
        }
        const auto status = iterator->symlink_status(error);
        if (error) break;
        if (std::filesystem::is_symlink(status) ||
            !std::filesystem::is_regular_file(status) ||
            iterator->path().extension() != ".vmwf") continue;

        const auto size = iterator->file_size(error);
        if (error) break;
        const auto modified = iterator->last_write_time(error);
        if (error) break;
        if (size > std::numeric_limits<std::uintmax_t>::max() - total) {
            return core::Result<void>::failure(
                core::ErrorCode::Validation,
                "Waveform cache directory size overflows the supported range.");
        }
        total += size;
        entries.push_back({iterator->path(), size, modified});
    }
    if (error) {
        return core::Result<void>::failure(
            core::ErrorCode::Io,
            "Unable to enumerate waveform cache files: " + error.message());
    }

    std::sort(entries.begin(), entries.end(),
        [](const Entry& left, const Entry& right) {
            return left.modified < right.modified;
        });
    for (const auto& entry : entries) {
        if (cancellation.stop_requested()) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState, "Waveform cache pruning was cancelled.");
        }
        if (total <= maximum_total_bytes) break;
        if (entry.path == keep_file) continue;
        error.clear();
        if (std::filesystem::remove(entry.path, error) && !error) {
            total -= entry.size;
        } else if (error) {
            return core::Result<void>::failure(
                core::ErrorCode::Io,
                "Unable to prune stale waveform cache file: " + error.message());
        }
    }

    if (total > maximum_total_bytes) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Waveform cache total-size budget is smaller than the retained cache entries.");
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> write_exclusive_temporary_file(
    const std::filesystem::path& path,
    std::span<const std::byte> bytes,
    std::stop_token cancellation,
    bool& already_exists) {
    already_exists = false;
#if defined(_WIN32)
    HANDLE file = ::CreateFileW(
        path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = ::GetLastError();
        if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) {
            already_exists = true;
            return core::Result<void>::success();
        }
        return core::Result<void>::failure(
            core::ErrorCode::Io,
            "Unable to exclusively create waveform cache temporary file (Windows error " +
                std::to_string(error) + ").");
    }

    bool write_succeeded = true;
    std::size_t offset = 0U;
    constexpr std::size_t chunk_limit = 1024U * 1024U;
    while (offset < bytes.size()) {
        if (cancellation.stop_requested()) {
            write_succeeded = false;
            break;
        }
        const auto count = static_cast<DWORD>(
            std::min(chunk_limit, bytes.size() - offset));
        DWORD written = 0U;
        if (!::WriteFile(file, bytes.data() + offset, count, &written, nullptr) ||
            written != count) {
            write_succeeded = false;
            break;
        }
        offset += static_cast<std::size_t>(written);
    }
    if (write_succeeded && !cancellation.stop_requested()) {
        write_succeeded = ::FlushFileBuffers(file) != 0;
    } else {
        write_succeeded = false;
    }
    const bool close_succeeded = ::CloseHandle(file) != 0;
    if (!write_succeeded || !close_succeeded || offset != bytes.size()) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        if (cancellation.stop_requested()) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState,
                "Waveform cache store was cancelled.");
        }
        return core::Result<void>::failure(
            core::ErrorCode::Io,
            "Unable to write and flush the complete waveform cache temporary file.");
    }
#else
    const int file = ::open(
        path.c_str(), O_WRONLY | O_CREAT | O_EXCL
#ifdef O_NOFOLLOW
            | O_NOFOLLOW
#endif
#ifdef O_CLOEXEC
            | O_CLOEXEC
#endif
        , S_IRUSR | S_IWUSR);
    if (file < 0) {
        if (errno == EEXIST) {
            already_exists = true;
            return core::Result<void>::success();
        }
        return core::Result<void>::failure(
            core::ErrorCode::Io,
            "Unable to exclusively create waveform cache temporary file.");
    }

    bool write_succeeded = true;
    std::size_t offset = 0U;
    constexpr std::size_t chunk_limit = 1024U * 1024U;
    while (offset < bytes.size()) {
        if (cancellation.stop_requested()) {
            write_succeeded = false;
            break;
        }
        const auto count = std::min(chunk_limit, bytes.size() - offset);
        const auto written = ::write(file, bytes.data() + offset, count);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            write_succeeded = false;
            break;
        }
        offset += static_cast<std::size_t>(written);
    }
    if (write_succeeded && !cancellation.stop_requested()) {
        write_succeeded = ::fsync(file) == 0;
    } else {
        write_succeeded = false;
    }
    const bool close_succeeded = ::close(file) == 0;
    if (!write_succeeded || !close_succeeded || offset != bytes.size()) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        if (cancellation.stop_requested()) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState,
                "Waveform cache store was cancelled.");
        }
        return core::Result<void>::failure(
            core::ErrorCode::Io,
            "Unable to write and flush the complete waveform cache temporary file.");
    }
#endif
    return core::Result<void>::success();
}

struct ResolvedCacheFile final {
    std::filesystem::path path;
    Sha256Digest key{};
};

[[nodiscard]] core::Result<ResolvedCacheFile> resolve_cache_file(
    const std::filesystem::path& project_root,
    std::string_view asset_id,
    const DecodedAudioClip& clip,
    WaveformBuildOptions options,
    std::stop_token cancellation) {
    if (asset_id.empty() || asset_id.size() > 1024U || !clip.is_valid() ||
        clip.frame_count == 0U || clip.sample_rate == 0U ||
        clip.channel_count == 0U) {
        return core::Result<ResolvedCacheFile>::failure(
            core::ErrorCode::InvalidArgument,
            "Waveform cache requires a valid decoded clip and a non-empty asset ID.");
    }
    auto directory = resolve_cache_directory(project_root);
    if (!directory) {
        return core::Result<ResolvedCacheFile>::failure(
            directory.error().code, directory.error().message);
    }
    auto key = make_cache_key(asset_id, clip, options, cancellation);
    if (!key) {
        return core::Result<ResolvedCacheFile>::failure(
            key.error().code, key.error().message);
    }
    return core::Result<ResolvedCacheFile>::success(
        ResolvedCacheFile{
            directory.value() / (digest_hex(key.value()) + ".vmwf"),
            std::move(key).value()});
}

[[nodiscard]] core::Result<void> remove_invalid_cache(
    const std::filesystem::path& path) {
    std::error_code error;
    (void)std::filesystem::remove(path, error);
    if (error) {
        return core::Result<void>::failure(
            core::ErrorCode::Io,
            "Unable to remove an invalid waveform cache file: " + error.message());
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<std::optional<WaveformPyramid>> WaveformCacheStore::load(
    const std::filesystem::path& project_root,
    std::string_view asset_id,
    const DecodedAudioClip& clip,
    WaveformBuildOptions options,
    WaveformCacheLimits limits,
    std::stop_token cancellation) {
    if (cancellation.stop_requested()) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            core::ErrorCode::InvalidState, "Waveform cache load was cancelled.");
    }
    const auto limits_valid = validate_limits(options, limits);
    if (!limits_valid) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            limits_valid.error().code, limits_valid.error().message);
    }
    auto resolved = resolve_cache_file(project_root, asset_id, clip, options, cancellation);
    if (!resolved) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            resolved.error().code, resolved.error().message);
    }

    if (cancellation.stop_requested()) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            core::ErrorCode::InvalidState, "Waveform cache load was cancelled.");
    }
    const auto path = resolved.value().path;
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory ||
        (!error && !std::filesystem::exists(status))) {
        return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
    }
    if (error) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            core::ErrorCode::Io,
            "Unable to inspect waveform cache file: " + error.message());
    }
    if (std::filesystem::is_symlink(status) ||
        !std::filesystem::is_regular_file(status)) {
        const auto removed = remove_invalid_cache(path);
        if (!removed) {
            return core::Result<std::optional<WaveformPyramid>>::failure(
                removed.error().code, removed.error().message);
        }
        return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
    }

    const auto file_size = std::filesystem::file_size(path, error);
    if (error) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            core::ErrorCode::Io,
            "Unable to inspect waveform cache size: " + error.message());
    }
    if (file_size < fixed_header_size + digest_size ||
        file_size > limits.max_cache_file_bytes ||
        file_size > std::numeric_limits<std::size_t>::max() ||
        file_size > static_cast<std::uintmax_t>(
            std::numeric_limits<std::streamsize>::max())) {
        const auto removed = remove_invalid_cache(path);
        if (!removed) {
            return core::Result<std::optional<WaveformPyramid>>::failure(
                removed.error().code, removed.error().message);
        }
        return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
    }

    try {
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            return core::Result<std::optional<WaveformPyramid>>::failure(
                core::ErrorCode::Io, "Unable to open waveform cache file.");
        }
        std::vector<std::byte> bytes(static_cast<std::size_t>(file_size));
        constexpr std::size_t read_chunk_size = 1024U * 1024U;
        std::size_t read_offset = 0U;
        while (read_offset < bytes.size()) {
            if (cancellation.stop_requested()) {
                return core::Result<std::optional<WaveformPyramid>>::failure(
                    core::ErrorCode::InvalidState, "Waveform cache load was cancelled.");
            }
            const auto chunk_size = std::min(
                read_chunk_size, bytes.size() - read_offset);
            stream.read(
                reinterpret_cast<char*>(bytes.data() + read_offset),
                static_cast<std::streamsize>(chunk_size));
            if (!stream || stream.gcount() != static_cast<std::streamsize>(chunk_size)) {
                const auto removed = remove_invalid_cache(path);
                if (!removed) {
                    return core::Result<std::optional<WaveformPyramid>>::failure(
                        removed.error().code, removed.error().message);
                }
                return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
            }
            read_offset += chunk_size;
        }

        // Release the Windows file handle before checksum and structural
        // validation can remove a corrupt cache entry. The cache is immutable
        // after publication, so no further reads are needed beyond this point.
        stream.close();
        if (stream.fail()) {
            return core::Result<std::optional<WaveformPyramid>>::failure(
                core::ErrorCode::Io, "Unable to close waveform cache file after reading.");
        }

        if (cancellation.stop_requested()) {
            return core::Result<std::optional<WaveformPyramid>>::failure(
                core::ErrorCode::InvalidState, "Waveform cache load was cancelled.");
        }
        const auto content_bytes = std::span<const std::byte>(
            bytes.data(), bytes.size() - digest_size);
        const auto actual_checksum = checksum_with_cancellation(
            content_bytes, cancellation);
        if (!actual_checksum) {
            return core::Result<std::optional<WaveformPyramid>>::failure(
                actual_checksum.error().code, actual_checksum.error().message);
        }
        const auto stored_checksum = std::span<const std::byte>(
            bytes.data() + bytes.size() - digest_size, digest_size);
        if (!digest_equal(stored_checksum, actual_checksum.value())) {
            const auto removed = remove_invalid_cache(path);
            if (!removed) {
                return core::Result<std::optional<WaveformPyramid>>::failure(
                    removed.error().code, removed.error().message);
            }
            return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
        }

        const auto& expected_key = resolved.value().key;
        std::size_t cursor = 0U;
        if (!std::equal(cache_magic.begin(), cache_magic.end(), bytes.begin())) {
            const auto removed = remove_invalid_cache(path);
            if (!removed) return core::Result<std::optional<WaveformPyramid>>::failure(
                removed.error().code, removed.error().message);
            return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
        }
        cursor += cache_magic.size();

        std::uint32_t version = 0U;
        std::uint32_t sample_rate = 0U;
        std::uint32_t channels = 0U;
        std::uint64_t frames = 0U;
        std::uint64_t base_frames = 0U;
        std::uint32_t max_levels = 0U;
        std::uint64_t max_peak_values = 0U;
        std::uint32_t level_count = 0U;
        if (!read_u32(content_bytes, cursor, version) ||
            cursor > content_bytes.size() ||
            content_bytes.size() - cursor < digest_size) {
            return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
        }
        if (version != cache_version ||
            !digest_equal(content_bytes.subspan(cursor, digest_size), expected_key)) {
            const auto removed = remove_invalid_cache(path);
            if (!removed) return core::Result<std::optional<WaveformPyramid>>::failure(
                removed.error().code, removed.error().message);
            return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
        }
        cursor += digest_size;

        if (!read_u32(content_bytes, cursor, sample_rate) ||
            !read_u32(content_bytes, cursor, channels) ||
            !read_u64(content_bytes, cursor, frames) ||
            !read_u64(content_bytes, cursor, base_frames) ||
            !read_u32(content_bytes, cursor, max_levels) ||
            !read_u64(content_bytes, cursor, max_peak_values) ||
            !read_u32(content_bytes, cursor, level_count)) {
            return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
        }

        if (sample_rate != clip.sample_rate || channels != clip.channel_count ||
            frames != static_cast<std::uint64_t>(clip.frame_count) ||
            base_frames != options.base_frames_per_peak ||
            max_levels != options.max_levels ||
            max_peak_values != options.max_peak_values ||
            level_count == 0U || level_count > options.max_levels) {
            const auto removed = remove_invalid_cache(path);
            if (!removed) return core::Result<std::optional<WaveformPyramid>>::failure(
                removed.error().code, removed.error().message);
            return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
        }

        WaveformPyramid waveform;
        waveform.sample_rate = sample_rate;
        waveform.channel_count = channels;
        waveform.frame_count = frames;
        waveform.levels.reserve(level_count);
        std::uint64_t expected_count =
            1U + (frames - 1U) / options.base_frames_per_peak;
        std::uint64_t expected_frames_per_peak = options.base_frames_per_peak;
        std::uint64_t total_values = 0U;

        for (std::uint32_t level_index = 0U; level_index < level_count; ++level_index) {
            if (cancellation.stop_requested()) {
                return core::Result<std::optional<WaveformPyramid>>::failure(
                    core::ErrorCode::InvalidState, "Waveform cache load was cancelled.");
            }
            std::uint64_t frames_per_peak = 0U;
            std::uint64_t peak_count = 0U;
            if (!read_u64(content_bytes, cursor, frames_per_peak) ||
                !read_u64(content_bytes, cursor, peak_count) ||
                frames_per_peak != expected_frames_per_peak ||
                peak_count != expected_count || peak_count == 0U ||
                peak_count > std::numeric_limits<std::uint64_t>::max() / channels) {
                return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
            }

            const auto value_count = peak_count * channels;
            if (value_count > options.max_peak_values - total_values ||
                value_count > std::numeric_limits<std::size_t>::max() ||
                value_count > (content_bytes.size() - cursor) / 8U) {
                return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
            }
            WaveformLevel level;
            level.frames_per_peak = frames_per_peak;
            level.peak_count = peak_count;
            level.channel_count = channels;
            level.peaks.resize(static_cast<std::size_t>(value_count));
            std::size_t loaded_peak_index = 0U;
            for (auto& peak : level.peaks) {
                if ((loaded_peak_index++ & 0x3FFU) == 0U &&
                    cancellation.stop_requested()) {
                    return core::Result<std::optional<WaveformPyramid>>::failure(
                        core::ErrorCode::InvalidState,
                        "Waveform cache load was cancelled.");
                }
                std::uint32_t minimum_bits = 0U;
                std::uint32_t maximum_bits = 0U;
                if (!read_u32(content_bytes, cursor, minimum_bits) ||
                    !read_u32(content_bytes, cursor, maximum_bits)) {
                    return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
                }
                peak.minimum = std::bit_cast<float>(minimum_bits);
                peak.maximum = std::bit_cast<float>(maximum_bits);
                if (!std::isfinite(peak.minimum) ||
                    !std::isfinite(peak.maximum) ||
                    peak.minimum > peak.maximum) {
                    return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
                }
            }
            total_values += value_count;
            waveform.levels.push_back(std::move(level));

            if (expected_count == 1U) {
                if (level_index + 1U != level_count) {
                    return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
                }
            } else {
                expected_count = 1U + (expected_count - 1U) / 2U;
                if (expected_frames_per_peak >
                    std::numeric_limits<std::uint64_t>::max() / 2U) {
                    return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
                }
                expected_frames_per_peak *= 2U;
            }
        }

        if (cursor != content_bytes.size()) {
            return core::Result<std::optional<WaveformPyramid>>::success(std::nullopt);
        }
        return core::Result<std::optional<WaveformPyramid>>::success(
            std::optional<WaveformPyramid>(std::move(waveform)));
    } catch (const std::bad_alloc&) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to load waveform cache data.");
    } catch (const std::length_error&) {
        return core::Result<std::optional<WaveformPyramid>>::failure(
            core::ErrorCode::Validation,
            "Waveform cache exceeds the supported in-memory container limits.");
    }
}

core::Result<void> WaveformCacheStore::store(
    const std::filesystem::path& project_root,
    std::string_view asset_id,
    const DecodedAudioClip& clip,
    const WaveformPyramid& waveform,
    WaveformBuildOptions options,
    WaveformCacheLimits limits,
    std::stop_token cancellation) {
    if (cancellation.stop_requested()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState, "Waveform cache store was cancelled.");
    }
    const auto limits_valid = validate_limits(options, limits);
    if (!limits_valid) return limits_valid;
    if (!clip.is_valid() || clip.frame_count == 0U ||
        clip.sample_rate == 0U || clip.channel_count == 0U ||
        waveform.sample_rate != clip.sample_rate ||
        waveform.channel_count != clip.channel_count ||
        waveform.frame_count != clip.frame_count ||
        waveform.levels.empty() || waveform.levels.size() > options.max_levels) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Waveform cache data does not match the decoded source or requested options.");
    }

    try {
        auto resolved = resolve_cache_file(
            project_root, asset_id, clip, options, cancellation);
        if (!resolved) {
            return core::Result<void>::failure(
                resolved.error().code, resolved.error().message);
        }
        const auto destination = resolved.value().path;
        std::error_code destination_error;
        const auto destination_status =
            std::filesystem::symlink_status(destination, destination_error);
        const bool destination_exists = !destination_error &&
            std::filesystem::exists(destination_status);
        if (destination_error &&
            destination_error != std::errc::no_such_file_or_directory) {
            return core::Result<void>::failure(
                core::ErrorCode::Io,
                "Unable to inspect destination waveform cache entry: " +
                    destination_error.message());
        }
        if (destination_exists) {
            auto existing = load(
                project_root, asset_id, clip, options, limits, cancellation);
            if (!existing) return core::Result<void>::failure(
                existing.error().code, existing.error().message);
            if (existing.value().has_value()) {
                return core::Result<void>::success();
            }
        }

        std::uint64_t expected_count =
            1U + (waveform.frame_count - 1U) / options.base_frames_per_peak;
        std::uint64_t expected_frames_per_peak = options.base_frames_per_peak;
        std::uint64_t total_values = 0U;
        std::size_t serialized_size = fixed_header_size + digest_size;
        for (std::size_t level_index = 0U;
             level_index < waveform.levels.size(); ++level_index) {
            if (cancellation.stop_requested()) {
                return core::Result<void>::failure(
                    core::ErrorCode::InvalidState, "Waveform cache store was cancelled.");
            }
            const auto& level = waveform.levels[level_index];
            if (level.frames_per_peak != expected_frames_per_peak ||
                level.peak_count != expected_count ||
                level.channel_count != waveform.channel_count ||
                level.channel_count == 0U ||
                level.peak_count > std::numeric_limits<std::uint64_t>::max() /
                    level.channel_count ||
                level.peak_count > std::numeric_limits<std::size_t>::max() /
                    level.channel_count ||
                level.peaks.size() != static_cast<std::size_t>(
                    level.peak_count * level.channel_count)) {
                return core::Result<void>::failure(
                    core::ErrorCode::Validation,
                    "Waveform cache levels do not match the requested pyramid layout.");
            }
            const auto level_values = level.peak_count * level.channel_count;
            constexpr std::size_t level_header_bytes = 16U;
            if (level_values > options.max_peak_values - total_values ||
                serialized_size > std::numeric_limits<std::size_t>::max() -
                    level_header_bytes ||
                level_values > (std::numeric_limits<std::size_t>::max() -
                    serialized_size - level_header_bytes) / 8U) {
                return core::Result<void>::failure(
                    core::ErrorCode::Validation,
                    "Waveform cache exceeds the configured peak-value or file-size limit.");
            }
            total_values += level_values;
            serialized_size += level_header_bytes +
                static_cast<std::size_t>(level_values) * 8U;
            std::size_t peak_index = 0U;
            for (const auto& peak : level.peaks) {
                if ((peak_index++ & 0x3FFU) == 0U &&
                    cancellation.stop_requested()) {
                    return core::Result<void>::failure(
                        core::ErrorCode::InvalidState,
                        "Waveform cache store was cancelled.");
                }
                if (!std::isfinite(peak.minimum) ||
                    !std::isfinite(peak.maximum) ||
                    peak.minimum > peak.maximum) {
                    return core::Result<void>::failure(
                        core::ErrorCode::Validation,
                        "Waveform cache contains invalid peak values.");
                }
            }

            if (expected_count == 1U) {
                if (level_index + 1U != waveform.levels.size()) {
                    return core::Result<void>::failure(
                        core::ErrorCode::Validation,
                        "Waveform pyramid continues after its coarsest possible level.");
                }
            } else {
                expected_count = 1U + (expected_count - 1U) / 2U;
                if (expected_frames_per_peak >
                    std::numeric_limits<std::uint64_t>::max() / 2U) {
                    return core::Result<void>::failure(
                        core::ErrorCode::Validation,
                        "Waveform peak frame width overflows the supported range.");
                }
                expected_frames_per_peak *= 2U;
            }
        }
        if (serialized_size > limits.max_cache_file_bytes ||
            serialized_size > limits.max_total_cache_bytes) {
            return core::Result<void>::failure(
                core::ErrorCode::Validation,
                "Waveform cache entry exceeds its configured disk budget.");
        }

        if (cancellation.stop_requested()) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState, "Waveform cache store was cancelled.");
        }
        std::vector<std::byte> bytes;
        bytes.reserve(serialized_size);
        bytes.insert(bytes.end(), cache_magic.begin(), cache_magic.end());
        append_u32(bytes, cache_version);
        const auto& key = resolved.value().key;
        bytes.insert(bytes.end(), key.begin(), key.end());
        append_u32(bytes, waveform.sample_rate);
        append_u32(bytes, waveform.channel_count);
        append_u64(bytes, waveform.frame_count);
        append_u64(bytes, options.base_frames_per_peak);
        append_u32(bytes, options.max_levels);
        append_u64(bytes, static_cast<std::uint64_t>(options.max_peak_values));
        append_u32(bytes, static_cast<std::uint32_t>(waveform.levels.size()));
        std::size_t serialized_peak_index = 0U;
        for (const auto& level : waveform.levels) {
            if (cancellation.stop_requested()) {
                return core::Result<void>::failure(
                    core::ErrorCode::InvalidState, "Waveform cache store was cancelled.");
            }
            append_u64(bytes, level.frames_per_peak);
            append_u64(bytes, level.peak_count);
            for (const auto& peak : level.peaks) {
                if ((serialized_peak_index++ & 0x3FFU) == 0U &&
                    cancellation.stop_requested()) {
                    return core::Result<void>::failure(
                        core::ErrorCode::InvalidState, "Waveform cache store was cancelled.");
                }
                append_u32(bytes, std::bit_cast<std::uint32_t>(peak.minimum));
                append_u32(bytes, std::bit_cast<std::uint32_t>(peak.maximum));
            }
        }
        const auto checksum = checksum_with_cancellation(bytes, cancellation);
        if (!checksum) {
            return core::Result<void>::failure(
                checksum.error().code, checksum.error().message);
        }
        bytes.insert(bytes.end(), checksum.value().begin(), checksum.value().end());
        if (bytes.size() != serialized_size) {
            return core::Result<void>::failure(
                core::ErrorCode::Internal,
                "Waveform cache serialization size calculation was inconsistent.");
        }

        if (cancellation.stop_requested()) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState, "Waveform cache store was cancelled.");
        }
        std::error_code error;
        std::filesystem::path temporary;
        bool temporary_created = false;
        for (std::size_t attempt = 0U; attempt < 32U; ++attempt) {
            const auto tick = std::chrono::steady_clock::now()
                .time_since_epoch().count();
            const auto sequence = temp_file_sequence.fetch_add(
                1U, std::memory_order_relaxed);
            temporary = destination;
            temporary += ".tmp-" + std::to_string(tick) + "-" +
                std::to_string(sequence);

            bool already_exists = false;
            const auto written = write_exclusive_temporary_file(
                temporary, bytes, cancellation, already_exists);
            if (!written) {
                return core::Result<void>::failure(
                    written.error().code, written.error().message);
            }
            if (already_exists) continue;
            temporary_created = true;
            break;
        }
        if (!temporary_created) {
            return core::Result<void>::failure(
                core::ErrorCode::Io,
                "Unable to allocate a unique waveform cache temporary file.");
        }

        if (cancellation.stop_requested()) {
            std::filesystem::remove(temporary, error);
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState, "Waveform cache store was cancelled.");
        }
        std::filesystem::rename(temporary, destination, error);
        if (error) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            if (std::filesystem::exists(destination, ignored) && !ignored) {
                auto raced = load(project_root, asset_id, clip, options, limits, cancellation);
                if (raced && raced.value().has_value()) {
                    return core::Result<void>::success();
                }
            }
            return core::Result<void>::failure(
                core::ErrorCode::Io,
                "Unable to atomically publish waveform cache file: " + error.message());
        }

        auto cache_directory = destination.parent_path();
        return prune_cache_directory(
            cache_directory, destination, limits.max_total_cache_bytes, cancellation);
    } catch (const std::bad_alloc&) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to serialize waveform cache.");
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Waveform cache operation failed: ") + exception.what());
    } catch (...) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Waveform cache operation failed with an unknown exception.");
    }
}

} // namespace vmsound::audio
