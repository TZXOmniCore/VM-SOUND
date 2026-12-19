#pragma once

#include "audio/wav_decoder.hpp"

#include <filesystem>

namespace vmsound::audio {

#if defined(_WIN32)
// Decodes compressed formats through installed Windows Media Foundation MFTs.
// The function is control-thread only; it must never run from an audio callback.
[[nodiscard]] core::Result<DecodedAudioClip> decode_media_foundation_audio_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options = {});

[[nodiscard]] bool is_media_foundation_audio_file_extension(
    const std::filesystem::path& path);
#endif

} // namespace vmsound::audio
