#pragma once

#include "audio/wav_decoder.hpp"
#include "core/result.hpp"
#include "projects/project_audio_graph_factory.hpp"
#include "projects/project_document.hpp"

#include <filesystem>

namespace vmsound::projects {

// Loads only media assets referenced by timeline regions. Paths are resolved
// under the project root, canonicalized to catch symlink escapes, and decoded
// on the calling control/worker thread, never from the audio callback.
class ProjectMediaAssetLoader final {
public:
    [[nodiscard]] static core::Result<DecodedAudioAssetMap> load(
        const std::filesystem::path& project_root,
        const ProjectDocument& document,
        audio::WavDecodeOptions options = {});
};

} // namespace vmsound::projects
