#pragma once

#include "audio/audio_graph_processor.hpp"
#include "audio/audio_timeline_track_processor.hpp"
#include "core/result.hpp"
#include "projects/project_document.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vmsound::projects {

// Decoded media is prepared by an importer/worker before building the runtime.
// The factory never opens files and never performs decoding.
using DecodedAudioAssetMap =
    std::unordered_map<std::string, std::shared_ptr<const audio::DecodedAudioClip>>;

struct RuntimeTrackBinding final {
    std::string id;
    std::string name;
    audio::AudioTimelineTrackProcessor* timeline{nullptr}; // Owned by graph.
};

struct ProjectAudioGraph final {
    std::unique_ptr<audio::AudioGraphProcessor> processor;
    std::vector<RuntimeTrackBinding> tracks;
};

// Converts a validated project document and its already-decoded media assets
// into the real-time graph. The returned graph is deliberately unprepared;
// AudioEngine::start() calls prepare() with the actual negotiated device format.
class ProjectAudioGraphFactory final {
public:
    [[nodiscard]] static core::Result<ProjectAudioGraph> build(
        const ProjectDocument& document,
        const DecodedAudioAssetMap& decoded_assets);
};

} // namespace vmsound::projects
