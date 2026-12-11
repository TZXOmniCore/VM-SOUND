# Project-to-Runtime Audio Graph Binding

## Input contract

`ProjectAudioGraphFactory::build()` accepts:
- A schema-validated `ProjectDocument`.
- A map of immutable, already-decoded `DecodedAudioClip` assets, keyed by the project media asset ID.

The media loader and factory are separate control-plane stages. `ProjectMediaAssetLoader` canonicalizes referenced supported-media paths under the project root, verifies the resolved file remains inside that root (including after symlink resolution), decodes under configured per-file limits and a configurable 2 GiB aggregate decoded-sample-payload budget, verifies audio metadata and caches identical canonical files. The aggregate budget counts each unique canonical media payload once. It skips media assets that no timeline region references. All file operations and decoding run on the calling control or worker thread, never on the audio callback.

The factory itself does not resolve file paths, open files or decode PCM; it consumes the resulting immutable decoded-asset map.

## Construction sequence

1. Load the versioned project with `ProjectStore::load()`.
2. Load referenced supported media assets with `ProjectMediaAssetLoader::load(project_root, document)`. Path traversal and symlink escapes are rejected after canonical resolution.
3. Pass the project and decoded immutable assets to `ProjectAudioGraphFactory::build()`.
4. Validate the project schema and region references.
5. Reject more than 32 tracks for the current runtime graph. The project format can preserve up to 512 tracks for future engine expansion; the factory never silently truncates a session.
6. Index media asset records by ID once, then resolve only assets referenced by regions.
7. Verify decoded sample rate, channel count and duration against the project asset metadata. The current clip renderer accepts mono and stereo assets.
8. Construct one `AudioTimelineTrackProcessor` for each project track, including empty tracks.
9. Add each region using timeline start, source start and duration, then apply its persistent gain and fade-in/fade-out envelope in project-frame units.
10. Restore each track's gain, pan, mute and solo controls.
11. Return the graph and stable runtime track bindings. The graph remains unprepared.

The factory constructs an asset-ID hash index once, then resolves each region in expected constant time. Region storage remains in project order; overlaps are preserved and rendered additively. The media loader also caches by canonical path, so different project asset IDs referencing the same canonical audio file share one decoded sample allocation.

## Ownership and lifetime

- The returned `ProjectAudioGraph::processor` owns all timeline processors and region playback state.
- `RuntimeTrackBinding::timeline` is a non-owning pointer into that graph. Keep the `ProjectAudioGraph` binding collection only while its processor (or a moved owner of that same processor) remains alive.
- Decoded clip assets are shared as immutable storage. The same asset referenced multiple times within one timeline track reuses one playback/resampler instance, while each region retains a separate scratch buffer for overlap mixing.
- Track topology must not be edited while the graph is prepared or the audio callback is active.

## Application-level project opening

`AudioApplication::create_for_project()` now composes the control-plane sequence:
1. Resolve the project file to a canonical regular-file path.
2. Deserialize the project with `ProjectStore::load()`.
3. Decode referenced supported media under the loader's per-file and aggregate budgets.
4. Build the graph and timeline bindings with `ProjectAudioGraphFactory`.
5. Transfer graph ownership to `AudioRuntimeService`, while retaining the project document, decoded-asset references and non-owning track bindings in the application object.

No device is opened and no audio callback is enabled during project deserialization, path validation, media decoding or graph construction. The graph is prepared later by `AudioEngine::start()` using the actual negotiated device format.

`create_default_for_project()` performs the same composition with the platform-selected backend. Both entry points fail with a structured result before returning an application when the project, referenced media or graph cannot be built.

## Stopped-state project replacement

`AudioApplication::replace_project()` replaces the active project only when both the application and audio engine are stopped. It resolves, deserializes, decodes and constructs the complete replacement graph before modifying the current runtime.

If project parsing, media loading or graph construction fails, the current project and processor remain active and unchanged. Once the new graph is ready, `AudioRuntimeService::replace_processor()` destroys the stopped `AudioEngine` (which no longer has a running callback), replaces the processor owner, and lets the next application start construct a new engine bound to the new graph.

This is a safe stopped-state replacement, not a seamless live swap or crossfade. Replacing a project while audio is running returns `InvalidState`; callers must stop first.

## Project track management

The application exposes project-track operations by stable ID:
- `add_track()` adds an empty or pre-populated `TrackDefinition`. Any supplied regions are validated and their referenced assets are loaded before the graph is replaced.
- `rename_track()` changes the display name without changing the track ID or region IDs.
- `remove_track()` removes the track and its regions from the project document.
- `track_name()` returns the current name or an empty optional for an unknown ID.

Track creation, rename and removal require the application and audio engine to be stopped. They use the same snapshot/validate/reload/build/swap pipeline as region editing, so invalid IDs, duplicate IDs, invalid names, unsupported runtime track counts or media failures leave the current graph untouched. Existing tracks' gain, pan, mute and solo values are captured from their live mixer channels before the rebuild. Track order follows project-document order, and runtime bindings continue to address tracks by stable ID rather than channel index.

Removing a track does not automatically delete media-asset table entries or files; unused assets remain project metadata and are not decoded unless a timeline region references them.
 

## Project media import

`AudioApplication::import_audio_asset()` registers WAV or uncompressed AIFF media in the active project while the application and audio engine are stopped:

1. Resolve the selected source to a canonical regular file and accept only `.wav`, `.aif` and `.aiff` extensions.
2. Check decoder options and source file size before copying.
3. Create `Media/Imported`, canonicalize the destination directory and reject it when it resolves outside the canonical project root.
4. Copy to a collision-resistant generated asset filename without overwriting an existing file.
5. Re-check the copied path and size, then decode the copied file through the container dispatcher. WAV and uncompressed AIFF are supported; only mono and stereo assets are accepted by the current playback graph.
6. Enforce the configured aggregate decoded-sample budget against the unique currently loaded assets plus the new clip.
7. Validate the extended project document and publish the new media-asset reference only after the copy and decode succeed.

A failed import removes the staged copy and leaves the project document unchanged. The new asset is initially unreferenced, so it does not require an audio-graph rebuild until a timeline region uses it. Adding a region then goes through the normal canonical-path loader and transactional stopped-state graph rebuild. `media_asset_count()` and `media_asset()` expose the project asset table to the application/UI layer.

Import updates the in-memory project document. Call `save_project()` to persist the asset reference; the copied audio file already resides under the project directory. WAV/RIFF and uncompressed AIFF/FORM are accepted. AIFF-C, compressed WAV codecs, RF64 and RIFX remain unsupported.

## Timeline region editing

The application exposes non-destructive region operations by stable track/region ID:
- `add_timeline_region()` adds a region that references an existing project media-asset ID.
- `update_timeline_region()` changes the region's timeline start, source start and duration while retaining its region and asset IDs.
- `set_timeline_region_processing()` changes a region's gain and linear fade-in/fade-out durations while retaining its timeline and media references.
- `remove_timeline_region()` removes the selected region.
- `track_region_count()` and `track_region()` expose the current document-level region definitions to the UI/control layer.

Timeline structure changes are accepted only while both the application and audio engine are stopped. Each operation:
1. Takes a project-document snapshot that includes the currently published track and master mixer settings.
2. Applies the edit to the snapshot and validates it with `ProjectCodec`, including global region-ID uniqueness, asset references, frame bounds, source ranges, region gain and non-overlapping fade bounds.
3. Reloads the supported media assets referenced by the edited document under the same canonical-root and resource-budget protections.
4. Builds a complete replacement graph before changing the currently active processor.
5. Replaces the stopped runtime processor and publishes the new document, decoded-asset map and stable bindings only after graph construction succeeds.

If validation, media loading or graph construction fails, the existing graph and document are retained. Adding a region can reference an existing asset that was previously unused; the media loader then loads that asset as part of the rebuilt session. New media files can be added through the stopped-state media import workflow described above.

This is a stopped-state rebuild rather than a live edit: playback must stop, the graph is reconstructed, and the next start prepares it with the device's negotiated audio format. Region fades are currently linear in amplitude and use project-sample frames; equal-power fade curves and clip automation are not implemented. Seamless live region changes and graph crossfades are not implemented.

## Project transport

After the application reports successful start, callers address timeline controls by stable project track ID:
- `play_track()` and `pause_track()` require a running audio engine.
- `stop_track()` resets that track's transport.
- `seek_track_to_frame()` validates the prepared timeline and frame range, then publishes the target atomically. The audio thread applies the seek at a process boundary; the control call does not access audio-thread cursor state.
- Position, duration and playback-state queries return an empty optional for an unknown track ID.
- `set_track_gain_db()`, `set_track_pan()`, `set_track_muted()` and `set_track_solo()` address the graph's stable `MixerChannel` binding by track ID. Gain is validated to [-90, +12] dB and pan to [-1, +1] before the channel's atomic parameter is updated.
- Gain, pan, mute and solo getters expose the currently published mixer values; unknown IDs return an empty optional.
- `track_peak_level()` and `track_rms_level()` return the runtime meters for the requested track, or an empty optional for an unknown ID. Meter reads are atomic snapshots published by the mixer.
- Master-bus controls are exposed separately through `set_master_gain_db()`, `set_master_pan()` and `set_master_muted()`; getters expose their current values and the master Peak/RMS meters.
- `ProjectAudioGraph` exposes a non-owning master `MixerChannel` binding owned by its processor. `AudioApplication` retains it only while the runtime graph remains alive.
- `save_project()` snapshots each track's current gain, pan, mute and solo values plus master gain, pan and mute into a copy of the project document, then persists that copy through `ProjectStore::save()`. The in-memory document is updated only after the disk save succeeds.

Transport position, transient playback state and live meter readings are deliberately not persisted. Region gain and linear fade durations are saved with each region definition; region edits require a stopped-state graph rebuild. Seamless live project hot-swap/crossfades remain unsupported.

Transport, region editing and lookup operations are control-plane calls and must not be made from the audio callback. Mixer parameter setters publish atomic values and do not lock or allocate in the callback. Both project replacement and timeline-structure editing require the application to be stopped.

## Failure handling

The factory returns a structured error for:
- Invalid project schema or region references.
- More than 32 runtime tracks.
- Missing decoded media.
- Decoded media metadata that disagrees with the project asset record.
- Unsupported multichannel clips.
- Region construction failures or allocation exceptions.

No partially constructed graph is returned on failure. The graph is destroyed and its owned processors/assets are released.
