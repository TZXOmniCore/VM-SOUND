# VM SOUND — engineering status

Last updated: 2026-12-04

ProjectStore security hardening now also uses 128-bit OS-generated temporary-name tokens (`BCryptGenRandom` on Windows; Linux `getrandom` with `/dev/urandom` fallback when the syscall is unavailable; `/dev/urandom` on other POSIX targets). Temporary names no longer expose timestamps, PIDs or counters. POSIX retains exclusive `openat(... O_EXCL ...)` creation and mode `0600`; Windows uses native `FILE_CREATE`, denies write/delete sharing while the temporary file is open, then atomically renames and flushes it. A cross-platform regression forces destination replacement to fail and asserts that the temporary file is removed. Latest ProjectCodec source commit: `ab990e07b29c56b484e5dac95921d4740eaa5e80`; latest product source/test HEAD: `81695335d8da0432fb8e29c39799289b714d6b92`. ProjectCodec now performs an allocation-light SAX preflight before DOM construction: it stops as soon as root-level `tracks` exceeds 512 or `assets` exceeds 10,000, recognizes escaped JSON member names, and keeps a second post-parse count guard. It also stops immediately when `project`/`settings` are not objects or `tracks`/`assets` are not arrays, including scalar values and nested object payloads under the wrong root key. Eight malformed-container cases cover these paths. The preflight does not replace DOM syntax/schema decoding for valid container shapes; it prevents oversized collections and structurally invalid roots from being materialized into the JSON DOM. `ProjectCodec::decode` rejects JSON deeper than 128 nested arrays/objects before recursive parsing; its pre-scan ignores brackets/braces inside quoted strings and respects backslash escapes. Tests cover depth 129 rejection, exactly 128 acceptance, and bracket characters inside strings with an escaped quote. A standalone C++20 compile/run of the same scanner logic passed with `-Wall -Wextra -Wpedantic -Werror`; this is not a full ProjectCodec or repository build. POSIX and Windows save/load resolve parent components relative to verified directory handles. Linux directory traversal uses `O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC`, so searchable directories do not require read/list permission. POSIX save retains the temporary-file descriptor through rename; it fsyncs the parent directory when readable, and uses `syncfs(temp_fd)` on Linux when parent listing is denied. Windows save opens the temp file with native `FILE_WRITE_THROUGH`, flushes the written file, performs handle-relative rename and calls `FlushFileBuffers` again after rename before success. The latest two Codex P2 findings—no-read POSIX parent traversal and Windows rename durability, each duplicated—were addressed and all four threads were replied to and resolved.

Regression coverage includes codec tests for wrong JSON container types, limits beyond 512 tracks/10,000 media references (including an escaped root key), and successful encode/decode at both exact collection limits; a POSIX check that the test-directory helper creates mode-private (no group/other access) directories; the Windows helper uses a protected DACL with full access for OWNER RIGHTS and does not inherit broad permissions from the shared temp parent, a Linux owner-write+execute/no-read ProjectStore test, POSIX/Windows symlink and reparse-point cases, FIFO rejection, reader-held Windows replacement, portable Windows drive/UNC/volume path parsing, 64 MiB limits, allocation-failure handling and a 128-level JSON nesting limit with boundary/string-scanner tests. An isolated Linux syscall smoke, run unprivileged against mode `0300`, verified `O_PATH`, `openat`, `renameat`, `syncfs` and reload. A separate C++20 smoke compiled with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror` and performed 128 unique CSPRNG temp-name creations, `fsync` and atomic replacements in a mode-0300 directory. These are isolated syscall/helper checks, not repository CMake/CTest.

The latest product source/test run is #232 (`47350347283`) on `81695335d8da0432fb8e29c39799289b714d6b92`. Both Windows and Linux jobs failed before runner allocation with `runner_id: 0`, empty runner names and `steps: []`. No checkout, configuration, compilation or tests ran. The workflow now has `paths-ignore: '**/*.md'`; GitHub evaluates pull-request path filters against the complete three-dot PR diff, so this only suppresses documentation-only PRs (or documentation-only pushes to main), not Markdown-only commits added to this already code-bearing PR. The last successful Windows CI remains the older commit `af4860cbf11a68754780742e2db8b1bfdb6452df` and does not validate this revision. The latest Codex review still predates the current ProjectStore/ProjectCodec hardening. The review bot reported that its usage limit had been reached, so no fresh automated review result is available. The latest SonarCloud check on the current product source/test HEAD (check run `145101270318`, 2026-12-04 14:06Z) still fails with `C Reliability Rating on New Code` (A required), with 50 annotations. This supersedes the older Maintainability-B observation. The current GitHub integration exposes the Quality Gate summary and annotation count but not the individual Sonar annotations, so rule-by-rule remediation remains unverified. Physical endpoint playback has not been confirmed.

Progress percentages represent the implementation and validation of the scoped module slice, not the percentage of the full commercial DAW. A module with only an interface or test double is not considered a production audio feature.

## Current state

| Area | Progress | State | Evidence / remaining work |
|---|---:|---|---|
| Repository baseline | 100% | Concluído e validado | Clean repository baseline established |
| Architecture | 55% | Em desenvolvimento | Core boundaries, realtime contract, WASAPI ownership model and application audio-service contract documented; full service graph and recovery design remain |
| CMake foundation | 100% | Concluído e validado | Windows Server 2022 / MSVC configure and build passed |
| Core lifecycle | 65% | Em desenvolvimento | Service registration, ordered startup, reverse shutdown and startup rollback implemented and tested |
| Event infrastructure | 65% | Em desenvolvimento | Typed synchronous control-plane EventBus, subscription and handler exception isolation implemented and tested |
| Project management | 30% | Em desenvolvimento | Schema-v1 document and JSON codec implemented; POSIX/Windows persistence uses directory-handle-relative, no-reparse operations; Linux O_PATH and syncfs cover searchable no-read directories; Windows rename uses FILE_WRITE_THROUGH + post-rename flush; current-HEAD CI not executed; migrations, recovery journal and autosave remain |
| PCM conversion | 95% | Em desenvolvimento | Allocation-free planar/interleaved Float32, PCM16, PCM24 and PCM32 conversion tested; fuzz/performance tests remain |
| WASAPI renderer | 50% | Em desenvolvimento | Shared-mode output adapter, endpoint enumeration, format negotiation, initial silent buffer, MMCSS worker, stop/join, typed asynchronous failure classification and exception-safe COM resource ownership implemented; latest refactor awaits a valid current-HEAD Windows CI run and physical endpoint testing |
| Audio engine | 40% | Em desenvolvimento | Backend/processor contracts, negotiated format, callback lifecycle and typed backend failure diagnostics propagated through AudioEngine, AudioRuntimeService and AudioApplication; no capture/duplex graph or automatic device-loss recovery |
| Audio runtime service | 60% | Em desenvolvimento | AudioRuntimeService implements core::IService, propagates asynchronous failure categories and supports explicit stop/start retry; AudioApplication exposes state, negotiated configuration and failure kind; platform factory composes the default backend without opening hardware; no executable desktop host yet |
| Test infrastructure | 100% | Implementado; latest PR HEAD validation pending | Catch2 + CTest passed on prior Windows commits; current HEAD requires a successful runner allocation and a fresh full run |
| Audio import / playback | 40% | Em desenvolvimento | Bounded RIFF/WAVE decoder, immutable clip playback processor, transport controls and an opt-in WAV-to-WASAPI playback smoke app; hardware playback and high-quality anti-alias resampling remain to be validated |
| Waveform / editor / timeline | 0% | Não iniciado | No implementation |
| Mixer / effects / routing | 0% | Não iniciado | No implementation |
| VST3 plugins | 0% | Não iniciado | No host, scanning or plugin sandbox |
| AI / Voice Lab | 0% | Não iniciado | No inference or voice processing |
| Spatial / binaural / surround | 0% | Não iniciado | No complete implementation |
| Mastering / export | 0% | Não iniciado | No renderer or export formats |
| UI / workspace | 0% | Não iniciado | Intentionally deferred |
| Product integration | 5% | Em desenvolvimento | Audio runtime lifecycle adapter is implemented and tested; no executable application host or end-to-end workflow yet |
| Distribution | 0% | Não iniciado | Intentionally last |

## Validated Windows CI runs

- Clip playback processor, WAV playback smoke tool, EOF hand-off and Float32 interpolation regressions: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/47134110847
- Foundation baseline: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46971126332
- WASAPI backend compile, PCM tests and shared-mode integration contracts: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46974258097
- Float32 headroom, PCM32 and worker exception-handling regression tests: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46975299796
- WASAPI invalid endpoint cleanup and retry: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46975999168
- Developer WASAPI smoke tool build and tests: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46977099986
- AudioRuntimeService compile, smoke-tool build and unit tests: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/46978052180
- Latest pre-refactor PR validation of the application failure-diagnostic facade: https://github.com/TZXOmniCore/VM-SOUND/actions/runs/47195661118

The last successful run for PR #3 was run `47195661118` on commit `af4860cbf11a68754780742e2db8b1bfdb6452df`; it compiled with MSVC x64 and passed CTest. It does not validate later commits. Runs on `b6de65163d916a9c054e764957986b4a4e90da3d` have failed before runner allocation (`runner_id: 0`, no steps), so their outcome is infrastructure failure rather than a source build result. CI uses an injected fake backend for application audio-service lifecycle and a deliberately nonexistent WASAPI endpoint for the device-failure path. CI does not require or prove playback through physical hardware.

## Current implementation scope

- The EventBus is for the application control plane. It locks and allocates and must never be called from the audio callback.
- ProjectStore persists the current schema, but does not yet implement migrations, autosave, crash recovery, backup rotation or full timeline/plugin state.
- The WASAPI renderer is shared-mode and output-only. It enumerates active render endpoints, selects a default or caller-supplied endpoint, negotiates a supported shared format, primes the initial buffer with silence, and renders callback output through preallocated scratch memory.
- PCM conversion is allocation-free for Float32 and integer PCM16/24/32. Float32 preserves headroom; integer formats saturate to their representable ranges.
- The backend worker owns COM interfaces, event handles and preallocated render buffers through a single WorkerResources lifetime. Endpoint activation, format selection, stream initialization, buffer allocation and event rendering are separate operations. Stop signals the worker and joins it before the engine's immutable callback configuration can be changed.
- Asynchronous WASAPI failures are categorized as DeviceInvalidated, ResourcesInvalidated, ServiceNotRunning or Other. The first HRESULT/message is retained. AudioApplication exposes the category; recovery is an explicit control-thread stop/start sequence, not automatic hot-plug recovery.
- AudioRuntimeService is the application lifecycle adapter. It owns its injected backend and processor and controls AudioEngine start/stop/restart from the application control thread. The platform factory creates the native backend separately; factory construction does not open the device. The service does not contain media playback logic.
- A developer-only WASAPI smoke tool enumerates real endpoints and emits a low-level 440 Hz tone for three seconds. Its build and link are validated in CI; audible playback still requires running it on a Windows machine with a physical output device.
- Capture, duplex clock synchronization, device hot-plug recovery and low-latency IAudioClient3 periods are not implemented.
- WAV import decodes PCM 8/16/24/32-bit and IEEE Float32 into bounded frame-major Float32 clip storage. AudioClipPlaybackProcessor consumes an immutable clip without callback allocations or locks, supports play/pause/stop/seek and linearly interpolates when device and clip rates differ. An opt-in Windows playback smoke app connects WAV import, the processor, AudioApplication and WASAPI. Audible hardware validation, high-quality anti-alias resampling, compressed codecs, project media management, editor, mixer and GUI remain outstanding.

## Next gate

1. Validate the backend factory and exception-containment tests in Windows CI.
2. Run the WASAPI smoke utility on a development PC with a physical output endpoint and confirm audible output, start/stop behavior and negotiated sample rate.
3. Add an executable desktop entry point and a concrete processing graph on top of AudioApplication.
4. Add device invalidation/hot-plug recovery and runtime error telemetry.
5. Implement WASAPI capture separately and design duplex clock synchronization.
6. Add band-limited resampling, transport integration with the project model, and a hardware playback smoke test; then proceed to editor/mixer work.
