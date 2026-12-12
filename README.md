# VM SOUND

VM SOUND is a Windows-first audio workstation in active development by TZX OmniCore. The repository remains private.

## Current integration state — 2026-12-12

The `main` branch includes the audio graph, clip playback, timeline-region processing, project/media integration, WAV/AIFF decoding, waveform analysis/cache/viewport/geometry, stereo mixing and hardened Windows audio-backend diagnostics.

Integrated source APIs currently cover:
- Project open, create/replace, save and schema migration.
- WAV PCM/IEEE Float and uncompressed AIFF import for supported mono/stereo media.
- A 32-track stereo graph with track/master gain, pan, mute, solo and Peak/RMS metering.
- Eight-band parametric peaking EQ per track, with frequency/gain/Q controls and project persistence in schema 6.
- Stereo-linked per-track compressor with threshold, ratio, attack/release, soft knee and makeup gain; settings persist in schema 6.
- Clip transport and seek, plus up to 64 frame-addressed regions per track.
- Non-destructive region gain and linear fade-in/fade-out.
- Timeline layout/hit-test geometry and waveform analysis, viewport and draw geometry.
- Hardened project persistence/path handling, bounded JSON preflight and PCM extensible valid-bit conversion.
- WASAPI asynchronous failure classification, endpoint-change notification and negotiated-format/health queries.
- Optional WASAPI capture input (mono/stereo) serviced with render on one COM worker, packet draining through `IAudioCaptureClient`, interleaved PCM-to-planar-float conversion and bounded FIFO clock-drift correction. The platform API enumerates input devices and the default-backend factory accepts separate render/capture endpoint IDs; project recording can import a completed take onto a timeline track. If the backend fails during capture, the WAV is preserved as a recovery file but is not registered as a complete timeline take.

These are integrated code paths, not a claim that the complete product workflow has passed a Windows end-to-end test.

## Not yet delivered

- Desktop GUI and the supplied VM SOUND workspace layout.
- A user-facing executable named `VM SOUND.exe`.
- A verified end-to-end recording experience: WASAPI capture code is now integrated, and the project API can finalize a take, import it as media, place a timeline region and save the project. Hardware validation, a visual capture-device picker, monitoring/record-arm controls and the recording UI are still pending. Capture and render may negotiate different nominal rates; the capture FIFO uses a precomputed polyphase Blackman-windowed sinc resampler (64..2048 taps) plus bounded clock-drift correction. This DSP path has algorithm tests but still requires Windows hardware/latency validation.
- A complete GUI export/recording workflow (the offline WAV export core is integrated; Windows build/test validation and UI wiring remain pending).
- Installer `VM-SOUND-Setup.exe`, shortcuts and uninstaller.
- Effect rack, VST3 host, AI separation, Voice Lab, spatial audio and mastering.

The repository is therefore **not yet a usable installed Windows application**.

## Build prerequisites

- Windows 10/11 x64
- Visual Studio 2022 with the Desktop development with C++ workload
- CMake 3.25 or newer
- Git
- Internet access on first configure, to retrieve pinned dependencies

From a Visual Studio Developer PowerShell:

```powershell
cmake -S . -B build -A x64 -DVMSOUND_BUILD_TESTS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake --build build --config Release --target vmsound_wav_playback_smoke --parallel
cmake --build build --config Release --target vmsound_wasapi_capture_smoke --parallel
```

The smoke targets are opt-in developer diagnostics, not the DAW application. The WAV playback smoke target requires an active output device and a WAV file. The WASAPI capture smoke target requires active render and capture endpoints plus a usable microphone signal. Run it from a Developer PowerShell, for example:

```powershell
.\build\Release\vmsound_wasapi_capture_smoke.exe 2 48000 5
```

Arguments are input channel count (1 or 2), requested sample rate, duration in seconds, optional render endpoint ID and optional capture endpoint ID. Use `-` for the default endpoint in either ID position. Speak into the selected microphone during the capture interval; the tool reports captured frames, peak and RMS and fails if no usable signal is detected.

## Validation record

Catch2 includes registered regression coverage for the WAV recorder queue/file format, graph input tap and AudioApplication recording API with a simulated capture-capable backend. These tests have not been confirmed passing. The latest Foundation CI run for WASAPI polyphase capture resampling, [run #49026205430](https://github.com/TZXOmniCore/VM-SOUND/actions/runs/49026205430), failed in both Windows/MSVC and Linux/POSIX jobs. Both log downloads returned 404 BlobNotFound, so the technical causes remain undiagnosed. Recorder, capture-converter, endpoint-notification, backend-failure and polyphase-resampler tests are registered but not confirmed passing. No real microphone hardware test has been performed.

See [docs/STATUS.md](docs/STATUS.md) and [docs/STATUS_ACTIVE_BRANCHES.md](docs/STATUS_ACTIVE_BRANCHES.md) for the evidence-based status.

## Engineering constraints

1. The audio callback must not allocate, block, perform file I/O, log, or run heavyweight work.
2. UI and application control-plane events must not be dispatched synchronously from the audio callback.
3. Project writes must be validated and committed atomically where the platform supports it.
4. Project schema changes require explicit versioning and migration tests.
5. Platform/framework details belong in adapters, not domain objects.
6. Progress is based on executable behavior and validation evidence, not file count or visual appearance.
