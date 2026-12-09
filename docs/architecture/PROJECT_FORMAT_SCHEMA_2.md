# VM SOUND Project Format — Schema 2 (Historical)

> Schema 2 is retained as a historical reference. Schema 3 later added persistent master-bus settings. The current project format is [Schema 4](PROJECT_FORMAT_SCHEMA_4.md), which also adds persistent per-region gain and linear fade envelopes.

## Purpose

Schema 2 adds non-destructive, frame-addressed clip regions to tracks while preserving all schema 1 project data. Audio payloads are not embedded in the project JSON; projects reference media assets by project-relative paths.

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
- Track gain is constrained to the runtime mixer's supported range of −90 dB to +12 dB; pan is constrained to −1 through +1.
- Region duration must be non-zero.
- Region start plus length must remain within the supported (2^{52})-frame coordinate range.
- Every region must reference an existing asset with valid native sample-rate, channel-count and duration metadata.
- The requested source range must fit inside the referenced asset.
- Media paths remain project-relative and must not contain parent-directory traversal.

The codec validates references and ranges before encoding and after decoding. The real-time processor does not resolve paths, read files, decode audio or allocate memory.

## Schema 1 migration

Schema 1 projects contain tracks and media assets but no region arrays. Loading schema 1:

1. Preserves project identity, name, settings, track definitions and asset references.
2. Adds an empty region list to each existing track.
3. Sets the in-memory schema version to 2.
4. Saves in schema 2 on the next project save.

Migration does not invent clips or infer timeline positions from asset duration. Existing schema 1 files remain readable; unsupported versions other than 1 and 2 are rejected.
