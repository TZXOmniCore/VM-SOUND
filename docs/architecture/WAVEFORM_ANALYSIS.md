# Waveform Peak Analysis

## Scope

build_waveform_pyramid creates a multiresolution min/max peak representation from an immutable decoded audio clip. It is an offline/control-worker operation and must never run on the real-time audio callback.

## Data layout

Each level stores interleaved WaveformPeak values in peak-major, channel-minor order. A peak contains the minimum and maximum sample value for one channel over its represented source-frame interval. The base level uses a configurable frame bucket (64 frames by default). Each subsequent level combines adjacent child peaks, preserving extrema while halving the horizontal sample count. The last bucket at any level may be shorter than the nominal bucket width.

This pyramid lets a future timeline renderer select a resolution appropriate to its horizontal zoom without rescanning decoded PCM. It is analysis data only; it does not change audio, clip timing, transport or playback.

## Resource and input validation

- Reject invalid/empty clips and non-finite source samples.
- Validate bucket width, level count and total peak-value budget before allocating each level.
- Default cache budget is 16,777,216 peak values across all levels and channels.
- Catch allocation/container-length failures and return a structured error.
- Source samples remain unchanged.

## Current boundary

This module produces waveform data and supports cooperative cancellation through a stop token. `WaveformAnalysisService` in [WAVEFORM_ANALYSIS_SERVICE.md](WAVEFORM_ANALYSIS_SERVICE.md) runs analysis on a dedicated bounded worker and delivers terminal results to the control thread. Persistent disk caching, file identity/hash validation, cache invalidation, UI dispatch, zoom-level selection and GUI waveform painting remain future work.
