#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vmsound::projects {

inline constexpr std::uint32_t kCurrentProjectSchemaVersion = 1;

struct ProjectSettings {
    std::uint32_t sample_rate{48000};
    double tempo_bpm{120.0};
};

struct TrackDefinition {
    std::string id;
    std::string name;
    float gain_db{0.0F};
    float pan{0.0F};
    bool muted{false};
    bool solo{false};
};

struct MediaAssetReference {
    std::string id;
    std::string relative_path;
    std::uint32_t source_sample_rate{0};
    std::uint32_t channels{0};
    double duration_seconds{0.0};
};

struct ProjectDocument {
    std::uint32_t schema_version{kCurrentProjectSchemaVersion};
    std::string id;
    std::string name;
    ProjectSettings settings;
    std::vector<TrackDefinition> tracks;
    std::vector<MediaAssetReference> assets;
};

} // namespace vmsound::projects
