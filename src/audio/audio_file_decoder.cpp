#include "audio/audio_file_decoder.hpp"

#include "audio/aiff_decoder.hpp"

#include <algorithm>
#include <cctype>
#include <string>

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

} // namespace

bool is_wav_file_extension(const std::filesystem::path& path) {
    return normalized_extension(path) == ".wav";
}

bool is_supported_audio_file_extension(const std::filesystem::path& path) {
    const auto extension = normalized_extension(path);
    return extension == ".wav" || extension == ".aif" || extension == ".aiff";
}

core::Result<DecodedAudioClip> decode_audio_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options) {
    const auto extension = normalized_extension(path);
    if (extension == ".wav") return decode_wav_file(path, options);
    if (extension == ".aif" || extension == ".aiff") {
        return decode_aiff_file(path, options);
    }
    return core::Result<DecodedAudioClip>::failure(
        core::ErrorCode::Validation,
        "The file extension does not identify a supported audio container.");
}

} // namespace vmsound::audio
