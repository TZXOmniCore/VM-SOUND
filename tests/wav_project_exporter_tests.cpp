#include "export/wav_project_exporter.hpp"

#include "audio/wav_decoder.hpp"
#include "projects/decoded_audio_assets.hpp"
#include "support/temporary_directory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <stop_token>
#include <utility>
#include <vector>

namespace {

struct ExportFixture final {
    vmsound::projects::ProjectDocument document;
    vmsound::projects::DecodedAudioAssetMap assets;
};

[[nodiscard]] ExportFixture make_export_fixture(std::uint64_t frame_count = 64U) {
    using namespace vmsound;

    ExportFixture fixture;
    fixture.document.id = "offline-export-project";
    fixture.document.name = "Offline Export Test";
    fixture.document.settings.sample_rate = 48000U;
    fixture.document.settings.tempo_bpm = 120.0;

    projects::TrackDefinition track;
    track.id = "track-main";
    track.name = "Main";
    track.regions.push_back({
        "region-main",
        "asset-main",
        0U,
        0U,
        frame_count,
        0.0F,
        0U,
        0U
    });
    fixture.document.tracks.push_back(std::move(track));

    audio::DecodedAudioClip clip;
    clip.sample_rate = 48000U;
    clip.channel_count = 2U;
    clip.frame_count = static_cast<std::size_t>(frame_count);
    clip.interleaved_samples.resize(clip.frame_count * 2U);
    for (std::size_t frame = 0U; frame < clip.frame_count; ++frame) {
        const float sample = static_cast<float>(
            std::sin(static_cast<double>(frame) * 0.19) * 0.5);
        clip.interleaved_samples[frame * 2U] = sample;
        clip.interleaved_samples[frame * 2U + 1U] = -sample;
    }

    fixture.document.assets.push_back({
        "asset-main",
        "Media/clip.wav",
        clip.sample_rate,
        clip.channel_count,
        static_cast<double>(clip.frame_count) /
            static_cast<double>(clip.sample_rate)
    });
    fixture.assets.emplace(
        "asset-main",
        std::make_shared<const audio::DecodedAudioClip>(std::move(clip)));
    return fixture;
}

} // namespace

TEST_CASE("Offline WAV exporter renders a project without opening an audio device") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-export");
    const auto output = directory.path() / "render.wav";
    const auto fixture = make_export_fixture();

    exporting::WavExportOptions options;
    options.sample_format = exporting::WavSampleFormat::Pcm24;
    options.block_size = 16U;

    const auto exported = exporting::WavProjectExporter::export_project(
        output, fixture.document, fixture.assets, options);

    REQUIRE(exported);
    REQUIRE(exported.value().output_file == output);
    REQUIRE(exported.value().sample_rate == 48000U);
    REQUIRE(exported.value().frame_count == 64U);
    REQUIRE(exported.value().data_bytes == 64U * 2U * 3U);
    REQUIRE(std::filesystem::exists(output));

    const auto decoded = audio::decode_wav_file(output);
    REQUIRE(decoded);
    REQUIRE(decoded.value().sample_rate == 48000U);
    REQUIRE(decoded.value().channel_count == 2U);
    REQUIRE(decoded.value().frame_count == 64U);
    for (const auto sample : decoded.value().interleaved_samples) {
        REQUIRE(std::isfinite(sample));
    }
}

TEST_CASE("Offline WAV exporter supports each standard PCM and Float32 encoding") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-formats");
    const auto fixture = make_export_fixture(32U);
    const std::array formats{
        exporting::WavSampleFormat::Pcm16,
        exporting::WavSampleFormat::Pcm24,
        exporting::WavSampleFormat::Pcm32,
        exporting::WavSampleFormat::Float32
    };

    for (std::size_t index = 0U; index < formats.size(); ++index) {
        const auto output = directory.path() /
            ("format-" + std::to_string(index) + ".wav");
        exporting::WavExportOptions options;
        options.sample_format = formats[index];
        options.block_size = 16U;

        const auto exported = exporting::WavProjectExporter::export_project(
            output, fixture.document, fixture.assets, options);
        REQUIRE(exported);
        REQUIRE(exported.value().frame_count == 32U);

        const auto decoded = audio::decode_wav_file(output);
        REQUIRE(decoded);
        REQUIRE(decoded.value().frame_count == 32U);
        REQUIRE(decoded.value().channel_count == 2U);
    }
}

TEST_CASE("Offline WAV exporter reports monotonic progress and completion") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-progress");
    const auto output = directory.path() / "progress.wav";
    const auto fixture = make_export_fixture(64U);
    std::vector<exporting::WavExportProgress> updates;

    exporting::WavExportOptions options;
    options.sample_format = exporting::WavSampleFormat::Pcm16;
    options.block_size = 16U;

    const auto exported = exporting::WavProjectExporter::export_project(
        output,
        fixture.document,
        fixture.assets,
        options,
        {},
        [&updates](const exporting::WavExportProgress& progress) {
            updates.push_back(progress);
            return true;
        });

    REQUIRE(exported);
    REQUIRE(updates.size() == 5U);
    REQUIRE(updates.front().rendered_frames == 0U);
    REQUIRE(updates.front().fraction == 0.0);
    REQUIRE(updates.back().rendered_frames == 64U);
    REQUIRE(updates.back().total_frames == 64U);
    REQUIRE(updates.back().fraction == 1.0);
    for (std::size_t index = 1U; index < updates.size(); ++index) {
        REQUIRE(updates[index].rendered_frames >= updates[index - 1U].rendered_frames);
        REQUIRE(updates[index].fraction >= updates[index - 1U].fraction);
    }
}

TEST_CASE("Offline WAV exporter cancellation does not publish a partial file") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-cancel");
    const auto output = directory.path() / "cancelled.wav";
    const auto fixture = make_export_fixture(128U);

    exporting::WavExportOptions options;
    options.sample_format = exporting::WavSampleFormat::Pcm24;
    options.block_size = 16U;

    const auto exported = exporting::WavProjectExporter::export_project(
        output,
        fixture.document,
        fixture.assets,
        options,
        {},
        [](const exporting::WavExportProgress& progress) {
            return progress.rendered_frames == 0U;
        });

    REQUIRE_FALSE(exported);
    REQUIRE_FALSE(std::filesystem::exists(output));
    for (const auto& entry : std::filesystem::directory_iterator(directory.path())) {
        REQUIRE(entry.path().filename().string().find(".vmsound-tmp-") == std::string::npos);
    }
}

TEST_CASE("Offline WAV exporter honours a pre-requested stop token") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-stop-token");
    const auto output = directory.path() / "stopped.wav";
    const auto fixture = make_export_fixture();
    std::stop_source stop_source;
    stop_source.request_stop();

    const auto exported = exporting::WavProjectExporter::export_project(
        output, fixture.document, fixture.assets, {}, stop_source.get_token());

    REQUIRE_FALSE(exported);
    REQUIRE_FALSE(std::filesystem::exists(output));
}

TEST_CASE("Offline WAV exporter refuses empty timelines and invalid render settings") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-invalid");
    auto fixture = make_export_fixture();
    fixture.document.tracks.front().regions.clear();

    const auto empty = exporting::WavProjectExporter::export_project(
        directory.path() / "empty.wav",
        fixture.document,
        fixture.assets);
    REQUIRE_FALSE(empty);
    REQUIRE_FALSE(std::filesystem::exists(directory.path() / "empty.wav"));

    const auto valid_fixture = make_export_fixture();
    exporting::WavExportOptions invalid_options;
    invalid_options.block_size = 8U;
    const auto invalid = exporting::WavProjectExporter::export_project(
        directory.path() / "invalid.wav",
        valid_fixture.document,
        valid_fixture.assets,
        invalid_options);
    REQUIRE_FALSE(invalid);
    REQUIRE_FALSE(std::filesystem::exists(directory.path() / "invalid.wav"));
}

TEST_CASE("Offline WAV exporter atomically replaces an existing destination") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-replace");
    const auto output = directory.path() / "replace.wav";
    {
        std::ofstream old_file(output, std::ios::binary);
        REQUIRE(old_file.good());
        old_file << "not a wav";
    }
    const auto fixture = make_export_fixture(48U);
    exporting::WavExportOptions options;
    options.block_size = 16U;

    const auto exported = exporting::WavProjectExporter::export_project(
        output, fixture.document, fixture.assets, options);
    REQUIRE(exported);

    const auto decoded = audio::decode_wav_file(output);
    REQUIRE(decoded);
    REQUIRE(decoded.value().frame_count == 48U);
}

TEST_CASE("Offline WAV exporter cancellation preserves an existing destination") {
    using namespace vmsound;

    const test::TemporaryDirectory directory("vmsound-wav-preserve");
    const auto output = directory.path() / "existing.wav";
    {
        std::ofstream old_file(output, std::ios::binary);
        REQUIRE(old_file.good());
        old_file << "preserve-this-file";
    }

    const auto fixture = make_export_fixture(64U);
    exporting::WavExportOptions options;
    options.block_size = 16U;
    const auto exported = exporting::WavProjectExporter::export_project(
        output,
        fixture.document,
        fixture.assets,
        options,
        {},
        [](const exporting::WavExportProgress&) { return false; });

    REQUIRE_FALSE(exported);
    std::ifstream preserved(output, std::ios::binary);
    REQUIRE(preserved.good());
    const std::string contents(
        (std::istreambuf_iterator<char>(preserved)),
        std::istreambuf_iterator<char>());
    REQUIRE(contents == "preserve-this-file");

    for (const auto& entry : std::filesystem::directory_iterator(directory.path())) {
        REQUIRE(entry.path() == output);
    }
}
