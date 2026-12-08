# VM SOUND — active draft branches

Last updated: 2026-12-08

This document distinguishes code committed to draft branches from code integrated into `main`. A GitHub commit or an open pull request is not evidence of a validated or released product feature.

## Pull request #6 — Stereo Mixer Core

Branch: `feature/mixer-core-main`  
Base: `main`  
State: Draft, open, not integrated.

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
Base: `feature/mixer-core-main`  
State: Draft, open, not integrated.

Implemented in the branch:
- A 32-track source graph with graph-owned, preallocated planar scratch buffers.
- Control-thread track add/remove with mixer-control compaction.
- Block chunking, capture-input pointer offsets and per-track mixer controls.
- Fail-closed output for invalid callback formats and missing configured capture buffers.
- A default `IAudioProcessor::prepare()` control-thread hook.
- `AudioEngine` calls processor preparation with the actual negotiated device format before callback delivery.
- An atomic callback-ready gate keeps processing silent through initialization/preparation and is closed before stop/shutdown.
- A processor `release()` lifecycle hook frees prepared DSP resources after callback join; failed preparation/start paths roll back resources, and graph teardown releases only children whose preparation was attempted.
- 17 graph tests, 5 new AudioEngine preparation/release/rollback/callback-gate tests, and an audio graph contract document.

Validation:
- The fetched AudioEngine implementation, including `release()`, was compiled as an isolated C++20 translation unit against minimal interface/support stubs with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`; a runtime harness passed callback suppression during initialization, negotiated-rate publication, preparation, normal callback delivery, resource release and shutdown.
- The graph translation unit was syntax-compiled in an earlier isolated stub build. These are not full repository builds and do not replace the real dependency graph or Catch2 tests.
- The 17 graph tests and 5 new AudioEngine tests have not been executed.
- The Windows CI workflow is configured to run on pull requests targeting `main`. PR #7 currently targets the mixer feature branch, so no CI run is expected for this stacked review branch.
- No MSVC/CTest validation is established for this branch.

## Pull request #3 — Clip Playback

Branch: `feature/clip-playback`  
Base: `main`  
State: Open, not integrated.

The branch contains an immutable decoded-clip playback processor, transport/seek handling, sample-rate conversion and WAV playback validation work. It also contains its own `IAudioProcessor::prepare()` and AudioEngine lifecycle changes.

The processor-preparation and AudioEngine files overlap with PR #7. Their merge order and final diff must be reconciled before both branches can be integrated; do not merge them independently without reviewing that overlap.

## Current integration boundary

None of the mixer, graph or clip-playback draft branches should be counted as fully integrated product features while their pull requests remain open and their current Windows validation gates are incomplete.

The graph currently supports stereo source tracks only. It is not a timeline, region scheduler, bus/send/sidechain graph, plugin host, effect rack, editor or GUI. Those are subsequent implementation layers.
