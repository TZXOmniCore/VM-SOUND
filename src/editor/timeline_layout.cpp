#include "editor/timeline_layout.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace vmsound::editor {
namespace {

[[nodiscard]] core::Result<TimelineLayout> invalid_layout(std::string message) {
    return core::Result<TimelineLayout>::failure(
        core::ErrorCode::Validation, std::move(message));
}

[[nodiscard]] core::Result<std::uint64_t> invalid_frame(std::string message) {
    return core::Result<std::uint64_t>::failure(
        core::ErrorCode::Validation, std::move(message));
}

[[nodiscard]] bool valid_rect(const TimelineRect& rect) noexcept {
    return std::isfinite(rect.left) &&
        std::isfinite(rect.top) &&
        std::isfinite(rect.right) &&
        std::isfinite(rect.bottom) &&
        rect.right > rect.left &&
        rect.bottom > rect.top;
}

[[nodiscard]] bool to_finite_float(double value, float& result) noexcept {
    if (!std::isfinite(value) ||
        value > static_cast<double>(std::numeric_limits<float>::max()) ||
        value < -static_cast<double>(std::numeric_limits<float>::max())) {
        return false;
    }
    result = static_cast<float>(value);
    return std::isfinite(result);
}

[[nodiscard]] double frame_to_x(
    std::uint64_t frame,
    std::uint64_t visible_start,
    std::uint64_t visible_end,
    double left,
    double width) noexcept {
    const auto visible_frames = visible_end - visible_start;
    const auto frame_offset = frame - visible_start;
    return left + (static_cast<double>(frame_offset) /
                   static_cast<double>(visible_frames)) * width;
}

} // namespace

core::Result<TimelineLayout> build_timeline_layout(
    std::span<const projects::TrackDefinition> tracks,
    TimelineLayoutRequest request) {
    if (!valid_rect(request.bounds)) {
        return invalid_layout("Timeline viewport bounds must be finite and non-empty.");
    }
    if (request.visible_start_frame >= request.visible_end_frame ||
        request.visible_end_frame > projects::kMaximumProjectTimelineFrame) {
        return invalid_layout("Timeline visible frame range is empty or exceeds the project limit.");
    }
    if (!std::isfinite(request.track_row_height) ||
        request.track_row_height <= 0.0F ||
        !std::isfinite(request.track_row_gap) ||
        request.track_row_gap < 0.0F) {
        return invalid_layout("Timeline row height must be positive and row gap non-negative.");
    }

    try {
        TimelineLayout layout;
        layout.visible_start_frame = request.visible_start_frame;
        layout.visible_end_frame = request.visible_end_frame;
        layout.bounds = request.bounds;

        std::size_t total_regions = 0U;
        for (const auto& track : tracks) {
            if (track.regions.size() >
                std::numeric_limits<std::size_t>::max() - total_regions) {
                return invalid_layout("Timeline region count exceeds container limits.");
            }
            total_regions += track.regions.size();
        }
        layout.regions.reserve(total_regions);

        const double bounds_left = static_cast<double>(request.bounds.left);
        const double bounds_top = static_cast<double>(request.bounds.top);
        const double bounds_right = static_cast<double>(request.bounds.right);
        const double bounds_bottom = static_cast<double>(request.bounds.bottom);
        const double bounds_width = bounds_right - bounds_left;
        const double row_height = static_cast<double>(request.track_row_height);
        const double row_step = row_height +
            static_cast<double>(request.track_row_gap);
        const double frame_span = static_cast<double>(
            request.visible_end_frame - request.visible_start_frame);

        for (std::size_t track_index = 0U; track_index < tracks.size(); ++track_index) {
            const auto& track = tracks[track_index];
            if (track.id.empty()) {
                return invalid_layout("Timeline tracks require stable non-empty IDs.");
            }

            const double row_top = bounds_top +
                static_cast<double>(track_index) * row_step;
            if (!std::isfinite(row_top) || row_top >= bounds_bottom) {
                break;
            }
            const double row_bottom = std::min(row_top + row_height, bounds_bottom);
            if (row_bottom <= row_top) {
                continue;
            }

            float row_top_float = 0.0F;
            float row_bottom_float = 0.0F;
            if (!to_finite_float(row_top, row_top_float) ||
                !to_finite_float(row_bottom, row_bottom_float)) {
                return invalid_layout("Timeline row coordinates exceed the renderer numeric range.");
            }

            for (const auto& region : track.regions) {
                if (region.id.empty()) {
                    return invalid_layout("Timeline regions require stable non-empty IDs.");
                }
                if (region.length_frames == 0U ||
                    region.timeline_start_frame >
                        projects::kMaximumProjectTimelineFrame ||
                    region.length_frames >
                        projects::kMaximumProjectTimelineFrame -
                            region.timeline_start_frame) {
                    return invalid_layout("Timeline region has an invalid or overflowing frame range.");
                }

                const auto region_end = region.timeline_start_frame +
                    region.length_frames;
                if (region.timeline_start_frame >= request.visible_end_frame ||
                    region_end <= request.visible_start_frame) {
                    continue;
                }

                const auto visible_start = std::max(
                    region.timeline_start_frame, request.visible_start_frame);
                const auto visible_end = std::min(
                    region_end, request.visible_end_frame);
                const double left = frame_to_x(
                    visible_start, request.visible_start_frame,
                    request.visible_end_frame, bounds_left, bounds_width);
                const double right = frame_to_x(
                    visible_end, request.visible_start_frame,
                    request.visible_end_frame, bounds_left, bounds_width);

                TimelineRegionGeometry geometry;
                if (!to_finite_float(left, geometry.bounds.left) ||
                    !to_finite_float(right, geometry.bounds.right) ||
                    !to_finite_float(bounds_top, geometry.bounds.top) ||
                    !to_finite_float(row_bottom, geometry.bounds.bottom)) {
                    return invalid_layout("Timeline region coordinates exceed the renderer numeric range.");
                }
                // Sub-pixel regions that collapse to zero Float32 width cannot
                // be painted or hit-tested consistently; leave them out.
                if (geometry.bounds.right <= geometry.bounds.left) {
                    continue;
                }

                geometry.track_id = track.id;
                geometry.region_id = region.id;
                geometry.track_index = track_index;
                geometry.timeline_start_frame = region.timeline_start_frame;
                geometry.timeline_end_frame = region_end;
                geometry.visible_start_frame = visible_start;
                geometry.visible_end_frame = visible_end;
                geometry.start_edge_visible =
                    region.timeline_start_frame >= request.visible_start_frame;
                geometry.end_edge_visible =
                    region_end <= request.visible_end_frame;

                if (geometry.start_edge_visible) {
                    if (!to_finite_float(left, geometry.start_edge_x)) {
                        return invalid_layout("Timeline start edge exceeds the renderer numeric range.");
                    }
                } else {
                    geometry.start_edge_x = geometry.bounds.left;
                }
                if (geometry.end_edge_visible) {
                    if (!to_finite_float(right, geometry.end_edge_x)) {
                        return invalid_layout("Timeline end edge exceeds the renderer numeric range.");
                    }
                } else {
                    geometry.end_edge_x = geometry.bounds.right;
                }

                layout.regions.push_back(std::move(geometry));
            }
        }

        return core::Result<TimelineLayout>::success(std::move(layout));
    } catch (const std::bad_alloc&) {
        return core::Result<TimelineLayout>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to prepare timeline layout.");
    } catch (const std::length_error&) {
        return invalid_layout("Timeline layout exceeds platform container limits.");
    }
}

core::Result<std::uint64_t> timeline_frame_at_x(
    const TimelineLayout& layout,
    float x) {
    if (!valid_rect(layout.bounds) ||
        layout.visible_start_frame >= layout.visible_end_frame ||
        layout.visible_end_frame > projects::kMaximumProjectTimelineFrame ||
        !std::isfinite(x)) {
        return invalid_frame("Timeline frame mapping received an invalid viewport or coordinate.");
    }

    const double left = static_cast<double>(layout.bounds.left);
    const double right = static_cast<double>(layout.bounds.right);
    const double clamped_x = std::clamp(static_cast<double>(x), left, right);
    const double ratio = (clamped_x - left) / (right - left);
    const auto visible_frames =
        layout.visible_end_frame - layout.visible_start_frame;
    const double frame_offset = std::floor(
        ratio * static_cast<double>(visible_frames));
    if (!std::isfinite(frame_offset) || frame_offset < 0.0 ||
        frame_offset > static_cast<double>(visible_frames)) {
        return invalid_frame("Timeline coordinate cannot be mapped to a valid frame.");
    }

    const auto offset = static_cast<std::uint64_t>(frame_offset);
    if (offset > visible_frames) {
        return invalid_frame("Timeline coordinate maps beyond the visible frame range.");
    }
    return core::Result<std::uint64_t>::success(
        layout.visible_start_frame + offset);
}

core::Result<std::optional<TimelineHitTarget>> hit_test_timeline_region(
    const TimelineLayout& layout,
    float x,
    float y,
    float edge_tolerance_pixels) {
    if (!valid_rect(layout.bounds) ||
        layout.visible_start_frame >= layout.visible_end_frame ||
        layout.visible_end_frame > projects::kMaximumProjectTimelineFrame ||
        !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(edge_tolerance_pixels) ||
        edge_tolerance_pixels < 0.0F) {
        return core::Result<std::optional<TimelineHitTarget>>::failure(
            core::ErrorCode::Validation,
            "Timeline hit-test viewport and pointer coordinates must be finite; edge tolerance must be non-negative.");
    }

    if (x < layout.bounds.left || x > layout.bounds.right ||
        y < layout.bounds.top || y >= layout.bounds.bottom) {
        return core::Result<std::optional<TimelineHitTarget>>::success(std::nullopt);
    }

    try {
        for (auto it = layout.regions.rbegin(); it != layout.regions.rend(); ++it) {
            const auto& region = *it;
            if (x < region.bounds.left || x > region.bounds.right ||
                y < region.bounds.top || y >= region.bounds.bottom) {
                continue;
            }

            const float start_distance = std::abs(x - region.start_edge_x);
            const float end_distance = std::abs(x - region.end_edge_x);
            const bool near_start = region.start_edge_visible &&
                start_distance <= edge_tolerance_pixels;
            const bool near_end = region.end_edge_visible &&
                end_distance <= edge_tolerance_pixels;

            TimelineHitPart part = TimelineHitPart::RegionBody;
            if (near_start && (!near_end || start_distance <= end_distance)) {
                part = TimelineHitPart::StartEdge;
            } else if (near_end) {
                part = TimelineHitPart::EndEdge;
            }

            TimelineHitTarget target;
            target.track_id = region.track_id;
            target.region_id = region.region_id;
            target.track_index = region.track_index;
            target.part = part;
            target.timeline_start_frame = region.timeline_start_frame;
            target.timeline_end_frame = region.timeline_end_frame;
            return core::Result<std::optional<TimelineHitTarget>>::success(
                std::move(target));
        }
        return core::Result<std::optional<TimelineHitTarget>>::success(std::nullopt);
    } catch (const std::bad_alloc&) {
        return core::Result<std::optional<TimelineHitTarget>>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to return the timeline hit-test target.");
    }
}

} // namespace vmsound::editor
