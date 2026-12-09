#pragma once

#include "audio/wav_decoder.hpp"

#include <filesystem>

namespace vmsound::audio {

// Container dispatch for supported, uncompressed project media formats.
// File I/O and decoding must remain on a control/worker thread.
[[nodiscard]] core::Result<DecodedAudioClip> decode_audio_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options = {});

[[nodiscard]] bool is_supported_audio_file_extension(
    const std::filesystem::path& path);

[[nodiscard]] bool is_wav_file_extension(const std::filesystem::path& path);

} // namespace vmsound::audio
