#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vmsound::projects {

inline constexpr std::uint32_t kCurrentProjectSchemaVersion = 6U;
inline constexpr std::size_t kProjectEqualizerBandCount = 8U;
inline constexpr std::uint64_t kMaximumProjectTimelineFrame = (1ULL << 52U);

struct ProjectSettings {
    std::uint32_t sample_rate{48000U};
    double tempo_bpm{120.0};
};

struct MasterMixSettings {
    float gain_db{0.0F};
    float pan{0.0F};
    bool muted{false};
};

struct ClipRegionDefinition {
    std::string id;
    std::string asset_id;
    std::uint64_t timeline_start_frame{0U};
    std::uint64_t source_start_frame{0U};
    std::uint64_t length_frames{0U};
    float gain_db{0.0F};
    std::uint64_t fade_in_frames{0U};
    std::uint64_t fade_out_frames{0U};
};

struct ProjectEqualizerBandSettings final {
    bool enabled{false};
    float frequency_hz{1000.0F};
    float gain_db{0.0F};
    float q{0.70710678F};
};

struct ProjectCompressorSettings final {
    bool enabled{false};
    float threshold_db{-18.0F};
    float ratio{4.0F};
    float attack_ms{10.0F};
    float release_ms{100.0F};
    float knee_db{6.0F};
    float makeup_gain_db{0.0F};
};

struct TrackDefinition {
    std::string id;
    std::string name;
    float gain_db{0.0F};
    float pan{0.0F};
    bool muted{false};
    bool solo{false};
    std::vector<ClipRegionDefinition> regions;
    std::array<ProjectEqualizerBandSettings, kProjectEqualizerBandCount> equalizer_bands{};
    ProjectCompressorSettings compressor{};
};

struct MediaAssetReference {
    std::string id;
    std::string relative_path;
    std::uint32_t source_sample_rate{0U};
    std::uint32_t channels{0U};
    double duration_seconds{0.0};
};

struct ProjectDocument {
    std::uint32_t schema_version{kCurrentProjectSchemaVersion};
    std::string id;
    std::string name;
    ProjectSettings settings;
    MasterMixSettings master_mix;
    std::vector<TrackDefinition> tracks;
    std::vector<MediaAssetReference> assets;
};

} // namespace vmsound::projects
