#pragma once

#include "audio/audio_graph_processor.hpp"
#include "audio/audio_timeline_track_processor.hpp"
#include "core/result.hpp"
#include "projects/project_document.hpp"
#include "projects/decoded_audio_assets.hpp"

#include <memory>
#include <string>
#include <vector>

namespace vmsound::projects {

struct RuntimeTrackBinding final {
    std::string id;
    std::string name;
    audio::AudioTimelineTrackProcessor* timeline{nullptr}; // Owned by graph.
    audio::MixerChannel* mixer{nullptr}; // Owned by graph; control writes are atomic.
    audio::ParametricEqualizer* equalizer{nullptr}; // Owned by graph.
    audio::StereoCompressor* compressor{nullptr}; // Owned by graph.
};

struct ProjectAudioGraph final {
    std::unique_ptr<audio::AudioGraphProcessor> processor;
    std::vector<RuntimeTrackBinding> tracks;
    audio::MixerChannel* master_mixer{nullptr}; // Owned by processor.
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
