# VM SOUND — branch and integration audit

Last updated: 2026-12-12 — recording capture core and project API integrated into main

This document distinguishes code committed to draft branches from code integrated into `main`. A GitHub commit or an open pull request is not evidence of a validated or released product feature.

## Branch audit after integration — 2026-12-11

| Branch | Disposition |
|---|---|
| `feature/mixer-core-main` | PR #6 merged; `main` contains the newer defensive mixer implementation. |
| `feature/audio-graph-core` | PR #7 merged; authoritative graph, playback, timeline, project and waveform implementation. |
| `feature/clip-playback` | PR #3 closed as superseded after its unique security/WASAPI/PCM/WAV and test work was selectively integrated. |
| `feature/mixer-core` | Older mixer variant; superseded by the more defensive mixer from PR #6. |
| `feature/clip-playback-quality` | Older playback variant; superseded by the graph-integrated processor in `main`. |
| `feature/clip-playback-refactor` | Earlier refactor snapshot; superseded by the implementation integrated through PR #7. |
| `feature/wasapi-failure-classification` | Earlier backend-health iteration; the later implementation from PR #3 is in `main`. |
| `feature/wav-decoder` | No commits ahead of `main`; decoder work is already superseded/integrated. |
| `ci/foundation-validation` | Contains an older validation-document variant only; the current `main` document is more complete. |

The branches remain available for history; this audit did not delete branches. No open pull requests were found after the PR #3 closure.

## Pull request #6 — Stereo Mixer Core

Branch: `feature/mixer-core-main`  
Base: `main`  
State: Merged into `main` on 2026-12-11.

Implemented in the branch:
- Fixed-capacity 32-channel stereo summing.
- Per-channel gain, pan, mute, solo, Peak and RMS.
- Double-precision accumulation with finite Float32 output bounding.
- Atomic publication of coherent left/right pan coefficients.
- Explicit invalid-input and over-capacity status results.
- 13 Catch2 regression cases.

Validation:
- An isolated local C++20 compile/smoke check was reported for an earlier mixer revision.
- The latest recorded Windows Actions run for the mixer branch failed. GitHub returned no job-step information and the job log endpoint returned 404, so the failure cause is undiagnosed.
- No successful MSVC/CTest validation is established for the current branch head.

## Pull request #7 — Audio Graph and Processor Preparation

Branch: `feature/audio-graph-core`  
Base: `main`  
State: Merged into `main` on 2026-12-11 (two-parent merge; source integration, not yet Windows-validated).

Implemented in the branch:
- A 32-track source graph with graph-owned, preallocated planar scratch buffers and a separate preallocated stereo master stage.
- `audio_graph_processor.hpp` includes `<stdexcept>` directly for its public `std::out_of_range` contract instead of relying on transitive standard-library includes.
- Control-thread track add/remove with mixer-control compaction; independent master gain, pan, mute and Peak/RMS controls after track summing.
- Block chunking, capture-input pointer offsets and per-track mixer controls.
- Fail-closed output for invalid callback formats and missing configured capture buffers.
- A default `IAudioProcessor::prepare()` control-thread hook.
- `AudioEngine` calls processor preparation with the actual negotiated device format before callback delivery.
- An atomic callback-ready gate keeps processing silent through initialization/preparation and is closed before stop/shutdown.
- A processor `release()` lifecycle hook frees prepared DSP resources after callback join; failed preparation/start paths roll back resources, and graph teardown releases only children whose preparation was attempted.
- `AudioClipPlaybackProcessor` is registered in the branch and can be inserted as a graph track; it includes immutable decoded mono/stereo clip ownership, transport/seek and a precomputed sinc resampler.
- `AudioTimelineTrackProcessor` schedules up to 64 regions per track using project-frame positions, converts the timeline clock to the active device sample rate, sums overlaps and preserves silent gaps. Regions share immutable decoded media assets.
- Clip playback releases its resampler table and resets transport through `release()`; graph-level tests cover clip-to-track-to-mixer output.
- Project schema 4 persists region IDs, media references, frame-addressed positions, source offsets, lengths, per-region gain and linear fade lengths, plus master-bus gain/pan/mute. Schemas 1-3 migrate to neutral clip-processing defaults while preserving their supported timeline and master data.
- `ProjectMediaAssetLoader` loads only referenced WAV and uncompressed AIFF assets from the project root, canonicalizes paths to reject traversal and symlink escapes, applies per-file decoder limits plus a configurable 2 GiB aggregate decoded-sample-payload budget, validates sample rate/channel/duration metadata and shares decoded storage for duplicate canonical files.
- `ProjectAudioGraphFactory` converts a validated project plus decoded immutable assets into graph-owned runtime timeline tracks, restoring mixer controls and rejecting missing/mismatched media or more than 32 runtime tracks. It indexes asset IDs once and returns non-owning timeline bindings for control-thread transport.
- `AudioApplication::create_for_project()` now orchestrates canonical project resolution, project deserialization, secure media decoding, graph construction and transfer of graph ownership into `AudioRuntimeService`. The application retains the document and stable track bindings after moving the processor owner.
- `create_default_for_project()` uses the platform backend factory for the same project-opening sequence.
- `AudioRuntimeService::replace_processor()` and `AudioApplication::replace_project()` support transactional replacement while the application and audio engine are stopped. The full replacement project is decoded and graphed before the old processor is touched; failure leaves the current session unchanged, and the next start creates a fresh engine for the replacement graph.
- Project transport is exposed by stable track ID through play, pause, stop and frame-seek operations; position, duration and playback-state queries are available to the control/UI layer.
- Runtime track bindings now include the owning graph's stable MixerChannel pointer. AudioApplication exposes validated gain/pan setters, mute/solo setters and parameter getters by track ID; parameter writes use the mixer's atomic publication path and are safe while rendering.
- The application exposes per-track Peak/RMS meter queries by stable track ID, complementing the master-bus Peak/RMS queries; unknown track IDs return empty optionals.
- The application exposes stopped-state timeline region add/update/remove operations by stable IDs, plus region gain and linear fade-in/fade-out editing. Edits snapshot live mixer controls, validate the updated document, reload referenced media and construct a complete replacement graph before swapping; failed edits preserve the active graph. The existing region APIs do not import new files or create new media-asset table entries.
- `AudioApplication::import_audio_asset()` copies and decodes supported mono/stereo WAV or uncompressed AIFF files into `Media/Imported`, verifies canonical project-root containment and per-file/aggregate memory budgets, and registers their metadata. The new asset is added to the in-memory project; `save_project()` persists the reference, and the normal project media loader decodes it when a timeline region first references it. Failed imports remove the staged copy.
- The application exposes stopped-state project track create/rename/remove operations and track-name lookup by stable ID. Rebuilds preserve existing track mixer settings; deleting a track removes its regions but deliberately leaves media-asset metadata/files untouched.
- The project graph exposes its dedicated master MixerChannel binding. AudioApplication provides master gain/pan/mute controls and current gain/pan/mute plus Peak/RMS queries.
- `AudioApplication::save_project()` snapshots the current track mixer controls, master bus gain/pan/mute and current frame-addressed regions, then persists them through `ProjectStore`; the in-memory document is replaced only after a successful save. Transport positions and meter readings remain transient.
- `build_waveform_pyramid()` generates channel-separated min/max peaks from decoded PCM, then reduces adjacent peak pairs into coarser zoom levels. It validates source samples and a configurable total peak-value budget; the analysis is offline and does not alter source media or enter the real-time callback. A `std::stop_token` permits cooperative cancellation during input validation and peak reduction.
- `WaveformAnalysisService` adds a dedicated single-worker scheduler, immutable clip ownership, job IDs, bounded outstanding work (default two jobs), individual/batch cancellation, completion polling/timed waits, backpressure and cancellation-aware shutdown/join. For project-backed jobs it checks the persistent waveform cache first, reports cache hits and exposes cache warnings separately from analysis failures.
- `WaveformCacheStore` persists multiresolution min/max peaks under the project-local `.vmsound/cache/waveforms` folder. Keys include SHA-256 of the decoded source PCM, asset ID and analysis options, so content or option changes invalidate lookup without relying on timestamps. The versioned binary format stores source metadata and level layout, includes a SHA-256 integrity checksum, validates bounds/peak values, writes through a same-directory temporary file and atomic rename, and prunes oldest cache entries to a default 1 GiB aggregate budget (256 MiB per file). Cache key hashing, file reads/checksum, parsing, serialization, chunked writes and pruning accept cooperative cancellation; cancellation before final rename discards the temporary file. Temporary files are now created through native exclusive-create handles (CreateFileW with CREATE_NEW on Windows; open with O_CREAT|O_EXCL and O_NOFOLLOW where available on POSIX), written through that already-open handle, flushed, and removed on write/cancel failures; this closes the previous check-then-open symlink/TOCTOU window for the temporary filename.
- `AudioApplication` exposes waveform request/cancel/result APIs for assets already decoded by the active project. Project replacement and runtime graph rebuilds cancel and join old-snapshot waveform work before publishing the new graph.
- Added the missing `AudioTimelineTrackProcessor::seek_to_frame()` definition. It validates preparation and timeline bounds, then publishes a lock-free seek request for the next audio process boundary.
- Hardened timeline EOF publication against a seek race: the audio callback now claims the `Finishing` state before its final seek-sequence check, while control-thread seeks reject that transition state. A seek accepted before EOF finalization is therefore preserved for the next callback rather than being overwritten by `Finished`.
- 9 project-application integration tests, including stopped-state track create/rename/remove, region add/update/remove, per-region gain/fade persistence, WAV/AIFF import/reopen/playback, asynchronous waveform requests and persistent cache-hit reuse; 5 AIFF decoder tests; 4 waveform-analysis tests; 4 asynchronous waveform-service tests for completion, backpressure, cancellation and cache-failure isolation; 2 SHA-256 tests; 5 waveform-cache tests for round-trip, content invalidation, checksum corruption, disk-budget pruning and pre-cancelled operations; 20 graph tests, 5 AudioEngine preparation/release/rollback/callback-gate tests, 22 clip playback tests, 16 timeline tests, 12 project persistence/migration tests, 7 project-to-runtime factory tests and 10 project media-loader tests.

Validation:
- The fetched AudioEngine implementation, including `release()`, was compiled as an isolated C++20 translation unit against minimal interface/support stubs with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`; a runtime harness passed callback suppression during initialization, negotiated-rate publication, preparation, normal callback delivery, resource release and shutdown.
- The graph translation unit was syntax-compiled in an earlier isolated stub build.
- The C++20 standard-library session publication pattern used by stopped-state replacement (filesystem path, optional project document, decoded-asset map and runtime-track vector swaps) passed a minimal GCC 14.2 syntax check with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`; this is not a compile of `AudioApplication.cpp` or the full repository.
- The project runtime factory and secure media-loader translation units were also syntax-compiled with GCC 14.2 as isolated C++20 units against minimal interface stubs using `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`. These isolated checks do not replace a full repository build or compile against the integrated production headers.
- The 9 project-application integration tests, 5 AIFF decoder tests, 4 waveform-analysis tests, 8 waveform-viewport tests, 4 waveform-service tests, 2 SHA-256 tests, 5 waveform-cache tests, 20 graph tests, 5 AudioEngine tests, 22 clip playback tests, 16 timeline tests, 12 project codec/store tests, 7 project runtime factory tests and 10 project media-loader tests have not been executed. Across the nineteen CMake test files, 188 Catch2 cases are registered; this is a test inventory, not a passing test result.
- The graph branch has now been integrated into `main` with a two-parent merge commit. The post-integration Windows CI run is not green; its job log endpoint returned 404, so the failure cause remains undiagnosed. The full Catch2/CTest suite and MSVC build for this merged tree are not claimed.
- The application-level project-opening, transport, track/master mixer controls, save, stopped-state project replacement, timeline-region editing, track management, schema 4 clip processing, WAV/AIFF media import, waveform cache integration and new waveform request/result APIs have not yet been compiled or run against the complete production headers. The waveform-analysis, SHA-256, cache and asynchronous waveform-service translation units and tests have also not yet been compiled or executed.
- No MSVC/CTest validation is established for this branch.

### Waveform cache temporary-file hardening — current branch continuation

Replaced the prior symlink_status() followed by std::ofstream sequence with exclusive native creation and handle-based writes. Windows uses CreateFileW(..., CREATE_NEW, ...), WriteFile and FlushFileBuffers; POSIX uses open(O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC where available, 0600), a complete-write loop, and fsync. Temporary files are removed on cancellation or write/flush/close failure. Publication still uses same-directory rename.

Added a Catch2 regression case with two concurrent writers targeting the same cache key; it checks both stores succeed, one valid cache entry remains, no temporary files remain, and the resulting entry loads. This test is registered in the existing waveform-cache test source but has not been executed. The Windows native path and the full MSVC/CTest suite remain unvalidated.

Security scope note: this change hardens creation of the temporary file itself. It does not yet make the entire cache-directory lifecycle descriptor/handle-relative; directory-component replacement races and read/prune path races still require a separate platform-specific hardening pass. Do not interpret this change as a complete resolution of all cache-path TOCTOU risks.

## Pull request #3 — Clip Playback

Branch: `feature/clip-playback`  
Base: `main`  
State: Closed as superseded on 2026-12-11. Its unique WASAPI, persistence-security, PCM/WAV, smoke-tool and regression-test work was selectively integrated into `main`; the older overlapping playback and lifecycle files were replaced by the newer PR #7 implementation.

The branch supplied the first playback processor and several follow-on hardening changes. The newer PR #7 graph/clip implementation remains authoritative for processor lifecycle, release, transport and graph integration. The unique security and Windows backend changes were transplanted without replacing those newer files.

### Timeline EOF/seek race correction — current branch continuation

Changed the EOF transition in `AudioTimelineTrackProcessor::process()`: it atomically claims `Playing -> Finishing`, checks the seek sequence, and then attempts `Finishing -> Finished` or restores `Playing` when a seek was already accepted. Since `seek_to_frame()` rejects `Finishing`, it cannot report success in the former check-then-publish race window. Added a regression case proving a seek after EOF can be followed by playback from the requested frame. The new test is registered in the existing Catch2 timeline test source but has not been executed. No full build, MSVC, or CTest validation is claimed.

## Current integration boundary

PR #6 (mixer), PR #7 (graph/playback/timeline/project/waveform core) and the selectively retained work from PR #3 are now present in `main`. This is source integration, not a validated Windows release: the full MSVC build, Catch2/CTest suite and end-to-end audible workflow remain unverified. The old PR #3 was closed as superseded after its non-duplicate code and regression coverage were integrated.

The graph currently supports stereo source tracks and frame-addressed multi-region timeline tracks with per-region gain and linear fades. `WavProjectExporter` now renders project snapshots offline to stereo RIFF/WAVE PCM16/24/32 or IEEE Float32, with bounded render blocks, progress reporting, cancellation and same-directory atomic publication. `AudioApplication::export_project_wav()` exposes the renderer through the application API; the new path is registered in CMake with seven Catch2 cases but has not been executed on MSVC or Linux. Media import/decoding supports WAV PCM/IEEE Float and uncompressed AIFF PCM; FLAC and MP3 are not implemented. Project replacement is permitted only after the application and audio engine stop; seamless live swapping is not implemented. The runtime still has no visual editor, time-stretching, clip automation, buses, sends, sidechains, plugin host, effect rack or GUI. Those are subsequent implementation layers.


## Waveform viewport adapter — current branch continuation

Added `WaveformViewport`, `build_waveform_viewport()` and `build_timeline_region_waveform_viewport()` to prepare one pixel-column min/max envelope per channel from the analyzed/cached pyramid. The adapter selects an LOD by visible frames-per-pixel, validates the requested source-frame interval, aggregates every selected bucket intersecting each pixel interval (conservatively retaining the full bucket envelope at partial boundaries), and handles zoom-in beyond the base resolution by repeating source buckets. The timeline-region entry point maps visible project frames into source-media frames using integer floor/ceil conversion at the respective sample rates, validates the full region against the decoded asset and enforces the timeline processor's 2^52-frame bound. Output is limited to 32,768 columns.

Added eight viewport regression cases covering LOD selection, partial-window aggregation, stereo channel separation, extreme zoom-in, invalid ranges/layouts, equal-rate timeline mapping, sample-rate conversion and invalid region mappings. These cases are registered in CMake; they have not been executed. A locally reconstructed isolated C++20 smoke harness with minimal interface stubs passed GCC strict-warning compilation (`-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`) and AddressSanitizer/UndefinedBehaviorSanitizer execution. This is not a build of the exact repository translation unit or a full CMake/CTest run. No GUI renderer, timeline paint path, zoom/pan controls or invalidation scheduling is implemented by this change.


## Application-to-timeline waveform binding

`AudioApplication::build_region_waveform_viewport()` resolves the selected project track and region by stable IDs, confirms the supplied analysis completion is successful and carries the active process-unique project-session generation, checks its source asset ID against the region's media reference, and verifies sample-rate/channel/frame metadata against the active decoded clip. It then maps the requested visible project-frame interval and pixel width to source peaks using the project's sample rate. The returned viewport includes both source-frame and visible timeline-frame bounds.

Scroll and zoom are explicit requests: the UI calls the method again with the updated visible interval or pixel width. No hidden viewport cache can return data for an older view. The operation is control/UI-thread only; it does not run inside audio processing.

This change adds assertions to the existing application/service integration tests but does not add new Catch2 test cases. The full project test suite remains unexecuted.


## Waveform renderer geometry — current branch continuation

Added `WaveformRenderOptions`, `WaveformRenderRect`, `WaveformDrawSegment` and `WaveformGeometry` in `src/audio/waveform_geometry.hpp/.cpp`. The renderer-independent geometry builder converts each min/max column to a vertical segment centered on its pixel column. Mono uses the destination height; stereo uses stacked independent channel lanes. The vertical scale is validated and bounded to 16x; geometry is clipped to the intersection of destination bounds, painter clip and channel lane. Floating-point overshoots are clipped to the lane; non-finite or inverted min/max values are rejected. Segment coordinates are range-checked before conversion back to Float32.

Eight Catch2 geometry cases cover mono mapping, stereo lane separation, vertical gain and clipping, horizontal clip suppression, empty clip intersection, invalid inputs/layouts, over-range peak clipping, and exact clip-edge selection at the 32,768-column viewport limit. They are registered as a new CMake test source, but have not been executed. Horizontal clipping now uses binary search over column centers; both iteration and reserved output storage are bounded by the visible column interval. A local isolated GCC C++20 translation-unit harness compiled the geometry implementation from this branch against minimal `Result`/viewport interface stubs with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`, AddressSanitizer and UndefinedBehaviorSanitizer. Mono, stereo, scale/clipping, invalid-scale and maximum-width exact clip-edge assertions passed. This still does not compile against the integrated production headers and does not replace the Catch2 suite. No GUI framework, painter, styling/color pass, clip-selection overlay or redraw/invalidation scheduler is connected yet.


## Timeline layout and interaction geometry — current branch continuation

Added `vmsound::editor::build_timeline_layout()` to convert project-frame regions into shared pixel rectangles for a renderer and hit-testing. The layout clips regions to the visible frame interval, places tracks in fixed-height rows, retains true and visible frame bounds separately, and only exposes trim handles when the corresponding real region edge is inside the viewport.

Added `timeline_frame_at_x()` with clamped viewport coordinates and deterministic floor mapping, plus `hit_test_timeline_region()` to identify the visually topmost region and distinguish body, start-edge and end-edge targets. Edge selection uses pixel tolerance and chooses the nearest handle (start edge on exact ties). Invalid IDs, empty/overflowing frame ranges, invalid row dimensions and non-finite pointer inputs are rejected. Sub-pixel clips that collapse to zero Float32 width are intentionally not presented as hit targets.

Nine Catch2 cases are registered for frame-to-pixel layout, viewport clipping, body/trim hit targets, overlapping region draw order, short-clip handle priority, frame mapping/clamping, vertical scrolling with stable track indices, invalid ranges/IDs and non-finite pointer inputs. These tests are registered but not yet executed. The module is renderer-independent and control/UI-thread only; it does not yet implement drag transactions, snap, selection state, undo/redo, project mutation or a GUI painter.


## Secure temporary test fixtures — current branch continuation

Added the shared tests/support/temporary_directory.hpp helper. On POSIX it reserves directories with mkdtemp, which creates them exclusively with owner-only permissions. On Windows it generates a GUID name and reserves it with the atomic CreateDirectoryW operation under the OS temporary root. Directory names are sanitized, collision attempts are bounded, and an RAII owner removes the directory on scope exit.

Migrated project persistence, media-loader, project-application, waveform-service, waveform-cache and WAV decoder tests to the common helper. This removes timestamp-only directory naming and avoids the previous Windows marker-file deletion/recreation window in test fixtures. Added two Catch2 cases for unique reservation, POSIX permission isolation, cleanup and prefix traversal resistance.

The two new cases are registered in CMake. The complete Catch2 suite has not been executed for this branch; this update does not claim MSVC, CTest or SonarCloud validation. Existing production code and project data formats are unchanged by this security-focused test-fixture correction.


### Clip playback EOF/seek recovery regression

Added a clip-transport regression that renders a clip through EOF, seeks backward after the processor reaches `Finished`, verifies that the accepted seek returns the transport to `Playing`, and confirms the next callback renders from the requested source frame before reaching EOF again. The test is registered but has not been executed. This covers the clip processor's `Finishing` hand-off behavior at the public API level; it does not replace a concurrent stress test or a full Windows build.


### Timeline region resampler trim-boundary isolation

Timeline regions now pass their exclusive source-frame range to clip resampling. The FIR edge replication clamps to the region's first and final included source samples rather than the full media file's endpoints, preventing adjacent material outside a non-destructive trim from leaking into the rendered region. The full-clip playback entry point retains its previous [0, frame_count) range. A regression case uses non-unity sample-rate conversion and nonzero source offset, with nonzero audio immediately outside an otherwise silent trimmed range; the expected region output remains silent. The case is registered but has not been executed. Source-end frame bounds are calculated once with integer quotient/remainder arithmetic (including overflow checks) when the region is created and reused by the real-time callback.


## Parametric EQ and project schema 5 — main continuation (2026-12-12)

Integrated directly into `main` after the PR #6/#7 merge audit:

- `ParametricEqualizer` implements eight stereo peaking/bell biquad bands per track. Each band exposes enable, frequency (20 Hz–20 kHz, constrained by Nyquist when enabled), gain (−24 to +24 dB) and Q (0.1–18).
- Coefficients are calculated on the control thread and published through lock-free atomic fields with a bounded sequence snapshot. The audio callback does not lock, allocate, perform file I/O or calculate trigonometric coefficients. Coefficient updates are now crossfaded over 128 frames using a preallocated previous-filter state bank; parameter automation and GUI remain pending.
- The signal chain is timeline processor → per-track EQ → stereo track mixer → master stage.
- `AudioApplication` exposes per-track band set/get operations. Validated writes update both the live DSP state and the in-memory project model so later stopped-state rebuilds do not discard edits.
- Project schema 5 persists eight settings per track. Schemas 1–4 migrate with all bands disabled at unity gain; codec validation rejects non-finite/out-of-range parameters and enabled frequencies above the project's conservative Nyquist limit.
- Added eight DSP tests (including coefficient-transition continuity and stopped-state Nyquist retention), three codec/migration/validation tests, one graph-level sine-response test and one application-level save/reopen test. They are registered in CMake but have not been confirmed as passing.
- The latest CI run **#48978734411** failed both the MSVC x64 and Linux/POSIX jobs. Both log downloads returned `404 BlobNotFound`; no specific compiler diagnostic is available.

This is DSP and project/session integration only. No equalizer GUI, response-curve painter, parameter automation, smoothing/crossfade, or verified hardware playback is claimed.


## Stereo compressor and project schema 6 — main continuation (2026-12-12)

- `StereoCompressor` implements stereo-linked peak detection, attack/release envelope, hard/soft-knee ratio curve and makeup gain. Settings and timing coefficients are published from the control thread; audio processing performs bounded arithmetic without allocation or mutex.
- The per-track path is timeline → eight-band parametric EQ → stereo-linked compressor → track mixer → master.
- `AudioApplication` exposes compressor settings by stable track ID; accepted edits update the live DSP and the in-memory project model.
- Project schema 6 persists compressor enable, threshold, ratio, attack, release, knee and makeup gain. Schemas 1–5 migrate to a disabled neutral compressor. Validation rejects non-finite and out-of-range parameters.
- Added seven compressor DSP tests, three codec/migration/validation tests, one graph restoration test and one application save/reopen test. They are registered in CMake but have not been confirmed passing.
- Full MSVC and CTest approval remains unavailable; run #48980774722 for compressor persistence failed both jobs and log downloads return 404 BlobNotFound.

This does not yet include a compressor GUI, per-parameter automation, sidechain routing, or hardware-verified audio.


## Capture/recording core — main continuation (2026-12-12)

Committed to \`main\` in:
- \`1378b5a\` — SPSC capture queue, asynchronous Float32 WAV writer, fail-closed overflow handling, and graph input tap.
- \`9977ae7\` — moved the preallocated queue off the recorder object's stack footprint and added a sequentially consistent callback-tap quiescence barrier for safe sink detachment.
- \`d96d361\` — exposed project-level recording start/stop/status APIs, guarded graph replacement while recording, refreshed the non-owning graph pointer after project graph rebuild/replacement, and added simulated capture-backend application tests.

Implementation:
- The audio callback copies planar float input into a fixed-capacity, preallocated SPSC ring and never writes files, allocates memory, or waits for the disk worker.
- A dedicated worker writes mono/stereo interleaved IEEE Float32 WAV to a unique staging directory, finalizes RIFF sizes, and publishes without overwriting an existing destination.
- Input-format mismatch, queue overflow, write failure or RIFF size overflow invalidates the take rather than silently publishing incomplete audio.
- The graph captures each accepted device callback once, independently of track count and track insert processing.
- \`AudioApplication\` exposes \`start_audio_recording()\`, \`stop_audio_recording()\` and \`is_recording()\`; stopping the application finalizes an active take, and project graph rebuild/replacement is rejected while a recording session remains open.
- The tests include file-header/sample verification, channel ordering, graph tap integration, no-overwrite behavior, invalid input rejection, app-level fake backend capture and explicit rejection of a zero-input device.

Integration boundary:
- The current \`WasapiRenderBackend\` still rejects any nonzero \`input_channels\` and supplies null input pointers to the callback. It is render-only. Thus the recorder core and project APIs are implemented, but **physical microphone/input recording is not yet available through the default Windows backend**.
- `stop_audio_recording()` still supports a standalone WAV take. `stop_audio_recording_to_track()` provides the integrated API path: it validates before media copying, imports the WAV, adds a timeline region and saves the project. Record-arm/monitor controls, punch/loop recording and a GUI recording workflow are not implemented.
- The queue is bounded and 4 GiB RIFF/WAV-limited; RF64, crash recovery and power-loss durability are not included.
- The new Catch2 tests are registered but have not been confirmed passing. Foundation CI run #48999968062 (#506) for commit `eab8b88` failed both MSVC x64 and Linux jobs; both job-log downloads returned 404 BlobNotFound, leaving the cause unknown. No successful build or CTest result is confirmed for this recording integration.


## WASAPI input capture and duplex render — main continuation (2026-12-12)

Commit: \`3aa46c2\` — \`feat(windows): add WASAPI input capture to duplex audio worker\`.

Integrated files:
- \`src/platform/windows/wasapi_render_backend.cpp/.hpp\`
- \`src/platform/windows/wasapi_endpoint_notifications.hpp\`
- \`src/audio/pcm_conversion.cpp\`
- \`tests/wasapi_audio_regression_tests.cpp\`

Implementation:
- The Windows backend now accepts optional capture-channel configuration (one or two channels) while preserving the existing output-only path when \`input_channels == 0\`.
- The default capture endpoint is resolved independently from the render endpoint. The backend constructor also accepts an optional capture endpoint ID; the product-facing default factory currently uses the Windows default capture endpoint.
- Capture and rendering clients are initialized and serviced by the same COM worker thread. The worker waits on stop, capture and render events when capture is enabled; output-only mode still waits on only stop/render events.
- Capture uses \`IAudioCaptureClient\`. The worker drains all available packets, pairs each successful \`GetBuffer\` with \`ReleaseBuffer\` on the same thread, handles silent packets and discontinuity flags, and reports packet/FIFO failures as backend runtime errors.
- A bounded preallocated packet buffer and input FIFO convert interleaved Float32/PCM16/PCM24/PCM32 into planar float data. The input callback planes are preallocated before starting the clients.
- Render blocks read the input FIFO using linear interpolation and a small bounded occupancy correction to account for independent capture/render clock drift. No capture-thread file writes or allocations were introduced; the application recorder remains the separate disk worker.
- Capture endpoint default-device notifications now join render endpoint notifications, so a default capture change is reflected in the existing lock-free device-change state.
- Capture format negotiation requires the requested channel count and nominal sample rate to match the active render format. It fails initialization rather than silently misaligning streams. A general-purpose asynchronous sample-rate converter for mismatched devices is not included.
- Added pure conversion regression coverage for Float32 stereo ordering/non-finite input, PCM16/PCM24 signed extrema, left-aligned valid bits and invalid buffer/format parameters, plus default-capture endpoint-notification filtering.

Validation and remaining limits:
- The commit is integrated in \`main\`, but the corresponding Foundation CI run **#49024523253** / **#508** failed both MSVC x64 and Linux jobs. Both job log downloads returned \`404 BlobNotFound\`; the technical cause is unknown.
- The helper converter and WASAPI implementation have not been confirmed by a complete MSVC build/CTest run. The Windows-only capture branch cannot be compiled by the Linux job; actual microphone hardware and full-duplex drift have not been tested.
- The capture path is opt-in through \`AudioDeviceConfig::input_channels\`. The current product factory uses the default Windows capture endpoint; there is no GUI endpoint selector or independent capture device enumeration UI yet.
- Input is limited to mono/stereo. Mismatched input/output sample rates are rejected; no asynchronous sample-rate conversion, channel remapping, ASIO capture, loopback mode, monitoring controls, record-arm, punch-in/out, input metering UI or recording GUI is included.
- Existing project take finalization inserts the WAV as an asset/region and saves the project. This WASAPI commit does not add desktop UI, executable packaging or installer.


## Capture endpoint discovery and take integrity — main continuation (2026-12-12)

Commits:
- \`3b9218e\` — \`feat(platform): expose WASAPI capture endpoint discovery\`.
- \`a0f8375\` — \`fix(app): align capture endpoint factory declaration\`; the capture endpoint parameter belongs to \`create_default_for_project()\`, not \`create_for_project()\`.
- \`978d500\` — \`fix(recording): reject takes after backend runtime failure\`.

Integrated changes:
- \`WasapiRenderBackend::enumerate_capture_devices()\` complements output-device enumeration and marks the current eConsole default capture endpoint.
- The platform factory now accepts separate render and capture endpoint IDs. \`AudioApplication::create_default()\` and \`create_default_for_project()\` forward both IDs; the ordinary \`create_for_project()\` API remains unchanged.
- Capture remains opt-in through \`AudioDeviceConfig::input_channels\`; zero channels preserve the prior render-only behavior.
- If the backend enters its runtime-failed state during a take, finalization preserves the WAV at its requested destination for recovery, returns a backend error and refuses to import it into the project timeline as a complete take.
- Diagnostic file paths are rendered as UTF-8 with a non-throwing fallback so a path conversion failure cannot escape lifecycle/error handling.
- Added a fake-backend integration test that reports a runtime failure during a take and verifies that the standalone WAV is preserved while the project has no new media asset or timeline region.

Validation:
- CI run **#49024979175** / **#510** for the factory API change failed both jobs; both logs returned \`404 BlobNotFound\`. The signature correction \`a0f8375\` has the same CI run because it followed the initial API commit; the subsequent take-integrity commit \`978d500\` has no associated workflow run.
- These tests are registered but no passing build or test execution is established. Windows endpoint enumeration, hardware capture, long-running clock stability and actual device-loss recovery remain unverified.


## Windows capture hardware smoke utility — main continuation (2026-12-12)

Commit: \`b88fa47\` — \`test(windows): add duplex microphone capture smoke utility\`.

- Added \`tools/wasapi_capture_smoke.cpp\` and the opt-in CMake target \`vmsound_wasapi_capture_smoke\` (\`EXCLUDE_FROM_ALL\`).
- The utility lists active render/capture endpoints, selects the default endpoints or optional endpoint IDs, opens a duplex stream using the configured input channel count and sample rate, and keeps the stream active for a configurable number of seconds.
- A preallocated callback processor accumulates input frame count, finite-sample count, peak and RMS without logging, allocating or performing I/O in the callback. Output is explicitly silent to avoid feedback during microphone validation.
- The command fails when the backend errors, callback input format is inconsistent, non-finite samples appear, or no usable signal exceeds the configured floor. This makes the result more meaningful than merely confirming that the output stream started.
- The tool is a developer-only diagnostic and does not write audio files or alter project contents.

Build/run from a Windows Visual Studio Developer PowerShell:

\`\`\`powershell
cmake -S . -B build -A x64 -DVMSOUND_BUILD_TESTS=ON
cmake --build build --config Release --target vmsound_wasapi_capture_smoke --parallel
.\\build\\Release\\vmsound_wasapi_capture_smoke.exe 2 48000 5
\`\`\`

Arguments are input channels (1/2), sample rate, duration seconds, optional render endpoint ID and optional capture endpoint ID; \`-\` selects the Windows default for an ID position.

Validation boundary:
- The target is \`EXCLUDE_FROM_ALL\` and is not part of the default build or CTest, so normal CI does not validate its compilation.
- It has not been compiled or executed on real Windows hardware in this session. A successful smoke run is still required, including separate devices with mismatched sample rates; the backend currently rejects such pairs.


## Polyphase sinc sample-rate conversion for WASAPI capture — main continuation (2026-12-12)

Commit: \`f15282d\` — \`feat(audio): add polyphase sinc resampling for WASAPI capture\`.

Added:
- \`src/audio/polyphase_sinc_resampler.hpp/.cpp\`
- \`tests/polyphase_sinc_resampler_tests.cpp\`
- Registration of the new source and test in \`CMakeLists.txt\`
- WASAPI capture integration in \`src/platform/windows/wasapi_render_backend.cpp\`

DSP implementation:
- 1024 precomputed fractional phases.
- Blackman-windowed sinc coefficients prepared off the audio callback.
- 64..2048 taps, scaling the tap count with the decimation ratio to maintain a narrow transition band when downsampling.
- Per-phase coefficient normalization and exact impulse bypass for unity-rate phase zero.
- WASAPI worker performs bounded FIR accumulation using preallocated circular FIFO storage; no trigonometric coefficient generation or allocation is performed in the audio callback.
- The resampling ratio is based on the negotiated capture/render rates. A bounded FIFO-occupancy servo corrects small independent-clock drift (up to ±0.1% adjustment around the nominal conversion ratio).
- FIR history is retained on the left and sufficient right-side lookahead is required. The stream waits for prefill before rendering input; if the FIFO cannot provide a complete resampled block, the backend fails rather than handing a partial block to the recorder.
- Render events are prioritized over capture events in the worker wait set; each render deadline drains capture packets before processing, preventing continuous capture notifications from starving output.

Algorithm tests registered:
- Table dimensions/rate-ratio boundaries and tap limits.
- All 1024 phases finite and normalized.
- DC preservation across fractional phases.
- Attenuation above the downsampled Nyquist limit.
- Exact impulse coefficient for unity-rate phase zero.
- Invalid/unsupported sample rate rejection and stale-table reset.

Validation boundary:
- CI run **#49026205430** / **#514** for commit \`f15282d\` failed both MSVC x64 and Linux jobs; both job logs returned \`404 BlobNotFound\`. No compiler or test failure details were available.
- The new tests are registered but not confirmed passing. The helper has not been built in this environment, and no Windows hardware validation has been run.
- The algorithm's unit checks do not establish actual endpoint synchronization, latency, stability under long-running drift, or sound quality on physical devices. The opt-in \`vmsound_wasapi_capture_smoke.exe\` remains the next hardware validation step.


## Capture discontinuity fail-closed policy — main continuation (2026-12-12)

Follow-up to \`f15282d\`:
- WASAPI capture packets marked \`AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY\` now cause a runtime backend failure instead of resetting the FIFO and continuing.
- This policy prevents the application from silently dropping a device-time interval and then registering a shortened or apparently continuous take in the project timeline.
- The normal recording error path detaches the capture sink, preserves the finalized WAV for recovery and refuses project insertion when the backend reports failure.
- The unused FIFO reset helper was removed after discontinuities became terminal for the active capture session.

Validation remains unchanged:
- Latest Foundation CI run **#49026205430** / **#514** failed both jobs; both job-log downloads returned \`404 BlobNotFound\`. The cause is unknown.
- This fail-closed adjustment is code-reviewed against the existing application failure lifecycle but has not received a successful Windows build, CTest run or microphone hardware validation.


## Standalone resampler validation evidence (2026-12-12)

A temporary, isolated C++20 harness was built using the polyphase sinc header/source content from current \`main\`, with GCC 14.2 and project warning flags:
\`-Wall -Wextra -Wpedantic -Wconversion -Wshadow\`.

Observed results:
- 48 kHz → 24 kHz filter: 128 taps, 63 left-history samples.
- DC preservation across fractional phases: maximum absolute error \(\approx 1.77\times10^{-8}\).
- 0.4 cycles/source-sample test tone (above the 24 kHz output Nyquist limit): maximum residual peak \(\approx 2.25\times10^{-6}\).
- 384 kHz → 8 kHz: 2048 taps, source/output step 48.
- Invalid rate re-prepare clears the previous prepared table.

This is a portable algorithm smoke check only. It does not build the complete repository or the Windows WASAPI translation unit, and it does not replace Catch2/CTest or hardware testing.


## Per-channel input metering — main continuation (2026-12-12)

Commits:
- \`2c8ce46\` — \`feat(audio): expose lock-free input peak and RMS metering\`.
- \`7278dee\` — \`test(audio): isolate input meter graph test output\`.

Implementation:
- \`AudioGraphProcessor\` computes the absolute peak and RMS for each configured input channel once per device callback, before track processing.
- Meter snapshots are published as IEEE-754 bit patterns in \`std::atomic<std::uint32_t>\`; a compile-time assertion requires lock-free 32-bit atomic operations.
- \`AudioApplication::input_peak_level(channel)\` and \`input_rms_level(channel)\` forward the current snapshot to the UI/control thread.
- Channels not enabled by the current device configuration return \`nullopt\`; release of the graph clears the configured input-channel count and meter values.
- The graph regression test uses a dedicated silent-output processor to keep output summing independent of the input meter assertions. A project application test drives a fake capture backend and checks left/right peak and RMS values.

Meter semantics:
- These values represent the most recently received device callback block. UI code should apply visual ballistics/peak-hold separately.
- They are not an integrated loudness measurement, LUFS, mastering analyzer, or long-window recording statistic.

Validation:
- Foundation CI run **#49027225356** / **#517** for commit \`7278dee\` failed both MSVC and Linux jobs; both job logs returned \`404 BlobNotFound\`. The failure cause is unknown.
- No full repository build or CTest pass is confirmed for this meter addition; no physical microphone hardware test has been performed.


## Per-track live input monitoring — main continuation (2026-12-12)

Commit: 12196c5 — feat(audio): add per-track live input monitoring.

Implementation:
- AudioGraphProcessor::set_track_input_monitor(track_index, enabled, left_input_channel, right_input_channel) configures one live stereo monitor route for a track.
- AudioApplication::set_track_input_monitor(track_id, ...) exposes the same behavior using the project's stable track ID; track_input_monitor_enabled(track_id) reports the current session state.
- One 64-bit atomic stores the left/right source-channel pair as a single publication unit. A disabled sentinel means no live input reaches the track; compile-time lock-free assertion protects the audio-thread contract.
- The graph adds live input after the timeline processor and before per-track EQ, compressor and mixer. Therefore track gain/pan/mute/solo and inserts apply to monitored input as they do to playback audio.
- Monitoring is opt-in, runtime-only and disabled by default. Routes are cleared when the graph is released. Track removal shifts monitor routing with its track node.
- Input samples are sanitized for non-finite values before summing. Route selection is validated against the active capture-channel count; an unknown track ID or unavailable device channel returns a Result error.
- Catch2 coverage registered for channel cross-routing, enabling/disabling monitor, rejection of non-existent channel/track indexes, app-level project track ID control and observed output samples using a fake capture-capable backend.

Semantics and limits:
- This is direct input monitoring through the software graph. It is not ASIO direct monitoring and it can add round-trip latency through WASAPI, buffering, DSP and output-device buffers. Hardware latency/feedback safety has not been measured.
- There is no input-monitor gain independent of track gain, record-arm state, punch-in/out, monitoring latency compensation, GUI meter/route controls or persistent input routing yet. Monitoring state is not saved in the project and resets when the graph is released.
- Monitoring routes both a left and right source channel; mono monitoring is achieved by selecting the same input channel for both sides.

Validation:
- Foundation CI run #49027602288 / #518 failed both MSVC x64 and Linux jobs. Both job-log downloads returned 404 BlobNotFound, so no technical diagnosis is available.
- The new tests are registered but not confirmed passing. No full build, CTest run or hardware latency/feedback test has succeeded for this snapshot.
