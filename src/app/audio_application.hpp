#pragma once

#include "audio/audio_runtime_service.hpp"
#include "audio/audio_input_recorder.hpp"
#include "audio/stereo_compressor.hpp"
#include "audio/waveform_analysis_service.hpp"
#include "audio/waveform_viewport.hpp"
#include "core/application.hpp"
#include "export/wav_project_exporter.hpp"
#include "projects/decoded_audio_assets.hpp"
#include "projects/project_audio_graph_factory.hpp"
#include "projects/project_document.hpp"
#include "projects/project_media_asset_loader.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vmsound::app {

// Owns application lifecycle, the audio runtime and (when opened) the active
// project graph's control-plane bindings. All project I/O and decoding happen
// before device callbacks are enabled.
class AudioApplication final {
public:
    [[nodiscard]] static core::Result<std::unique_ptr<AudioApplication>> create(
        std::unique_ptr<audio::IAudioDeviceBackend> backend,
        std::unique_ptr<audio::IAudioProcessor> processor,
        audio::AudioDeviceConfig config);

    // Endpoint IDs are independently selected for render and capture. Capture
    // is activated only when config.input_channels is nonzero.
    [[nodiscard]] static core::Result<std::unique_ptr<AudioApplication>> create_default(
        std::unique_ptr<audio::IAudioProcessor> processor,
        audio::AudioDeviceConfig config,
        std::wstring endpoint_id = {},
        std::wstring capture_endpoint_id = {});

    [[nodiscard]] static core::Result<std::unique_ptr<AudioApplication>> create_for_project(
        std::unique_ptr<audio::IAudioDeviceBackend> backend,
        const std::filesystem::path& project_file,
        audio::AudioDeviceConfig config,
        audio::AudioDecodeOptions decode_options = {},
        std::size_t max_total_decoded_bytes =
            projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes);

    [[nodiscard]] static core::Result<std::unique_ptr<AudioApplication>> create_default_for_project(
        const std::filesystem::path& project_file,
        audio::AudioDeviceConfig config,
        std::wstring endpoint_id = {},
        audio::AudioDecodeOptions decode_options = {},
        std::size_t max_total_decoded_bytes =
            projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes,
        std::wstring capture_endpoint_id = {});

    ~AudioApplication();

    AudioApplication(const AudioApplication&) = delete;
    AudioApplication& operator=(const AudioApplication&) = delete;

    [[nodiscard]] core::Result<void> start();
    [[nodiscard]] core::Result<void> stop();
    [[nodiscard]] core::Result<void> start_audio_recording(
        const std::filesystem::path& destination);
    [[nodiscard]] core::Result<audio::AudioRecordingResult> stop_audio_recording();
    // Finalizes a take, imports it into the current project, creates a timeline
    // region on the selected track and saves the resulting project.
    [[nodiscard]] core::Result<projects::MediaAssetReference>
    stop_audio_recording_to_track(
        std::string_view track_id,
        std::string region_id,
        std::uint64_t timeline_start_frame);
    [[nodiscard]] bool is_recording() const noexcept;
    [[nodiscard]] core::Result<void> save_project();
    // Renders an immutable snapshot of the active project to WAV without
    // taking over or stopping the live WASAPI playback engine.
    [[nodiscard]] core::Result<exporting::WavExportResult> export_project_wav(
        const std::filesystem::path& destination,
        exporting::WavExportOptions options = {},
        std::stop_token stop_token = {},
        exporting::WavExportProgressCallback progress = {});
    // Copies and decodes supported media into Media/Imported, preserving the source container.
    // then registers metadata in the current stopped project. Persist with save_project().
    [[nodiscard]] core::Result<projects::MediaAssetReference> import_audio_asset(
        const std::filesystem::path& source_file,
        audio::AudioDecodeOptions decode_options = {},
        std::size_t max_total_decoded_bytes =
            projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes);
    // Compatibility entry point restricted to WAV.
    [[nodiscard]] core::Result<projects::MediaAssetReference> import_wav_asset(
        const std::filesystem::path& source_file,
        audio::WavDecodeOptions decode_options = {},
        std::size_t max_total_decoded_bytes =
            projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes);
    [[nodiscard]] core::Result<void> add_track(projects::TrackDefinition track);
    [[nodiscard]] core::Result<void> rename_track(
        std::string_view track_id, std::string name);
    [[nodiscard]] core::Result<void> remove_track(std::string_view track_id);
    [[nodiscard]] std::optional<std::string> track_name(
        std::string_view track_id) const;

    [[nodiscard]] core::Result<void> add_timeline_region(
        std::string_view track_id,
        projects::ClipRegionDefinition region);
    [[nodiscard]] core::Result<void> update_timeline_region(
        std::string_view track_id,
        std::string_view region_id,
        std::uint64_t timeline_start_frame,
        std::uint64_t source_start_frame,
        std::uint64_t length_frames);
    [[nodiscard]] core::Result<void> set_timeline_region_processing(
        std::string_view track_id,
        std::string_view region_id,
        float gain_db,
        std::uint64_t fade_in_frames,
        std::uint64_t fade_out_frames);
    [[nodiscard]] core::Result<void> remove_timeline_region(
        std::string_view track_id,
        std::string_view region_id);

    [[nodiscard]] std::size_t track_region_count(
        std::string_view track_id) const noexcept;
    [[nodiscard]] std::optional<projects::ClipRegionDefinition> track_region(
        std::string_view track_id,
        std::string_view region_id) const;

    // Builds a replacement session off the callback thread and swaps it
    // only while the application and audio engine are stopped.
    [[nodiscard]] core::Result<void> replace_project(
        const std::filesystem::path& project_file,
        audio::AudioDecodeOptions decode_options = {},
        std::size_t max_total_decoded_bytes =
            projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes);

    // Project transport and track lookup are control-plane operations. Playback
    // and pause require a running, prepared engine; seek is published lock-free
    // and applied by the next callback. Mixer setters use atomic channel
    // parameters and may update a live graph without blocking the audio thread.
    [[nodiscard]] core::Result<void> play_track(std::string_view track_id);
    [[nodiscard]] core::Result<void> pause_track(std::string_view track_id);
    [[nodiscard]] core::Result<void> stop_track(std::string_view track_id);
    [[nodiscard]] core::Result<void> seek_track_to_frame(
        std::string_view track_id, std::uint64_t frame);

    // Tempo is project metadata consumed by the timeline/grid UI, not the
    // real-time audio callback. Updates are validated and persisted with the
    // next project save without rebuilding the audio graph.
    [[nodiscard]] core::Result<void> set_project_tempo(double beats_per_minute);

    [[nodiscard]] core::Result<void> set_track_gain_db(
        std::string_view track_id, float decibels);
    [[nodiscard]] core::Result<void> set_track_equalizer_band(
        std::string_view track_id, std::size_t band_index,
        const audio::ParametricEqBandSettings& settings);
    [[nodiscard]] std::optional<audio::ParametricEqBandSettings> track_equalizer_band(
        std::string_view track_id, std::size_t band_index) const noexcept;
    [[nodiscard]] core::Result<void> set_track_compressor_settings(
        std::string_view track_id, const audio::CompressorSettings& settings);
    [[nodiscard]] std::optional<audio::CompressorSettings> track_compressor_settings(
        std::string_view track_id) const noexcept;
    [[nodiscard]] core::Result<void> set_track_pan(
        std::string_view track_id, float pan);
    [[nodiscard]] core::Result<void> set_track_muted(
        std::string_view track_id, bool muted);
    [[nodiscard]] core::Result<void> set_track_solo(
        std::string_view track_id, bool solo);
    [[nodiscard]] core::Result<void> set_track_input_monitor(
        std::string_view track_id,
        bool enabled,
        std::uint32_t left_input_channel = 0U,
        std::uint32_t right_input_channel = 0U);
    [[nodiscard]] std::optional<bool> track_input_monitor_enabled(
        std::string_view track_id) const noexcept;

    [[nodiscard]] core::Result<void> set_master_gain_db(float decibels);
    [[nodiscard]] core::Result<void> set_master_pan(float pan);
    [[nodiscard]] core::Result<void> set_master_muted(bool muted);

    [[nodiscard]] std::optional<float> master_gain_db() const noexcept;
    [[nodiscard]] std::optional<float> master_pan() const noexcept;
    [[nodiscard]] std::optional<bool> master_muted() const noexcept;
    [[nodiscard]] std::optional<float> master_peak_level() const noexcept;
    [[nodiscard]] std::optional<float> master_rms_level() const noexcept;
    [[nodiscard]] std::optional<float> input_peak_level(
        std::size_t channel) const noexcept;
    [[nodiscard]] std::optional<float> input_rms_level(
        std::size_t channel) const noexcept;

    [[nodiscard]] std::optional<float> track_gain_db(
        std::string_view track_id) const noexcept;
    [[nodiscard]] std::optional<float> track_pan(
        std::string_view track_id) const noexcept;
    [[nodiscard]] std::optional<bool> track_muted(
        std::string_view track_id) const noexcept;
    [[nodiscard]] std::optional<bool> track_solo(
        std::string_view track_id) const noexcept;

    [[nodiscard]] std::optional<float> track_peak_level(
        std::string_view track_id) const noexcept;
    [[nodiscard]] std::optional<float> track_rms_level(
        std::string_view track_id) const noexcept;

    [[nodiscard]] std::optional<std::uint64_t> track_position_frames(
        std::string_view track_id) const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> track_duration_frames(
        std::string_view track_id) const noexcept;
    [[nodiscard]] std::optional<audio::TimelinePlaybackState> track_playback_state(
        std::string_view track_id) const noexcept;

    [[nodiscard]] core::Result<projects::ProjectDocument> project_snapshot() const {
        return snapshot_project_document();
    }

    [[nodiscard]] bool has_project() const noexcept { return project_document_.has_value(); }
    [[nodiscard]] const std::filesystem::path& project_file() const noexcept {
        return project_file_;
    }
    [[nodiscard]] std::size_t project_track_count() const noexcept {
        return runtime_tracks_.size();
    }
    [[nodiscard]] std::size_t media_asset_count() const noexcept {
        return project_document_ ? project_document_->assets.size() : 0U;
    }
    [[nodiscard]] std::optional<projects::MediaAssetReference> media_asset(
        std::string_view asset_id) const;

    // Waveform jobs are available for media assets already decoded into the
    // active project runtime (that is, assets referenced by timeline regions).
    // The worker owns its clip reference; completion delivery remains on the
    // caller's control thread.
    [[nodiscard]] core::Result<audio::WaveformAnalysisJobId> request_waveform_analysis(
        std::string_view asset_id,
        audio::WaveformBuildOptions options = {});

    // Prepares a visible timeline-region viewport from a completed analysis
    // result. Call again with the new visible frame range or pixel width after
    // horizontal scrolling or zooming; this is a control/UI-thread operation.
    [[nodiscard]] core::Result<audio::WaveformViewport>
    build_region_waveform_viewport(
        std::string_view track_id,
        std::string_view region_id,
        std::uint64_t visible_timeline_start_frame,
        std::uint64_t visible_timeline_end_frame,
        std::size_t pixel_width,
        const audio::WaveformAnalysisCompletion& analysis) const;
    [[nodiscard]] bool cancel_waveform_analysis(audio::WaveformAnalysisJobId job_id);
    void cancel_all_waveform_analyses();
    [[nodiscard]] std::optional<audio::WaveformAnalysisCompletion>
    try_take_waveform_analysis();
    [[nodiscard]] std::optional<audio::WaveformAnalysisCompletion>
    wait_take_waveform_analysis(std::chrono::milliseconds timeout);

    [[nodiscard]] core::ApplicationState state() const noexcept;
    [[nodiscard]] audio::AudioEngineState audio_state() const noexcept;
    [[nodiscard]] audio::AudioBackendFailureKind audio_failure_kind() const noexcept {
        return audio_service_ ? audio_service_->failure_kind()
                              : audio::AudioBackendFailureKind::None;
    }
    [[nodiscard]] bool audio_device_change_pending() const noexcept {
        return audio_service_ && audio_service_->device_change_pending();
    }
    [[nodiscard]] audio::AudioDeviceConfig audio_config() const noexcept {
        return audio_service_ ? audio_service_->active_config() : audio::AudioDeviceConfig{};
    }

private:
    [[nodiscard]] core::Result<void> stop_audio_runtime();

    AudioApplication() = default;

    [[nodiscard]] core::Result<projects::ProjectDocument>
    snapshot_project_document() const;
    [[nodiscard]] core::Result<void> rebuild_project_session(
        projects::ProjectDocument document,
        audio::AudioDecodeOptions decode_options =
            audio::AudioDecodeOptions{},
        std::size_t max_total_decoded_bytes =
            projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes);

    [[nodiscard]] projects::RuntimeTrackBinding* find_runtime_binding(
        std::string_view track_id) noexcept;
    [[nodiscard]] const projects::RuntimeTrackBinding* find_runtime_binding(
        std::string_view track_id) const noexcept;
    [[nodiscard]] audio::AudioTimelineTrackProcessor* find_timeline_track(
        std::string_view track_id) noexcept;
    [[nodiscard]] const audio::AudioTimelineTrackProcessor* find_timeline_track(
        std::string_view track_id) const noexcept;

    core::Application application_;
    std::shared_ptr<audio::AudioRuntimeService> audio_service_;
    audio::AudioGraphProcessor* graph_processor_{nullptr}; // Non-owning; owned by audio_service_.
    std::unique_ptr<audio::AudioInputRecorder> input_recorder_;
    audio::MixerChannel* master_mixer_{nullptr}; // Owned by the runtime graph.

    // Declared after the runtime service and destroyed before it. The app
    // destructor stops the engine first, so non-owning bindings are never
    // invalidated while a callback can still access their owning graph.
    std::filesystem::path project_file_;
    std::optional<projects::ProjectDocument> project_document_;
    projects::DecodedAudioAssetMap decoded_assets_;
    std::vector<projects::RuntimeTrackBinding> runtime_tracks_;
    // Declared last so it is cancelled and joined before project media is
    // released during object destruction.
    std::uint64_t waveform_session_generation_{0U};
    std::unique_ptr<audio::WaveformAnalysisService> waveform_analysis_service_;
};

} // namespace vmsound::app
