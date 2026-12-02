# VM SOUND — engineering status

Last updated: 2026-12-02

Progress percentages represent the implementation and validation of the scoped module slice, not the percentage of the full commercial DAW. A module with only an interface or test double is not considered a production audio feature.

## Current state

| Area | Progress | State | Evidence / remaining work |
|---|---:|---|---|
| Repository baseline | 100% | Concluído e validado | Clean repository baseline established |
| Architecture | 45% | Em desenvolvimento | Initial dependency direction and ADR documented; full module contracts and recovery design remain |
| CMake foundation | 100% | Concluído e validado | Windows Server 2022 / MSVC configure and build passed |
| Core lifecycle | 60% | Em desenvolvimento | Service registration, ordered startup, reverse shutdown and startup rollback implemented and tested |
| Event infrastructure | 65% | Em desenvolvimento | Typed synchronous control-plane EventBus, subscription and handler exception isolation implemented and tested |
| Project management | 30% | Em desenvolvimento | Schema-v1 document, validation, JSON codec and file save/load/replace tested; migrations, recovery journal and autosave remain |
| PCM conversion | 85% | Em desenvolvimento | Allocation-free planar-to-interleaved Float32/PCM16/PCM24/PCM32 converter with unit tests; fuzz and performance tests remain |
| WASAPI renderer | 25% | Em desenvolvimento | Shared-mode render adapter, endpoint enumeration, event-driven worker, format negotiation and clean stop path implemented; latest Windows CI and hardware validation pending |
| Audio engine | 30% | Em desenvolvimento | Backend/processor contracts, negotiated format and WASAPI output path; no capture/duplex graph or device-loss recovery |
| Test infrastructure | 100% | Concluído e validado (foundation baseline) | Catch2 + CTest passed on Windows Server 2022 before the latest WASAPI commit |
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

## Previously validated foundation baseline

Workflow run: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46971126332

- CMake configured successfully with Visual Studio 2022 / MSVC x64.
- Core, project and audio foundation libraries compiled successfully.
- Catch2 test executable linked successfully.
- CTest passed with 0 failed tests.

This run predates the current WASAPI source and is not evidence that the new adapter compiles. The new commit must pass the Windows CI job before this module can be marked validated.

## Current implementation scope

- The EventBus is for the application control plane. It locks and allocates and must never be called from the audio callback.
- ProjectStore persists the current schema, but does not yet implement migrations, autosave, crash recovery, backup rotation or full timeline/plugin state.
- The WASAPI renderer is shared-mode, output-only. It enumerates active render endpoints and can select the default endpoint or a caller-supplied endpoint ID.
- The renderer negotiates an endpoint-supported shared stream format and supplies the actual sample rate to the processor.
- Capture, duplex clock synchronization, device hot-plug recovery and low-latency IAudioClient3 periods are not implemented.
- No executable DAW entry point or GUI exists yet.

## Next gate

1. Run the Windows CI build and resolve all compile/test errors without weakening tests.
2. Add backend lifecycle tests for initialization failure, start failure, stop and repeated start/stop.
3. Validate endpoint enumeration and rendering against actual Windows audio endpoints.
4. Add device invalidation/hot-plug recovery and runtime error telemetry.
5. Implement WASAPI capture separately and design duplex clock synchronization.
6. Integrate the backend with an application audio service before building import/playback.
