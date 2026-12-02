# ADR-0001: Language, build system and initial dependencies

- Status: Accepted for the foundation; JUCE integration pending license approval.
- Date: 2026-12-02

## Context

VM SOUND targets Windows first and requires a low-latency native audio engine, explicit memory/thread control, integration with Windows audio APIs, and a maintainable cross-module build.

## Decision

- Use C++20 as the minimum language standard.
- Use CMake 3.25+ for reproducible project generation.
- Use MSVC / Visual Studio 2022 as the primary Windows toolchain.
- Use nlohmann/json 3.12.0 for the versioned project document codec.
- Use Catch2 3.16.1 for tests.
- Evaluate JUCE 9.0.6 as the likely audio/UI framework, but do not make the core depend on it until the proprietary product's licensing path is confirmed.

## Rationale

C++20 provides mature compiler support in current MSVC toolchains and language facilities sufficient for the core without requiring C++23. CMake keeps IDE generation and CI consistent. JSON is suitable for the initial human-inspectable project schema, subject to a bounded file size and strict validation. Catch2 supplies an established CMake-integrated test runner.

JUCE offers substantial Windows audio, GUI, format and plugin-hosting capabilities, but framework licensing materially affects a closed-source commercial DAW. Deferring integration avoids an accidental licensing commitment and keeps the core testable independently.

## Consequences

- The foundation build does not compile a GUI application or JUCE.
- A native Windows audio backend and app host are future deliverables.
- Dependencies are pinned to explicit tags; updates require review and CI.
- License texts and notices must be collected before redistribution.
