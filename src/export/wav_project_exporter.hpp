#pragma once

#include "core/result.hpp"
#include "projects/decoded_audio_assets.hpp"
#include "projects/project_document.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>

namespace vmsound::exporting {

enum class WavSampleFormat {
    Pcm16,
    Pcm24,
    Pcm32,
    Float32
};

struct WavExportOptions final {
    WavSampleFormat sample_format{WavSampleFormat::Pcm24};
    std::uint32_t block_size{2048U};
};

struct WavExportProgress final {
    std::uint64_t rendered_frames{0U};
    std::uint64_t total_frames{0U};
    double fraction{0.0};
};

struct WavExportResult final {
    std::filesystem::path output_file;
    std::uint32_t sample_rate{0U};
    std::uint64_t frame_count{0U};
    WavSampleFormat sample_format{WavSampleFormat::Pcm24};
    std::uint64_t data_bytes{0U};
};

// Returns false from the callback to cancel the export. It is invoked only on
// the caller's control thread, between fully rendered audio blocks.
using WavExportProgressCallback = std::function<bool(const WavExportProgress&)>;

// Renders the project graph offline without opening WASAPI or starting an
// AudioEngine. Output is stereo RIFF/WAVE PCM or IEEE Float32. The destination
// is published only after the header, audio data and file flush all succeed;
// cancellation and failures remove the temporary file.
class WavProjectExporter final {
public:
    [[nodiscard]] static core::Result<WavExportResult> export_project(
        const std::filesystem::path& destination,
        const projects::ProjectDocument& document,
        const projects::DecodedAudioAssetMap& decoded_assets,
        WavExportOptions options = {},
        std::stop_token stop_token = {},
        WavExportProgressCallback progress = {});
};

} // namespace vmsound::exporting
