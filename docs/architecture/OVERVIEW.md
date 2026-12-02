# VM SOUND architecture — foundation and first Windows audio backend

## Scope

This architecture is Windows-first. The current deliverable is a testable C++ core and the first real Windows audio output adapter. UI and distribution remain deferred.

## Dependency direction

Windows application host (future)
  -> Application layer
  -> Projects / Audio / Workflow services
  -> Core contracts
  -> Platform adapters (Windows)

The dependency direction is inward: domain and core contracts do not depend on JUCE, Win32, UI widgets, codecs, or AI runtimes.

## Foundation modules

- core/result: explicit success/error return values for control-plane operations.
- core/application: ordered service startup, reverse shutdown, and rollback after partial startup failure.
- core/event_bus: typed control-plane event delivery. It is thread-safe but may lock and allocate; it is prohibited on the audio callback.
- projects: schema-v1 document, validation, JSON codec, bounded read, and temp-file replacement.
- audio: device configuration, non-owning callback buffers, processor/backend contracts, lifecycle orchestration, and planar-to-interleaved PCM conversion.
- platform/windows: shared-mode WASAPI render adapter and active render-endpoint enumeration.

## Audio thread contract

The backend owns all device buffers and invokes the callback with views valid only until callback return. The processor must perform bounded work and may not allocate, lock, log, access files, or throw. The callback does not call the EventBus or application services. Heavy work is scheduled by higher-level services on worker/control threads.

The sample rate and negotiated channel configuration are written before the backend starts and remain immutable for the callback-thread lifetime. The backend's stop operation must quiesce and join all callback invocations before returning.

The WASAPI renderer uses an event-driven shared-mode stream. The worker thread owns COM activation, IAudioClient, IAudioRenderClient, buffer access, and stream shutdown. The application control thread communicates only through bounded lifecycle handshakes and stop signaling. Audio buffers and planar conversion scratch storage are allocated before the stream starts.

The PCM converter supports Float32, signed PCM16, PCM24 and PCM32 interleaving. It performs no allocation and saturates integer output. The initial renderer supports output only; input capture and synchronized duplex operation are deliberately separate follow-up work.

WASAPI shared mode uses the endpoint's supported shared stream format. If the preferred float format is unsupported, the backend uses the closest format returned by IsFormatSupported, or the endpoint mix format. The actual sample rate is returned through negotiated_config() and is supplied to the audio processor. The requested block size is a hint; the actual shared endpoint buffer capacity is reported by the backend and callback frame counts may vary.

The current WASAPI implementation is not yet evidence of glitch-free, low-latency operation. It requires hardware validation, device-loss recovery, and callback stress measurement on real Windows endpoints.

## Project persistence

The project document is JSON with an explicit schema_version. Schema changes require a migration path and fixture tests. Media paths are stored relative to the project root and parent traversal is rejected. The store writes a sibling temporary file and replaces the target only after the stream is flushed and closed. Windows uses MoveFileExW with replacement and write-through flags.

The first schema intentionally stores only project metadata, audio settings, track controls, and referenced media metadata. Timeline regions, plugin state, automation, routing graphs, and edit history are not yet represented.

## Deferred decisions

1. JUCE integration — JUCE 9.0.6 is evaluated for device I/O, GUI, codecs and plugin hosting. Do not integrate until the commercial distribution/license path is approved.
2. WASAPI capture — implement a separate capture worker and define clock synchronization before enabling full-duplex input/output.
3. IAudioClient3 — evaluate explicit shared engine periods after the baseline shared-mode renderer is stable.
4. ASIO — evaluate SDK/license and deployment implications before implementation. Treat it as optional and never require it for basic application operation.
5. VST3 hosting — separate plugin process or crash containment needs a technical spike; an in-process wrapper alone is not fault isolation.
6. AI inference — keep models and runtimes outside the real-time graph; evaluate model licenses, redistribution, CPU/GPU requirements and offline behavior independently.
7. UI — choose only after the application services and interaction contracts stabilize.

## Reliability requirements still to implement

- Recovery journal/autosave and backup rotation for project persistence.
- Explicit schema migrations and backward-compatibility fixtures.
- WASAPI device hot-plug and invalidation recovery.
- Capture/render clock synchronization and duplex stream lifecycle.
- Lock-free parameter handoff and immutable processing graph snapshots.
- Bounded callback telemetry without locks or allocations.
- Audio graph topology and cycle detection.
- Worker queue with cancellation and shutdown semantics.
- Crash reporting and structured diagnostics on non-real-time threads.
