# VM SOUND Project Format — Schema 3 (Historical)

> Schema 3 is retained as a historical reference. The current project format is [Schema 4](PROJECT_FORMAT_SCHEMA_4.md), which adds persistent per-region gain and linear fade envelopes.

## Purpose

Schema 3 preserves the non-destructive, frame-addressed clip regions introduced in schema 2 and adds persistent master-bus controls. Audio payloads remain external files referenced through project-relative media paths.

## Master bus

The project root contains a `master` object:

- `gain_db`: master output gain in dB, constrained to -90 through +12 dB.
- `pan`: master stereo balance/pan parameter, constrained to -1 through +1.
- `muted`: whether the master output is muted.

The runtime restores these values into the graph's dedicated post-sum master `MixerChannel`. Master gain, pan and mute are independent of per-track controls. Peak and RMS meters are runtime measurements and are not persisted.

## Track regions

Each track has a `regions` array. A region contains:

- `id`: globally unique region identifier.
- `asset_id`: identifier of a media asset in the project asset table.
- `timeline_start_frame`: start position in project-sample frames.
- `source_start_frame`: read offset in the referenced asset's native sample frames.
- `length_frames`: duration in project-sample frames.

Timeline coordinates always use `settings.sample_rate`. Source offsets use the native sample rate declared by the media asset. At normal playback speed, the source-frame advance for each timeline frame is the ratio `asset.source_sample_rate / settings.sample_rate`. The runtime then maps the project-frame clock to the negotiated output-device sample rate.

Regions are non-destructive references. Overlapping regions on one track are summed; uncovered timeline intervals produce silence. Multiple regions can reference the same asset without duplicating decoded sample storage in the runtime.

## Validation limits

- 512 tracks per project.
- 10,000 media asset references.
- 10,000 regions per track and 100,000 regions per project.
- Region identifiers are unique across the project.
- Track and master gain are constrained to -90 dB through +12 dB.
- Track and master pan are constrained to -1 through +1.
- Region duration must be non-zero.
- Region start plus length must remain within the supported (2^52)-frame coordinate range.
- Every region must reference an existing asset with valid native sample-rate, channel-count and duration metadata.
- The requested source range must fit inside the referenced asset.
- Media paths remain project-relative and must not contain parent-directory traversal.

The codec validates references and ranges before encoding and after decoding. The real-time processor does not resolve paths, read files, decode audio or allocate memory.

## Migration

### Schema 1 to schema 3

Schema 1 projects have no timeline-region arrays or master-mix object. Loading schema 1:

1. Preserves project identity, name, settings, tracks and media references.
2. Creates an empty region list for every track.
3. Uses unity/centre/unmuted defaults for the master bus.
4. Produces an in-memory schema 3 document.

Migration does not infer clips or invent timeline positions from media duration.

### Schema 2 to schema 3

Schema 2 projects already contain frame-addressed timeline regions but do not contain master-bus settings. Loading schema 2:

1. Preserves all schema 2 track, region and media data.
2. Uses unity/centre/unmuted defaults for the master bus.
3. Produces an in-memory schema 3 document.

The next successful project save writes schema 3. Schema 1 and schema 2 remain readable; versions newer than the current schema are rejected.

## Runtime persistence boundary

`AudioApplication::save_project()` persists each track's gain, pan, mute and solo state, the master bus gain/pan/mute settings, and the current frame-addressed timeline regions. The project document in memory is replaced only after the atomic project-file save succeeds.

The application can add, update and remove region definitions while stopped. Each structural edit validates the updated document and builds a replacement runtime graph before the active graph is swapped. Transport cursor positions, playback state and live meter readings are transient and are not saved. Seamless live region mutation and live project replacement/crossfades remain unsupported.
