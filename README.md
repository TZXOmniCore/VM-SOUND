# VM SOUND

VM SOUND is a Windows-first digital audio workstation (DAW) developed by TZX OmniCore.

The repository starts from a clean slate. The current milestone is the engineering foundation and the first Windows audio output adapter. A feature is not considered implemented until it has executable behavior and automated or documented validation.

## Current milestone

Phase 1 — Foundation and architecture

- [x] Repository baseline and initial architecture decisions
- [x] Core lifecycle and event infrastructure implemented
- [x] Versioned project document and atomic persistence implemented
- [x] Windows shared-mode WASAPI render backend implemented
- [x] PCM Float32/PCM16/PCM24/PCM32 conversion and tests
- [x] AudioRuntimeService integrated with core::Application lifecycle
- [x] Windows CI previously compiled the backend and smoke tools and passed hardware-independent CTest
- [x] Default backend factory and AudioApplication composition/lifecycle adapter implemented
- [ ] Re-run Windows CI on the current PR HEAD
- [ ] Physical endpoint and WAV playback smoke tests

See docs/STATUS.md for evidence-based progress, validation evidence and pending work.

## Technology baseline

| Area | Selection |
|---|---|
| Language | C++20 |
| Build system | CMake 3.25+ |
| Windows toolchain | Visual Studio 2022 / MSVC |
| Audio and GUI framework | JUCE 9.0.6 evaluated; integration pending license approval |
| Project serialization | nlohmann/json 3.12.0 |
| Test framework | Catch2 3.16.1 |
| CI | GitHub Actions / Windows Server 2022 |

JUCE is intentionally not fetched or compiled by the foundation build. Its AGPLv3/commercial licensing must be resolved before integrating it into a product intended for proprietary distribution. The core is kept independent of JUCE.

## Build the foundation

Requirements:

- Windows 10/11 x64
- Visual Studio 2022 with the Desktop development with C++ workload
- CMake 3.25 or newer
- Git
- Internet access on first configure, to retrieve pinned dependencies

From a Visual Studio Developer PowerShell:

    cmake -S . -B build -A x64 -DVMSOUND_BUILD_TESTS=ON
    cmake --build build --config Release --parallel
    ctest --test-dir build -C Release --output-on-failure

The developer-only hardware smoke tool is excluded from the default build. Build it explicitly:

    cmake --build build --config Release --target vmsound_wasapi_smoke --parallel
    cmake --build build --config Release --target vmsound_wav_playback_smoke --parallel

Run the tone smoke on a Windows machine with an active playback device:

    .\build\Release\vmsound_wasapi_smoke.exe

It lists render endpoints, opens the default output and emits a low-level 440 Hz tone for three seconds. This is a hardware diagnostic, not the DAW's media playback service. The opt-in `vmsound_wav_playback_smoke` tool accepts a WAV path and exercises decoding, single-clip playback and the default WASAPI output.

## Architecture map

- src/core: lifecycle, errors/results, and typed control-plane events.
- src/projects: schema-v1 document, JSON codec, validation and persistence.
- src/app: AudioApplication composition, lifecycle and audio diagnostics.
- src/audio: AudioRuntimeService, callback data, backend/processor contracts, PCM conversion, WAV decoder, clip playback processor and engine lifecycle.
- src/platform/windows: shared-mode WASAPI render adapter.
- tools: developer-only Windows audio smoke test.
- tests: automated tests for implemented foundation behavior.
- docs/architecture: architecture overview and architecture decisions.
- .github/workflows: Windows CI pipeline.

Editor, media library, mixer, effects, plugins, AI, voice, spatial audio, mastering, export, and UI modules will be introduced only when their contracts and implementation scope are ready.

## Engineering constraints

1. The audio callback must not allocate, block, perform file I/O, log, or run heavyweight work.
2. UI and application control-plane events must not be dispatched synchronously from the real-time audio thread.
3. Project writes must be validated and committed atomically where the platform supports it.
4. Project schema changes require explicit versioning and migration tests.
5. Platform/framework details belong in adapters, not in domain objects.
6. Progress is based on implemented and validated behavior, not file count or visual appearance.

## Current limitations

The WASAPI backend is shared-mode output-only. A default backend factory, AudioApplication composition facade, WAV decoder and single-clip playback processor are implemented. The backend publishes typed asynchronous failure categories and supports explicit control-thread stop/start retry; automatic hot-plug recovery and device fallback are not implemented. Windows CI passed on an earlier PR commit, but the current PR HEAD is not yet validated because recent jobs fail before runner allocation. Audible playback on a physical endpoint remains unverified. Capture, duplex clock synchronization, waveform/timeline editor, mixer, effects, plugin host, AI module, mastering, export renderer, GUI and installer are not implemented.

## License

The VM SOUND source license and distribution model have not yet been declared. No project-wide open-source license is implied by hosting this repository on GitHub. Third-party license notices will be preserved and collected before binary distribution.
