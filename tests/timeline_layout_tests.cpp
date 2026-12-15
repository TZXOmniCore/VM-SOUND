#include "editor/timeline_layout.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace vmsound::editor;
using vmsound::projects::ClipRegionDefinition;
using vmsound::projects::TrackDefinition;

namespace {

[[nodiscard]] TrackDefinition make_track(
    std::string id,
    std::vector<ClipRegionDefinition> regions) {
    TrackDefinition track;
    track.id = std::move(id);
    track.name = "Track";
    track.regions = std::move(regions);
    return track;
}

[[nodiscard]] ClipRegionDefinition make_region(
    std::string id,
    std::uint64_t start,
    std::uint64_t length) {
    ClipRegionDefinition region;
    region.id = std::move(id);
    region.asset_id = "asset";
    region.timeline_start_frame = start;
    region.length_frames = length;
    return region;
}

[[nodiscard]] TimelineLayoutRequest request(
    std::uint64_t start = 0U,
    std::uint64_t end = 1000U) {
    return TimelineLayoutRequest{
        start, end, {100.0F, 20.0F, 1100.0F, 220.0F}, 80.0F, 10.0F
    };
}

} // namespace

TEST_CASE("Timeline layout maps clip frame bounds into shared row geometry") {
    const std::vector tracks{
        make_track("track-a", {make_region("region-a", 100U, 200U)}),
        make_track("track-b", {make_region("region-b", 500U, 250U)})
    };
    const auto layout = build_timeline_layout(tracks, request());
    REQUIRE(layout);
    REQUIRE(layout.value().regions.size() == 2U);

    const auto& first = layout.value().regions[0];
    REQUIRE(first.track_index == 0U);
    REQUIRE(first.bounds.left == 200.0F);
    REQUIRE(first.bounds.right == 400.0F);
    REQUIRE(first.bounds.top == 20.0F);
    REQUIRE(first.bounds.bottom == 100.0F);
    REQUIRE(first.start_edge_visible);
    REQUIRE(first.end_edge_visible);

    const auto& second = layout.value().regions[1];
    REQUIRE(second.bounds.left == 600.0F);
    REQUIRE(second.bounds.right == 850.0F);
    REQUIRE(second.bounds.top == 110.0F);
    REQUIRE(second.bounds.bottom == 190.0F);
}

TEST_CASE("Timeline layout clips offscreen region edges without exposing trim handles") {
    const std::vector tracks{
        make_track("track-a", {make_region("region-a", 50U, 200U)})
    };
    const auto layout = build_timeline_layout(tracks, request(100U, 500U));
    REQUIRE(layout);
    REQUIRE(layout.value().regions.size() == 1U);
    const auto& region = layout.value().regions.front();
    REQUIRE(region.bounds.left == 100.0F);
    REQUIRE(region.bounds.right == 475.0F);
    REQUIRE_FALSE(region.start_edge_visible);
    REQUIRE(region.end_edge_visible);
}

TEST_CASE("Timeline layout supports vertical scrolling with absolute track identity") {
    const std::vector tracks{
        make_track("track-a", {make_region("region-a", 100U, 100U)}),
        make_track("track-b", {make_region("region-b", 200U, 100U)}),
        make_track("track-c", {make_region("region-c", 300U, 100U)})
    };
    auto scrolled_request = request();
    scrolled_request.first_track_index = 1U;
    const auto layout = build_timeline_layout(tracks, scrolled_request);
    REQUIRE(layout);
    REQUIRE(layout.value().regions.size() == 2U);
    REQUIRE(layout.value().regions[0].track_index == 1U);
    REQUIRE(layout.value().regions[0].track_id == "track-b");
    REQUIRE(layout.value().regions[0].bounds.top == 20.0F);
    REQUIRE(layout.value().regions[1].track_index == 2U);
    REQUIRE(layout.value().regions[1].bounds.top == 110.0F);

    scrolled_request.first_track_index = tracks.size() + 1U;
    REQUIRE_FALSE(build_timeline_layout(tracks, scrolled_request));
}

TEST_CASE("Timeline hit testing distinguishes clip body and both trim edges") {
    const std::vector tracks{
        make_track("track-a", {make_region("region-a", 100U, 200U)})
    };
    const auto layout = build_timeline_layout(tracks, request());
    REQUIRE(layout);

    const auto body = hit_test_timeline_region(layout.value(), 300.0F, 60.0F, 6.0F);
    REQUIRE(body);
    REQUIRE(body.value().has_value());
    REQUIRE(body.value()->part == TimelineHitPart::RegionBody);
    REQUIRE(body.value()->region_id == "region-a");

    const auto start = hit_test_timeline_region(layout.value(), 202.0F, 60.0F, 6.0F);
    REQUIRE(start);
    REQUIRE(start.value().has_value());
    REQUIRE(start.value()->part == TimelineHitPart::StartEdge);

    const auto end = hit_test_timeline_region(layout.value(), 398.0F, 60.0F, 6.0F);
    REQUIRE(end);
    REQUIRE(end.value().has_value());
    REQUIRE(end.value()->part == TimelineHitPart::EndEdge);
}

TEST_CASE("Timeline hit testing chooses nearest visible edge and topmost overlapping region") {
    const std::vector tracks{
        make_track("track-a", {
            make_region("lower", 100U, 400U),
            make_region("upper", 200U, 200U)
        })
    };
    const auto layout = build_timeline_layout(tracks, request());
    REQUIRE(layout);

    // Later project entries are drawn above earlier entries on the same track.
    const auto upper = hit_test_timeline_region(layout.value(), 400.0F, 60.0F, 10.0F);
    REQUIRE(upper);
    REQUIRE(upper.value().has_value());
    REQUIRE(upper.value()->region_id == "upper");

    const auto lower = hit_test_timeline_region(layout.value(), 250.0F, 60.0F, 10.0F);
    REQUIRE(lower);
    REQUIRE(lower.value().has_value());
    REQUIRE(lower.value()->region_id == "lower");

    // When both handles of a short clip are within tolerance, choose the nearer.
    const std::vector short_tracks{
        make_track("track-short", {make_region("short", 100U, 4U)})
    };
    const auto short_layout = build_timeline_layout(short_tracks, request());
    REQUIRE(short_layout);
    const auto nearest = hit_test_timeline_region(
        short_layout.value(), 203.0F, 60.0F, 4.0F);
    REQUIRE(nearest);
    REQUIRE(nearest.value().has_value());
    REQUIRE(nearest.value()->part == TimelineHitPart::EndEdge);

    const auto tie = hit_test_timeline_region(
        short_layout.value(), 202.0F, 60.0F, 4.0F);
    REQUIRE(tie);
    REQUIRE(tie.value().has_value());
    REQUIRE(tie.value()->part == TimelineHitPart::StartEdge);
}

TEST_CASE("Timeline x mapping clamps viewport edges and maps frame positions") {
    const std::vector tracks{
        make_track("track-a", {make_region("region-a", 0U, 1000U)})
    };
    const auto layout = build_timeline_layout(tracks, request(100U, 1100U));
    REQUIRE(layout);

    const auto left = timeline_frame_at_x(layout.value(), 100.0F);
    REQUIRE(left);
    REQUIRE(left.value() == 100U);

    const auto midpoint = timeline_frame_at_x(layout.value(), 600.0F);
    REQUIRE(midpoint);
    REQUIRE(midpoint.value() == 600U);

    const auto right = timeline_frame_at_x(layout.value(), 1200.0F);
    REQUIRE(right);
    REQUIRE(right.value() == 1100U);
}

TEST_CASE("Timeline layout rejects invalid rows, IDs and overflowing region ranges") {
    const std::vector tracks{make_track("", {})};
    REQUIRE_FALSE(build_timeline_layout(tracks, request()));
    const std::vector missing_region_id{
        make_track("track-a", {make_region("", 10U, 20U)})
    };
    REQUIRE_FALSE(build_timeline_layout(missing_region_id, request()));
    REQUIRE_FALSE(build_timeline_layout(
        std::span<const TrackDefinition>{},
        TimelineLayoutRequest{0U, 0U, {0.0F, 0.0F, 10.0F, 10.0F}, 10.0F, 0.0F}));
    REQUIRE_FALSE(build_timeline_layout(
        std::span<const TrackDefinition>{},
        TimelineLayoutRequest{0U, 10U, {0.0F, 0.0F, 10.0F, 10.0F}, 0.0F, 0.0F}));

    const std::vector invalid_region_tracks{
        make_track("track-a", {make_region(
            "region-a", vmsound::projects::kMaximumProjectTimelineFrame - 2U, 4U)})
    };
    REQUIRE_FALSE(build_timeline_layout(invalid_region_tracks, request()));
}

TEST_CASE("Timeline layout excludes regions outside the viewport and empty hit areas") {
    const std::vector tracks{
        make_track("track-a", {
            make_region("before", 0U, 50U),
            make_region("after", 1200U, 20U),
            make_region("visible", 300U, 100U)
        })
    };
    const auto layout = build_timeline_layout(tracks, request(100U, 1100U));
    REQUIRE(layout);
    REQUIRE(layout.value().regions.size() == 1U);
    const auto miss = hit_test_timeline_region(layout.value(), 900.0F, 60.0F, 4.0F);
    REQUIRE(miss);
    REQUIRE_FALSE(miss.value().has_value());
}

TEST_CASE("Timeline hit testing and frame mapping reject non-finite pointer values") {
    const auto layout = build_timeline_layout(
        std::span<const TrackDefinition>{}, request());
    REQUIRE(layout);
    REQUIRE_FALSE(timeline_frame_at_x(
        layout.value(), std::numeric_limits<float>::quiet_NaN()));
    REQUIRE_FALSE(hit_test_timeline_region(
        layout.value(), 1.0F, 1.0F,
        std::numeric_limits<float>::infinity()));
}
