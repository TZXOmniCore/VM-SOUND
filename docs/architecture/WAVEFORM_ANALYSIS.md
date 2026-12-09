# Waveform Peak Analysis

## Scope

`build_waveform_pyramid` creates a multiresolution min/max peak representation from an immutable decoded audio clip. It is an offline/control-worker operation and must never run on the real-time audio callback.

## Data layout

Each level stores interleaved `WaveformPeak` values in peak-major, channel-minor order. A peak contains the minimum and maximum sample value for one channel over its represented source-frame interval. The base level uses a configurable frame bucket (64 frames by default). Each subsequent level combines adjacent child peaks, preserving extrema while halving the horizontal sample count. The last bucket at any level may be shorter than the nominal bucket width.

This pyramid lets a timeline renderer select a resolution appropriate to its horizontal zoom without rescanning decoded PCM. It is analysis data only; it does not change audio, clip timing, transport or playback.

## Viewport adapter

`build_waveform_viewport` converts an exclusive source-frame range and a target pixel width into one min/max column per output pixel and channel.

- Selects the coarsest available pyramid level whose bucket width does not exceed the viewport's average frames-per-pixel. If the base bucket is already wider than a pixel at extreme zoom-in, it is reused conservatively.
- Aggregates every selected source bucket intersecting each pixel's frame interval, preserving peaks at column boundaries and across stereo channels.
- Uses integer frame partitioning; when there are more display pixels than source frames, source-frame buckets are repeated rather than returning undefined/empty columns.
- `build_timeline_region_waveform_viewport` accepts a region's timeline start, source start, timeline length, project sample rate and an already-clipped visible timeline interval. It maps project frames into decoded source frames using the source clip's sample rate, floors the inclusive start and ceils the exclusive end, and validates the complete region against the decoded asset before preparing columns.
- The rate conversion avoids floating-point drift and multiplication overflow by splitting the integer multiply/divide into quotient and remainder components. Project timeline coordinates are capped at the same 2^52-frame bound used by the timeline processor.
- Rejects empty/out-of-range frame windows, malformed pyramid layouts, invalid peak values and widths above 32,768 columns.
- Returns column-major, channel-minor data with the chosen LOD index and source bucket width so a renderer can draw without touching decoded PCM.

The viewport adapter is a control/UI-thread operation. It allocates its output and is not part of the real-time audio callback. `build_waveform_geometry()` converts viewport envelopes to draw-ready vertical segments: mono uses the full region height, stereo uses separate stacked channel lanes, vertical scale is configurable, and segments are intersected with the destination and painter clip rectangles. Invalid dimensions, unsupported channel layouts, malformed envelopes and non-finite coordinates are rejected. Over-range floating-point peaks are clipped to the lane instead of producing out-of-bounds geometry. Horizontal clipping is resolved with binary searches over column centers, so iteration and reserved segment storage are bounded by the visible column interval rather than the full viewport width.

The geometry layer is renderer-independent: it does not call a GUI toolkit, paint directly, choose colors, draw clip borders/selections, or schedule invalidation. The UI/painter should consume its per-column/per-channel segments and request a new viewport after zoom/scroll changes.

## Resource and input validation

- Reject invalid/empty clips and non-finite source samples during pyramid creation.
- Validate bucket width, level count and total peak-value budget before allocating each level.
- Default analysis budget is 16,777,216 peak values across all levels and channels.
- Catch allocation/container-length failures and return a structured error.
- Source samples remain unchanged.

## Current boundary

This module produces waveform data and supports cooperative cancellation through a stop token. `WaveformAnalysisService` in [WAVEFORM_ANALYSIS_SERVICE.md](WAVEFORM_ANALYSIS_SERVICE.md) runs analysis on a dedicated bounded worker and delivers terminal results to the control thread. `WaveformCacheStore` persists derived waveform peaks under the project cache directory; see [WAVEFORM_CACHE.md](WAVEFORM_CACHE.md). `AudioApplication::build_region_waveform_viewport()` now resolves stable track/region IDs in the active project document, requires a completed analysis result carrying the stable media asset ID and active project-session generation, then validates the pyramid against the region's decoded asset (sample rate, channel count and frame count), and applies the project's sample rate plus the region's source/timeline offsets. UI code requests a new immutable viewport whenever its visible frame interval or pixel width changes, so scroll/zoom updates cannot accidentally reuse a stale viewport. `WaveformViewport` carries the visible project-frame range alongside the mapped source-frame range. `WaveformGeometry` is the next renderer boundary: the GUI still must submit these segments to its painter, implement color/theme treatment, clip selection/region overlays, and schedule invalidation.
