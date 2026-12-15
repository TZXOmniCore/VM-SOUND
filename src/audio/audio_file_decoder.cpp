#include "audio/audio_file_decoder.hpp"

#include "audio/aiff_decoder.hpp"
#include "audio/miniaudio_audio_decoder.hpp"
#if defined(_WIN32)
#include "audio/media_foundation_audio_decoder.hpp"
#endif
#ifdef _WIN32
#include "audio/media_foundation_decoder.hpp"
#endif

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace vmsound::audio {
namespace {

[[nodiscard]] std::string normalized_extension(
    const std::filesystem::path& path) {
    auto extension = path.extension().string();
    std::transform(
        extension.begin(), extension.end(), extension.begin(),
        [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        });
    return extension;
}

#ifdef _WIN32
[[nodiscard]] bool is_media_foundation_extension(
    const std::string& extension) noexcept {
    // File containers documented by Microsoft Media Foundation. FLAC decoding
    // is available on Windows 10 and later; the file still depends on the
    // machine's installed Media Foundation components and codec availability.
    return extension == ".mp3" ||
        extension == ".aac" || extension == ".adts" ||
        extension == ".m4a" || extension == ".mp4" ||
        extension == ".wma" || extension == ".asf" ||
        extension == ".flac" ||
        extension == ".3gp" || extension == ".3gpp" ||
        extension == ".3gp2" || extension == ".3g2";
}
#endif

} // namespace

bool is_wav_file_extension(const std::filesystem::path& path) {
    return normalized_extension(path) == ".wav";
}

bool is_supported_audio_file_extension(const std::filesystem::path& path) {
    const auto extension = normalized_extension(path);
    if (extension == ".wav" || extension == ".aif" || extension == ".aiff") {
        return true;
    }
#ifdef _WIN32
    return is_media_foundation_extension(extension);
#else
    return false;
#endif
}

core::Result<DecodedAudioClip> decode_audio_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options) {
    const auto extension = normalized_extension(path);

    if (extension == ".wav") {
        auto decoded = decode_wav_file(path, options);
        if (decoded) return decoded;
#ifdef _WIN32
        // Media Foundation can decode compressed WAVE/ADPCM variants rejected
        // by the strict PCM/Float WAV parser. Keep the native parser as the
        // preferred path for the PCM formats it validates more precisely.
        auto fallback = decode_media_foundation_file(path, options);
        if (fallback) return fallback;
        return core::Result<DecodedAudioClip>::failure(
            decoded.error().code,
            decoded.error().message + " Media Foundation fallback: " +
                fallback.error().message);
#else
        return decoded;
#endif
    }

    if (extension == ".aif" || extension == ".aiff") {
        auto decoded = decode_aiff_file(path, options);
        if (decoded) return decoded;
#ifdef _WIN32
        auto fallback = decode_media_foundation_file(path, options);
        if (fallback) return fallback;
        return core::Result<DecodedAudioClip>::failure(
            decoded.error().code,
            decoded.error().message + " Media Foundation fallback: " +
                fallback.error().message);
#else
        return decoded;
#endif
    }

#ifdef _WIN32
    if (is_media_foundation_extension(extension)) {
        return decode_media_foundation_file(path, options);
    }
#endif

    return core::Result<DecodedAudioClip>::failure(
        core::ErrorCode::Validation,
        "The selected file format is not supported by the audio decoders in this build.");
}

} // namespace vmsound::audio
