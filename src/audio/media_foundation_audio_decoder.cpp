#include "audio/media_foundation_audio_decoder.hpp"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace vmsound::audio {
namespace {

using Microsoft::WRL::ComPtr;

[[nodiscard]] std::string hresult_text(HRESULT value) {
    std::ostringstream stream;
    stream << "0x" << std::uppercase << std::hex
           << static_cast<std::uint32_t>(value);
    return stream.str();
}

[[nodiscard]] core::Result<DecodedAudioClip> decode_error(
    core::ErrorCode code, std::string message) {
    return core::Result<DecodedAudioClip>::failure(code, std::move(message));
}

class ComApartment final {
public:
    ComApartment() noexcept : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment() {
        if (SUCCEEDED(result_)) CoUninitialize();
    }
    [[nodiscard]] bool valid() const noexcept {
        return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
    }
    [[nodiscard]] HRESULT result() const noexcept { return result_; }

private:
    HRESULT result_;
};

class MediaFoundationRuntime final {
public:
    MediaFoundationRuntime() noexcept : result_(MFStartup(MF_VERSION, MFSTARTUP_FULL)) {}
    ~MediaFoundationRuntime() {
        if (SUCCEEDED(result_)) MFShutdown();
    }
    [[nodiscard]] HRESULT result() const noexcept { return result_; }

private:
    HRESULT result_;
};

[[nodiscard]] HRESULT ensure_media_foundation_started() noexcept {
    static const MediaFoundationRuntime runtime;
    return runtime.result();
}

[[nodiscard]] bool supported_extension(const std::filesystem::path& path) {
    auto extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(),
        [](wchar_t value) {
            return value >= L'A' && value <= L'Z'
                ? static_cast<wchar_t>(value - L'A' + L'a')
                : value;
        });
    return extension == L".mp3" || extension == L".m4a" ||
           extension == L".mp4" || extension == L".aac" ||
           extension == L".wma" || extension == L".asf" ||
           extension == L".flac" || extension == L".ogg" ||
           extension == L".oga" || extension == L".opus" ||
           extension == L".aifc" || extension == L".caf";
}

} // namespace

bool is_media_foundation_audio_file_extension(const std::filesystem::path& path) {
    return supported_extension(path);
}

core::Result<DecodedAudioClip> decode_media_foundation_audio_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options) {
    if (!supported_extension(path)) {
        return decode_error(
            core::ErrorCode::Validation,
            "The file extension is not routed to the Windows compressed-audio decoder.");
    }
    if (options.max_file_bytes == 0U || options.max_decoded_bytes == 0U ||
        options.max_channels == 0U || options.max_channels > 64U) {
        return decode_error(
            core::ErrorCode::InvalidArgument,
            "Audio decode resource limits are invalid.");
    }

    std::error_code file_error;
    const auto input_size = std::filesystem::file_size(path, file_error);
    if (file_error || input_size == 0U) {
        return decode_error(
            core::ErrorCode::Io,
            "Unable to read the selected audio file size: " + file_error.message());
    }
    if (input_size > options.max_file_bytes) {
        return decode_error(
            core::ErrorCode::Validation,
            "The compressed audio file exceeds the configured import-size limit.");
    }

    ComApartment apartment;
    if (!apartment.valid()) {
        return decode_error(
            core::ErrorCode::Internal,
            "Unable to initialize COM for Windows audio decoding: " +
                hresult_text(apartment.result()));
    }

    const HRESULT startup = ensure_media_foundation_started();
    if (FAILED(startup)) {
        return decode_error(
            core::ErrorCode::Internal,
            "Windows Media Foundation could not start: " + hresult_text(startup));
    }

    ComPtr<IMFSourceReader> reader;
    HRESULT result = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
    if (FAILED(result) || !reader) {
        return decode_error(
            core::ErrorCode::Validation,
            "No installed Windows Media Foundation decoder could open this audio file. "
            "Install a codec for this format or choose WAV/AIFF. HRESULT: " +
                hresult_text(result));
    }

    result = reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(result)) {
        return decode_error(core::ErrorCode::Internal,
            "Unable to disable non-audio streams: " + hresult_text(result));
    }
    result = reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(result)) {
        return decode_error(core::ErrorCode::Validation,
            "The selected file does not expose a decodable audio stream: " +
                hresult_text(result));
    }

    ComPtr<IMFMediaType> native_type;
    result = reader->GetNativeMediaType(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0U, &native_type);
    if (FAILED(result) || !native_type) {
        return decode_error(core::ErrorCode::Validation,
            "Unable to inspect the source audio stream: " + hresult_text(result));
    }

    UINT32 source_channels = 0U;
    UINT32 source_rate = 0U;
    result = native_type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &source_channels);
    if (FAILED(result) || source_channels == 0U) {
        return decode_error(core::ErrorCode::Validation,
            "The source audio stream has no valid channel count.");
    }
    result = native_type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &source_rate);
    if (FAILED(result) || source_rate < 8000U || source_rate > 384000U) {
        return decode_error(core::ErrorCode::Validation,
            "The source audio sample rate is outside the supported 8–384 kHz range.");
    }

    // The current playback graph is mono/stereo. Ask Media Foundation for at
    // most two channels; it uses an installed channel-mixer transform if the
    // compressed source has a wider layout.
    const UINT32 output_channels = std::min<UINT32>(
        source_channels, std::min<UINT32>(options.max_channels, 2U));
    if (output_channels == 0U) {
        return decode_error(core::ErrorCode::Validation,
            "The source audio stream has no channels that the engine can render.");
    }

    ComPtr<IMFMediaType> output_type;
    result = MFCreateMediaType(&output_type);
    if (FAILED(result)) {
        return decode_error(core::ErrorCode::Internal,
            "Unable to allocate a PCM output media type: " + hresult_text(result));
    }
    result = output_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(result)) result = output_type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    if (SUCCEEDED(result)) result = output_type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32U);
    if (SUCCEEDED(result)) result = output_type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, output_channels);
    if (SUCCEEDED(result)) result = output_type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, source_rate);
    if (SUCCEEDED(result)) result = output_type->SetUINT32(
        MF_MT_AUDIO_BLOCK_ALIGNMENT, output_channels * static_cast<UINT32>(sizeof(float)));
    if (SUCCEEDED(result)) result = output_type->SetUINT32(
        MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
        source_rate * output_channels * static_cast<UINT32>(sizeof(float)));
    if (FAILED(result)) {
        return decode_error(core::ErrorCode::Internal,
            "Unable to configure Float32 audio output: " + hresult_text(result));
    }

    result = reader->SetCurrentMediaType(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, output_type.Get());
    if (FAILED(result)) {
        return decode_error(
            core::ErrorCode::Validation,
            "The installed Windows codec cannot convert this file to the VM SOUND "
            "Float32 editing format: " + hresult_text(result));
    }

    ComPtr<IMFMediaType> negotiated_type;
    result = reader->GetCurrentMediaType(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM, &negotiated_type);
    if (FAILED(result) || !negotiated_type) {
        return decode_error(core::ErrorCode::Internal,
            "Unable to inspect the negotiated decoded audio format: " +
                hresult_text(result));
    }

    UINT32 channels = 0U;
    UINT32 sample_rate = 0U;
    result = negotiated_type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
    if (SUCCEEDED(result)) {
        result = negotiated_type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sample_rate);
    }
    GUID subtype{};
    if (SUCCEEDED(result)) result = negotiated_type->GetGUID(MF_MT_SUBTYPE, &subtype);
    if (FAILED(result) || channels == 0U || channels > 2U ||
        sample_rate < 8000U || sample_rate > 384000U ||
        subtype != MFAudioFormat_Float) {
        return decode_error(core::ErrorCode::Validation,
            "The negotiated decoder output is not supported interleaved Float32 mono/stereo audio.");
    }

    DecodedAudioClip clip;
    clip.sample_rate = sample_rate;
    clip.channel_count = channels;
    std::size_t decoded_bytes = 0U;
    constexpr DWORD read_flags = 0U;

    for (;;) {
        DWORD stream_flags = 0U;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        result = reader->ReadSample(
            MF_SOURCE_READER_FIRST_AUDIO_STREAM,
            read_flags,
            &stream_flags,
            &timestamp,
            &sample);
        if (FAILED(result)) {
            return decode_error(core::ErrorCode::Io,
                "Windows Media Foundation failed while decoding the audio stream: " +
                    hresult_text(result));
        }
        if ((stream_flags & MF_SOURCE_READERF_ERROR) != 0U) {
            return decode_error(core::ErrorCode::Io,
                "Windows Media Foundation reported a source-reader decoding error.");
        }
        if (sample) {
            ComPtr<IMFMediaBuffer> buffer;
            result = sample->ConvertToContiguousBuffer(&buffer);
            if (FAILED(result) || !buffer) {
                return decode_error(core::ErrorCode::Io,
                    "Unable to access a decoded audio sample: " + hresult_text(result));
            }

            BYTE* data = nullptr;
            DWORD maximum_length = 0U;
            DWORD current_length = 0U;
            result = buffer->Lock(&data, &maximum_length, &current_length);
            if (FAILED(result)) {
                return decode_error(core::ErrorCode::Io,
                    "Unable to lock decoded audio samples: " + hresult_text(result));
            }

            (void)maximum_length;
            const std::size_t byte_count = static_cast<std::size_t>(current_length);
            const std::size_t frame_bytes =
                static_cast<std::size_t>(channels) * sizeof(float);
            bool valid = frame_bytes != 0U && byte_count % frame_bytes == 0U;
            if (valid && byte_count > options.max_decoded_bytes - decoded_bytes) {
                valid = false;
            }
            if (valid) {
                const auto sample_count = byte_count / sizeof(float);
                const auto previous_count = clip.interleaved_samples.size();
                if (sample_count > clip.interleaved_samples.max_size() - previous_count) {
                    valid = false;
                } else {
                    try {
                        clip.interleaved_samples.resize(previous_count + sample_count);
                        if (byte_count != 0U) {
                            std::memcpy(
                                clip.interleaved_samples.data() + previous_count,
                                data,
                                byte_count);
                        }
                        decoded_bytes += byte_count;
                    } catch (...) {
                        (void)buffer->Unlock();
                        throw;
                    }
                }
            }
            const HRESULT unlock_result = buffer->Unlock();
            if (FAILED(unlock_result)) {
                return decode_error(core::ErrorCode::Io,
                    "Unable to unlock decoded audio samples: " +
                        hresult_text(unlock_result));
            }
            if (!valid) {
                return decode_error(core::ErrorCode::Validation,
                    byte_count % frame_bytes != 0U
                        ? "The decoder returned a partial audio frame."
                        : "Decoded audio exceeds the configured memory limit.");
            }
        }
        if ((stream_flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0U) break;
    }

    if (clip.interleaved_samples.empty() ||
        clip.interleaved_samples.size() % clip.channel_count != 0U) {
        return decode_error(core::ErrorCode::Validation,
            "The audio decoder produced no complete audio frames.");
    }
    clip.frame_count = clip.interleaved_samples.size() / clip.channel_count;
    if (!clip.is_valid()) {
        return decode_error(core::ErrorCode::Validation,
            "The decoded audio failed VM SOUND's PCM validation.");
    }
    return core::Result<DecodedAudioClip>::success(std::move(clip));
}

} // namespace vmsound::audio

#endif // defined(_WIN32)
