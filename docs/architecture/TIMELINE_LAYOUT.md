# Timeline Layout and Interaction Geometry

## Purpose

`vmsound::editor` provides renderer-independent geometry shared by a future timeline painter and pointer interaction layer. It consumes the active project's track/region definitions but does not mutate the project, schedule playback, allocate audio buffers, or call GUI APIs.

## Coordinate model

- Horizontal coordinates map an exclusive project-frame viewport `[visible_start_frame, visible_end_frame)` onto supplied pixel bounds.
- Region rectangles are intersected with that visible interval. True project-frame start/end values are retained separately from the clipped visible range.
- A start/end trim edge is exposed only when the corresponding real region boundary is inside the visible interval. A clip continuing beyond the viewport edge cannot accidentally expose a trim handle at the viewport boundary.
- Tracks use fixed row height and configurable non-negative row gap. `first_track_index` selects the first visible project track, allowing vertical scrolling while retaining absolute track indices in hit targets. A partially visible last row is clipped to the timeline bounds.
- Sub-pixel regions that collapse at Float32 precision are omitted rather than returned as zero-width hit targets.

## Pointer behavior

`timeline_frame_at_x()` clamps out-of-viewport x coordinates. The left edge maps to the first visible frame; the right edge maps to the exclusive end frame. Interior positions use floor semantics, making the mapping monotonic and deterministic.

`hit_test_timeline_region()` returns the visually topmost region in project draw order. A pointer near a visible start/end boundary returns `StartEdge` or `EndEdge` according to the nearest handle; an exact distance tie chooses the start edge. Otherwise, a point inside the region rectangle returns `RegionBody`. The edge tolerance is expressed in pixels and must be finite and non-negative.

## Validation and threading

The builder rejects invalid viewport bounds, frame intervals, row dimensions, missing stable IDs, zero-length regions and frame-range overflow beyond the project's 2^52-frame limit. Arithmetic uses 64-bit frame values and double-precision coordinate calculations, with checked conversion to Float32 renderer coordinates. Allocation failures are returned as structured errors.

These operations allocate/copy stable IDs and are control/UI-thread only. They must never run on the real-time audio callback. The module creates layout and hit targets only: no mouse capture, drag transaction, snap engine, selection model, painter, clip mutation, undo/redo, zoom controller or GUI framework is implemented yet.
