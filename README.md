# VM SOUND

**VM SOUND** is a Windows-first digital audio workstation (DAW) developed by TZX OmniCore.

The repository starts from a clean slate. The current milestone is the engineering foundation: application lifecycle, domain boundaries, project persistence, real-time audio contracts, automated tests, and Windows CI. A feature is not considered implemented until it has executable behavior and automated or documented validation.

## Current milestone

**Phase 1 — Foundation and architecture**

- [x] Repository baseline and architectural direction
- [ ] Core lifecycle and event infrastructure
- [ ] Versioned project document and atomic persistence
- [ ] Real-time-safe audio engine boundary
- [ ] Automated tests and Windows CI validation
- [ ] Foundation review before production features

See [docs/STATUS.md](docs/STATUS.md) for evidence-based progress and pending work.

## Technology baseline

| Area | Selection |
|---|---|
| Language | C++20 |
| Build system | CMake |
| Windows toolchain | Visual Studio 2022 / MSVC |
| Audio and GUI framework | JUCE 9.0.6, subject to license approval |
| Project serialization | nlohmann/json 3.12.0 |
| Test framework | Catch2 3.16.1 |
| CI | GitHub Actions, Windows Server 2022 |

JUCE is intentionally not fetched or compiled by the foundation build. Its AGPLv3/commercial licensing must be resolved before integrating it into a product intended for proprietary distribution. The core is kept independent of JUCE so that licensing and platform adapters do not leak into the domain model.

## Build the foundation

Requirements:

- Windows 10/11 x64
- Visual Studio 2022 with the Desktop development with C++ workload
- CMake 3.25 or newer
- Git
- Internet access on the first configure, to retrieve pinned test/serialization dependencies

From a Visual Studio Developer PowerShell:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DVMSOUND_BUILD_TESTS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

The foundation build is not the integrated DAW build and does not produce the final application or installer. It validates the core libraries and their tests.

## Architecture

- `src/core`: lifecycle coordination, typed control-plane events, errors, and result types.
- `src/projects`: versioned project document, codec, validation, and crash-conscious file persistence.
- `src/audio`: device configuration, buffer views, processing callback contract, and engine lifecycle.
- `tests`: unit and integration tests for implemented foundation behavior.
- `docs/architecture`: architecture overview and recorded decisions.
- `.github/workflows`: Windows CI pipeline.

Future modules (editor, media library, mixer, effects, plugins, AI, voice, spatial audio, mastering, export, and UI) will be introduced only when their domain contracts and implementation scope are ready.

## Engineering constraints

1. The audio callback must not allocate, block, perform file I/O, log, or run heavyweight work.
2. UI and application control-plane events must not be dispatched synchronously from the real-time audio thread.
3. Project writes must be validated and committed atomically where the platform supports it.
4. Project schema changes require explicit versioning and migration tests.
5. Platform/framework details belong in adapters, not in domain objects.
6. Progress is based on implemented and validated behavior, not file count or visual appearance.

## License and third-party notices

The VM SOUND source license and distribution model have not yet been declared. No project-wide open-source license is implied by this repository being hosted on GitHub. Third-party license notices will be preserved and collected before binary distribution.
