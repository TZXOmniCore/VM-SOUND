# Project-to-Runtime Audio Graph Binding

## Input contract

`ProjectAudioGraphFactory::build()` accepts:
- A schema-validated `ProjectDocument`.
- A map of immutable, already-decoded `DecodedAudioClip` assets, keyed by the project media asset ID.

The media loader and factory are separate control-plane stages. `ProjectMediaAssetLoader` canonicalizes referenced WAV paths under the project root, verifies the resolved file remains inside that root (including after symlink resolution), decodes under configured per-file limits and a configurable 2 GiB aggregate decoded-sample-payload budget, verifies audio metadata and caches identical canonical files. The aggregate budget counts each unique canonical WAV payload once. It skips media assets that no timeline region references. All file operations and decoding run on the calling control or worker thread, never on the audio callback.

The factory itself does not resolve file paths, open files or decode PCM; it consumes the resulting immutable decoded-asset map.

## Construction sequence

1. Load the versioned project with `ProjectStore::load()`.
2. Load referenced WAV assets with `ProjectMediaAssetLoader::load(project_root, document)`. Path traversal and symlink escapes are rejected after canonical resolution.
3. Pass the project and decoded immutable assets to `ProjectAudioGraphFactory::build()`.
4. Validate the project schema and region references.
5. Reject more than 32 tracks for the current runtime graph. The project format can preserve up to 512 tracks for future engine expansion; the factory never silently truncates a session.
6. Index media asset records by ID once, then resolve only assets referenced by regions.
7. Verify decoded sample rate, channel count and duration against the project asset metadata. The current clip renderer accepts mono and stereo assets.
8. Construct one `AudioTimelineTrackProcessor` for each project track, including empty tracks.
9. Add each region using its timeline start, source start and duration in frames.
10. Restore each track's gain, pan, mute and solo controls.
11. Return the graph and stable runtime track bindings. The graph remains unprepared.

The factory constructs an asset-ID hash index once, then resolves each region in expected constant time. Region storage remains in project order; overlaps are preserved and rendered additively. The media loader also caches by canonical path, so different project asset IDs referencing the same WAV share one decoded sample allocation.

## Ownership and lifetime

- The returned `ProjectAudioGraph::processor` owns all timeline processors and region playback state.
- `RuntimeTrackBinding::timeline` is a non-owning pointer into that graph. Keep the `ProjectAudioGraph` binding collection only while its processor (or a moved owner of that same processor) remains alive.
- Decoded clip assets are shared as immutable storage. The same asset referenced multiple times within one timeline track reuses one playback/resampler instance, while each region retains a separate scratch buffer for overlap mixing.
- Track topology must not be edited while the graph is prepared or the audio callback is active.

## Starting the engine

The factory deliberately does not call `prepare()`. Pass its graph processor to `AudioRuntimeService` / `AudioApplication`. `AudioEngine::start()` initializes the backend, reads the actual negotiated device format and then prepares the graph before enabling callback processing.

After the application reports successful start, the application control layer can invoke `play()`, `pause()`, `stop()` and `seek_to_frame()` on the timeline pointers exposed by the retained track bindings. These calls are control-thread operations. Do not call them from the audio callback.

## Failure handling

The factory returns a structured error for:
- Invalid project schema or region references.
- More than 32 runtime tracks.
- Missing decoded media.
- Decoded media metadata that disagrees with the project asset record.
- Unsupported multichannel clips.
- Region construction failures or allocation exceptions.

No partially constructed graph is returned on failure. The graph is destroyed and its owned processors/assets are released.
