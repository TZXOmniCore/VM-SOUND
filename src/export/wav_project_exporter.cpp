#include "export/wav_project_exporter.hpp"

#include "audio/audio_graph_processor.hpp"
#include "audio/pcm_conversion.hpp"
#include "audio/audio_timeline_track_processor.hpp"
#include "projects/project_audio_graph_factory.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace vmsound::exporting {
namespace {

using core::ErrorCode;
using core::Result;

constexpr std::uint64_t maximum_riff_payload =
    static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) - 36U;
std::atomic<std::uint64_t> temporary_sequence{0U};

struct SampleFormatInfo final {
    audio::PcmSampleFormat pcm;
    std::uint16_t wav_tag{1U};
    std::uint16_t bits_per_sample{16U};
};

[[nodiscard]] Result<SampleFormatInfo> resolve_format(WavSampleFormat format) {
    switch (format) {
    case WavSampleFormat::Pcm16:
        return Result<SampleFormatInfo>::success({
            {audio::PcmEncoding::Signed16, 2U, 0U}, 1U, 16U});
    case WavSampleFormat::Pcm24:
        return Result<SampleFormatInfo>::success({
            {audio::PcmEncoding::Signed24, 3U, 0U}, 1U, 24U});
    case WavSampleFormat::Pcm32:
        return Result<SampleFormatInfo>::success({
            {audio::PcmEncoding::Signed32, 4U, 0U}, 1U, 32U});
    case WavSampleFormat::Float32:
        return Result<SampleFormatInfo>::success({
            {audio::PcmEncoding::Float32, 4U, 0U}, 3U, 32U});
    }
    return Result<SampleFormatInfo>::failure(
        ErrorCode::InvalidArgument, "Unsupported WAV sample format.");
}

void store_u16(std::array<unsigned char, 4U>& bytes, std::uint16_t value) noexcept {
    bytes[0] = static_cast<unsigned char>(value & 0xFFU);
    bytes[1] = static_cast<unsigned char>((value >> 8U) & 0xFFU);
}

void store_u32(std::array<unsigned char, 4U>& bytes, std::uint32_t value) noexcept {
    bytes[0] = static_cast<unsigned char>(value & 0xFFU);
    bytes[1] = static_cast<unsigned char>((value >> 8U) & 0xFFU);
    bytes[2] = static_cast<unsigned char>((value >> 16U) & 0xFFU);
    bytes[3] = static_cast<unsigned char>((value >> 24U) & 0xFFU);
}

[[nodiscard]] bool write_bytes(
    std::FILE* file, const void* data, std::size_t size) noexcept {
    return file != nullptr && (size == 0U || std::fwrite(data, 1U, size, file) == size);
}

[[nodiscard]] bool write_u16(std::FILE* file, std::uint16_t value) noexcept {
    std::array<unsigned char, 4U> bytes{};
    store_u16(bytes, value);
    return write_bytes(file, bytes.data(), 2U);
}

[[nodiscard]] bool write_u32(std::FILE* file, std::uint32_t value) noexcept {
    std::array<unsigned char, 4U> bytes{};
    store_u32(bytes, value);
    return write_bytes(file, bytes.data(), 4U);
}

[[nodiscard]] bool seek_file(std::FILE* file, long offset) noexcept {
#ifdef _WIN32
    return file != nullptr && _fseeki64(file, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return file != nullptr && std::fseek(file, offset, SEEK_SET) == 0;
#endif
}

[[nodiscard]] std::FILE* create_exclusive_file(
    const std::filesystem::path& path,
    bool& already_exists,
    std::error_code& failure) noexcept {
    already_exists = false;
    failure.clear();
#ifdef _WIN32
    const HANDLE handle = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0U,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        already_exists = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS;
        failure = std::error_code(static_cast<int>(error), std::system_category());
        return nullptr;
    }

    const int descriptor = _open_osfhandle(
        reinterpret_cast<std::intptr_t>(handle), _O_BINARY | _O_RDWR);
    if (descriptor < 0) {
        const int saved_error = errno;
        (void)CloseHandle(handle);
        (void)DeleteFileW(path.c_str());
        failure = std::error_code(saved_error, std::generic_category());
        return nullptr;
    }
    auto* file = _fdopen(descriptor, "w+b");
    if (file == nullptr) {
        const int saved_error = errno;
        (void)_close(descriptor);
        (void)DeleteFileW(path.c_str());
        failure = std::error_code(saved_error, std::generic_category());
        return nullptr;
    }
    return file;
#else
    int flags = O_CREAT | O_EXCL | O_RDWR;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int descriptor = ::open(path.c_str(), flags, S_IRUSR | S_IWUSR);
    if (descriptor < 0) {
        const int saved_error = errno;
        already_exists = saved_error == EEXIST;
        failure = std::error_code(saved_error, std::generic_category());
        return nullptr;
    }
    auto* file = ::fdopen(descriptor, "w+b");
    if (file == nullptr) {
        const int saved_error = errno;
        (void)::close(descriptor);
        (void)::unlink(path.c_str());
        failure = std::error_code(saved_error, std::generic_category());
    }
    return file;
#endif
}

void remove_file(const std::filesystem::path& path) noexcept {
    if (path.empty()) return;
#ifdef _WIN32
    (void)DeleteFileW(path.c_str());
#else
    (void)::unlink(path.c_str());
#endif
}

[[nodiscard]] bool flush_file(std::FILE* file) noexcept {
    if (file == nullptr || std::fflush(file) != 0) return false;
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return ::fsync(::fileno(file)) == 0;
#endif
}

[[nodiscard]] bool publish_file(
    const std::filesystem::path& temporary,
    const std::filesystem::path& destination,
    std::error_code& failure) noexcept {
#ifdef _WIN32
    if (MoveFileExW(
            temporary.c_str(),
            destination.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
        failure.clear();
        return true;
    }
    failure = std::error_code(
        static_cast<int>(GetLastError()), std::system_category());
    return false;
#else
    if (::rename(temporary.c_str(), destination.c_str()) == 0) {
        failure.clear();
        return true;
    }
    failure = std::error_code(errno, std::generic_category());
    return false;
#endif
}

class TemporaryWavFile final {
public:
    TemporaryWavFile() = default;

    TemporaryWavFile(
        const TemporaryWavFile&) = delete;
    TemporaryWavFile& operator=(
        const TemporaryWavFile&) = delete;

    TemporaryWavFile(TemporaryWavFile&& other) noexcept
        : destination_(std::move(other.destination_)),
          temporary_(std::move(other.temporary_)),
          file_(std::exchange(other.file_, nullptr)),
          bytes_per_frame_(other.bytes_per_frame_),
          data_bytes_(other.data_bytes_),
          owns_temporary_(std::exchange(other.owns_temporary_, false)),
          published_(std::exchange(other.published_, true)) {}

    TemporaryWavFile& operator=(TemporaryWavFile&& other) noexcept {
        if (this == &other) return *this;
        discard();
        destination_ = std::move(other.destination_);
        temporary_ = std::move(other.temporary_);
        file_ = std::exchange(other.file_, nullptr);
        bytes_per_frame_ = other.bytes_per_frame_;
        data_bytes_ = other.data_bytes_;
        owns_temporary_ = std::exchange(other.owns_temporary_, false);
        published_ = std::exchange(other.published_, true);
        return *this;
    }

    ~TemporaryWavFile() {
        discard();
    }

    [[nodiscard]] static Result<TemporaryWavFile> create(
        const std::filesystem::path& destination,
        std::uint32_t sample_rate,
        const SampleFormatInfo& format) {
        if (destination.empty() || destination.filename().empty()) {
            return Result<TemporaryWavFile>::failure(
                ErrorCode::InvalidArgument, "A WAV destination filename is required.");
        }
        if (sample_rate < 8000U || sample_rate > 384000U) {
            return Result<TemporaryWavFile>::failure(
                ErrorCode::Validation, "WAV sample rate must be between 8 and 384 kHz.");
        }

        TemporaryWavFile result;
        result.destination_ = destination;
        result.bytes_per_frame_ =
            static_cast<std::uint32_t>(2U * format.pcm.bytes_per_sample);

        for (std::uint32_t attempt = 0U; attempt < 64U; ++attempt) {
            const auto sequence = temporary_sequence.fetch_add(
                1U, std::memory_order_relaxed);
            result.temporary_ = destination;
#ifdef _WIN32
            result.temporary_ +=
                L".vmsound-tmp-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(sequence);
#else
            result.temporary_ +=
                ".vmsound-tmp-" + std::to_string(static_cast<unsigned long long>(::getpid())) +
                "-" + std::to_string(sequence);
#endif
            bool collision = false;
            std::error_code creation_error;
            result.file_ = create_exclusive_file(
                result.temporary_, collision, creation_error);
            if (result.file_ != nullptr) {
                result.owns_temporary_ = true;
                break;
            }
            if (!collision) {
                const auto detail = creation_error
                    ? creation_error.message()
                    : std::string("unknown operating-system error");
                return Result<TemporaryWavFile>::failure(
                    ErrorCode::Io,
                    "Unable to create a same-directory temporary WAV file: " + detail);
            }
        }

        if (result.file_ == nullptr) {
            return Result<TemporaryWavFile>::failure(
                ErrorCode::Io, "Unable to reserve a unique temporary WAV filename.");
        }

        if (!result.write_header(sample_rate, format)) {
            result.discard();
            return Result<TemporaryWavFile>::failure(
                ErrorCode::Io, "Unable to write the initial RIFF/WAVE header.");
        }
        return Result<TemporaryWavFile>::success(std::move(result));
    }

    [[nodiscard]] Result<void> append(
        const float* left,
        const float* right,
        std::uint32_t frame_count,
        const SampleFormatInfo& format) {
        if (file_ == nullptr || published_) {
            return Result<void>::failure(
                ErrorCode::InvalidState, "WAV output is no longer writable.");
        }
        if (frame_count == 0U) return Result<void>::success();
        if (left == nullptr || right == nullptr || left == right) {
            return Result<void>::failure(
                ErrorCode::InvalidArgument, "WAV export requires two distinct audio channels.");
        }

        const auto bytes_per_frame = static_cast<std::size_t>(bytes_per_frame_);
        if (frame_count > std::numeric_limits<std::size_t>::max() / bytes_per_frame) {
            return Result<void>::failure(
                ErrorCode::Validation, "WAV output block size overflows addressable memory.");
        }
        const auto block_bytes = static_cast<std::size_t>(frame_count) * bytes_per_frame;
        if (data_bytes_ > maximum_riff_payload ||
            block_bytes > maximum_riff_payload - data_bytes_) {
            return Result<void>::failure(
                ErrorCode::Validation, "The output exceeds the 4 GiB RIFF/WAVE size limit.");
        }

        try {
            std::vector<std::byte> interleaved(block_bytes);
            const float* input_channels[]{left, right};
            if (!audio::convert_planar_float_to_interleaved(
                    input_channels,
                    2U,
                    frame_count,
                    format.pcm,
                    interleaved.data(),
                    interleaved.size())) {
                return Result<void>::failure(
                    ErrorCode::Validation, "Audio-to-PCM conversion rejected the export block.");
            }
            if (!write_bytes(file_, interleaved.data(), interleaved.size())) {
                return Result<void>::failure(
                    ErrorCode::Io, "A write failed while streaming WAV audio data.");
            }
            data_bytes_ += static_cast<std::uint64_t>(block_bytes);
            return Result<void>::success();
        } catch (const std::bad_alloc&) {
            return Result<void>::failure(
                ErrorCode::Internal, "Insufficient memory for the WAV conversion buffer.");
        } catch (const std::length_error&) {
            return Result<void>::failure(
                ErrorCode::Validation, "The WAV conversion buffer exceeds its supported size.");
        }
    }

    [[nodiscard]] Result<void> finalize() {
        if (file_ == nullptr || published_) {
            return Result<void>::failure(
                ErrorCode::InvalidState, "WAV output cannot be finalized in its current state.");
        }
        if (data_bytes_ > maximum_riff_payload) {
            return Result<void>::failure(
                ErrorCode::Validation, "The output exceeds the 4 GiB RIFF/WAVE size limit.");
        }

        const auto riff_size = static_cast<std::uint32_t>(36U + data_bytes_);
        const auto data_size = static_cast<std::uint32_t>(data_bytes_);
        if (!seek_file(file_, 4L) || !write_u32(file_, riff_size) ||
            !seek_file(file_, 40L) || !write_u32(file_, data_size) ||
            !flush_file(file_)) {
            discard();
            return Result<void>::failure(
                ErrorCode::Io, "Unable to finalize or flush the RIFF/WAVE header and data.");
        }

        const int close_result = std::fclose(file_);
        file_ = nullptr;
        if (close_result != 0) {
            discard();
            return Result<void>::failure(
                ErrorCode::Io, "Unable to close the completed temporary WAV file.");
        }

        std::error_code publish_error;
        if (!publish_file(temporary_, destination_, publish_error)) {
            const auto message = publish_error
                ? publish_error.message()
                : std::string("unknown operating-system error");
            discard();
            return Result<void>::failure(
                ErrorCode::Io, "Unable to publish the completed WAV file: " + message);
        }

        published_ = true;
        owns_temporary_ = false;
        temporary_.clear();
        return Result<void>::success();
    }

    void discard() noexcept {
        if (file_ != nullptr) {
            (void)std::fclose(file_);
            file_ = nullptr;
        }
        if (owns_temporary_) remove_file(temporary_);
        owns_temporary_ = false;
        temporary_.clear();
        published_ = true;
    }

    [[nodiscard]] std::uint64_t data_bytes() const noexcept { return data_bytes_; }

private:
    [[nodiscard]] bool write_header(
        std::uint32_t sample_rate,
        const SampleFormatInfo& format) noexcept {
        if (file_ == nullptr) return false;
        static constexpr char riff[] = "RIFF";
        static constexpr char wave[] = "WAVE";
        static constexpr char fmt[] = "fmt ";
        static constexpr char data[] = "data";
        const auto block_align = static_cast<std::uint16_t>(bytes_per_frame_);
        const auto byte_rate =
            sample_rate * static_cast<std::uint32_t>(bytes_per_frame_);

        return write_bytes(file_, riff, 4U) &&
            write_u32(file_, 0U) &&
            write_bytes(file_, wave, 4U) &&
            write_bytes(file_, fmt, 4U) &&
            write_u32(file_, 16U) &&
            write_u16(file_, format.wav_tag) &&
            write_u16(file_, 2U) &&
            write_u32(file_, sample_rate) &&
            write_u32(file_, byte_rate) &&
            write_u16(file_, block_align) &&
            write_u16(file_, format.bits_per_sample) &&
            write_bytes(file_, data, 4U) &&
            write_u32(file_, 0U);
    }

    std::filesystem::path destination_;
    std::filesystem::path temporary_;
    std::FILE* file_{nullptr};
    std::uint32_t bytes_per_frame_{0U};
    std::uint64_t data_bytes_{0U};
    bool owns_temporary_{false};
    bool published_{false};
};

class PreparedGraphGuard final {
public:
    explicit PreparedGraphGuard(audio::AudioGraphProcessor& graph) noexcept
        : graph_(&graph) {}
    ~PreparedGraphGuard() {
        if (graph_ != nullptr) graph_->release();
    }
    PreparedGraphGuard(const PreparedGraphGuard&) = delete;
    PreparedGraphGuard& operator=(const PreparedGraphGuard&) = delete;
private:
    audio::AudioGraphProcessor* graph_;
};

} // namespace

Result<WavExportResult> WavProjectExporter::export_project(
    const std::filesystem::path& destination,
    const projects::ProjectDocument& document,
    const projects::DecodedAudioAssetMap& decoded_assets,
    WavExportOptions options,
    std::stop_token stop_token,
    WavExportProgressCallback progress) {
    const auto format_result = resolve_format(options.sample_format);
    if (!format_result) {
        return Result<WavExportResult>::failure(
            format_result.error().code, format_result.error().message);
    }
    const auto format = format_result.value();

    if (options.block_size < 16U || options.block_size > 8192U) {
        return Result<WavExportResult>::failure(
            ErrorCode::InvalidArgument,
            "WAV export block size must be between 16 and 8192 frames.");
    }
    if (destination.empty() || destination.filename().empty()) {
        return Result<WavExportResult>::failure(
            ErrorCode::InvalidArgument, "A WAV destination filename is required.");
    }
    if (stop_token.stop_requested()) {
        return Result<WavExportResult>::failure(
            ErrorCode::InvalidState, "WAV export was cancelled before rendering started.");
    }

    try {
        auto graph_result = projects::ProjectAudioGraphFactory::build(
            document, decoded_assets);
        if (!graph_result) {
            return Result<WavExportResult>::failure(
                graph_result.error().code, graph_result.error().message);
        }
        auto graph = std::move(graph_result).value();

        std::uint64_t total_frames = 0U;
        for (const auto& binding : graph.tracks) {
            if (binding.timeline != nullptr) {
                total_frames = std::max(
                    total_frames, binding.timeline->duration_frames());
            }
        }
        if (total_frames == 0U) {
            return Result<WavExportResult>::failure(
                ErrorCode::Validation, "The project contains no timeline audio to export.");
        }

        const auto bytes_per_frame = static_cast<std::uint64_t>(
            2U * format.pcm.bytes_per_sample);
        if (total_frames > maximum_riff_payload / bytes_per_frame) {
            return Result<WavExportResult>::failure(
                ErrorCode::Validation,
                "The rendered project exceeds the 4 GiB RIFF/WAVE limit. Export a shorter range or use a future RF64 exporter.");
        }

        const audio::AudioDeviceConfig offline_config{
            static_cast<double>(document.settings.sample_rate),
            options.block_size,
            0U,
            2U
        };
        const auto prepared = graph.processor->prepare(offline_config);
        if (!prepared) {
            return Result<WavExportResult>::failure(
                prepared.error().code, prepared.error().message);
        }
        PreparedGraphGuard graph_guard(*graph.processor);

        bool any_playable_track = false;
        for (const auto& binding : graph.tracks) {
            if (binding.timeline == nullptr || binding.timeline->duration_frames() == 0U) {
                continue;
            }
            const auto started = binding.timeline->play();
            if (!started) {
                return Result<WavExportResult>::failure(
                    started.error().code,
                    "Unable to start offline rendering for track " + binding.id +
                        ": " + started.error().message);
            }
            any_playable_track = true;
        }
        if (!any_playable_track) {
            return Result<WavExportResult>::failure(
                ErrorCode::Validation, "The project contains no playable timeline tracks.");
        }

        auto writer_result = TemporaryWavFile::create(
            destination, document.settings.sample_rate, format);
        if (!writer_result) {
            return Result<WavExportResult>::failure(
                writer_result.error().code, writer_result.error().message);
        }
        auto writer = std::move(writer_result).value();

        std::vector<float> left(options.block_size, 0.0F);
        std::vector<float> right(options.block_size, 0.0F);
        float* output_channels[]{left.data(), right.data()};

        if (progress && !progress({0U, total_frames, 0.0})) {
            return Result<WavExportResult>::failure(
                ErrorCode::InvalidState, "WAV export was cancelled by the progress callback.");
        }

        std::uint64_t rendered_frames = 0U;
        while (rendered_frames < total_frames) {
            if (stop_token.stop_requested()) {
                return Result<WavExportResult>::failure(
                    ErrorCode::InvalidState, "WAV export was cancelled.");
            }

            const auto remaining = total_frames - rendered_frames;
            const auto frames = static_cast<std::uint32_t>(
                std::min<std::uint64_t>(remaining, options.block_size));
            const audio::AudioProcessContext context{
                nullptr,
                output_channels,
                0U,
                2U,
                frames,
                static_cast<double>(document.settings.sample_rate)
            };
            graph.processor->process(context);

            const auto appended = writer.append(
                left.data(), right.data(), frames, format);
            if (!appended) {
                return Result<WavExportResult>::failure(
                    appended.error().code, appended.error().message);
            }

            rendered_frames += frames;
            if (progress) {
                const double fraction =
                    static_cast<double>(rendered_frames) /
                    static_cast<double>(total_frames);
                if (!progress({rendered_frames, total_frames, fraction})) {
                    return Result<WavExportResult>::failure(
                        ErrorCode::InvalidState,
                        "WAV export was cancelled by the progress callback.");
                }
            }
        }

        if (stop_token.stop_requested()) {
            return Result<WavExportResult>::failure(
                ErrorCode::InvalidState, "WAV export was cancelled before finalization.");
        }

        const auto finalized = writer.finalize();
        if (!finalized) {
            return Result<WavExportResult>::failure(
                finalized.error().code, finalized.error().message);
        }

        return Result<WavExportResult>::success({
            destination,
            document.settings.sample_rate,
            rendered_frames,
            options.sample_format,
            writer.data_bytes()
        });
    } catch (const std::bad_alloc&) {
        return Result<WavExportResult>::failure(
            ErrorCode::Internal, "Insufficient memory to render the project to WAV.");
    } catch (const std::exception& exception) {
        return Result<WavExportResult>::failure(
            ErrorCode::Internal,
            std::string("Offline WAV export failed: ") + exception.what());
    } catch (...) {
        return Result<WavExportResult>::failure(
            ErrorCode::Internal, "Offline WAV export failed with an unknown exception.");
    }
}

} // namespace vmsound::exporting
