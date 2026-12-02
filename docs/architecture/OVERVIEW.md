# VM SOUND architecture — foundation

## Scope

This architecture is Windows-first. The first deliverable is a testable C++ core, not a visual shell or a distributable application. Framework and Windows API details must stay behind adapters.

## Dependency direction

Windows application host (future)
  -> Application layer
  -> Projects / Audio / Workflow services
  -> Core contracts
  -> Platform adapters (Windows)

The dependency direction is inward: domain and core contracts do not depend on JUCE, Win32, UI widgets, codecs, or AI runtimes.

## Implemented foundation modules

- core/result: explicit success/error return values for control-plane operations.
- core/application: ordered service startup, reverse shutdown, and rollback after partial startup failure.
- core/event_bus: typed control-plane event delivery. It is thread-safe but may lock and allocate; it is prohibited on the audio callback.
- projects: schema-v1 document, validation, JSON codec, bounded read, and temp-file replacement.
- audio: device configuration, non-owning callback buffers, processor/backend contracts, and engine lifecycle orchestration.

## Audio thread contract

The backend owns all device buffers and invokes the callback with views valid only until callback return. The processor must perform bounded work and may not allocate, lock, log, access files, or throw. The callback does not call the EventBus or application services. Heavy work is scheduled by higher-level services on worker/control threads.

The sample rate is written by the control thread before backend initialization/start and remains immutable for the entire callback-thread lifetime. The backend's stop operation must quiesce and join all callback invocations before returning; only then may control-thread configuration be changed for a subsequent start. This avoids relying on an atomic floating-point operation being lock-free inside the callback.

The current AudioEngine is an orchestration boundary with an injectable backend. No WASAPI or ASIO implementation exists yet; therefore this repository does not yet play audio through a physical device.

## Project persistence

The project document is JSON with an explicit schema_version. Schema changes require a migration path and fixture tests. Media paths are stored relative to the project root and parent traversal is rejected. The store writes a sibling temporary file and replaces the target only after the stream is flushed and closed. Windows uses MoveFileExW with replacement and write-through flags.

The first schema intentionally stores only project metadata, audio settings, track controls, and referenced media metadata. Timeline regions, plugin state, automation, routing graphs, and edit history are not yet represented.

## Deferred decisions

1. JUCE integration — JUCE 9.0.6 is evaluated for device I/O, GUI, codecs and plugin hosting. Do not integrate until the commercial distribution/license path is approved and a minimal audio-device spike is tested.
2. WASAPI — implement as the first native Windows backend; validate shared/exclusive modes, device changes, buffer negotiation and loopback policy.
3. ASIO — evaluate SDK/license and deployment implications before implementation. Treat it as optional and never require it for basic application operation.
4. VST3 hosting — separate plugin process or crash containment needs a technical spike; an in-process wrapper alone is not fault isolation.
5. AI inference — keep models and runtimes outside the real-time graph; evaluate model licenses, redistribution, CPU/GPU requirements and offline behavior independently.
6. UI — choose only after the application services and interaction contracts stabilize.

## Reliability requirements still to implement

- Recovery journal/autosave and backup rotation for project persistence.
- Explicit schema migrations and backward-compatibility fixtures.
- Device hot-plug and backend failure recovery.
- Lock-free parameter handoff and immutable processing graph snapshots.
- Bounded callback telemetry without locks or allocations.
- Audio graph topology and cycle detection.
- Worker queue with cancellation and shutdown semantics.
- Crash reporting and structured diagnostics on non-real-time threads.
