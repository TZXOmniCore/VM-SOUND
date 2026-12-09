#pragma once

#include "core/result.hpp"
#include "projects/project_document.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace vmsound::editor {

struct TimelineRect final {
    float left{0.0F};
    float top{0.0F};
    float right{0.0F};
    float bottom{0.0F};
};

struct TimelineLayoutRequest final {
    std::uint64_t visible_start_frame{0U};
    std::uint64_t visible_end_frame{0U}; // Exclusive.
    TimelineRect bounds;
    float track_row_height{64.0F};
    float track_row_gap{4.0F};
    std::size_t first_track_index{0U};
};

struct TimelineRegionGeometry final {
    std::string track_id;
    std::string region_id;
    std::size_t track_index{0U};
    std::uint64_t timeline_start_frame{0U};
    std::uint64_t timeline_end_frame{0U}; // Exclusive.
    std::uint64_t visible_start_frame{0U};
    std::uint64_t visible_end_frame{0U}; // Exclusive.
    TimelineRect bounds; // Clipped to the timeline viewport.
    float start_edge_x{0.0F};
    float end_edge_x{0.0F};
    bool start_edge_visible{false};
    bool end_edge_visible{false};
};

struct TimelineLayout final {
    std::uint64_t visible_start_frame{0U};
    std::uint64_t visible_end_frame{0U};
    TimelineRect bounds;
    std::vector<TimelineRegionGeometry> regions;
};

enum class TimelineHitPart : std::uint8_t {
    RegionBody,
    StartEdge,
    EndEdge
};

struct TimelineHitTarget final {
    std::string track_id;
    std::string region_id;
    std::size_t track_index{0U};
    TimelineHitPart part{TimelineHitPart::RegionBody};
    std::uint64_t timeline_start_frame{0U};
    std::uint64_t timeline_end_frame{0U};
};

// Builds the shared clip rectangles consumed by a renderer and hit-testing.
// Regions outside the visible frame interval are omitted. Region order follows
// project order; later entries are considered visually above earlier entries.
// This function allocates and must run on the control/UI thread.
[[nodiscard]] core::Result<TimelineLayout> build_timeline_layout(
    std::span<const projects::TrackDefinition> tracks,
    TimelineLayoutRequest request);

// Maps a pointer's horizontal coordinate to project frames. Coordinates beyond
// the viewport are clamped; the right edge maps to the exclusive end frame.
[[nodiscard]] core::Result<std::uint64_t> timeline_frame_at_x(
    const TimelineLayout& layout,
    float x);

// Returns the visually topmost region under a pointer. Edge handles take
// precedence within the configured pixel tolerance; equal-distance ties choose
// the start edge. The tolerance must be finite and non-negative.
[[nodiscard]] core::Result<std::optional<TimelineHitTarget>>
hit_test_timeline_region(
    const TimelineLayout& layout,
    float x,
    float y,
    float edge_tolerance_pixels);

} // namespace vmsound::editor
