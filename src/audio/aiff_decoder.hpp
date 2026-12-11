#pragma once

#include "audio/wav_decoder.hpp"

#include <filesystem>
#include <span>

namespace vmsound::audio {

// Supports uncompressed AIFF (FORM/AIFF) with signed big-endian PCM,
// 8-32 significant bits, and sample rates from 8 kHz through 384 kHz.
// AIFC compression variants are intentionally not accepted by this decoder.
[[nodiscard]] core::Result<DecodedAudioClip> decode_aiff(
    std::span<const std::byte> file_bytes,
    AudioDecodeOptions options = {});

[[nodiscard]] core::Result<DecodedAudioClip> decode_aiff_file(
    const std::filesystem::path& path,
    AudioDecodeOptions options = {});

} // namespace vmsound::audio
