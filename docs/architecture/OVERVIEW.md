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
- core/event_bus: typed control-plane event delivery with exception isolation. It is thread-safe but may lock and allocate; it is prohibited on the audio callback.
- projects: schema-v1 document, validation, JSON codec, bounded read, and temp-file replacement.
- app: AudioApplication composition facade, lifecycle operations and audio diagnostics.
- audio: device configuration, non-owning callback buffers, processor/backend contracts, PCM conversion, bounded WAV decode, clip playback processor, engine lifecycle and AudioRuntimeService.
- platform: native audio-backend factory; on Windows it creates the shared-mode WASAPI render adapter.
- tools/wasapi_smoke.cpp: opt-in developer harness for audible hardware validation.

## Application audio-service boundary

AudioRuntimeService implements core::IService and owns an injected IAudioDeviceBackend, IAudioProcessor and AudioEngine. This keeps the application lifecycle independent from WASAPI, Win32 and the future UI. Application::start() opens the injected backend, while Application::stop() stops and joins it through reverse-order service shutdown.

The service validates dependencies and AudioDeviceConfig, prevents duplicate starts while active, supports clean restart after stop, and destroys AudioEngine before its referenced backend and processor. The platform factory creates the native backend (WASAPI shared-mode on Windows) without opening an endpoint; the endpoint is opened only when the service starts. The application still has no executable host, and the processor/graph remains explicitly injected.

## Runtime failure diagnostics and manual restart

Asynchronous WASAPI worker failures are published through an atomic health flag and a typed AudioBackendFailureKind. AudioApplication exposes the current lifecycle through audio_state() and the last asynchronous category through audio_failure_kind(). The categories distinguish endpoint invalidation, stream-resource invalidation, Windows Audio Service shutdown and other failures; the first failure's detailed HRESULT/message is retained by the backend and returned by stop().

Recovery is explicit and control-thread-driven: call AudioApplication::stop() before attempting AudioApplication::start() again. A stop result may contain the retained backend error even though the stop path has signaled and joined the worker, released the stream resources, and transitioned the application to Stopped. Check the application state after stop rather than interpreting the diagnostic result as proof that cleanup did not occur.

A subsequent start initializes a new WASAPI worker. When the application was created with an empty endpoint ID, the worker resolves the current default render endpoint again. When a specific endpoint ID was supplied, the worker retries that endpoint; it does not silently select a different device. Automatic reconnect and fallback selection are not implemented.

## WAV import boundary

The initial import decoder accepts RIFF/WAVE files with PCM 8/16/24/32-bit or IEEE Float32 data, including WAVE_FORMAT_EXTENSIBLE when its PCM/Float subtype and valid-bit metadata are consistent. Samples are decoded to frame-major interleaved Float32. Integer PCM is normalized to [-1, 1); Float32 retains finite headroom and replaces NaN/Inf with silence.

The parser validates RIFF and chunk boundaries, odd-sized chunk padding, required fmt/data chunks, sample rate, channel count, byte rate, block alignment, frame alignment, valid bits, and configured input/output memory limits. Files are read and decoded on the control/worker side, never from the real-time callback. Compressed formats, RIFX, RF64, multiple data chunks and more than 64 channels are not supported in this first slice. A single-clip playback processor and opt-in WAV-to-WASAPI smoke executable now consume the decoded clips; project media management and compressed streaming remain absent.

## Clip playback processor

AudioClipPlaybackProcessor owns an immutable DecodedAudioClip and implements IAudioProcessor. Its play/pause/stop/seek controls are serialized on the application control thread; seek requests cross into the audio callback through atomics and a sequence counter. The callback filters preloaded Float32 samples through a precomputed 1,024-phase Blackman-windowed sinc table, using a 64-to-2,048-tap kernel selected from the source/device decimation ratio. It maps mono clips to all outputs, averages stereo when rendering to mono, and leaves unmatched extra outputs silent. It clears the complete output block before rendering, so paused/stopped/finished clips produce silence.

The callback performs no allocation, locking, file access or logging. Clip decoding and processor construction happen before the stream starts. AudioEngine first initializes the backend and reads its negotiated format; the backend contract forbids `initialize()` from delivering callbacks. An atomic callback gate also forces any premature callback to silence without entering the processor. AudioEngine then calls `IAudioProcessor::prepare()` on the control thread while the processor is quiescent, publishes the negotiated config and opens the gate immediately before `start()`; the gate closes before stop/shutdown. The clip processor builds and publishes its immutable filter table in this phase; a valid callback-rate change without re-preparation emits silence rather than rebuilding DSP state in real time. The sinc resampler attenuates content above the output Nyquist limit during downsampling. Pitch shifting, looping, time stretching and a multi-clip mixer remain separate audio features.

## Audio thread contract

The backend owns all device buffers and invokes the callback with views valid only until callback return. The processor must perform bounded work and may not allocate, lock, log, access files, or throw. The callback does not call the EventBus or application services. Heavy work is scheduled by higher-level services on worker/control threads.

The sample rate and negotiated channel configuration are written before the backend starts and remain immutable for the callback-thread lifetime. The backend's stop operation must quiesce and join all callback invocations before returning.

The WASAPI renderer uses an event-driven shared-mode stream. The worker thread owns COM activation, IAudioClient, IAudioRenderClient, buffer access, and stream shutdown. The application control thread communicates only through bounded lifecycle handshakes and stop signaling. Audio buffers and planar conversion scratch storage are allocated before the stream starts.

The PCM converter supports Float32, signed PCM16, PCM24 and PCM32 interleaving. It performs no allocation. Float32 preserves floating-point headroom above 0 dBFS while non-finite samples become silence; integer PCM saturates to the target representation.

The backend enumerates active render endpoints. It accepts either a selected endpoint ID or the system default, negotiates a supported shared-mode format, primes the endpoint buffer with silence, and reports the actual sample rate and buffer capacity. Callback frame counts may vary and follow the available endpoint buffer space.

The worker is enrolled in MMCSS under the Pro Audio task category. Stop signaling is synchronized with event-handle lifetime and joins the worker before shutdown returns. Worker exceptions and startup failures are reported to the control thread rather than leaving Start waiting indefinitely.

The initial renderer is output-only. Capture and synchronized duplex operation are deliberately separate follow-up work because input/output clock domains require explicit synchronization.

The platform backend factory selects WASAPI shared-mode rendering on Windows and returns an explicit backend error on unsupported hosts. Factory construction is side-effect-light: it allocates the adapter but does not enumerate, activate, or open a device. Endpoint activation remains part of the AudioRuntimeService startup path, so application composition can be assembled before hardware availability is known.

This code has passed Windows CI compilation and hardware-independent tests. That does not prove glitch-free or low-latency operation on physical hardware.

## Manual hardware validation

The optional tools/wasapi_smoke.cpp executable enumerates active endpoints, opens the default render endpoint and emits a low-level 440 Hz tone for three seconds. It is excluded from the default build, compiled explicitly by CI, and must be run on a Windows development machine with an active output device for audible validation.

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

## Negotiated render configuration and buffer drain

AudioEngine stores the backend's negotiated AudioDeviceConfig before starting the callback thread. AudioApplication exposes it to control-thread diagnostics; the value remains immutable for the stream lifetime and is safe to read after start returns. The WAV playback smoke tool waits for one full negotiated render-buffer duration (plus a small scheduling margin) after its final callback before stopping WASAPI, so a successfully rendered last block is not immediately discarded from the endpoint queue.

Clip EOF uses a Finishing hand-off state. If a seek was accepted while the final render block was completing, the control thread can restore Playing before the EOF transition commits Finished. The callback never takes a lock to arbitrate this transition.
