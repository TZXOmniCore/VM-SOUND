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

These are integrated code paths, not a claim that the complete product workflow has passed a Windows end-to-end test.

## Not yet delivered

- Desktop GUI and the supplied VM SOUND workspace layout.
- A user-facing executable named `VM SOUND.exe`.
- Recording/capture and a complete GUI export workflow (the offline WAV export core is integrated; it still requires Windows build/test validation and UI wiring).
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
```

The smoke target is opt-in and requires a Windows machine with an active output device plus a WAV file to play. It is a developer diagnostic, not the DAW application.

## Validation record

Catch2 now includes regression coverage for the offline WAV exporter and the parametric EQ, including project-schema migration and integrated EQ/compressor signal-path and application-level save/reopen coverage. The current suite has not been confirmed as a complete passing run. The latest Foundation CI run for compressor persistence, [run #48980774722](https://github.com/TZXOmniCore/VM-SOUND/actions/runs/48980774722), failed in both Windows/MSVC and Linux/POSIX jobs. Both log downloads returned 404 BlobNotFound, so the technical causes remain undiagnosed.

See [docs/STATUS.md](docs/STATUS.md) and [docs/STATUS_ACTIVE_BRANCHES.md](docs/STATUS_ACTIVE_BRANCHES.md) for the evidence-based status.

## Engineering constraints

1. The audio callback must not allocate, block, perform file I/O, log, or run heavyweight work.
2. UI and application control-plane events must not be dispatched synchronously from the audio callback.
3. Project writes must be validated and committed atomically where the platform supports it.
4. Project schema changes require explicit versioning and migration tests.
5. Platform/framework details belong in adapters, not domain objects.
6. Progress is based on executable behavior and validation evidence, not file count or visual appearance.
