#pragma once

#include "audio/wav_decoder.hpp"
#include "core/result.hpp"
#include "projects/decoded_audio_assets.hpp"
#include "projects/project_document.hpp"

#include <cstddef>
#include <filesystem>

namespace vmsound::projects {

// Loads only media assets referenced by timeline regions. Paths are resolved
// under the project root, canonicalized to catch symlink escapes, and decoded
// under per-file and aggregate sample-payload limits on the calling control/worker
// thread, never from the audio callback.
class ProjectMediaAssetLoader final {
public:
    inline static constexpr std::size_t default_max_total_decoded_bytes =
        2ULL * 1024ULL * 1024ULL * 1024ULL;

    [[nodiscard]] static core::Result<DecodedAudioAssetMap> load(
        const std::filesystem::path& project_root,
        const ProjectDocument& document,
        audio::AudioDecodeOptions options = {},
        std::size_t max_total_decoded_bytes = default_max_total_decoded_bytes);
};

} // namespace vmsound::projects
