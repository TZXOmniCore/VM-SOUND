#pragma once

#include "audio/wav_decoder.hpp"

#include <filesystem>

namespace vmsound::audio {

// Decodes Windows Media Foundation-supported compressed audio containers to
// interleaved Float32. Runs on a control/worker thread, never on the audio
// callback. Available only in Windows builds.
[[nodiscard]] core::Result<DecodedAudioClip> decode_media_foundation_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options = {});

} // namespace vmsound::audio
