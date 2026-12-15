#pragma once

#include "audio/wav_decoder.hpp"

#include <filesystem>

namespace vmsound::audio {

// Container dispatch for imported project media. Decodes source files to
// interleaved Float32 on a control/worker thread, never on the audio callback.
// Windows builds also use Media Foundation for installed system codecs.
[[nodiscard]] core::Result<DecodedAudioClip> decode_audio_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options = {});

// True only for extensions with a decoder in this build. On Windows, codec
// availability can still depend on the installed Media Foundation components.
[[nodiscard]] bool is_supported_audio_file_extension(
    const std::filesystem::path& path);

[[nodiscard]] bool is_wav_file_extension(const std::filesystem::path& path);

} // namespace vmsound::audio
