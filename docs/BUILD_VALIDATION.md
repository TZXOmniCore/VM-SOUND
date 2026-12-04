# Windows foundation, WASAPI and POSIX persistence validation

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
    cmake --build build --config Release --target vmsound_wav_playback_smoke --parallel
    ctest --test-dir build -C Release --output-on-failure

## POSIX project-persistence validation

The GitHub Actions workflow also runs the portable project, core and audio test suite on Ubuntu 24.04. This job specifically exercises POSIX-only ProjectStore protections, including directory-handle-relative save and load operations, searchable/no-read parent directory support through Linux O_PATH, parent-directory sync or syncfs fallback, symlinked parent rejection on save and load, final-symlink replacement, FIFO rejection without blocking, embedded-NUL path rejection and symlink-safe load behavior. The platform-independent Windows path parser is also tested on Linux for drive, extended-drive, UNC, extended-UNC, volume-GUID and share-root traversal behavior.

To reproduce locally on Linux:

    cmake -S . -B build -DVMSOUND_BUILD_TESTS=ON
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

The POSIX save and load implementations resolve parent components with `O_PATH` directory handles on Linux (no directory read/list permission required) and use `openat`, `renameat` and `O_NOFOLLOW`. When the final parent is readable, save synchronizes it with `fsync`; otherwise Linux uses `syncfs` on the still-open temp-file descriptor after rename. The Windows save and load implementations resolve the caller-selected drive/share root first, inspect the returned directory handle, then use `NtCreateFile` with relative directory `RootDirectory` handles and `OBJ_DONT_REPARSE` for every descendant component. Atomic replacement uses `SetFileInformationByHandle(FileRenameInfo)` with a relative `FILE_RENAME_INFO.RootDirectory`; the temporary file is opened with native `FILE_WRITE_THROUGH` and flushed again after rename before save success. Windows load handles share delete access so a save can replace the directory entry while an already-open reader continues using its previous file handle. Windows save opens the temp file with native `FILE_WRITE_THROUGH`, flushes the completed file, performs the handle-relative rename and flushes the same write-through handle again before returning success. The Linux job validates POSIX behavior and the platform-independent Windows path parser; Windows reparse-point tests are part of the MSVC CTest run and may skip only when the runner does not permit creating symbolic links. A further Windows regression test holds a reader handle open during atomic replacement and verifies the reader sees the old document while subsequent loads see the new one. Both platform jobs must pass on the exact PR HEAD before merge.

## Manual hardware smoke test

On a Windows machine with an active speaker/headphone endpoint, run:

    .\build\Release\vmsound_wasapi_smoke.exe

The tool lists active render endpoints, selects the default endpoint (or first available endpoint if no default marker is returned), opens a shared-mode WASAPI output stream, emits a low-level 440 Hz tone for three seconds, and stops the stream.

This tool is a diagnostic harness, not a product UI, media player, or benchmark. Reduce system volume before running. The test does not validate capture, full-duplex clock synchronization, ultra-low latency, device hot-plug recovery, or sustained production workloads.

## Manual WAV playback smoke test

On a Windows machine with an active speaker/headphone endpoint, run:

    .\\build\\Release\\vmsound_wav_playback_smoke.exe "C:\\path\\to\\audio.wav"

The tool reads and validates the WAV file on the main thread, builds an immutable clip playback processor, opens the default shared-mode WASAPI output device, plays the decoded clip, waits for end-of-file and then waits one negotiated render-buffer duration before stopping the stream. Reduce system volume before running. It supports the current PCM/Float32 WAV decoder only. AudioEngine prepares a ratio-adaptive Blackman-windowed sinc filter using the negotiated output sample rate before WASAPI starts callbacks; the playback callback does not rebuild the filter if the device rate changes.

## Automated acceptance criteria

1. CMake configure and generate complete without errors.
2. All foundation and WASAPI source files compile with the configured warning level.
3. AudioRuntimeService builds as part of the core and is exercised through core::Application start/stop/restart tests.
4. The developer WASAPI tone smoke executable compiles and links successfully.
5. The opt-in WAV playback smoke executable compiles and links successfully.
6. The Catch2 test executable links, runs under CTest and returns exit code zero.
7. The WASAPI invalid-endpoint test fails initialization cleanly and permits a retry without a stale worker thread.
8. Failed tests are fixed at their source; tests are never disabled or weakened to obtain a green run.

## Current automated scope

The tests exercise application service lifecycle and rollback, AudioRuntimeService integration and restart, event delivery and exception containment, project document validation/JSON round-trip, file save/replace/load behavior, POSIX directory-chain and symbolic-link protections, FIFO rejection, concurrent project saves, embedded-NUL rejection, oversized ProjectStore file rejection, oversized ProjectCodec JSON rejection before parsing, ProjectStore buffer allocation failure handling, ProjectCodec validation/encode/decode allocation failure handling, 64 MiB document cap, 128-level JSON nesting scanner, SAX preflight that rejects more than 512 tracks or 10,000 assets before DOM materialization, rejects wrong root container types before DOM construction, and has boundary tests for 128/129 nesting, exact/over collection limits, eight invalid container shapes (including nested invalid collection objects) and escaped root keys; 128-bit system-generated temp names and atomic-save failure cleanup, portable Windows-normalized media-path rejection, Windows drive/UNC/volume root parsing, and Windows reader-handle-safe atomic replacement, audio-engine lifecycle using an injected fake backend, planar-to-interleaved PCM16/PCM24/PCM32 conversion, Float32 headroom preservation and non-finite sample sanitization, RIFF/WAVE PCM 8/16/24/32 and IEEE Float32 decoding, extensible valid-bit handling, malformed-chunk rejection, clip playback transport, prepared band-limited sinc resampling, passband/stopband behavior at 3:1 and 6:1 downsampling ratios, negotiated-format processor preparation, seek-position publication when invalid callback rates emit silence, and WASAPI initialization failure/worker cleanup on Windows.

Passing CI proves Windows compilation and hardware-independent tests. It does not prove playback through a physical endpoint; that requires running the manual smoke executable on a development machine with a real output device.


## Focused resampler algorithm check

The current Blackman-windowed sinc coefficient generation and FIR convolution were reproduced in a standalone C++20 harness and compiled with GCC using `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`. The isolated check passed 3:1, 6:1 and 48:1 downsampling cases: 1 kHz and 6 kHz passband RMS at 48 kHz to 16 kHz were 0.707108 and 0.707066; 12 kHz stopband RMS was 0.00000426. At 48 kHz to 8 kHz, 3.5 kHz passband RMS was 0.706864 and 5 kHz stopband RMS was 0.0000422. At 384 kHz to 8 kHz, a combined 1 kHz / 6 kHz test returned 0.353555 RMS, consistent with rejection of the out-of-band tone. Opposite-sign Float32 extremes remained finite and saturated to the representable Float32 range. This verifies the isolated filter algorithm, not the repository source build, MSVC integration, CMake or Catch2/CTest.

A second isolated C++20 harness compiled with GCC using AddressSanitizer, UndefinedBehaviorSanitizer and `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`. It compared the optimized left-edge/interior/right-edge convolution against the previous per-tap clamping reference across 420 combinations of tap lengths (64/256/1,024/2,048), mono/stereo layouts, source positions and phase indices. It also checked normalized DC values for short clips and a one-frame stereo source. The comparison passed within a `2e-5` absolute tolerance, and the sanitizer run reported no memory/undefined-behavior diagnostics. This is a standalone helper-level check, not the repository's CMake or CTest run.

## FIR callback microbenchmark

A Release C++20 FIR-only harness was compiled with GCC 14.2 on x86_64 Intel Xeon Platinum 8573C using `-O3 -DNDEBUG -march=native`. It measured 300 blocks of 256 output frames at the maximum supported 48:1 decimation ratio (2,048 taps), sampling interior frames and blocks at the startup and EOF edges. Three runs measured 1.55–1.98 ms per stereo block and 0.76–0.84 ms per mono-to-stereo block. At 8 kHz, 256 frames represent a 32 ms callback interval, so the worst observed FIR kernel time used approximately 6.2% of that interval for stereo and 2.7% for mono fanout. The benchmark excludes WASAPI/device scheduling, buffer clearing and the rest of the application callback. It is a Linux microbenchmark and does not establish Windows real-time behavior or guarantee deadline safety on other CPUs.

## Current PR validation state

For PR #3, the most recent successful Windows run before the current refactor was run 47195661118 on commit af4860cbf11a68754780742e2db8b1bfdb6452df. It does not validate later commits. The latest audio-engine source revision is `9dcc14d487eaef1ef2f044206ad6c5eab61ac7a9` (the latest callback-lifecycle regression-test revision is `fb263181669d03b47cfc10f6f865063c67251493`); the latest clip-playback factory implementation is `414aef2f0a036dc898e56d49a9eaab45c09cf880` and malformed-clip regression tests are at `8b3716cd1ebdf9742812d31646eaa962872c8030`; latest WASAPI format-negotiation and GetBuffer cleanup revision is `3f7313988a819797cfda1b06d4fe927fc3e2f8a7`; latest enumeration and startup exception-safety revision is `35921cb79e4c16b10b023110b4a75760a059fa7c`. A source audit found that the public `AudioClipPlaybackProcessor::create()` declaration had no definition anywhere in the compiled source tree, despite CMake and tests using it. The factory is now implemented with structural clip validation, mono/stereo-only enforcement, immutable clip ownership and allocation-failure reporting. Regression tests now cover zero sample rate, zero channels and sample-count/channel metadata mismatch. A subsequent WASAPI review hardened format negotiation so only `AUDCLNT_E_UNSUPPORTED_FORMAT` triggers the documented endpoint-mix-format fallback; other failed HRESULTs are preserved as initialization errors, and `S_FALSE` without a closest-match descriptor is rejected. Both the initial-silence and steady-state render paths now release a successfully acquired buffer with `AUDCLNT_BUFFERFLAGS_SILENT` if the driver unexpectedly returns a null buffer pointer before failing. WASAPI device enumeration now catches allocation and unexpected exceptions and returns an error `Result`; stream startup publishes `start_completed` only after constructing a failure diagnostic, checks both stored diagnostics and the atomic runtime-failure fallback, and does not report successful startup if the render worker has already failed before the control thread resumes. The audio implementation includes the ratio-adaptive 1,024-phase sinc table (64–2,048 taps), the `IAudioProcessor::prepare()` negotiation hook, anti-alias tests at 3:1, 6:1 and 48:1 downsampling, a FakeAudioBackend integration test for 48 kHz requested / 44.1 kHz negotiated clip rendering, Float32 saturation for sinc overshoot, preparation-failure/exception cleanup, short-clip DC preservation, a one-frame stereo FIR-boundary regression, overflow-safe interior-frame pointer setup, and callback-gate tests for callbacks attempted during backend initialize/start/stop and shutdown after backend-start failure. The tests now also verify that the synchronous callback sees the negotiated 44.1 kHz / 128-frame format after prepare, that an invalid negotiated format is rejected before processor preparation/backend start, that shutdown callbacks remain silent after both invalid negotiation and processor-preparation failure, and that AudioEngine destruction closes the callback gate correctly while running and after asynchronous backend failure. The backend interface now explicitly requires `shutdown()` to stop and join callback delivery after partial initialization or failed start, matching the direct shutdown path used for asynchronous `Failed` state destruction. The gate must silence callbacks during initialize, permit them during start only after prepare, and close before stop/shutdown. The latest Foundation CI run is #334 (`47438040289`) on WASAPI source revision `35921cb79e4c16b10b023110b4a75760a059fa7c`. Both Windows and Linux jobs failed with `steps: null` and `logs_url: null`; no runner identity, compiler output or CTest result was exposed. Runs #331–#333 and #328–#330 also lack executable job-step/log records. The repeated failure metadata does not establish source defects, but it does not validate the latest WASAPI changes. There is no successful CMake configure, MSVC/Linux compilation or CTest result for the current implementation. Earlier runs #313 (`47420208386`) and #309 (`47419901956`) also failed without executable job-step records. There is no successful CMake configure, MSVC/Linux compile or CTest result for the current implementation; full validation on the latest source/test revision is required before merge. Do not interpret an infrastructure failure as a source failure. The latest available SonarCloud result remains a Quality Gate failure on the preceding source/test revision, with Reliability Rating C on New Code (A required) and 50 annotations; there is no confirmed SonarCloud result for this current HEAD.

The workflow's `paths-ignore: '**/*.md'` filter is evaluated against the complete three-dot pull-request diff, not only the latest commit. It therefore skips a PR whose entire diff is documentation-only; Markdown-only commits added to this existing code-bearing PR can still trigger the jobs.

The latest SonarCloud check currently available is run `145158712732` on preceding source/test HEAD `cfb96924971b62526812bb729165deaa05a7b244`; it reports C for Reliability Rating on New Code; the merge criterion is A, and 50 annotations are present. SonarCloud did create a check for source/test HEAD `f2418512d5ca3679d672674e14997363d91fe019`, but the check was cancelled with zero annotations; there is no completed Quality Gate result for the new PCM work. This supersedes the previous B Maintainability observation. Sonar reports 50 annotations, but the current GitHub integration does not expose their individual contents, so the exact Reliability issues still need to be inspected in SonarQube Cloud. Physical endpoint and WAV playback remain manual validations.


## Focused PCM conversion check

The current PCM converter logic was also exercised in an isolated C++20 compile/run with GCC 14.2 using `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`. Exact-byte assertions passed for 24 valid bits in a 32-bit container and 20 valid bits in a 24-bit container; legacy full-container PCM16 output remained unchanged; a valid-bit count larger than its container was rejected. This verifies the conversion arithmetic in isolation only. It does not replace the full MSVC build, POSIX build, Catch2/CTest run or Windows physical endpoint test.