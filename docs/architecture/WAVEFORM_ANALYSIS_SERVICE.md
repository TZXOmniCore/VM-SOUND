# Asynchronous Waveform Analysis

## Service contract

`WaveformAnalysisService` owns one dedicated worker thread and accepts immutable shared decoded clips. `submit()` returns a globally monotonic job identifier and does not scan PCM on the caller. Results are delivered as `WaveformAnalysisCompletion` values through `try_take_completed()` or `wait_take_completed()`, so the consumer decides which control/UI thread publishes the data.

Each completion carries the stable `asset_id` supplied at submission and the immutable `project_generation` token passed when the service is created. `AudioApplication` obtains process-unique tokens and allocates a new one for each successful project open, replacement or graph rebuild. The clip-only overload intentionally produces an empty asset ID and generation zero; project-backed work submits the project asset ID and the active application-session generation. This lets higher-level consumers bind a completed waveform to the exact project media reference and project-session snapshot instead of relying only on sample rate, channel count and frame count, which may be identical across different files or project replacements.

The service does not call UI callbacks and does not depend on `AudioEngine`. `AudioApplication` lazily exposes request/cancel/completion APIs for assets decoded into the active project graph. Imported assets are eligible after a timeline region references them and the normal secure media loader decodes them. For project-backed jobs, the worker checks the persistent cache first, reports `cache_hit` on reuse and reports cache I/O problems separately through `cache_warning`; valid analysis is not failed solely because cache persistence is unavailable. The service must never be owned by the real-time callback.

## Bounded scheduling and ownership

- One worker processes jobs sequentially.
- The default maximum outstanding-job count is two; configuration is restricted to 1-64.
- Outstanding includes queued, active and completed-but-unconsumed jobs. This bounds retained decoded clip references and completed waveform memory.
- Queue storage is reserved before the worker starts. The completion vector is reserved to the same fixed capacity.
- Submitting while the bound is reached returns `InvalidState` instead of allowing unbounded queue growth.
- A job holds shared ownership of its immutable decoded clip until its terminal result is published. Its asset ID is transferred into the completion without an additional string allocation inside the `noexcept` worker loop. The immutable project generation is copied from the service into every completion.

## Cancellation and shutdown

`cancel(job_id)` requests cooperative cancellation for an active or queued job. `cancel_all()` requests cancellation for all accepted work. The waveform builder checks its stop token during source validation, base peak scanning and coarser-level reduction. The cache store also checks cancellation while hashing decoded PCM, reading/checksumming cache files, parsing peak levels, serializing peaks, writing in bounded chunks and pruning older entries. A cancelled cache write removes its temporary file when cancellation occurs before final rename. The service reports a `Cancelled` terminal state and does not expose partial waveform data. Destruction requests cancellation, wakes the worker and joins it before releasing service-owned state.

## Result delivery

A completed, failed or cancelled job remains outstanding until the consumer removes its completion from the service. This applies backpressure when consumers do not keep up. `wait_take_completed(timeout)` is intended for non-real-time control threads; it must never be called by the audio callback.

## Current boundary

The service schedules and returns analysis data; it does not own a GUI or dispatch UI events. `AudioApplication::build_region_waveform_viewport()` uses a completed result's asset ID, resolves the requested project track/region, validates the result's asset ID and project generation against the active session as well as the decoded media, then prepares the requested timeline viewport. The viewport must be requested again after horizontal scrolling or zoom changes. The viewport operation is a control/UI-thread task and is separate from worker analysis and the audio callback. Actual waveform painting, GUI event dispatch and viewport invalidation remain unimplemented. Project replacement and successful graph rebuilds cancel and join the previous session's service instance before publishing the new media snapshot.
