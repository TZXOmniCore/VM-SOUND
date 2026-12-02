# VM SOUND — engineering status

Last updated: 2026-12-02

Progress percentages represent the implementation and validation of the scoped module slice, not the percentage of the full commercial DAW. A module with only an interface or test double is not considered a production audio feature.

## Current state

| Area | Progress | State | Evidence / remaining work |
|---|---:|---|---|
| Repository baseline | 100% | Concluído e validado | Clean repository baseline established |
| Architecture | 50% | Em desenvolvimento | Core boundaries, realtime contract, WASAPI ownership model and ADR documented; full service graph and recovery design remain |
| CMake foundation | 100% | Concluído e validado | Windows Server 2022 / MSVC configure and build passed |
| Core lifecycle | 60% | Em desenvolvimento | Service registration, ordered startup, reverse shutdown and startup rollback implemented and tested |
| Event infrastructure | 65% | Em desenvolvimento | Typed synchronous control-plane EventBus, subscription and handler exception isolation implemented and tested |
| Project management | 30% | Em desenvolvimento | Schema-v1 document, validation, JSON codec and file save/load/replace tested; migrations, recovery journal and autosave remain |
| PCM conversion | 95% | Em desenvolvimento | Allocation-free planar/interleaved Float32, PCM16, PCM24 and PCM32 conversion tested; fuzz/performance tests remain |
| WASAPI renderer | 50% | Em desenvolvimento | Shared-mode output adapter, endpoint enumeration, format negotiation, initial silent buffer, MMCSS worker, stop/join and invalid-endpoint cleanup compiled/tested; physical endpoint smoke test remains |
| Audio engine | 35% | Em desenvolvimento | Backend/processor contracts, negotiated format, callback lifecycle and WASAPI output adapter; no capture/duplex graph or device-loss recovery |
| Test infrastructure | 100% | Concluído e validado (foundation + Windows audio paths) | Catch2 + CTest passed on Windows Server 2022; see runs below |
| Audio import / playback | 0% | Não iniciado | No decoder or application playback service yet |
| Waveform / editor / timeline | 0% | Não iniciado | No implementation |
| Mixer / effects / routing | 0% | Não iniciado | No implementation |
| VST3 plugins | 0% | Não iniciado | No host, scanning or plugin sandbox |
| AI / Voice Lab | 0% | Não iniciado | No inference or voice processing |
| Spatial / binaural / surround | 0% | Não iniciado | No complete implementation |
| Mastering / export | 0% | Não iniciado | No renderer or export formats |
| UI / workspace | 0% | Não iniciado | Intentionally deferred |
| Product integration | 0% | Não iniciado | No end-to-end DAW flow |
| Distribution | 0% | Não iniciado | Intentionally last |

## Validated Windows CI runs

- Foundation baseline: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46971126332
- WASAPI backend compile, PCM tests and shared-mode integration contracts: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46974258097
- Float32 headroom, PCM32 and worker exception-handling regression tests: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46975299796
- WASAPI invalid endpoint cleanup and retry: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46975999168

The latest completed run compiled with MSVC x64, built the WASAPI backend and passed CTest with zero failed tests. The CI uses a deliberately nonexistent WASAPI endpoint for the failure path; it does not require or prove playback through physical hardware.

## Current implementation scope

- The EventBus is for the application control plane. It locks and allocates and must never be called from the audio callback.
- ProjectStore persists the current schema, but does not yet implement migrations, autosave, crash recovery, backup rotation or full timeline/plugin state.
- The WASAPI renderer is shared-mode and output-only. It enumerates active render endpoints, selects a default or caller-supplied endpoint, negotiates a supported shared format, primes the initial buffer with silence, and renders callback output through preallocated scratch memory.
- PCM conversion is allocation-free for Float32 and integer PCM16/24/32. Float32 preserves headroom; integer formats saturate to their representable ranges.
- The backend worker owns COM interfaces and event handles. Stop signals the worker and joins it before the engine's immutable callback configuration can be changed.
- A developer-only WASAPI smoke tool is being added to enumerate real endpoints and emit a low-level 440 Hz tone for three seconds. Its build will be validated in CI; audible playback requires running it on a Windows machine with a physical output device.
- Capture, duplex clock synchronization, device hot-plug recovery and low-latency IAudioClient3 periods are not implemented.
- No application-level playback service, media decoder, DAW entry point or GUI exists yet.

## Next gate

1. Compile the WASAPI smoke tool in Windows CI.
2. Run it on a development PC with a physical Windows output endpoint and confirm audible output, start/stop behavior and negotiated sample rate.
3. Add device invalidation/hot-plug recovery and runtime error telemetry.
4. Implement WASAPI capture separately and design duplex clock synchronization.
5. Integrate the backend with an application audio service.
6. Implement decoding/import and a real media playback path before editor/mixer work.
