# Windows foundation validation

This document records the reproducible build gate for the first foundation milestone.

## Required environment

- Windows Server 2022 runner or Windows 10/11 x64 developer workstation
- Visual Studio 2022 with the Desktop development with C++ workload
- MSVC x64 toolset and Windows SDK
- CMake 3.25 or newer
- Git and outbound access to GitHub for the pinned FetchContent dependencies

## Commands

Run from a Visual Studio Developer PowerShell at the repository root:

    cmake -S . -B build -A x64 -DVMSOUND_BUILD_TESTS=ON
    cmake --build build --config Release --parallel
    ctest --test-dir build -C Release --output-on-failure

## Acceptance criteria

1. CMake configure and generate complete without errors.
2. All foundation sources compile with the configured warning level.
3. The Catch2 test executable links successfully.
4. CTest runs the test executable and returns exit code zero.
5. Failed tests are fixed at their source; tests are never disabled or weakened to obtain a green run.

## Current scope of validation

The tests exercise the application service lifecycle and rollback, event delivery and exception containment, project document validation/JSON round-trip, file save/replace/load behavior, audio-engine lifecycle using an injected fake backend, and non-owning callback buffer forwarding.

This gate does not prove real-time performance under audio hardware load and does not validate WASAPI/ASIO, codec compatibility, GUI behavior, project crash recovery, plugins, AI inference, surround processing, or export. Those require later subsystem-specific tests on appropriate Windows hardware and runners.
