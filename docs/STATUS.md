# VM SOUND — engineering status

Last updated: 2026-12-02

Progress percentages represent the implementation and validation of the scoped module slice, not the percentage of the full commercial DAW. A module with only an interface or test double is not considered a production audio feature.

## Current state

| Area | Progress | State | Evidence / remaining work |
|---|---:|---|---|
| Repository baseline | 100% | Concluído e validado | Clean repository baseline established |
| Architecture | 40% | Em desenvolvimento | Initial dependency direction and ADR documented; module contracts, lifecycle ownership and recovery design remain |
| CMake foundation | 100% | Concluído e validado | Windows Server 2022 / MSVC configure and build passed |
| Core lifecycle | 60% | Em desenvolvimento | Service registration, ordered startup, reverse shutdown and startup rollback implemented and tested; application host and full service graph remain |
| Event infrastructure | 65% | Em desenvolvimento | Typed synchronous control-plane EventBus, subscription and handler exception isolation implemented and tested; queued cross-thread dispatch remains |
| Project management | 30% | Em desenvolvimento | Schema-v1 document, validation, JSON codec and file save/load/replace tested; migrations, recovery journal, autosave, backups and application integration remain |
| Audio engine | 15% | Em desenvolvimento | Backend/processor contracts and lifecycle coordinator tested with a fake backend; no real device backend or processing graph |
| Test infrastructure | 100% | Concluído e validado (fundação) | Catch2 + CTest executed successfully on the Windows runner |
| Windows foundation CI | 100% | Concluído e validado (fundação) | Configure, Build and Test passed; run 46969736229 |
| Audio import / playback | 0% | Não iniciado | No decoder or physical audio backend |
| Waveform / editor / timeline | 0% | Não iniciado | No implementation |
| Mixer / effects / routing | 0% | Não iniciado | No implementation |
| VST3 plugins | 0% | Não iniciado | No host, scanning or plugin sandbox |
| AI / Voice Lab | 0% | Não iniciado | No inference or voice processing |
| Spatial / binaural / surround | 0% | Não iniciado | No implementation |
| Mastering / export | 0% | Não iniciado | No renderer or export formats |
| UI / workspace | 0% | Não iniciado | Intentionally deferred |
| Product integration | 0% | Não iniciado | No end-to-end DAW flow |
| Distribution | 0% | Não iniciado | Intentionally last |

## Validated in the foundation CI

Commit tested: cb0448d42e528287655bc5619d77278cc71fba15  
Workflow run: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46969736229

- CMake configured successfully with Visual Studio 2022 / MSVC x64.
- Core, project and audio foundation libraries compiled successfully.
- The Catch2 test executable linked successfully.
- CTest result: 1/1 test executable passed; 100% tests passed, 0 tests failed.
- No MSVC compiler warnings or errors were reported in the completed build log.

The test executable includes cases for lifecycle order and rollback, typed event delivery and handler exceptions, project schema round-trip and invalid data, project file save/replace/load, audio engine lifecycle using a fake backend, and audio callback buffer forwarding.

## Implemented but not production-complete

- The audio engine is only an orchestration contract. It does not open WASAPI or ASIO devices and does not prove hardware latency or glitch-free operation.
- The EventBus is for the application control plane. It locks and allocates and must never be called from the audio callback.
- ProjectStore persists the current schema, but does not yet implement schema migrations, autosave, crash recovery, backup rotation or full timeline/plugin state.
- No executable DAW entry point exists yet.

## Not implemented

- No physical WASAPI/ASIO device backend.
- No audio decoding, import pipeline or playback graph.
- No waveform, timeline editor, mixer, routing graph or effects.
- No VST3 hosting or crash isolation.
- No AI separation, voice conversion or noise-reduction module.
- No spatial, binaural or surround processing.
- No mastering, metering or export renderer.
- No GUI, installer or release package.

## Next gate

1. Complete the architectural contracts and review the real-time lifecycle/thread-safety edge cases.
2. Implement the first native Windows audio backend, beginning with WASAPI and a hardware-free integration test seam.
3. Add device enumeration, negotiated sample-rate/buffer handling, start/stop recovery and callback stress tests.
4. Integrate audio engine services into an application host.
5. Implement audio import/decoding and a real playback path only after the backend is stable.
