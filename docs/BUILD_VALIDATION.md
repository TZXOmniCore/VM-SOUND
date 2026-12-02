# Windows foundation and WASAPI validation

This document records the reproducible build gate and the manual hardware smoke test for the first Windows audio backend.

## Required environment

- Windows 10/11 x64 or Windows Server 2022
- Visual Studio 2022 with the Desktop development with C++ workload
- MSVC x64 toolset and Windows SDK
- CMake 3.25 or newer
- Git and outbound access to GitHub for the pinned FetchContent dependencies
- An active Windows playback endpoint for the audible smoke test

## Configure, build and test

Run from a Visual Studio Developer PowerShell at the repository root:

    cmake -S . -B build -A x64 -DVMSOUND_BUILD_TESTS=ON
    cmake --build build --config Release --parallel
    cmake --build build --config Release --target vmsound_wasapi_smoke --parallel
    ctest --test-dir build -C Release --output-on-failure

## Manual hardware smoke test

On a Windows machine with an active speaker/headphone endpoint, run:

    .\build\Release\vmsound_wasapi_smoke.exe

The tool lists active render endpoints, selects the default endpoint (or first available endpoint if no default marker is returned), opens a shared-mode WASAPI output stream, emits a low-level 440 Hz tone for three seconds, and stops the stream.

This tool is a diagnostic harness, not a product UI, media player, or benchmark. Reduce system volume before running. The test does not validate capture, full-duplex clock synchronization, ultra-low latency, device hot-plug recovery, or sustained production workloads.

## Automated acceptance criteria

1. CMake configure and generate complete without errors.
2. All foundation and WASAPI source files compile with the configured warning level.
3. The Catch2 test executable links successfully.
4. CTest runs the test executable and returns exit code zero.
5. The WASAPI invalid-endpoint test fails initialization cleanly and permits a retry without a stale worker thread.
6. Failed tests are fixed at their source; tests are never disabled or weakened to obtain a green run.

## Current automated scope

The tests exercise the application service lifecycle and rollback, event delivery and exception containment, project document validation/JSON round-trip, file save/replace/load behavior, audio-engine lifecycle using an injected fake backend, planar-to-interleaved PCM16/PCM24/PCM32 conversion, Float32 headroom preservation and non-finite sample sanitization, capacity validation, and WASAPI initialization failure/worker cleanup on Windows.

Passing CI proves Windows compilation and the hardware-independent tests. It does not prove playback through a physical endpoint; that requires running the manual smoke executable on a development machine with a real output device.
