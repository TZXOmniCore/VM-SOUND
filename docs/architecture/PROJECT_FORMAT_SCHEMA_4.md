# VM SOUND Project Format — Schema 4

## Purpose

Schema 4 extends schema 3 with persistent, non-destructive per-region gain and linear fade-in/fade-out envelopes. It preserves schema 3 master-bus controls, schema 2 frame-addressed regions and project-relative external media references.

## Master bus

The project root contains a `master` object with `gain_db` (-90 to +12 dB), `pan` (-1 to +1) and `muted`. These settings restore into the dedicated post-sum master mixer. Meter values remain runtime-only.

## Clip regions

Each track's `regions` array contains:

- `id`: globally unique region identifier.
- `asset_id`: media asset ID in the project asset table.
- `timeline_start_frame`: start in project-sample frames.
- `source_start_frame`: source offset in native media frames.
- `length_frames`: non-zero duration in project-sample frames.
- `gain_db`: per-region gain in dB, constrained to -90 through +12 dB.
- `fade_in_frames`: linear-amplitude fade-in duration in project-sample frames.
- `fade_out_frames`: linear-amplitude fade-out duration in project-sample frames.

Timeline and source clocks remain independent: source read position advances at the ratio of the asset's native sample rate to the project's sample rate. The audio device sample rate is mapped by the prepared resampler.

The renderer applies the region gain and envelope to prepared scratch samples before overlap summing. The source asset remains immutable. Fade durations must fit inside the region and may not overlap; their sum must be no greater than `length_frames`. A zero-length fade is disabled. Fade-in starts at zero gain at the region boundary and reaches unity over the specified duration. Fade-out reaches zero at the exclusive region end. Both currently use linear amplitude curves.

## Validation and real-time boundary

The codec rejects non-finite or out-of-range region gain, fades longer than the region, overlapping fade intervals, invalid region/source frame bounds and invalid asset references. The audio callback performs only arithmetic and reads immutable prepared region parameters; it performs no allocation, locking, decoding, file access or curve construction. Region topology and processing edits require a stopped application and rebuild the graph before publishing the replacement.

## Migration

- Schema 1: retains project, track and asset metadata, creates empty region lists, and applies neutral master and clip-processing defaults.
- Schema 2: preserves region positions, source offsets and lengths, applies neutral master settings and neutral clip-processing defaults.
- Schema 3: preserves region positions, source offsets, lengths and master settings, and applies neutral clip-processing defaults.

All migrated documents are represented in memory as schema 4. The next successful save writes schema 4. Schemas newer than the current version are rejected.
