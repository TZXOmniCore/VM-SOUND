#pragma once

#include "core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace vmsound::audio {

// Decoded clips are frame-major/interleaved Float32 and immutable by convention
// once handed to a playback processor. Decode/load these on a control or worker
// thread, never from the audio callback.
struct DecodedAudioClip final {
    std::uint32_t sample_rate{0};
    std::uint32_t channel_count{0};
    std::size_t frame_count{0};
    std::vector<float> interleaved_samples;

    [[nodiscard]] bool is_valid() const noexcept;
};

struct AudioDecodeOptions final {
    // Resource limits protect project import from malformed or unexpectedly
    // large files. Decoding itself is not real-time safe.
    std::size_t max_file_bytes{512U * 1024U * 1024U};
    std::size_t max_decoded_bytes{512U * 1024U * 1024U};
    std::uint32_t max_channels{64U};
};

// Kept as a source-compatible name for existing WAV-specific callers.
using WavDecodeOptions = AudioDecodeOptions;

// Supports little-endian RIFF/WAVE PCM 8/16/24/32-bit and IEEE Float32,
// including WAVE_FORMAT_EXTENSIBLE with a matching PCM/Float subtype.
// Compressed codecs, RIFX and RF64 are intentionally unsupported.
[[nodiscard]] core::Result<DecodedAudioClip> decode_wav(
    std::span<const std::byte> file_bytes,
    AudioDecodeOptions options = {});

[[nodiscard]] core::Result<DecodedAudioClip> decode_wav_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options = {});

} // namespace vmsound::audio
