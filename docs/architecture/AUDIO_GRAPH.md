# Audio Graph — Initial Stereo Track Contract

## Scope

The initial `AudioGraphProcessor` is a source-track orchestration layer for the Windows audio engine. It owns at most 32 track processors and produces a two-channel Float32 output. Each track is an independent `IAudioProcessor` source. The graph renders tracks into private planar scratch buffers, routes those buffers through the track `StereoMixer`, then routes the track sum through a second `StereoMixer` master stage using separate preallocated planar buffers.

Each track may host either a single source processor or an `AudioTimelineTrackProcessor`. A timeline track schedules up to 64 decoded clip regions on the project-frame clock; regions can be disjoint or overlapping. Overlap is summed and gaps remain silent. Schema 4 region processing applies per-region gain and linear-amplitude fade-in/fade-out envelopes before overlap summing. These are non-destructive playback parameters; source assets remain immutable. The graph still does not provide a visual timeline editor, time-stretching, clip automation or advanced edit operations. Buses, sends, sidechains, plugin inserts and graph editing remain separate layers.

## Processing sequence

1. The control thread adds track processors while the graph is not prepared.
2. `AudioEngine` initializes the backend, reads the negotiated device format, then calls the graph's `prepare(config)` on the control thread before callback delivery. The graph validates stereo output, allocates each track's left/right scratch buffers to the negotiated block size, and calls every child processor's `prepare(config)`.
3. The audio callback provides the current device input and output buffers in `AudioProcessContext`.
4. For each callback chunk, the graph offsets capture input pointers, clears track scratch buffers, and invokes each child processor. A timeline track maps the project-frame transport position to the device sample rate, finds regions intersecting the current block and renders each active segment from its source-frame offset.
5. The graph submits the track buffers to the track `StereoMixer`, which applies per-track gain, pan, mute, solo and meters before summing into the preallocated master scratch buffers.
6. The graph submits that stereo sum to the master `StereoMixer`, which applies master gain, pan, mute and its own Peak/RMS meters before writing the device output.
7. If the callback is larger than the prepared block size, the graph processes it in bounded chunks using the same preallocated track and master scratch storage.

## Thread and ownership contract

- Track topology, `prepare()` and `release()` are control-thread-only.
- The owner must stop the `AudioEngine` and wait for its callback worker to join before calling `release()`, adding/removing tracks, or otherwise changing topology.
- Runtime gain, pan, mute and solo controls are published through the track's `MixerChannel` atomics and may be changed concurrently with rendering.
- Child processors are owned by the graph through `std::unique_ptr`; they remain alive until the track is removed or the graph is destroyed.
- `IAudioProcessor::prepare()` is a control-thread hook with a default no-op implementation. `AudioEngine` invokes it with the negotiated device format. The matching `release()` hook is called only after callback delivery is stopped and joined, and is also used to roll back partially failed preparation or backend start. Implementations must make `release()` idempotent and safe after partial preparation. A callback-ready atomic gate keeps callback delivery silent through backend initialization and processor preparation and is closed before stop/shutdown.
- Track scratch buffers are owned by the graph and are sized before callback delivery. The callback path performs no allocation, locking, I/O or exception handling.
- Child `process()` implementations must honor the existing real-time processor contract and write only within the supplied output buffers.

## Format and failure behavior

- The initial graph requires exactly two output channels.
- The input channel count and sample rate used by the callback must match the prepared device configuration.
- Missing capture channel buffers, missing output buffers, an unprepared graph or an incompatible runtime context produce silence rather than stale output.
- A child `prepare()` failure is returned to the engine with the failing track index in the message. The graph remains unprepared.
- A malformed child output is sanitized by `StereoMixer`; more than 32 tracks cannot be added.
- `release()` releases DSP resources of children whose `prepare()` was attempted, frees graph-owned scratch-buffer allocations, and retains child processors and track controls so the graph can be prepared again for a new device configuration. It is idempotent and also permits track topology changes while the callback is quiescent.

## Current limitations

- The timeline processor supports up to 64 frame-addressed regions per track, including overlaps and gaps, per-region gain and linear-amplitude fades. There is no visual editor, non-unity time-stretch, loop/comp lanes, equal-power fade curves or per-region automation yet.
- Additional buses, sends, sidechains and the master-effects chain are not implemented; the current master stage only provides stereo gain, pan, mute and meters.
- All tracks currently receive the same capture-input view; independent input routing is not implemented.
- Track processor order is insertion order. There is no routing graph, dependency scheduling or cycle detection.
- Stereo output is the only supported graph output layout.
- The graph is a processing primitive. `ProjectAudioGraphFactory` can now build it from a validated project plus already-decoded media assets; the resulting processor is still passed into the application/audio runtime by the control layer. No visual project or timeline UI is wired yet.
- `AudioClipPlaybackProcessor` can be added as a track source or referenced by a timeline region. Timeline regions share immutable decoded clip assets and build per-region resampler tables during `prepare()`. WAV import still happens on a control/worker thread before the asset is attached; file browsing and asynchronous import are separate application services.

## Validation gate

This module has dedicated Catch2 tests for source summing, track controls, block chunking, capture pointer offsets, topology restrictions, track removal/control compaction, meter reset and callback-window aggregation, master-bus gain/pan/mute, capacity limits, child preparation failures and invalid runtime formats. It must compile with Windows MSVC x64 and pass CTest before the draft can be considered validated or integrated.
