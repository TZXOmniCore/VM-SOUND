# VM SOUND

VM SOUND is a Windows-first audio workstation in active development by TZX OmniCore. The repository remains private.

## Current integration state — 2026-12-11

The `main` branch now includes the audio graph, clip playback, timeline-region processing, project/media integration, WAV/AIFF decoding and waveform-analysis infrastructure.

The integrated source APIs currently cover:

- Project open, create/replace and save operations.
- WAV and uncompressed AIFF import for supported mono/stereo media.
- A 32-track stereo graph with track and master gain, pan, mute, solo and Peak/RMS metering.
- Clip transport and seek, plus up to 64 frame-addressed regions per track.
- Non-destructive region gain and linear fade-in/fade-out.
- Timeline layout/hit-test geometry and waveform analysis, viewport and draw geometry.
- Versioned project schema migration and project-local waveform cache.

These are integrated code paths, not a claim that the complete product workflow has passed a Windows end-to-end test.

## Not yet delivered

- Desktop GUI and the supplied VM SOUND workspace layout.
- A user-facing executable named `VM SOUND.exe`.
- WAV export/rendering, recording and final output verification.
- Installer `VM-SOUND-Setup.exe`, shortcuts and uninstaller.
- Equalizer, compressor, effect rack, VST3 host, AI separation, Voice Lab, spatial audio and mastering.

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
```

The default CMake project currently builds the core library and test executable; it does not yet produce the final desktop application. The developer-only WASAPI smoke tool remains a hardware diagnostic, not the DAW.

## Engineering constraints

1. The audio callback must not allocate, block, perform file I/O, log, or run heavyweight work.
2. UI and application control-plane events must not be dispatched synchronously from the audio callback.
3. Project writes must be validated and committed atomically where the platform supports it.
4. Project schema changes require explicit versioning and migration tests.
5. Platform/framework details belong in adapters, not domain objects.
6. Progress is based on executable behavior and validation evidence, not file count or visual appearance.

## Validation record

PR #7 records 185 registered Catch2 cases in its integration summary, but does not claim those tests were executed as a complete suite or that MSVC/CTest passed. The post-integration Windows workflow run for commit `562b2353c9989db1f7a5054ed16e879a169c585c` concluded with failure; its job logs were unavailable, so the cause is not attributed to source code without evidence. See [docs/STATUS.md](docs/STATUS.md) and [docs/STATUS_ACTIVE_BRANCHES.md](docs/STATUS_ACTIVE_BRANCHES.md) for the detailed, evidence-based status.
