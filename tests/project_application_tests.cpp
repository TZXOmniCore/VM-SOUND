#include "app/audio_application.hpp"
#include "projects/project_store.hpp"
#include "support/temporary_directory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <limits>
#include <string>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#else
#include <stdlib.h>
#include <unistd.h>
#endif

namespace {

class TestAudioBackend final : public vmsound::audio::IAudioDeviceBackend {
public:
    [[nodiscard]] vmsound::core::Result<void> initialize(
        const vmsound::audio::AudioDeviceConfig&,
        vmsound::audio::AudioCallback callback,
        void* user_data) override {
        callback_ = callback;
        user_data_ = user_data;
        runtime_failed_ = false;
        runtime_failure_kind_ = vmsound::audio::AudioBackendFailureKind::None;
        return vmsound::core::Result<void>::success();
    }

    [[nodiscard]] vmsound::core::Result<void> start() override {
        running_ = true;
        return vmsound::core::Result<void>::success();
    }

    [[nodiscard]] vmsound::core::Result<void> stop() override {
        running_ = false;
        if (runtime_failed_) {
            return vmsound::core::Result<void>::failure(
                vmsound::core::ErrorCode::Backend,
                "simulated asynchronous backend failure");
        }
        return vmsound::core::Result<void>::success();
    }

    void shutdown() noexcept override {
        running_ = false;
    }

    [[nodiscard]] bool has_runtime_error() const noexcept override {
        return runtime_failed_;
    }

    [[nodiscard]] vmsound::audio::AudioBackendFailureKind
    runtime_failure_kind() const noexcept override {
        return runtime_failure_kind_;
    }

    void simulate_runtime_failure() noexcept {
        runtime_failed_ = true;
        runtime_failure_kind_ = vmsound::audio::AudioBackendFailureKind::Other;
    }

    void render(const vmsound::audio::AudioCallbackData& data) noexcept {
        if (running_ && callback_ != nullptr) callback_(user_data_, data);
    }

private:
    vmsound::audio::AudioCallback callback_{nullptr};
    void* user_data_{nullptr};
    bool running_{false};
    bool runtime_failed_{false};
    vmsound::audio::AudioBackendFailureKind runtime_failure_kind_{
        vmsound::audio::AudioBackendFailureKind::None};
};

void append_tag(std::vector<std::uint8_t>& bytes, const char* tag) {
    for (std::size_t index = 0U; index < 4U; ++index) {
        bytes.push_back(static_cast<std::uint8_t>(tag[index]));
    }
}

void append_u16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

void append_u32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

void append_chunk(
    std::vector<std::uint8_t>& destination,
    const char* tag,
    const std::vector<std::uint8_t>& payload) {
    append_tag(destination, tag);
    append_u32(destination, static_cast<std::uint32_t>(payload.size()));
    destination.insert(destination.end(), payload.begin(), payload.end());
    if ((payload.size() & 1U) != 0U) destination.push_back(0U);
}

[[nodiscard]] std::vector<std::uint8_t> make_pcm16_mono_wav(
    const std::array<std::int16_t, 4U>& samples) {
    constexpr std::uint32_t sample_rate = 48000U;
    std::vector<std::uint8_t> format;
    append_u16(format, 1U); // PCM
    append_u16(format, 1U); // Mono
    append_u32(format, sample_rate);
    append_u32(format, sample_rate * 2U);
    append_u16(format, 2U);
    append_u16(format, 16U);

    std::vector<std::uint8_t> pcm;
    for (const auto sample : samples) {
        append_u16(pcm, static_cast<std::uint16_t>(sample));
    }

    std::vector<std::uint8_t> body;
    append_tag(body, "WAVE");
    append_chunk(body, "fmt ", format);
    append_chunk(body, "data", pcm);

    std::vector<std::uint8_t> file;
    append_tag(file, "RIFF");
    append_u32(file, static_cast<std::uint32_t>(body.size()));
    file.insert(file.end(), body.begin(), body.end());
    return file;
}


void append_be_u16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

void append_be_u32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

void append_aiff_chunk(
    std::vector<std::uint8_t>& destination,
    const char* tag,
    const std::vector<std::uint8_t>& payload) {
    append_tag(destination, tag);
    append_be_u32(destination, static_cast<std::uint32_t>(payload.size()));
    destination.insert(destination.end(), payload.begin(), payload.end());
    if ((payload.size() & 1U) != 0U) destination.push_back(0U);
}

[[nodiscard]] std::vector<std::uint8_t> make_pcm16_mono_aiff(
    const std::array<std::int16_t, 4U>& samples) {
    std::vector<std::uint8_t> common;
    append_be_u16(common, 1U);
    append_be_u32(common, static_cast<std::uint32_t>(samples.size()));
    append_be_u16(common, 16U);
    append_be_u16(common, 0x400EU);
    constexpr std::uint64_t sample_rate_mantissa = 0xBB80000000000000ULL;
    for (std::uint32_t index = 0U; index < 8U; ++index) {
        const auto shift = (7U - index) * 8U;
        common.push_back(static_cast<std::uint8_t>(
            (sample_rate_mantissa >> shift) & 0xFFU));
    }

    std::vector<std::uint8_t> sound;
    append_be_u32(sound, 0U); // SSND offset
    append_be_u32(sound, 0U); // Unblocked PCM
    for (const auto sample : samples) {
        append_be_u16(sound, static_cast<std::uint16_t>(sample));
    }

    std::vector<std::uint8_t> form;
    append_tag(form, "AIFF");
    append_aiff_chunk(form, "COMM", common);
    append_aiff_chunk(form, "SSND", sound);

    std::vector<std::uint8_t> file;
    append_tag(file, "FORM");
    append_be_u32(file, static_cast<std::uint32_t>(form.size()));
    file.insert(file.end(), form.begin(), form.end());
    return file;
}

struct TemporaryProject final {
    TemporaryProject()
        : directory("vmsound-app-session"),
          root(directory.path()) {
        std::filesystem::create_directories(root / "Media");
    }

    [[nodiscard]] std::filesystem::path create_project_file() const {
        const auto wav = make_pcm16_mono_wav({16384, -16384, 8192, -8192});
        {
            std::ofstream stream(root / "Media" / "tone.wav", std::ios::binary);
            stream.write(
                reinterpret_cast<const char*>(wav.data()),
                static_cast<std::streamsize>(wav.size()));
            if (!stream) throw std::runtime_error("Unable to write test WAV asset.");
        }

        vmsound::projects::ProjectDocument document;
        document.id = "session-project";
        document.name = "Application Session";
        document.settings.sample_rate = 48000U;
        document.settings.tempo_bpm = 120.0;
        document.tracks.push_back({
            "track-main", "Main", 0.0F, 0.0F, false, false,
            {{"region-main", "asset-main", 0U, 0U, 4U}}
        });
        document.assets.push_back({
            "asset-main", "Media/tone.wav", 48000U, 1U, 4.0 / 48000.0
        });

        const auto project_file = root / "Session.vmsproj";
        const auto saved = vmsound::projects::ProjectStore::save(project_file, document);
        if (!saved) throw std::runtime_error(saved.error().message);
        return project_file;
    }

    vmsound::test::TemporaryDirectory directory;
    std::filesystem::path root;
};

} // namespace

TEST_CASE("AudioApplication reconciles a failed audio runtime before restarting") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();

    auto backend = std::make_unique<TestAudioBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});

    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->state() == vmsound::core::ApplicationState::Running);
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Running);

    // Simulate an asynchronous WASAPI failure. The engine reports Failed but
    // the core Application still owns the active service lifecycle.
    backend_view->simulate_runtime_failure();
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Failed);
    REQUIRE(application->state() == vmsound::core::ApplicationState::Running);

    // A manual stop must reconcile both lifecycle layers even when WASAPI
    // reports a runtime error while completing shutdown.
    const auto stopped_after_failure = application->stop();
    REQUIRE_FALSE(stopped_after_failure);
    REQUIRE(application->state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Stopped);

    // Starting after a recoverable stop diagnostic must create a fresh engine.
    REQUIRE(application->start());
    REQUIRE(application->state() == vmsound::core::ApplicationState::Running);
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Running);

    REQUIRE(application->stop());
    REQUIRE(application->state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Stopped);
}

TEST_CASE("AudioApplication opens a project and routes timeline transport to the audio graph") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();

    auto backend = std::make_unique<TestAudioBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});

    REQUIRE(opened);
    auto application = std::move(opened).value();
    REQUIRE(application->has_project());
    REQUIRE(application->project_file() == std::filesystem::canonical(project_file));
    REQUIRE(application->project_track_count() == 1U);
    REQUIRE(application->track_duration_frames("track-main") == 4U);
    REQUIRE_FALSE(application->track_position_frames("missing-track").has_value());

    const auto initial_gain = application->track_gain_db("track-main");
    REQUIRE(initial_gain.has_value());
    REQUIRE(std::fabs(*initial_gain) < 1.0e-4F);
    REQUIRE(application->set_track_gain_db("track-main", -6.0F));
    REQUIRE(std::fabs(*application->track_gain_db("track-main") + 6.0F) < 1.0e-3F);
    const auto invalid_gain = application->set_track_gain_db("track-main", 13.0F);
    REQUIRE_FALSE(invalid_gain);
    REQUIRE(invalid_gain.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(application->set_track_gain_db("track-main", 0.0F));

    REQUIRE(application->set_track_pan("track-main", -0.25F));
    REQUIRE(std::fabs(*application->track_pan("track-main") + 0.25F) < 1.0e-6F);
    REQUIRE_FALSE(application->set_track_pan(
        "track-main", std::numeric_limits<float>::infinity()));
    REQUIRE(application->set_track_pan("track-main", 0.0F));

    REQUIRE(application->set_track_muted("track-main", true));
    REQUIRE(application->track_muted("track-main") == true);
    REQUIRE(application->set_track_muted("track-main", false));
    REQUIRE(application->set_track_solo("track-main", true));
    REQUIRE(application->track_solo("track-main") == true);
    REQUIRE(application->set_track_solo("track-main", false));
    REQUIRE_FALSE(application->set_track_solo("missing-track", true));

    REQUIRE(application->master_gain_db().has_value());
    REQUIRE(std::fabs(*application->master_gain_db()) < 1.0e-4F);
    REQUIRE(std::fabs(*application->master_pan()) < 1.0e-6F);
    REQUIRE(application->master_muted() == false);
    REQUIRE(application->set_master_gain_db(-2.5F));
    REQUIRE(std::fabs(*application->master_gain_db() + 2.5F) < 1.0e-3F);
    const auto invalid_master_gain = application->set_master_gain_db(12.5F);
    REQUIRE_FALSE(invalid_master_gain);
    REQUIRE(invalid_master_gain.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(application->set_master_pan(-0.2F));
    REQUIRE(std::fabs(*application->master_pan() + 0.2F) < 1.0e-6F);
    REQUIRE_FALSE(application->set_master_pan(
        std::numeric_limits<float>::quiet_NaN()));
    REQUIRE(application->set_master_muted(false));
    // Restore unity/centre settings before the transport audio assertions.
    REQUIRE(application->set_master_gain_db(0.0F));
    REQUIRE(application->set_master_pan(0.0F));

    const auto play_before_start = application->play_track("track-main");
    REQUIRE_FALSE(play_before_start);
    REQUIRE(play_before_start.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE_FALSE(application->play_track("missing-track"));

    REQUIRE(application->start());
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Running);
    REQUIRE(application->seek_track_to_frame("track-main", 1U));
    REQUIRE(application->track_position_frames("track-main") == 1U);
    REQUIRE(application->play_track("track-main"));
    REQUIRE(application->track_playback_state("track-main") ==
            vmsound::audio::TimelinePlaybackState::Playing);

    std::array<float, 2U> left{};
    std::array<float, 2U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    backend_view->render({nullptr, outputs.data(), 0U, 2U, 2U});
    INFO("Rendered timeline samples: left=" << left[0] << "," << left[1]
         << " right=" << right[0] << "," << right[1]);

    // The mono timeline source uses the mixer's constant-power centre pan.
    constexpr float centre_pan_gain = 0.7071067811865475F;
    REQUIRE(std::fabs(left[0] + 0.5F * centre_pan_gain) < 1.0e-5F);
    REQUIRE(std::fabs(right[0] + 0.5F * centre_pan_gain) < 1.0e-5F);
    REQUIRE(std::fabs(left[1] - 0.25F * centre_pan_gain) < 1.0e-5F);
    REQUIRE(std::fabs(right[1] - 0.25F * centre_pan_gain) < 1.0e-5F);
    REQUIRE(application->track_position_frames("track-main") == 3U);
    REQUIRE(application->master_peak_level().has_value());
    REQUIRE(*application->master_peak_level() > 0.0F);
    REQUIRE(application->master_rms_level().has_value());
    REQUIRE(*application->master_rms_level() > 0.0F);
    REQUIRE(application->track_peak_level("track-main").has_value());
    REQUIRE(*application->track_peak_level("track-main") > 0.0F);
    REQUIRE(application->track_rms_level("track-main").has_value());
    REQUIRE(*application->track_rms_level("track-main") > 0.0F);
    REQUIRE_FALSE(application->track_peak_level("missing-track").has_value());

    REQUIRE(application->pause_track("track-main"));
    REQUIRE(application->track_playback_state("track-main") ==
            vmsound::audio::TimelinePlaybackState::Paused);

    left.fill(1.0F);
    right.fill(1.0F);
    backend_view->render({nullptr, outputs.data(), 0U, 2U, 2U});
    REQUIRE(left[0] == 0.0F);
    REQUIRE(right[0] == 0.0F);

    REQUIRE(application->stop_track("track-main"));
    REQUIRE(application->track_position_frames("track-main") == 0U);

    REQUIRE(application->set_track_gain_db("track-main", -4.5F));
    REQUIRE(application->set_track_pan("track-main", 0.25F));
    REQUIRE(application->set_track_muted("track-main", true));
    REQUIRE(application->set_track_solo("track-main", true));
    REQUIRE(application->set_master_gain_db(-3.25F));
    REQUIRE(application->set_master_pan(0.3F));
    REQUIRE(application->set_master_muted(true));
    REQUIRE(application->save_project());

    const auto saved_document = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(saved_document);
    REQUIRE(std::fabs(saved_document.value().tracks.front().gain_db + 4.5F) < 1.0e-3F);
    REQUIRE(std::fabs(saved_document.value().tracks.front().pan - 0.25F) < 1.0e-6F);
    REQUIRE(saved_document.value().tracks.front().muted);
    REQUIRE(saved_document.value().tracks.front().solo);

    REQUIRE(std::fabs(saved_document.value().master_mix.gain_db + 3.25F) < 1.0e-3F);
    REQUIRE(std::fabs(saved_document.value().master_mix.pan - 0.3F) < 1.0e-6F);
    REQUIRE(saved_document.value().master_mix.muted);

    REQUIRE(application->stop());
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Stopped);
    application.reset();

    auto reopened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(reopened);
    REQUIRE(std::fabs(*reopened.value()->track_gain_db("track-main") + 4.5F) < 1.0e-3F);
    REQUIRE(std::fabs(*reopened.value()->track_pan("track-main") - 0.25F) < 1.0e-6F);
    REQUIRE(reopened.value()->track_muted("track-main") == true);
    REQUIRE(reopened.value()->track_solo("track-main") == true);
    REQUIRE(std::fabs(*reopened.value()->master_gain_db() + 3.25F) < 1.0e-3F);
    REQUIRE(std::fabs(*reopened.value()->master_pan() - 0.3F) < 1.0e-6F);
    REQUIRE(reopened.value()->master_muted() == true);
}

TEST_CASE("AudioApplication replaces project graphs transactionally while stopped") {
    TemporaryProject original_project;
    TemporaryProject unreadable_project;
    TemporaryProject replacement_project;
    const auto original_file = original_project.create_project_file();
    const auto unreadable_file = unreadable_project.create_project_file();
    const auto replacement_file = replacement_project.create_project_file();

    // Make the valid replacement use a different stable track ID.
    auto replacement_document = vmsound::projects::ProjectStore::load(replacement_file);
    REQUIRE(replacement_document);
    replacement_document.value().id = "replacement-project";
    replacement_document.value().name = "Replacement Session";
    replacement_document.value().tracks.front().id = "track-replacement";
    replacement_document.value().tracks.front().name = "Replacement";
    REQUIRE(vmsound::projects::ProjectStore::save(
        replacement_file, replacement_document.value()));

    // Missing referenced media must fail before touching the active graph.
    std::error_code ignored;
    std::filesystem::remove(unreadable_project.root / "Media" / "tone.wav", ignored);

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        original_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    const auto active_replacement = application->replace_project(replacement_file);
    REQUIRE_FALSE(active_replacement);
    REQUIRE(active_replacement.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE(application->track_duration_frames("track-main") == 4U);
    REQUIRE(application->stop());

    const auto missing_media_replacement = application->replace_project(unreadable_file);
    REQUIRE_FALSE(missing_media_replacement);
    REQUIRE(missing_media_replacement.error().code == vmsound::core::ErrorCode::Io);
    REQUIRE(application->project_file() == std::filesystem::canonical(original_file));
    REQUIRE(application->track_duration_frames("track-main") == 4U);
    REQUIRE_FALSE(application->track_duration_frames("track-replacement").has_value());

    REQUIRE(application->replace_project(replacement_file));
    REQUIRE(application->project_file() == std::filesystem::canonical(replacement_file));
    REQUIRE(application->project_track_count() == 1U);
    REQUIRE_FALSE(application->track_duration_frames("track-main").has_value());
    REQUIRE(application->track_duration_frames("track-replacement") == 4U);
    REQUIRE(std::fabs(*application->master_gain_db()) < 1.0e-4F);

    // The runtime service must be able to create a fresh engine for the
    // replacement graph after the previous engine was stopped and destroyed.
    REQUIRE(application->start());
    REQUIRE(application->play_track("track-replacement"));
    REQUIRE(application->track_playback_state("track-replacement") ==
            vmsound::audio::TimelinePlaybackState::Playing);
    REQUIRE(application->stop());
}

TEST_CASE("AudioApplication edits timeline regions transactionally and persists them") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->track_region_count("track-main") == 1U);
    const auto original_region = application->track_region("track-main", "region-main");
    REQUIRE(original_region.has_value());
    REQUIRE(original_region->timeline_start_frame == 0U);
    REQUIRE(original_region->source_start_frame == 0U);
    REQUIRE(original_region->length_frames == 4U);

    // Reposition and trim the existing non-destructive region.
    REQUIRE(application->update_timeline_region(
        "track-main", "region-main", 8U, 1U, 2U));
    REQUIRE(application->track_duration_frames("track-main") == 10U);
    const auto updated_region = application->track_region("track-main", "region-main");
    REQUIRE(updated_region.has_value());
    REQUIRE(updated_region->timeline_start_frame == 8U);
    REQUIRE(updated_region->source_start_frame == 1U);
    REQUIRE(updated_region->length_frames == 2U);

    // An invalid source range must leave the previous graph and document intact.
    const auto invalid_edit = application->update_timeline_region(
        "track-main", "region-main", 40U, 3U, 3U);
    REQUIRE_FALSE(invalid_edit);
    REQUIRE(invalid_edit.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(application->track_duration_frames("track-main") == 10U);
    REQUIRE(application->track_region("track-main", "region-main")->timeline_start_frame == 8U);

    REQUIRE(application->add_timeline_region(
        "track-main",
        {"region-second", "asset-main", 16U, 0U, 2U}));
    REQUIRE(application->track_region_count("track-main") == 2U);
    REQUIRE(application->track_duration_frames("track-main") == 18U);
    REQUIRE(application->set_timeline_region_processing(
        "track-main", "region-second", -6.0F, 1U, 1U));
    const auto processed_region = application->track_region(
        "track-main", "region-second");
    REQUIRE(processed_region.has_value());
    REQUIRE(processed_region->gain_db == -6.0F);
    REQUIRE(processed_region->fade_in_frames == 1U);
    REQUIRE(processed_region->fade_out_frames == 1U);

    const auto overlapping_fades = application->set_timeline_region_processing(
        "track-main", "region-second", 0.0F, 2U, 1U);
    REQUIRE_FALSE(overlapping_fades);
    REQUIRE(overlapping_fades.error().code == vmsound::core::ErrorCode::Validation);

    const auto duplicate_region = application->add_timeline_region(
        "track-main",
        {"region-second", "asset-main", 24U, 0U, 1U});
    REQUIRE_FALSE(duplicate_region);
    REQUIRE(duplicate_region.error().code == vmsound::core::ErrorCode::Validation);
    const auto unknown_track_edit = application->add_timeline_region(
        "missing-track",
        {"region-unknown", "asset-main", 24U, 0U, 1U});
    REQUIRE_FALSE(unknown_track_edit);
    REQUIRE(unknown_track_edit.error().code == vmsound::core::ErrorCode::InvalidArgument);
    const auto unknown_region_edit = application->update_timeline_region(
        "track-main", "missing-region", 24U, 0U, 1U);
    REQUIRE_FALSE(unknown_region_edit);
    REQUIRE(unknown_region_edit.error().code == vmsound::core::ErrorCode::InvalidArgument);
    REQUIRE(application->track_region_count("track-main") == 2U);
    REQUIRE(application->track_duration_frames("track-main") == 18U);

    REQUIRE(application->remove_timeline_region("track-main", "region-main"));
    REQUIRE(application->track_region_count("track-main") == 1U);
    REQUIRE_FALSE(application->track_region("track-main", "region-main").has_value());
    REQUIRE(application->track_duration_frames("track-main") == 18U);

    REQUIRE(application->start());
    const auto move_while_running = application->update_timeline_region(
        "track-main", "region-second", 17U, 0U, 2U);
    REQUIRE_FALSE(move_while_running);
    REQUIRE(move_while_running.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE(application->track_region("track-main", "region-second")
                ->timeline_start_frame == 16U);

    const auto edit_while_running = application->add_timeline_region(
        "track-main",
        {"region-live", "asset-main", 20U, 0U, 1U});
    REQUIRE_FALSE(edit_while_running);
    REQUIRE(edit_while_running.error().code == vmsound::core::ErrorCode::InvalidState);
    const auto process_while_running = application->set_timeline_region_processing(
        "track-main", "region-second", -3.0F, 0U, 0U);
    REQUIRE_FALSE(process_while_running);
    REQUIRE(process_while_running.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE(application->stop());

    REQUIRE(application->save_project());
    const auto saved = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(saved);
    REQUIRE(saved.value().tracks.front().regions.size() == 1U);
    REQUIRE(saved.value().tracks.front().regions.front().id == "region-second");
    REQUIRE(saved.value().tracks.front().regions.front().timeline_start_frame == 16U);
    REQUIRE(saved.value().tracks.front().regions.front().source_start_frame == 0U);
    REQUIRE(saved.value().tracks.front().regions.front().length_frames == 2U);
    REQUIRE(saved.value().tracks.front().regions.front().gain_db == -6.0F);
    REQUIRE(saved.value().tracks.front().regions.front().fade_in_frames == 1U);
    REQUIRE(saved.value().tracks.front().regions.front().fade_out_frames == 1U);

    application.reset();
    auto reopened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(reopened);
    REQUIRE(reopened.value()->track_region_count("track-main") == 1U);
    REQUIRE(reopened.value()->track_duration_frames("track-main") == 18U);
    const auto persisted_region = reopened.value()->track_region(
        "track-main", "region-second");
    REQUIRE(persisted_region.has_value());
    REQUIRE(persisted_region->timeline_start_frame == 16U);
    REQUIRE(persisted_region->gain_db == -6.0F);
    REQUIRE(persisted_region->fade_in_frames == 1U);
    REQUIRE(persisted_region->fade_out_frames == 1U);
}

TEST_CASE("AudioApplication creates renames removes and persists project tracks") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->project_track_count() == 1U);
    REQUIRE(application->track_name("track-main") == "Main");
    REQUIRE_FALSE(application->track_name("missing-track").has_value());

    REQUIRE(application->add_track({
        "track-aux", "Auxiliary", -6.0F, 0.0F, false, false, {}
    }));
    REQUIRE(application->project_track_count() == 2U);
    REQUIRE(application->track_name("track-aux") == "Auxiliary");
    REQUIRE(application->track_duration_frames("track-aux") == 0U);
    REQUIRE(std::fabs(*application->track_gain_db("track-aux") + 6.0F) < 1.0e-3F);

    const auto duplicate_track = application->add_track({
        "track-main", "Duplicate", 0.0F, 0.0F, false, false, {}
    });
    REQUIRE_FALSE(duplicate_track);
    REQUIRE(duplicate_track.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(application->project_track_count() == 2U);

    REQUIRE(application->rename_track("track-aux", "Control Room"));
    REQUIRE(application->track_name("track-aux") == "Control Room");
    const auto unknown_rename = application->rename_track("missing-track", "Missing");
    REQUIRE_FALSE(unknown_rename);
    REQUIRE(unknown_rename.error().code == vmsound::core::ErrorCode::InvalidArgument);

    REQUIRE(application->start());
    const auto rename_while_running = application->rename_track("track-aux", "Live Rename");
    REQUIRE_FALSE(rename_while_running);
    REQUIRE(rename_while_running.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE(application->stop());

    const auto unknown_remove = application->remove_track("missing-track");
    REQUIRE_FALSE(unknown_remove);
    REQUIRE(unknown_remove.error().code == vmsound::core::ErrorCode::InvalidArgument);
    REQUIRE(application->remove_track("track-main"));
    REQUIRE(application->project_track_count() == 1U);
    REQUIRE_FALSE(application->track_name("track-main").has_value());
    REQUIRE(application->track_name("track-aux") == "Control Room");

    REQUIRE(application->save_project());
    const auto saved = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(saved);
    REQUIRE(saved.value().tracks.size() == 1U);
    REQUIRE(saved.value().tracks.front().id == "track-aux");
    REQUIRE(saved.value().tracks.front().name == "Control Room");
    REQUIRE(std::fabs(saved.value().tracks.front().gain_db + 6.0F) < 1.0e-3F);

    application.reset();
    auto reopened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(reopened);
    REQUIRE(reopened.value()->project_track_count() == 1U);
    REQUIRE(reopened.value()->track_name("track-aux") == "Control Room");
    REQUIRE(std::fabs(*reopened.value()->track_gain_db("track-aux") + 6.0F) < 1.0e-3F);
}

TEST_CASE("AudioApplication refuses to open a project with missing referenced media") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();
    std::error_code ignored;
    std::filesystem::remove(temporary.root / "Media" / "tone.wav", ignored);

    auto backend = std::make_unique<TestAudioBackend>();
    const auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});

    REQUIRE_FALSE(opened);
    REQUIRE(opened.error().code == vmsound::core::ErrorCode::Io);
}


TEST_CASE("AudioApplication imports WAV media, registers the asset and reopens playable audio") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();
    const auto import_source = temporary.root / "incoming.wav";
    const auto wav = make_pcm16_mono_wav({16384, -16384, 8192, -8192});
    {
        std::ofstream stream(import_source, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.good());
        stream.write(
            reinterpret_cast<const char*>(wav.data()),
            static_cast<std::streamsize>(wav.size()));
        REQUIRE(stream.good());
    }

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();
    REQUIRE(application->media_asset_count() == 1U);

    auto imported = application->import_wav_asset(import_source);
    REQUIRE(imported);
    const auto imported_asset = std::move(imported).value();
    REQUIRE(imported_asset.id.starts_with("asset-import-"));
    REQUIRE(imported_asset.relative_path.starts_with("Media/Imported/"));
    REQUIRE(imported_asset.source_sample_rate == 48000U);
    REQUIRE(imported_asset.channels == 1U);
    REQUIRE(imported_asset.duration_seconds == 4.0 / 48000.0);
    REQUIRE(application->media_asset_count() == 2U);
    REQUIRE(application->media_asset(imported_asset.id).has_value());
    REQUIRE_FALSE(application->media_asset("missing-asset").has_value());
    REQUIRE(application->media_asset(imported_asset.id)->relative_path ==
            imported_asset.relative_path);
    REQUIRE(std::filesystem::is_regular_file(
        temporary.root / std::filesystem::path(imported_asset.relative_path)));

    // The newly imported asset becomes part of the runtime graph only when a
    // region references it; that operation exercises the normal secure loader.
    REQUIRE(application->add_timeline_region(
        "track-main",
        {"region-imported", imported_asset.id, 16U, 0U, 4U}));
    REQUIRE(application->track_duration_frames("track-main") == 20U);
    REQUIRE(application->save_project());

    const auto saved = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(saved);
    REQUIRE(saved.value().assets.size() == 2U);
    REQUIRE(saved.value().assets.back().id == imported_asset.id);
    REQUIRE(saved.value().tracks.front().regions.size() == 2U);
    REQUIRE(saved.value().tracks.front().regions.back().asset_id == imported_asset.id);

    application.reset();

    auto backend = std::make_unique<TestAudioBackend>();
    auto* backend_view = backend.get();
    auto reopened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(reopened);
    application = std::move(reopened).value();
    REQUIRE(application->media_asset_count() == 2U);
    REQUIRE(application->track_duration_frames("track-main") == 20U);
    REQUIRE(application->track_region("track-main", "region-imported")->asset_id ==
            imported_asset.id);

    REQUIRE(application->start());
    REQUIRE(application->seek_track_to_frame("track-main", 16U));
    REQUIRE(application->play_track("track-main"));
    std::array<float, 4U> left{};
    std::array<float, 4U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    backend_view->render({nullptr, outputs.data(), 0U, 2U, 4U});
    REQUIRE(left[0] > 0.1F);
    REQUIRE(left[1] < -0.1F);
    REQUIRE(left[2] > 0.04F);
    REQUIRE(left[3] < -0.04F);
    REQUIRE(application->stop());
}

TEST_CASE("AudioApplication WAV import rejects unsupported, invalid, oversized and running-state requests") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();
    const auto unsupported_source = temporary.root / "incoming.mp3";
    const auto invalid_source = temporary.root / "invalid.wav";
    const auto valid_source = temporary.root / "valid.wav";
    {
        std::ofstream stream(unsupported_source, std::ios::binary | std::ios::trunc);
        stream << "not an audio file";
        REQUIRE(stream.good());
    }
    {
        std::ofstream stream(invalid_source, std::ios::binary | std::ios::trunc);
        stream << "not a RIFF/WAVE payload";
        REQUIRE(stream.good());
    }
    const auto wav = make_pcm16_mono_wav({16384, -16384, 8192, -8192});
    {
        std::ofstream stream(valid_source, std::ios::binary | std::ios::trunc);
        stream.write(
            reinterpret_cast<const char*>(wav.data()),
            static_cast<std::streamsize>(wav.size()));
        REQUIRE(stream.good());
    }

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();
    REQUIRE(application->media_asset_count() == 1U);

    const auto unsupported = application->import_wav_asset(unsupported_source);
    REQUIRE_FALSE(unsupported);
    REQUIRE(unsupported.error().code == vmsound::core::ErrorCode::InvalidArgument);

    const auto invalid = application->import_wav_asset(invalid_source);
    REQUIRE_FALSE(invalid);
    REQUIRE(application->media_asset_count() == 1U);
    const auto import_directory = temporary.root / "Media" / "Imported";
    REQUIRE(std::filesystem::is_directory(import_directory));
    REQUIRE(std::filesystem::is_empty(import_directory));

    vmsound::audio::WavDecodeOptions small_file_limit;
    small_file_limit.max_file_bytes = 8U;
    const auto oversized_file = application->import_wav_asset(
        valid_source, small_file_limit);
    REQUIRE_FALSE(oversized_file);
    REQUIRE(oversized_file.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(application->media_asset_count() == 1U);
    REQUIRE(std::filesystem::is_empty(import_directory));

    const auto over_budget = application->import_wav_asset(valid_source, {}, 4U);
    REQUIRE_FALSE(over_budget);
    REQUIRE(over_budget.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(application->media_asset_count() == 1U);
    REQUIRE(std::filesystem::is_empty(import_directory));

    REQUIRE(application->start());
    const auto while_running = application->import_wav_asset(valid_source);
    REQUIRE_FALSE(while_running);
    REQUIRE(while_running.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE(application->media_asset_count() == 1U);
    REQUIRE(application->stop());
    REQUIRE(std::filesystem::is_empty(import_directory));
}


TEST_CASE("AudioApplication imports AIFF media through the generic asset pipeline and plays it") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();
    const auto import_source = temporary.root / "incoming.AIFF";
    const auto aiff = make_pcm16_mono_aiff({16384, -16384, 8192, -8192});
    {
        std::ofstream stream(import_source, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.good());
        stream.write(
            reinterpret_cast<const char*>(aiff.data()),
            static_cast<std::streamsize>(aiff.size()));
        REQUIRE(stream.good());
    }

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    const auto imported = application->import_audio_asset(import_source);
    REQUIRE(imported);
    REQUIRE(imported.value().relative_path.ends_with(".aiff"));
    REQUIRE(imported.value().source_sample_rate == 48000U);
    REQUIRE(imported.value().channels == 1U);
    REQUIRE(imported.value().duration_seconds == 4.0 / 48000.0);
    REQUIRE(std::filesystem::is_regular_file(
        temporary.root / std::filesystem::path(imported.value().relative_path)));

    REQUIRE(application->add_timeline_region(
        "track-main",
        {"region-aiff", imported.value().id, 16U, 0U, 4U}));
    REQUIRE(application->save_project());
    application.reset();

    auto backend = std::make_unique<TestAudioBackend>();
    auto* backend_view = backend.get();
    auto reopened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(reopened);
    application = std::move(reopened).value();
    REQUIRE(application->media_asset_count() == 2U);
    REQUIRE(application->track_region("track-main", "region-aiff")->asset_id ==
            imported.value().id);

    REQUIRE(application->start());
    REQUIRE(application->seek_track_to_frame("track-main", 16U));
    REQUIRE(application->play_track("track-main"));
    std::array<float, 4U> left{};
    std::array<float, 4U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    backend_view->render({nullptr, outputs.data(), 0U, 2U, 4U});
    REQUIRE(left[0] > 0.1F);
    REQUIRE(left[1] < -0.1F);
    REQUIRE(left[2] > 0.04F);
    REQUIRE(left[3] < -0.04F);
    REQUIRE(application->stop());
}


TEST_CASE("AudioApplication schedules waveform analysis for decoded project media") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    const auto missing_asset = application->request_waveform_analysis("missing-asset");
    REQUIRE_FALSE(missing_asset);
    REQUIRE(missing_asset.error().code == vmsound::core::ErrorCode::InvalidState);

    const auto request = application->request_waveform_analysis(
        "asset-main", vmsound::audio::WaveformBuildOptions{2U, 8U, 1024U});
    REQUIRE(request);

    const auto completion = application->wait_take_waveform_analysis(
        std::chrono::seconds(5));
    REQUIRE(completion.has_value());
    REQUIRE(completion->id == request.value());
    REQUIRE(completion->asset_id == "asset-main");
    REQUIRE(completion->project_generation != 0U);
    REQUIRE(completion->state ==
            vmsound::audio::WaveformAnalysisJobState::Completed);
    REQUIRE(completion->waveform.has_value());
    REQUIRE(completion->waveform->frame_count == 4U);
    REQUIRE(completion->waveform->channel_count == 1U);
    REQUIRE(completion->waveform->levels.size() == 2U);
    REQUIRE_FALSE(completion->error.has_value());
    REQUIRE_FALSE(completion->cache_hit);
    REQUIRE_FALSE(completion->cache_warning.has_value());

    const auto initial_viewport = application->build_region_waveform_viewport(
        "track-main", "region-main", 0U, 4U, 2U, *completion);
    REQUIRE(initial_viewport);
    REQUIRE(initial_viewport.value().timeline_start_frame == 0U);
    REQUIRE(initial_viewport.value().timeline_end_frame == 4U);
    REQUIRE(initial_viewport.value().start_frame == 0U);
    REQUIRE(initial_viewport.value().end_frame == 4U);
    REQUIRE(initial_viewport.value().column_count == 2U);

    // A scroll/zoom change is an explicit new viewport request. It must
    // return the new visible source window rather than reuse stale columns.
    const auto scrolled_viewport = application->build_region_waveform_viewport(
        "track-main", "region-main", 1U, 4U, 3U, *completion);
    REQUIRE(scrolled_viewport);
    REQUIRE(scrolled_viewport.value().timeline_start_frame == 1U);
    REQUIRE(scrolled_viewport.value().timeline_end_frame == 4U);
    REQUIRE(scrolled_viewport.value().start_frame == 1U);
    REQUIRE(scrolled_viewport.value().end_frame == 4U);
    REQUIRE(scrolled_viewport.value().column_count == 3U);

    const auto unknown_region_viewport = application->build_region_waveform_viewport(
        "track-main", "missing-region", 0U, 1U, 1U, *completion);
    REQUIRE_FALSE(unknown_region_viewport);
    REQUIRE(unknown_region_viewport.error().code ==
        vmsound::core::ErrorCode::InvalidArgument);

    auto mismatched_analysis = *completion;
    mismatched_analysis.asset_id = "different-asset-with-identical-audio-metadata";
    const auto stale_media_viewport = application->build_region_waveform_viewport(
        "track-main", "region-main", 0U, 4U, 2U, mismatched_analysis);
    REQUIRE_FALSE(stale_media_viewport);
    REQUIRE(stale_media_viewport.error().code ==
        vmsound::core::ErrorCode::Validation);

    auto old_session_analysis = *completion;
    if (old_session_analysis.project_generation ==
        std::numeric_limits<std::uint64_t>::max()) {
        old_session_analysis.project_generation = 1U;
    } else {
        ++old_session_analysis.project_generation;
    }
    const auto old_session_viewport = application->build_region_waveform_viewport(
        "track-main", "region-main", 0U, 4U, 2U, old_session_analysis);
    REQUIRE_FALSE(old_session_viewport);
    REQUIRE(old_session_viewport.error().code ==
        vmsound::core::ErrorCode::Validation);

    auto failed_analysis = *completion;
    failed_analysis.state = vmsound::audio::WaveformAnalysisJobState::Failed;
    const auto incomplete_viewport = application->build_region_waveform_viewport(
        "track-main", "region-main", 0U, 4U, 2U, failed_analysis);
    REQUIRE_FALSE(incomplete_viewport);
    REQUIRE(incomplete_viewport.error().code ==
        vmsound::core::ErrorCode::InvalidState);

    REQUIRE_FALSE(application->cancel_waveform_analysis(request.value()));

    // A second request for the same immutable media and analysis options
    // must load the persisted pyramid rather than scanning the PCM again.
    const auto cached_request = application->request_waveform_analysis(
        "asset-main", vmsound::audio::WaveformBuildOptions{2U, 8U, 1024U});
    REQUIRE(cached_request);
    const auto cached_completion = application->wait_take_waveform_analysis(
        std::chrono::seconds(5));
    REQUIRE(cached_completion.has_value());
    REQUIRE(cached_completion->id == cached_request.value());
    REQUIRE(cached_completion->asset_id == "asset-main");
    REQUIRE(cached_completion->state ==
        vmsound::audio::WaveformAnalysisJobState::Completed);
    REQUIRE(cached_completion->waveform.has_value());
    REQUIRE(cached_completion->cache_hit);
    REQUIRE_FALSE(cached_completion->cache_warning.has_value());

    // Replacing the project with another session that deliberately reuses the
    // same track ID, region ID, asset ID and media metadata must still reject
    // the completion retained from the former project generation.
    TemporaryProject replacement;
    const auto replacement_file = replacement.create_project_file();
    REQUIRE(application->replace_project(replacement_file));
    const auto prior_session_viewport =
        application->build_region_waveform_viewport(
            "track-main", "region-main", 0U, 4U, 2U, *completion);
    REQUIRE_FALSE(prior_session_viewport);
    REQUIRE(prior_session_viewport.error().code ==
        vmsound::core::ErrorCode::Validation);
}



TEST_CASE("AudioApplication saves and restores live parametric EQ band edits") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    const vmsound::audio::ParametricEqBandSettings settings{
        true, 3200.0F, -5.5F, 1.25F
    };
    REQUIRE(application->set_track_equalizer_band("track-main", 3U, settings));
    const auto active = application->track_equalizer_band("track-main", 3U);
    REQUIRE(active.has_value());
    REQUIRE(active->enabled);
    REQUIRE(active->frequency_hz == 3200.0F);
    REQUIRE(active->gain_db == -5.5F);
    REQUIRE(active->q == 1.25F);

    const auto invalid_band = application->set_track_equalizer_band(
        "track-main", 8U, settings);
    REQUIRE_FALSE(invalid_band);
    REQUIRE_FALSE(application->track_equalizer_band("track-main", 8U).has_value());
    REQUIRE_FALSE(application->set_track_equalizer_band(
        "missing-track", 0U, settings));

    REQUIRE(application->start());
    const vmsound::audio::ParametricEqBandSettings live_settings{
        true, 6400.0F, 3.0F, 0.8F
    };
    REQUIRE(application->set_track_equalizer_band(
        "track-main", 3U, live_settings));
    REQUIRE(application->stop());

    REQUIRE(application->save_project());
    const auto saved = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(saved);
    const auto& saved_band = saved.value().tracks.front().equalizer_bands[3U];
    REQUIRE(saved_band.enabled);
    REQUIRE(saved_band.frequency_hz == 6400.0F);
    REQUIRE(saved_band.gain_db == 3.0F);
    REQUIRE(saved_band.q == 0.8F);

    application.reset();
    auto reopened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(reopened);
    const auto restored = reopened.value()->track_equalizer_band("track-main", 3U);
    REQUIRE(restored.has_value());
    REQUIRE(restored->enabled);
    REQUIRE(restored->frequency_hz == 6400.0F);
    REQUIRE(restored->gain_db == 3.0F);
    REQUIRE(restored->q == 0.8F);
}


TEST_CASE("AudioApplication saves and restores live compressor settings") {
    TemporaryProject temporary;
    const auto project_file = temporary.create_project_file();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0,16U,0U,2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    vmsound::audio::CompressorSettings settings;
    settings.enabled = true;
    settings.threshold_db = -28.0F;
    settings.ratio = 7.0F;
    settings.attack_ms = 3.0F;
    settings.release_ms = 220.0F;
    settings.knee_db = 5.0F;
    settings.makeup_gain_db = 2.5F;
    REQUIRE(application->set_track_compressor_settings("track-main",settings));

    REQUIRE(application->start());
    settings.threshold_db = -32.0F;
    settings.ratio = 9.0F;
    REQUIRE(application->set_track_compressor_settings("track-main",settings));
    REQUIRE(application->stop());
    REQUIRE(application->save_project());

    const auto saved = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(saved);
    const auto& stored = saved.value().tracks.front().compressor;
    REQUIRE(stored.enabled);
    REQUIRE(stored.threshold_db == -32.0F);
    REQUIRE(stored.ratio == 9.0F);
    REQUIRE(stored.attack_ms == 3.0F);
    REQUIRE(stored.release_ms == 220.0F);
    REQUIRE(stored.knee_db == 5.0F);
    REQUIRE(stored.makeup_gain_db == 2.5F);

    application.reset();
    auto reopened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<TestAudioBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0,16U,0U,2U});
    REQUIRE(reopened);
    const auto restored = reopened.value()->track_compressor_settings("track-main");
    REQUIRE(restored.has_value());
    REQUIRE(restored->enabled);
    REQUIRE(restored->threshold_db == -32.0F);
    REQUIRE(restored->ratio == 9.0F);
    REQUIRE(restored->attack_ms == 3.0F);
    REQUIRE(restored->release_ms == 220.0F);
    REQUIRE(restored->knee_db == 5.0F);
    REQUIRE(restored->makeup_gain_db == 2.5F);
}
