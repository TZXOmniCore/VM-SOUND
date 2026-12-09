# Persistent Waveform Cache

## Location and ownership

Waveform cache files are stored below:

<project-root>/.vmsound/cache/waveforms/

The cache is disposable derived data. It is not part of the project document, does not modify imported source media and may be deleted at any time; the next waveform request rebuilds missing entries.

The cache implementation is a control/worker-thread service. It must never be invoked from the audio callback. Cache-key hashing, checksum calculation, cache reads, entry parsing, serialization, chunked writes and size-pruning loops accept cooperative cancellation tokens.

## Identity and invalidation

A cache key is SHA-256 over a domain/version tag, asset ID, decoded sample rate, channel count, frame count, waveform build options and every decoded Float32 sample encoded in a canonical little-endian representation.

The cache therefore invalidates by content identity rather than filesystem timestamp. Replacing or editing a source file and reopening/reloading the project produces a different key when its decoded PCM changes, even when file size or modification time is preserved. Identical PCM under a different project asset ID intentionally gets a distinct entry.

The key also includes the analysis bucket width, maximum level count and peak-value budget. Changing any of those options creates a separate entry.

## File format and integrity

Each cache file contains:
- Eight-byte format magic and a 32-bit format version.
- The 256-bit content/options identity digest.
- Source sample rate, channels and frame count.
- The analysis options used to build the pyramid.
- Per-level frames-per-peak and peak count.
- Interleaved per-channel Float32 minimum/maximum peak pairs, serialized as little-endian IEEE-754 bit patterns.
- A SHA-256 checksum covering the complete preceding file content.

Loading validates the checksum, identity, format version, source metadata, options, level progression, peak counts, memory bounds and finite/minimum-maximum peak values. A checksum mismatch, symlink or malformed cache artifact is rejected and removed where safe. The source file itself is never altered.

## Resource limits

Defaults:
- Maximum individual cache file: 256 MiB.
- Maximum aggregate waveform cache directory: 1 GiB.
- Cache entries above the per-file or aggregate budget are not persisted.
- When the directory exceeds its aggregate budget, the oldest .vmwf entries are pruned while retaining the entry just written.

Limits are configurable through WaveformCacheLimits. The cache reader checks file size before allocating its input buffer and validates peak counts before allocating level vectors.

## Atomic publication

A write is serialized to a unique temporary file in the cache directory, flushed and closed, then published by a same-directory filesystem rename. Cancellation is checked while preparing and writing the file and immediately before publication; cancellation before rename removes the temporary file and does not publish a partial entry. A failed write or rename also removes its temporary file where possible. This prevents readers from observing a partially written final cache filename. The current C++ stream path does not claim power-loss durability equivalent to an explicit operating-system fsync/FlushFileBuffers transaction.

## Worker integration

WaveformAnalysisService first attempts a cache load. A hit completes the job with cache_hit=true and skips PCM peak analysis. On a miss, it builds the pyramid and then attempts to save it. Cache I/O failure is reported separately as cache_warning; a valid waveform remains a successful analysis result even when the cache cannot be read or written.

AudioApplication uses the active project's root directory and stable asset ID. Replacing the project or successfully rebuilding its runtime graph cancels and joins the previous analysis service, preventing stale in-flight results from crossing media-session boundaries.

## Current boundary

The cache uses a single format version (1); future incompatible formats must bump the version. It does not yet include an explicit user-facing cache-clear action, cross-process cache locking, a persistent asset database or file-watcher integration. Stale entries created by changed content/options are reclaimed by the aggregate-size pruning policy.
