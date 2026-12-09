# Asynchronous Waveform Analysis

## Service contract

WaveformAnalysisService owns one dedicated worker thread and accepts immutable shared decoded clips. submit() returns a monotonically assigned job identifier and never performs PCM scanning on the caller. Results are delivered as WaveformAnalysisCompletion values through try_take_completed() or wait_take_completed(), so the consumer decides which control/UI thread publishes the data.

The service does not call UI callbacks and does not depend on AudioEngine. `AudioApplication` lazily exposes request/cancel/completion APIs for assets decoded into the active project graph. Imported assets are currently eligible after a timeline region references them and the normal secure media loader decodes them. For project-backed jobs, the worker checks the persistent cache first, reports cache_hit on reuse and reports cache I/O problems separately through cache_warning; valid analysis is not failed solely because cache persistence is unavailable. The service must never be owned by the real-time callback.

## Bounded scheduling and ownership

- One worker processes jobs sequentially.
- The default maximum outstanding-job count is two; configuration is restricted to 1-64.
- Outstanding includes queued, active and completed-but-unconsumed jobs. This bounds retained decoded clip references and completed waveform memory.
- Queue storage is reserved before the worker starts. The completion vector is reserved to the same fixed capacity.
- Submitting while the bound is reached returns InvalidState instead of allowing unbounded queue growth.
- A job holds shared ownership of its immutable decoded clip until its terminal result is published.

## Cancellation and shutdown

cancel(job_id) requests cooperative cancellation for an active or queued job. cancel_all() requests cancellation for all accepted work. The waveform builder checks its stop token during source validation, base peak scanning and coarser-level reduction. The cache store also checks cancellation while hashing decoded PCM, reading/checksumming cache files, parsing peak levels, serializing peaks, writing in bounded chunks and pruning older entries. A cancelled cache write removes its temporary file when cancellation occurs before final rename. The service reports a Cancelled terminal state and does not expose partial waveform data. Destruction requests cancellation, wakes the worker and joins it before releasing service-owned state.

## Result delivery

A completed, failed or cancelled job remains outstanding until the consumer removes its completion from the service. This applies backpressure when consumers do not keep up. wait_take_completed(timeout) is intended for non-real-time control threads; it must never be called by the audio callback.

## Current boundary

The service is an in-memory scheduler. There is no persistent waveform cache, file identity/hash validation, cache invalidation, priority scheduling, multi-worker parallelism, UI event dispatch or waveform painting yet. Project replacement cancels and joins the previous session's service instance so stale results are not delivered into a newly opened project.
