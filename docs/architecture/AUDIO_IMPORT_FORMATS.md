# Audio Import Format Support and Decoder Decisions

## Current decoder matrix

| Container | Decoder path | Accepted encoding | Current boundaries |
|---|---|---|---|
| WAV / RIFF | `decode_wav_file()` | PCM 8/16/24/32-bit, IEEE Float32, matching WAVE_FORMAT_EXTENSIBLE PCM/Float | Little-endian RIFF only; RF64, RIFX and compressed WAV codecs are rejected |
| AIFF / FORM | `decode_aiff_file()` | Signed big-endian PCM, 8-32 significant bits, including non-byte-aligned precision in a left-justified byte container | Plain AIFF only; AIFC, compressed types and non-zero SSND block-size layouts are rejected |

The generic dispatcher `decode_audio_file()` recognizes `.wav`, `.aif` and `.aiff`, then validates the actual container signature. The extension is only a dispatch hint and is not trusted as proof of file format.

Both decoders output interleaved Float32 samples into the shared `DecodedAudioClip` contract. They enforce file-size, decoded-byte and channel-count limits. Project media loading additionally enforces a configurable aggregate decoded-sample budget and verifies decoded rate/channel/duration metadata against the project asset record. Import and decoding run on control/worker threads, never on the real-time audio callback. The current project graph accepts mono and stereo media; decoder-side channel limits are broader to keep container parsing separate from the graph's channel policy.

### AIFF implementation boundary

The AIFF parser handles the `FORM`, `COMM` and `SSND` chunks, including even-byte chunk padding, the SSND offset field and the 80-bit extended sample-rate field. It converts signed big-endian samples into normalized Float32 while respecting valid precision and left-justified padding bits. The decoder does not depend on a third-party library.

AIFF-C is a distinct form with an explicit compression type. It is rejected rather than guessed or decoded as ordinary AIFF PCM. The parser also rejects blocked SSND layouts, invalid sample rates, duplicate COMM/SSND chunks, truncated chunk payloads, impossible offsets, zero frame counts and resource-limit violations.

## FLAC and MP3 dependency assessment

FLAC and MP3 are not yet supported by the VM SOUND import pipeline. No codec dependency has been added for either format in this change.

| Candidate | Format | License / packaging facts | Engineering implications |
|---|---|---|---|
| `dr_flac` from `mackron/dr_libs` | FLAC | The upstream project describes its decoder headers as single-file and public-domain; the repository license offers Unlicense or MIT No Attribution terms | Small integration surface and permissive redistribution, but upstream header code must be pinned to an immutable commit and independently reviewed/fuzzed |
| `dr_mp3` from `mackron/dr_libs` | MP3 | Same Unlicense / MIT No Attribution choice; the implementation is based on minimp3 | Avoids a separately distributed LGPL decoder, but still needs malformed-frame, VBR/Xing, metadata and allocation-boundary testing |
| `libFLAC` 1.5.0 | FLAC | The upstream `libFLAC` and `libFLAC++` libraries use Xiph.org's BSD-like license; the wider source tree also contains command-line tools and helper components under different licenses | Mature reference decoder and a clearly documented library license; build and package only the required library components, not the GPL command-line tools |
| `libmpg123` 1.33.7 | MP3 | The official project site lists 1.33.7 dated 2026-08-02 and identifies the project as LGPL 2.1 | Windows support exists, but proprietary distribution needs an explicit LGPL linking and replacement strategy plus license/notice handling |

### Current decision

Keep the native WAV and AIFF decoders independent of external codecs. For the next compressed-format implementation, evaluate the pinned `dr_flac` and `dr_mp3` headers first because their available license choices are more straightforward for a closed-source product than embedding an LGPL decoder. This is a candidate, not an approval to vendor or ship the code.

Before adopting either header:
1. Pin an immutable upstream commit; never fetch an unpinned `master` at configure time.
2. Record the exact upstream revision, selected license text and required notices in the dependency ledger.
3. Review the selected source version, recent security advisories/issues and memory/length arithmetic.
4. Add bounded memory-input decoding, strict decoded-sample limits, metadata validation and cancellation on a worker thread.
5. Add malformed-file and valid-file corpora, fuzz targets where the toolchain permits, and Windows/MSVC tests.
6. Verify MP3 VBR duration/frame-count handling and FLAC STREAMINFO metadata before accepting an asset into a project.

The existing per-file and aggregate resource budgets must apply to compressed formats too. A compressed file's small on-disk size must never be treated as a bound on its decoded PCM size.

## Upstream references

- [AIFF / AIFF-C format description (McGill MMSP)](https://www-mmsp.ece.mcgill.ca/MMSP/Documents/AudioFormats/AIFF/AIFF.html)
- [dr_libs project and decoder list](https://github.com/mackron/dr_libs)
- [dr_libs license choices](https://github.com/mackron/dr_libs/blob/master/LICENSE)
- [FLAC 1.5.0 release notes](https://github.com/xiph/flac/releases/tag/1.5.0)
- [libFLAC component and license description](https://github.com/xiph/flac)
- [mpg123 project and license](https://www.mpg123.de/)
