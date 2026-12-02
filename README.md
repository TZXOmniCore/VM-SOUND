# VM SOUND

VM SOUND is a Windows-first digital audio workstation (DAW) developed by TZX OmniCore.

The repository starts from a clean slate. The current milestone is the engineering foundation: application lifecycle, domain boundaries, project persistence, real-time audio contracts, automated tests, and Windows CI. A feature is not considered implemented until it has executable behavior and automated or documented validation.

## Current milestone

Phase 1 — Foundation and architecture

- [x] Repository baseline and initial architecture decisions
- [x] Core lifecycle and event infrastructure implemented
- [x] Versioned project document and atomic persistence implemented
- [x] Real-time audio backend/processor boundary implemented
- [x] Windows foundation CMake configure, MSVC build and CTest passed
- [ ] Foundation architecture review and real Windows audio backend

See [docs/STATUS.md](docs/STATUS.md) for evidence-based progress, validation evidence and pending work.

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

```powershell
cmake -S . -B build -A x64 -DVMSOUND_BUILD_TESTS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

This validates the foundation libraries and tests. It does not produce the integrated DAW, an installer, or a distribution package.

## Architecture map

- src/core: lifecycle, errors/results, and typed control-plane events.
- src/projects: schema-v1 document, JSON codec, validation and persistence.
- src/audio: callback data, backend/processor contracts and engine lifecycle.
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

No executable DAW entry point or graphical interface exists yet. There is no physical WASAPI/ASIO backend, decoder, playback graph, editor, mixer, effect implementation, plugin host, AI module, or export renderer. The audio engine in this milestone is a testable orchestration boundary only.

## License

The VM SOUND source license and distribution model have not yet been declared. No project-wide open-source license is implied by hosting this repository on GitHub. Third-party license notices will be preserved and collected before binary distribution.
