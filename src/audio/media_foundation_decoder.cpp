#include "audio/media_foundation_decoder.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

namespace vmsound::audio {
namespace {

using Microsoft::WRL::ComPtr;

std::mutex& media_foundation_mutex() {
    static std::mutex mutex;
    return mutex;
}

[[nodiscard]] std::string hresult_text(HRESULT result) {
    std::ostringstream message;
    message << "0x" << std::hex << std::uppercase
            << static_cast<std::uint32_t>(result);
    return message.str();
}

[[nodiscard]] core::Result<DecodedAudioClip> media_error(
    core::ErrorCode code,
    std::string message) {
    return core::Result<DecodedAudioClip>::failure(code, std::move(message));
}

class MediaFoundationSession final {
public:
    MediaFoundationSession() = default;
    ~MediaFoundationSession() {
        if (media_foundation_started_) {
            (void)MFShutdown();
        }
        if (com_initialized_here_) {
            CoUninitialize();
        }
    }

    MediaFoundationSession(const MediaFoundationSession&) = delete;
    MediaFoundationSession& operator=(const MediaFoundationSession&) = delete;

    [[nodiscard]] HRESULT start() noexcept {
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (com_result == S_OK || com_result == S_FALSE) {
            com_initialized_here_ = true;
        } else if (com_result != RPC_E_CHANGED_MODE) {
            return com_result;
        }

        const HRESULT startup_result = MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (SUCCEEDED(startup_result)) {
            media_foundation_started_ = true;
        }
        return startup_result;
    }

private:
    bool com_initialized_here_{false};
    bool media_foundation_started_{false};
};

struct OutputAudioFormat final {
    std::uint32_t sample_rate{0U};
    std::uint32_t channels{0U};
    std::uint32_t bytes_per_sample{0U};
    bool floating_point{false};
};

[[nodiscard]] HRESULT configure_output_type(
    IMFSourceReader* reader,
    const GUID& subtype,
    std::uint32_t bits_per_sample,
    bool floating_point,
    OutputAudioFormat& output) {
    ComPtr<IMFMediaType> requested_type;
    HRESULT result = MFCreateMediaType(&requested_type);
    if (FAILED(result)) return result;

    result = requested_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (FAILED(result)) return result;
    result = requested_type->SetGUID(MF_MT_SUBTYPE, subtype);
    if (FAILED(result)) return result;
    result = requested_type->SetUINT32(
        MF_MT_AUDIO_BITS_PER_SAMPLE, bits_per_sample);
    if (FAILED(result)) return result;

    result = reader->SetCurrentMediaType(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, requested_type.Get());
    if (FAILED(result)) return result;

    ComPtr<IMFMediaType> current_type;
    result = reader->GetCurrentMediaType(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM, &current_type);
    if (FAILED(result)) return result;

    UINT32 sample_rate = 0U;
    UINT32 channels = 0U;
    UINT32 actual_bits = 0U;
    result = current_type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sample_rate);
    if (FAILED(result)) return result;
    result = current_type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
    if (FAILED(result)) return result;
    result = current_type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &actual_bits);
    if (FAILED(result)) return result;

    const std::uint32_t expected_bits = floating_point ? 32U : 16U;
    if (sample_rate == 0U || channels == 0U || actual_bits != expected_bits) {
        return MF_E_INVALIDMEDIATYPE;
    }

    output.sample_rate = sample_rate;
    output.channels = channels;
    output.bytes_per_sample = expected_bits / 8U;
    output.floating_point = floating_point;
    return S_OK;
}

class ScopedMediaBufferLock final {
public:
    explicit ScopedMediaBufferLock(IMFMediaBuffer* buffer) noexcept
        : buffer_(buffer) {}

    ~ScopedMediaBufferLock() {
        unlock();
    }

    ScopedMediaBufferLock(const ScopedMediaBufferLock&) = delete;
    ScopedMediaBufferLock& operator=(const ScopedMediaBufferLock&) = delete;

    [[nodiscard]] HRESULT lock() noexcept {
        if (buffer_ == nullptr) return E_POINTER;
        const HRESULT result = buffer_->Lock(&data_, &maximum_length_, &current_length_);
        locked_ = SUCCEEDED(result);
        return result;
    }

    void unlock() noexcept {
        if (locked_ && buffer_ != nullptr) {
            (void)buffer_->Unlock();
            locked_ = false;
        }
    }

    [[nodiscard]] BYTE* data() const noexcept { return data_; }
    [[nodiscard]] DWORD current_length() const noexcept { return current_length_; }

private:
    IMFMediaBuffer* buffer_{nullptr};
    BYTE* data_{nullptr};
    DWORD maximum_length_{0U};
    DWORD current_length_{0U};
    bool locked_{false};
};

[[nodiscard]] bool append_sample(
    IMFSourceReader* reader,
    IMFSample* sample,
    const OutputAudioFormat& format,
    const AudioDecodeOptions& options,
    DecodedAudioClip& clip,
    std::string& error_message) {
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT result = sample->ConvertToContiguousBuffer(&buffer);
    if (FAILED(result)) {
        error_message = "Unable to access decoded audio sample. HRESULT " +
            hresult_text(result);
        return false;
    }

    ScopedMediaBufferLock lock(buffer.Get());
    result = lock.lock();
    if (FAILED(result)) {
        error_message = "Unable to lock decoded audio sample. HRESULT " +
            hresult_text(result);
        return false;
    }

    const std::size_t bytes_per_frame =
        static_cast<std::size_t>(format.channels) * format.bytes_per_sample;
    if (bytes_per_frame == 0U ||
        static_cast<std::size_t>(lock.current_length()) % bytes_per_frame != 0U) {
        error_message = "The decoded audio sample ends in the middle of a frame.";
        return false;
    }

    const std::size_t frame_count =
        static_cast<std::size_t>(lock.current_length()) / bytes_per_frame;
    if (format.channels != 0U &&
        frame_count > std::numeric_limits<std::size_t>::max() / format.channels) {
        error_message = "The decoded audio sample count exceeds the supported range.";
        return false;
    }
    const std::size_t sample_count =
        frame_count * static_cast<std::size_t>(format.channels);
    if (sample_count > std::numeric_limits<std::size_t>::max() -
            clip.interleaved_samples.size()) {
        error_message = "The decoded audio sample count overflows this platform.";
        return false;
    }

    const std::size_t current_bytes =
        clip.interleaved_samples.size() * sizeof(float);
    if (current_bytes > options.max_decoded_bytes ||
        sample_count > (options.max_decoded_bytes - current_bytes) / sizeof(float)) {
        error_message =
            "The decoded audio exceeds the configured memory limit.";
        return false;
    }

    const std::size_t original_size = clip.interleaved_samples.size();
    clip.interleaved_samples.resize(original_size + sample_count);
    const BYTE* source = lock.data();

    if (format.floating_point) {
        for (std::size_t index = 0U; index < sample_count; ++index) {
            float value = 0.0F;
            std::memcpy(
                &value,
                source + index * sizeof(float),
                sizeof(float));
            clip.interleaved_samples[original_size + index] =
                std::isfinite(value) ? value : 0.0F;
        }
    } else {
        for (std::size_t index = 0U; index < sample_count; ++index) {
            std::int16_t value = 0;
            std::memcpy(
                &value,
                source + index * sizeof(std::int16_t),
                sizeof(std::int16_t));
            clip.interleaved_samples[original_size + index] =
                static_cast<float>(value) / 32768.0F;
        }
    }

    if (frame_count > std::numeric_limits<std::size_t>::max() - clip.frame_count) {
        error_message = "The decoded audio duration exceeds the supported range.";
        return false;
    }
    clip.frame_count += frame_count;
    lock.unlock();
    (void)reader;
    return true;
}

} // namespace

core::Result<DecodedAudioClip> decode_media_foundation_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options) {
    if (path.empty()) {
        return media_error(
            core::ErrorCode::InvalidArgument,
            "An audio file path is required.");
    }
    if (options.max_file_bytes == 0U || options.max_decoded_bytes == 0U ||
        options.max_channels == 0U) {
        return media_error(
            core::ErrorCode::InvalidArgument,
            "Audio decoder resource limits must be greater than zero.");
    }

    std::error_code file_error;
    const auto file_size = std::filesystem::file_size(path, file_error);
    if (file_error) {
        return media_error(
            core::ErrorCode::Io,
            "Unable to inspect audio file size: " + file_error.message());
    }
    if (file_size > options.max_file_bytes) {
        return media_error(
            core::ErrorCode::Validation,
            "The audio file exceeds the configured input-size limit.");
    }

    // Media Foundation startup/shutdown is process-wide. Serialize decoder
    // sessions so one import cannot shut the platform down during another.
    std::lock_guard<std::mutex> platform_lock(media_foundation_mutex());
    MediaFoundationSession session;
    HRESULT result = session.start();
    if (FAILED(result)) {
        return media_error(
            core::ErrorCode::Io,
            "Windows Media Foundation could not be initialized. HRESULT " +
                hresult_text(result) +
                ". Check that the Windows Media Foundation components are installed.");
    }

    ComPtr<IMFSourceReader> reader;
    result = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
    if (FAILED(result) || !reader) {
        return media_error(
            core::ErrorCode::Validation,
            "Windows could not open or recognize this audio file. It may use a "
            "codec that is not installed. HRESULT " + hresult_text(result));
    }

    result = reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(result)) {
        return media_error(
            core::ErrorCode::Io,
            "Unable to select the audio stream. HRESULT " + hresult_text(result));
    }
    result = reader->SetStreamSelection(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(result)) {
        return media_error(
            core::ErrorCode::Validation,
            "The selected media file does not contain a decodable audio stream. HRESULT " +
                hresult_text(result));
    }

    OutputAudioFormat output_format{};
    HRESULT float_result = configure_output_type(
        reader.Get(), MFAudioFormat_Float, 32U, true, output_format);
    if (FAILED(float_result)) {
        // Some installed decoder transforms expose PCM16 but not Float32.
        // Requesting PCM16 lets Media Foundation perform the conversion.
        const HRESULT pcm_result = configure_output_type(
            reader.Get(), MFAudioFormat_PCM, 16U, false, output_format);
        if (FAILED(pcm_result)) {
            return media_error(
                core::ErrorCode::Validation,
                "Windows could not convert this file to Float32 or PCM16 audio. "
                "Float32 HRESULT " + hresult_text(float_result) +
                "; PCM16 HRESULT " + hresult_text(pcm_result));
        }
    }

    if (output_format.channels > options.max_channels) {
        return media_error(
            core::ErrorCode::Validation,
            "The audio file has more channels than the configured decoder limit.");
    }

    DecodedAudioClip clip;
    clip.sample_rate = output_format.sample_rate;
    clip.channel_count = output_format.channels;

    for (;;) {
        DWORD stream_index = 0U;
        DWORD stream_flags = 0U;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;

        result = reader->ReadSample(
            MF_SOURCE_READER_FIRST_AUDIO_STREAM,
            0U,
            &stream_index,
            &stream_flags,
            &timestamp,
            &sample);
        if (FAILED(result)) {
            return media_error(
                core::ErrorCode::Io,
                "Windows Media Foundation failed while decoding the audio stream. HRESULT " +
                    hresult_text(result));
        }
        if ((stream_flags & MF_SOURCE_READERF_ERROR) != 0U) {
            return media_error(
                core::ErrorCode::Io,
                "Windows Media Foundation reported a decoder error while reading the file.");
        }
        if ((stream_flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0U) {
            return media_error(
                core::ErrorCode::Validation,
                "The audio stream changed format while decoding; this file cannot be "
                "represented as one continuous project asset.");
        }
        if ((stream_flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0U) {
            break;
        }
        if (!sample) {
            continue;
        }

        std::string append_error;
        if (!append_sample(
                reader.Get(), sample.Get(), output_format,
                options, clip, append_error)) {
            return media_error(core::ErrorCode::Validation, std::move(append_error));
        }
    }

    if (clip.frame_count == 0U || !clip.is_valid()) {
        return media_error(
            core::ErrorCode::Validation,
            "The selected file did not contain usable decoded audio samples.");
    }
    return core::Result<DecodedAudioClip>::success(std::move(clip));
}

} // namespace vmsound::audio
