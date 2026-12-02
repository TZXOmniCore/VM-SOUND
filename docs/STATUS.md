# VM SOUND — engineering status

Last updated: 2026-12-02

Progress means implementation that has passed automated validation. Files, directories, design notes, and code not yet tested do not count as completed functionality.

## Current state

| Area | Progress | State | Evidence / remaining work |
|---|---:|---|---|
| Repository baseline | 100% | Concluído e validado | Empty repository confirmed; README and baseline commit created |
| Architecture | 35% | Em desenvolvimento | Initial boundaries and ADR documented; deeper module contracts remain |
| Core lifecycle | 0% | Em desenvolvimento | Implemented; awaiting Windows CI execution |
| Event infrastructure | 0% | Em desenvolvimento | Control-plane EventBus implemented; awaiting CI |
| Project management | 0% | Em desenvolvimento | Schema-v1 codec/store implemented; awaiting CI and migration tests |
| Audio engine | 0% | Em desenvolvimento | Injectable backend contract implemented; no physical backend |
| Import/playback | 0% | Não iniciado | Requires decoders and a real Windows device backend |
| Editor/mixer/effects | 0% | Não iniciado | No production implementation |
| Plugins / AI / Voice / Spatial / Mastering | 0% | Não iniciado | No production implementation |
| UI | 0% | Não iniciado | Intentionally deferred |
| Integration | 0% | Não iniciado | Foundation CI must pass first |
| Distribution | 0% | Não iniciado | Intentionally last |

## Implemented but not yet validated

- CMake target and pinned dependency declarations.
- Core service lifecycle and startup rollback.
- Typed control-plane EventBus.
- Project schema v1, validation and JSON codec.
- ProjectStore with temporary write and atomic replacement.
- Audio backend/processor interfaces and lifecycle coordinator.
- Catch2 tests and Windows GitHub Actions workflow.

These items remain at 0% validated progress until the Windows CI result is inspected and any failures are resolved.

## Not implemented

- No executable DAW entry point.
- No WASAPI/ASIO device backend.
- No audio decoding or playback.
- No waveform, timeline, mixer or effects.
- No VST3 hosting.
- No AI separation or voice conversion.
- No spatial/binaural/surround processing.
- No mastering or export.
- No GUI, installer or release package.

## Next gate

1. Run and inspect the Windows Actions job.
2. Correct compile/test failures without suppressing tests.
3. Review real-time and persistence edge cases.
4. Only after CI passes, mark the foundation slices validated and begin the first real Windows audio backend spike.
