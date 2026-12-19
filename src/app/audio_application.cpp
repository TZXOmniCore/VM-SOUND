#include "app/audio_application.hpp"

#include "audio/audio_file_decoder.hpp"
#include "audio/audio_graph_processor.hpp"

#include "platform/audio_backend_factory.hpp"
#include "projects/project_codec.hpp"
#include "projects/project_store.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <new>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace vmsound::app {
namespace {

[[nodiscard]] std::string path_for_diagnostic(
    const std::filesystem::path& path) noexcept {
    try {
        const auto utf8 = path.u8string();
        return std::string(
            reinterpret_cast<const char*>(utf8.data()), utf8.size());
    } catch (...) {
        return "<path unavailable>";
    }
}

[[nodiscard]] core::Result<std::filesystem::path> canonical_project_file(
    const std::filesystem::path& project_file) {
    if (project_file.empty()) {
        return core::Result<std::filesystem::path>::failure(
            core::ErrorCode::InvalidArgument,
            "A project file path is required.");
    }

    std::error_code error;
    auto canonical = std::filesystem::canonical(project_file, error);
    if (error) {
        return core::Result<std::filesystem::path>::failure(
            core::ErrorCode::Io,
            "Unable to resolve project file: " + error.message());
    }
    if (!std::filesystem::is_regular_file(canonical, error) || error) {
        return core::Result<std::filesystem::path>::failure(
            core::ErrorCode::Io,
            "Project path does not resolve to a regular file.");
    }
    return core::Result<std::filesystem::path>::success(std::move(canonical));
}


std::atomic<std::uint64_t> g_media_import_sequence{0U};
std::atomic<std::uint64_t> g_waveform_session_generation{1U};

[[nodiscard]] std::uint64_t allocate_waveform_session_generation() noexcept {
    auto generation = g_waveform_session_generation.fetch_add(
        1U, std::memory_order_relaxed);
    if (generation == 0U) {
        generation = g_waveform_session_generation.fetch_add(
            1U, std::memory_order_relaxed);
    }
    return generation;
}

[[nodiscard]] bool is_path_within_root(
    const std::filesystem::path& candidate,
    const std::filesystem::path& canonical_root) {
    const auto relative = candidate.lexically_relative(canonical_root);
    if (relative.empty() || relative.is_absolute() ||
        relative.has_root_name() || relative.has_root_directory()) {
        return false;
    }
    for (const auto& component : relative) {
        if (component == "..") return false;
    }
    return true;
}
class ScopedImportedMediaFile final {
public:
    explicit ScopedImportedMediaFile(std::filesystem::path path)
        : path_(std::move(path)) {}

    ScopedImportedMediaFile(const ScopedImportedMediaFile&) = delete;
    ScopedImportedMediaFile& operator=(const ScopedImportedMediaFile&) = delete;

    ~ScopedImportedMediaFile() {
        if (!committed_ && !path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove(path_, ignored);
        }
    }

    void commit() noexcept { committed_ = true; }

private:
    std::filesystem::path path_;
    bool committed_{false};
};

} // namespace

core::Result<std::unique_ptr<AudioApplication>> AudioApplication::create(
    std::unique_ptr<audio::IAudioDeviceBackend> backend,
    std::unique_ptr<audio::IAudioProcessor> processor,
    audio::AudioDeviceConfig config) {
    if (!backend || !processor) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application requires both a device backend and a processor.");
    }
    if (!config.is_valid()) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application configuration is invalid.");
    }

    try {
        auto application = std::unique_ptr<AudioApplication>(new AudioApplication());
        application->audio_service_ = std::make_shared<audio::AudioRuntimeService>(
            std::move(backend), std::move(processor), config);

        const auto registration = application->application_.add_service(
            application->audio_service_);
        if (!registration) {
            return core::Result<std::unique_ptr<AudioApplication>>::failure(
                registration.error().code, registration.error().message);
        }

        return core::Result<std::unique_ptr<AudioApplication>>::success(
            std::move(application));
    } catch (const std::exception& exception) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to compose audio application: ") + exception.what());
    } catch (...) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::Internal,
            "Unable to compose audio application due to an unknown exception.");
    }
}

core::Result<std::unique_ptr<AudioApplication>> AudioApplication::create_default(
    std::unique_ptr<audio::IAudioProcessor> processor,
    audio::AudioDeviceConfig config,
    std::wstring endpoint_id,
    std::wstring capture_endpoint_id) {
    if (!processor) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application requires a processor.");
    }
    if (!config.is_valid()) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application configuration is invalid.");
    }

    auto backend = platform::create_default_audio_backend(
        std::move(endpoint_id), std::move(capture_endpoint_id));
    if (!backend) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            backend.error().code, backend.error().message);
    }

    return create(std::move(backend).value(), std::move(processor), config);
}

core::Result<std::unique_ptr<AudioApplication>> AudioApplication::create_for_project(
    std::unique_ptr<audio::IAudioDeviceBackend> backend,
    const std::filesystem::path& project_file,
    audio::AudioDeviceConfig config,
    audio::AudioDecodeOptions decode_options,
    std::size_t max_total_decoded_bytes) {
    if (!backend) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Opening a project requires an audio device backend.");
    }
    if (!config.is_valid()) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application configuration is invalid.");
    }

    try {
        const auto resolved_path = canonical_project_file(project_file);
        if (!resolved_path) {
            return core::Result<std::unique_ptr<AudioApplication>>::failure(
                resolved_path.error().code, resolved_path.error().message);
        }

        auto document = projects::ProjectStore::load(resolved_path.value());
        if (!document) {
            return core::Result<std::unique_ptr<AudioApplication>>::failure(
                document.error().code, document.error().message);
        }

        auto decoded_assets = projects::ProjectMediaAssetLoader::load(
            resolved_path.value().parent_path(),
            document.value(),
            decode_options,
            max_total_decoded_bytes);
        if (!decoded_assets) {
            return core::Result<std::unique_ptr<AudioApplication>>::failure(
                decoded_assets.error().code, decoded_assets.error().message);
        }

        auto runtime_graph = projects::ProjectAudioGraphFactory::build(
            document.value(), decoded_assets.value());
        if (!runtime_graph) {
            return core::Result<std::unique_ptr<AudioApplication>>::failure(
                runtime_graph.error().code, runtime_graph.error().message);
        }

        auto graph = std::move(runtime_graph).value();
        auto* graph_processor = graph.processor.get();
        auto composed = create(
            std::move(backend), std::move(graph.processor), config);
        if (!composed) {
            return composed;
        }

        auto application = std::move(composed).value();
        application->master_mixer_ = graph.master_mixer;
        application->graph_processor_ = graph_processor;
        application->input_recorder_ =
            std::make_unique<audio::AudioInputRecorder>();
        application->waveform_session_generation_ =
            allocate_waveform_session_generation();
        application->project_file_ = resolved_path.value();
        application->project_document_ = std::move(document).value();
        application->decoded_assets_ = std::move(decoded_assets).value();
        application->runtime_tracks_ = std::move(graph.tracks);

        return core::Result<std::unique_ptr<AudioApplication>>::success(
            std::move(application));
    } catch (const std::exception& exception) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to open project session: ") + exception.what());
    } catch (...) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::Internal,
            "Unable to open project session due to an unknown exception.");
    }
}

core::Result<std::unique_ptr<AudioApplication>> AudioApplication::create_default_for_project(
    const std::filesystem::path& project_file,
    audio::AudioDeviceConfig config,
    std::wstring endpoint_id,
    audio::AudioDecodeOptions decode_options,
    std::size_t max_total_decoded_bytes,
    std::wstring capture_endpoint_id) {
    if (!config.is_valid()) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application configuration is invalid.");
    }

    auto backend = platform::create_default_audio_backend(
        std::move(endpoint_id), std::move(capture_endpoint_id));
    if (!backend) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            backend.error().code, backend.error().message);
    }

    return create_for_project(
        std::move(backend).value(),
        project_file,
        config,
        decode_options,
        max_total_decoded_bytes);
}

AudioApplication::~AudioApplication() {
    (void)stop();
}

core::Result<void> AudioApplication::start() {
    // AudioEngine can report Failed after an asynchronous WASAPI runtime error
    // while core::Application still owns a Running service lifecycle. UI callers
    // correctly consult audio_state(), so reconcile the outer lifecycle before
    // attempting another start instead of returning the stale "start from
    // stopped state" error.
    const auto application_state = application_.state();
    const auto runtime_state = audio_state();
    const bool lifecycle_mismatch =
        (application_state == core::ApplicationState::Running &&
            runtime_state != audio::AudioEngineState::Running) ||
        (application_state == core::ApplicationState::Stopped &&
            runtime_state != audio::AudioEngineState::Stopped);
    if (lifecycle_mismatch) {
        const bool recording_was_active = is_recording();

        // Use the public stop path so a failed runtime also detaches and
        // finalizes an active recorder before the graph/backend is restarted.
        const auto stopped = stop();

        // A failed take must be reported and must not be silently followed by
        // a fresh session. For non-recording sessions, a backend stop error is
        // recoverable only when both lifecycle layers reached Stopped.
        if (recording_was_active && !stopped) return stopped;

        if (application_.state() != core::ApplicationState::Stopped ||
            audio_state() != audio::AudioEngineState::Stopped) {
            if (!stopped) return stopped;
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState,
                "The previous audio session could not be fully stopped; restart was cancelled.");
        }
    }

    return application_.start();
}

core::Result<void> AudioApplication::stop_audio_runtime() {
    auto stopped = application_.stop();
    // Reconcile a stale outer lifecycle with a still-active or failed engine.
    if (application_.state() == core::ApplicationState::Stopped &&
        audio_state() != audio::AudioEngineState::Stopped && audio_service_) {
        const auto runtime_stopped = audio_service_->stop();
        if (!runtime_stopped) return runtime_stopped;
    }
    return stopped;
}

core::Result<void> AudioApplication::stop() {
    if (input_recorder_ && input_recorder_->has_session()) {
        bool backend_failed =
            audio_state() == audio::AudioEngineState::Failed;
        if (graph_processor_ != nullptr) {
            graph_processor_->set_input_recorder(nullptr);
        }
        backend_failed = backend_failed ||
            audio_state() == audio::AudioEngineState::Failed;
        if (backend_failed) input_recorder_->invalidate_due_to_backend_failure();
        const auto application_stop = stop_audio_runtime();
        if (!application_stop) {
            input_recorder_->invalidate_due_to_backend_failure();
        }
        const auto recording = input_recorder_->stop();
        if (!recording) {
            std::string message = recording.error().message;
            if (!application_stop) {
                message += " Audio shutdown also reported: " +
                    application_stop.error().message;
            }
            return core::Result<void>::failure(
                recording.error().code, std::move(message));
        }
        return core::Result<void>::success();
    }
    return stop_audio_runtime();
}

core::Result<void> AudioApplication::start_audio_recording(
    const std::filesystem::path& destination) {
    if (!project_document_ || graph_processor_ == nullptr || !input_recorder_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Recording requires an open project audio graph.");
    }
    if (audio_state() != audio::AudioEngineState::Running) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Start the audio engine before starting an input recording.");
    }
    if (input_recorder_->has_session()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "A recording session is already active; finalize it before starting another.");
    }

    const auto config = audio_config();
    if (config.input_channels == 0U) {
        return core::Result<void>::failure(
            core::ErrorCode::Backend,
            "The active audio configuration has no capture input channels. Recreate the "
            "application with input_channels set to one or two and a capture-capable endpoint.");
    }
    if (config.input_channels > audio::AudioInputRecorder::maximum_channels ||
        config.sample_rate < 8000.0 || config.sample_rate > 384000.0 ||
        static_cast<double>(static_cast<std::uint32_t>(config.sample_rate)) !=
            config.sample_rate) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "The active device format is not supported by the WAV input recorder.");
    }

    const auto started = input_recorder_->start(
        destination,
        static_cast<std::uint32_t>(config.sample_rate),
        config.input_channels);
    if (!started) return started;

    graph_processor_->set_input_recorder(input_recorder_.get());
    return core::Result<void>::success();
}

core::Result<audio::AudioRecordingResult>
AudioApplication::stop_audio_recording() {
    if (!input_recorder_ || !input_recorder_->has_session()) {
        return core::Result<audio::AudioRecordingResult>::failure(
            core::ErrorCode::InvalidState,
            "There is no active input recording to stop.");
    }
    bool backend_failed =
        audio_state() == audio::AudioEngineState::Failed;
    if (graph_processor_ != nullptr) {
        graph_processor_->set_input_recorder(nullptr);
    }
    backend_failed = backend_failed ||
        audio_state() == audio::AudioEngineState::Failed;

    core::Result<void> engine_stop = core::Result<void>::success();
    if (backend_failed) {
        input_recorder_->invalidate_due_to_backend_failure();
        engine_stop = stop_audio_runtime();
        if (!engine_stop) {
            input_recorder_->invalidate_due_to_backend_failure();
        }
    }

    auto recording = input_recorder_->stop();
    if (!recording) {
        if (!engine_stop) {
            return core::Result<audio::AudioRecordingResult>::failure(
                recording.error().code,
                recording.error().message + " Audio shutdown also reported: " +
                    engine_stop.error().message);
        }
        return recording;
    }

    if (backend_failed || !engine_stop) {
        return core::Result<audio::AudioRecordingResult>::failure(
            core::ErrorCode::Backend,
            "Recording was discarded because the audio engine failed. No WAV was published.");
    }
    return recording;
}

core::Result<projects::MediaAssetReference>
AudioApplication::stop_audio_recording_to_track(
    std::string_view track_id,
    std::string region_id,
    std::uint64_t timeline_start_frame) {
    using Result = core::Result<projects::MediaAssetReference>;
    try {

    if (!project_document_ || !input_recorder_ ||
        !input_recorder_->has_session() || graph_processor_ == nullptr) {
        return Result::failure(
            core::ErrorCode::InvalidState,
            "An active project recording is required before creating a timeline take.");
    }
    if (track_id.empty() || region_id.empty()) {
        return Result::failure(
            core::ErrorCode::InvalidArgument,
            "A target track ID and a unique region ID are required.");
    }

    const auto target_track = std::find_if(
        project_document_->tracks.begin(),
        project_document_->tracks.end(),
        [track_id](const projects::TrackDefinition& track) {
            return track.id == track_id;
        });
    if (target_track == project_document_->tracks.end()) {
        return Result::failure(
            core::ErrorCode::InvalidArgument,
            "The target recording track does not exist in the active project.");
    }
    const bool region_id_in_use = std::any_of(
        project_document_->tracks.begin(),
        project_document_->tracks.end(),
        [&region_id](const projects::TrackDefinition& track) {
            return std::any_of(
                track.regions.begin(), track.regions.end(),
                [&region_id](const projects::ClipRegionDefinition& region) {
                    return region.id == region_id;
                });
        });
    if (region_id_in_use) {
        return Result::failure(
            core::ErrorCode::InvalidArgument,
            "The requested recording region ID is already in use.");
    }

    bool backend_failed =
        audio_state() == audio::AudioEngineState::Failed;
    graph_processor_->set_input_recorder(nullptr);
    backend_failed = backend_failed ||
        audio_state() == audio::AudioEngineState::Failed;
    if (backend_failed) {
        input_recorder_->invalidate_due_to_backend_failure();
    }
    const auto stopped = stop_audio_runtime();
    if (backend_failed || !stopped) {
        input_recorder_->invalidate_due_to_backend_failure();
    }
    const auto recording = input_recorder_->stop();
    if (!recording) {
        std::string message = recording.error().message;
        if (!stopped) {
            message += " Audio shutdown also reported: " + stopped.error().message;
        }
        return Result::failure(recording.error().code, std::move(message));
    }
    if (backend_failed || !stopped) {
        return Result::failure(
            backend_failed ? core::ErrorCode::Backend : stopped.error().code,
            "Recording was discarded because the audio engine failed or did not shut down cleanly. No WAV was published.");
    }
    if (recording.value().frame_count == 0U) {
        return Result::failure(
            core::ErrorCode::Validation,
            "An empty recording cannot be inserted as a timeline region.");
    }

    const auto project_rate =
        static_cast<std::uint64_t>(project_document_->settings.sample_rate);
    const auto source_rate =
        static_cast<std::uint64_t>(recording.value().sample_rate);
    if (project_rate == 0U || source_rate == 0U) {
        return Result::failure(
            core::ErrorCode::Validation,
            "Project or recording sample rate is invalid.");
    }

    const auto whole_seconds = recording.value().frame_count / source_rate;
    const auto remaining_frames = recording.value().frame_count % source_rate;
    if (whole_seconds >
        std::numeric_limits<std::uint64_t>::max() / project_rate) {
        return Result::failure(
            core::ErrorCode::Validation,
            "The recorded take is too long to map onto the project timeline.");
    }

    const auto whole_project_frames = whole_seconds * project_rate;
    if (remaining_frames >
        std::numeric_limits<std::uint64_t>::max() / project_rate) {
        return Result::failure(
            core::ErrorCode::Validation,
            "The recorded take's fractional duration overflows timeline conversion.");
    }
    const auto fractional_project_frames =
        (remaining_frames * project_rate) / source_rate;
    if (whole_project_frames >
        std::numeric_limits<std::uint64_t>::max() - fractional_project_frames) {
        return Result::failure(
            core::ErrorCode::Validation,
            "The recorded take length overflows the project timeline frame range.");
    }

    // Timeline duration is quantized to project frames. Floor conversion
    // ensures the clip's mapped source interval never extends beyond the
    // exact recorded frame count; the discarded remainder is below one
    // project frame and cannot be represented by this timeline model.
    const auto timeline_length =
        whole_project_frames + fractional_project_frames;
    if (timeline_length == 0U ||
        timeline_start_frame >
            std::numeric_limits<std::uint64_t>::max() - timeline_length) {
        return Result::failure(
            core::ErrorCode::Validation,
            "The requested recording position and duration exceed the timeline frame range.");
    }

    // Validate the full candidate mutation before importing/copying media.
    // This catches duplicate IDs, frame bounds and region/source consistency
    // without leaving an orphaned project asset on a rejected take.
    auto candidate_document = *project_document_;
    std::string validation_asset_id;
    for (std::uint32_t attempt = 0U; attempt < 32U; ++attempt) {
        validation_asset_id = "recording-preflight-" + std::to_string(attempt);
        const bool in_use = std::any_of(
            candidate_document.assets.begin(),
            candidate_document.assets.end(),
            [&validation_asset_id](const projects::MediaAssetReference& asset) {
                return asset.id == validation_asset_id;
            });
        if (!in_use) break;
        validation_asset_id.clear();
    }
    if (validation_asset_id.empty()) {
        return Result::failure(
            core::ErrorCode::Internal,
            "Unable to allocate a unique recording preflight asset ID.");
    }

    projects::MediaAssetReference candidate_asset{
        validation_asset_id,
        (std::filesystem::path("Media") / "Imported" /
            (validation_asset_id + ".wav")).generic_string(),
        recording.value().sample_rate,
        recording.value().channel_count,
        static_cast<double>(recording.value().frame_count) /
            static_cast<double>(recording.value().sample_rate)
    };
    candidate_document.assets.push_back(candidate_asset);

    const auto candidate_track = std::find_if(
        candidate_document.tracks.begin(),
        candidate_document.tracks.end(),
        [track_id](const projects::TrackDefinition& track) {
            return track.id == track_id;
        });
    if (candidate_track == candidate_document.tracks.end()) {
        return Result::failure(
            core::ErrorCode::InvalidState,
            "The target recording track is no longer available.");
    }

    projects::ClipRegionDefinition candidate_region;
    candidate_region.id = region_id;
    candidate_region.asset_id = validation_asset_id;
    candidate_region.timeline_start_frame = timeline_start_frame;
    candidate_region.source_start_frame = 0U;
    candidate_region.length_frames = timeline_length;
    candidate_track->regions.push_back(std::move(candidate_region));

    const auto candidate_validation =
        projects::ProjectCodec::validate(candidate_document);
    if (!candidate_validation) {
        return Result::failure(
            candidate_validation.error().code,
            "Recorded take cannot be placed on the requested project timeline: " +
                candidate_validation.error().message);
    }

    const auto imported = import_audio_asset(recording.value().output_file);
    if (!imported) {
        return Result::failure(imported.error().code, imported.error().message);
    }

    projects::ClipRegionDefinition region;
    region.id = std::move(region_id);
    region.asset_id = imported.value().id;
    region.timeline_start_frame = timeline_start_frame;
    region.source_start_frame = 0U;
    region.length_frames = timeline_length;

    const auto inserted = add_timeline_region(track_id, std::move(region));
    if (!inserted) {
        return Result::failure(inserted.error().code, inserted.error().message);
    }
    const auto saved = save_project();
    if (!saved) {
        return Result::failure(saved.error().code, saved.error().message);
    }

    return Result::success(imported.value());
    } catch (const std::bad_alloc&) {
        return Result::failure(
            core::ErrorCode::Internal,
            "Insufficient memory while finalizing a recording into the project timeline.");
    } catch (const std::exception& exception) {
        return Result::failure(
            core::ErrorCode::Internal,
            std::string("Unable to finalize the recording into the project: ") +
                exception.what());
    } catch (...) {
        return Result::failure(
            core::ErrorCode::Internal,
            "Unable to finalize the recording into the project due to an unknown exception.");
    }
}
bool AudioApplication::is_recording() const noexcept {
    return input_recorder_ != nullptr && input_recorder_->is_recording();
}

core::Result<void> AudioApplication::replace_project(
    const std::filesystem::path& project_file,
    audio::AudioDecodeOptions decode_options,
    std::size_t max_total_decoded_bytes) {
    if (!audio_service_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Audio runtime service is not available.");
    }
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before replacing the project.");
    }
    if (input_recorder_ && input_recorder_->has_session()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Finalize the active recording before replacing the project.");
    }

    try {
        // Prepare the complete new session before changing the currently
        // owned processor. A load/decode/build error leaves the old session
        // untouched.
        const auto resolved_path = canonical_project_file(project_file);
        if (!resolved_path) {
            return core::Result<void>::failure(
                resolved_path.error().code, resolved_path.error().message);
        }

        auto document = projects::ProjectStore::load(resolved_path.value());
        if (!document) {
            return core::Result<void>::failure(
                document.error().code, document.error().message);
        }

        auto decoded_assets = projects::ProjectMediaAssetLoader::load(
            resolved_path.value().parent_path(),
            document.value(),
            decode_options,
            max_total_decoded_bytes);
        if (!decoded_assets) {
            return core::Result<void>::failure(
                decoded_assets.error().code, decoded_assets.error().message);
        }

        auto runtime_graph = projects::ProjectAudioGraphFactory::build(
            document.value(), decoded_assets.value());
        if (!runtime_graph) {
            return core::Result<void>::failure(
                runtime_graph.error().code, runtime_graph.error().message);
        }

        auto graph = std::move(runtime_graph).value();
        auto* replacement_graph = graph.processor.get();

        // Stage every potentially allocating session value before the service
        // drops the old processor. The final swaps only publish prepared state.
        auto replacement_path = resolved_path.value();
        std::optional<projects::ProjectDocument> replacement_document(
            std::move(document).value());
        auto replacement_assets = std::move(decoded_assets).value();
        auto replacement_tracks = std::move(graph.tracks);
        auto* replacement_master = graph.master_mixer;

        if (graph_processor_ != nullptr) {
            graph_processor_->set_input_recorder(nullptr);
        }
        const auto replaced = audio_service_->replace_processor(
            std::move(graph.processor));
        if (!replaced) {
            return replaced;
        }

        // Do not publish a waveform result produced from the previous project's
        // media into the newly opened project session.
        waveform_analysis_service_.reset();

        // The service has destroyed its stopped AudioEngine and now owns the
        // new graph. Publish the new non-owning pointers and staged session.
        project_file_.swap(replacement_path);
        project_document_.swap(replacement_document);
        decoded_assets_.swap(replacement_assets);
        runtime_tracks_.swap(replacement_tracks);
        master_mixer_ = replacement_master;
        graph_processor_ = replacement_graph;
        waveform_session_generation_ = allocate_waveform_session_generation();
        return core::Result<void>::success();
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to replace project session: ") + exception.what());
    } catch (...) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Unable to replace project session due to an unknown exception.");
    }
}


core::Result<projects::MediaAssetReference> AudioApplication::import_wav_asset(
    const std::filesystem::path& source_file,
    audio::WavDecodeOptions decode_options,
    std::size_t max_total_decoded_bytes) {
    if (!audio::is_wav_file_extension(source_file)) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::InvalidArgument,
            "The WAV-only import entry point requires a .wav file.");
    }
    return import_audio_asset(
        source_file, decode_options, max_total_decoded_bytes);
}

core::Result<projects::MediaAssetReference> AudioApplication::import_audio_asset(
    const std::filesystem::path& source_file,
    audio::AudioDecodeOptions decode_options,
    std::size_t max_total_decoded_bytes) {
    if (!project_document_ || project_file_.empty()) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::InvalidState,
            "A loaded project is required before importing media.");
    }
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before importing media.");
    }
    if (source_file.empty() ||
        !audio::is_supported_audio_file_extension(source_file)) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::InvalidArgument,
            "This audio format is not supported by the decoders available in this build.");
    }
    auto normalized_extension = source_file.extension().string();
    std::transform(
        normalized_extension.begin(), normalized_extension.end(),
        normalized_extension.begin(),
        [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        });
    if (max_total_decoded_bytes == 0U) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::InvalidArgument,
            "The aggregate decoded-audio memory limit must be greater than zero.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<projects::MediaAssetReference>::failure(
            snapshot.error().code, snapshot.error().message);
    }

    if (decode_options.max_file_bytes == 0U ||
        decode_options.max_decoded_bytes == 0U ||
        decode_options.max_channels == 0U || decode_options.max_channels > 64U) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio decoder limits must be non-zero and max_channels cannot exceed 64.");
    }

    try {
        std::error_code error;
        const auto canonical_source = std::filesystem::canonical(source_file, error);
        if (error) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Io,
                "Unable to resolve the source audio file: " + error.message());
        }
        if (!std::filesystem::is_regular_file(canonical_source, error) || error) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Validation,
                "The selected media source must be a regular file.");
        }
        const auto source_size = std::filesystem::file_size(canonical_source, error);
        if (error) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Io,
                "Unable to inspect the source audio file size: " + error.message());
        }
        if (source_size > decode_options.max_file_bytes) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Validation,
                "The source audio exceeds the configured input-size limit.");
        }

        const auto canonical_root = std::filesystem::canonical(
            project_file_.parent_path(), error);
        if (error || !std::filesystem::is_directory(canonical_root, error) || error) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Io,
                "Unable to resolve the active project media directory.");
        }

        const auto import_directory =
            canonical_root / "Media" / "Imported";
        std::filesystem::create_directories(import_directory, error);
        if (error) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Io,
                "Unable to create the project import directory: " + error.message());
        }

        const auto canonical_import_directory =
            std::filesystem::canonical(import_directory, error);
        if (error || !std::filesystem::is_directory(
                canonical_import_directory, error) || error) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Io,
                "Unable to resolve the project import directory.");
        }
        if (!is_path_within_root(canonical_import_directory, canonical_root)) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Validation,
                "The project import directory resolves outside the project root.");
        }

        auto document = std::move(snapshot).value();
        std::string asset_id;
        std::filesystem::path destination;
        bool copied = false;

        for (std::size_t attempt = 0U; attempt < 128U; ++attempt) {
            const auto ticks = std::chrono::steady_clock::now()
                .time_since_epoch().count();
            const auto sequence = g_media_import_sequence.fetch_add(
                1U, std::memory_order_relaxed);
            asset_id = "asset-import-" + std::to_string(ticks) + "-" +
                std::to_string(sequence);

            const bool duplicate_id = std::any_of(
                document.assets.begin(), document.assets.end(),
                [&asset_id](const projects::MediaAssetReference& asset) {
                    return asset.id == asset_id;
                });
            if (duplicate_id) continue;

            destination = canonical_import_directory / (asset_id + normalized_extension);
            error.clear();
            const bool already_exists = std::filesystem::exists(destination, error);
            if (error) {
                return core::Result<projects::MediaAssetReference>::failure(
                    core::ErrorCode::Io,
                    "Unable to inspect the generated media destination: " + error.message());
            }
            if (already_exists) continue;

            error.clear();
            copied = std::filesystem::copy_file(
                canonical_source,
                destination,
                std::filesystem::copy_options::none,
                error);
            if (copied) break;
            if (error == std::errc::file_exists) continue;
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Io,
                "Unable to copy the audio into the project: " + error.message());
        }

        if (!copied) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Internal,
                "Unable to allocate a unique project media asset name.");
        }

        ScopedImportedMediaFile staged_file(destination);

        const auto canonical_destination =
            std::filesystem::canonical(destination, error);
        if (error || !is_path_within_root(canonical_destination, canonical_root) ||
            !std::filesystem::is_regular_file(canonical_destination, error) || error) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Validation,
                "The imported media destination failed project-root containment checks.");
        }
        const auto copied_size = std::filesystem::file_size(
            canonical_destination, error);
        if (error || copied_size != source_size ||
            copied_size > decode_options.max_file_bytes) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Validation,
                "The source audio file changed during import or the copied file exceeds its size limit.");
        }

        auto decoded = audio::decode_audio_file(canonical_destination, decode_options);
        if (!decoded) {
            return core::Result<projects::MediaAssetReference>::failure(
                decoded.error().code,
                "The selected file is not a supported audio asset: " +
                    decoded.error().message);
        }
        const auto& clip = decoded.value();
        if (!clip.is_valid() || clip.channel_count == 0U || clip.channel_count > 2U) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Validation,
                "The current project playback graph accepts mono or stereo decoded audio only.");
        }

        std::size_t existing_decoded_bytes = 0U;
        std::unordered_set<const audio::DecodedAudioClip*> counted_assets;
        for (const auto& [existing_id, existing_clip] : decoded_assets_) {
            (void)existing_id;
            if (existing_clip == nullptr ||
                !counted_assets.insert(existing_clip.get()).second) {
                continue;
            }
            const auto existing_samples =
                existing_clip->interleaved_samples.size();
            if (existing_samples >
                (max_total_decoded_bytes - existing_decoded_bytes) / sizeof(float)) {
                return core::Result<projects::MediaAssetReference>::failure(
                    core::ErrorCode::Validation,
                    "The active project already exceeds the configured aggregate decoded-audio memory limit.");
            }
            existing_decoded_bytes += existing_samples * sizeof(float);
        }

        const auto sample_count = clip.interleaved_samples.size();
        const auto remaining_decoded_bytes =
            max_total_decoded_bytes - existing_decoded_bytes;
        if (sample_count > remaining_decoded_bytes / sizeof(float)) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::Validation,
                "The imported audio exceeds the configured aggregate decoded-audio memory limit.");
        }

        projects::MediaAssetReference imported_asset{
            asset_id,
            (std::filesystem::path("Media") / "Imported" /
                (asset_id + normalized_extension)).generic_string(),
            clip.sample_rate,
            clip.channel_count,
            static_cast<double>(clip.frame_count) /
                static_cast<double>(clip.sample_rate)
        };

        document.assets.push_back(imported_asset);
        const auto validation = projects::ProjectCodec::validate(document);
        if (!validation) {
            return core::Result<projects::MediaAssetReference>::failure(
                validation.error().code, validation.error().message);
        }

        if (application_.state() != core::ApplicationState::Stopped ||
            audio_state() != audio::AudioEngineState::Stopped) {
            return core::Result<projects::MediaAssetReference>::failure(
                core::ErrorCode::InvalidState,
                "The audio engine started while the media import was being prepared.");
        }

        // The newly registered asset is not yet referenced by a timeline
        // region, so the active audio graph does not need rebuilding. When a
        // region references it, rebuild_project_session() loads and validates
        // this file with the normal project-root and aggregate-budget checks.
        std::optional<projects::ProjectDocument> replacement_document(
            std::move(document));
        project_document_.swap(replacement_document);
        staged_file.commit();
        return core::Result<projects::MediaAssetReference>::success(
            std::move(imported_asset));
    } catch (const std::bad_alloc&) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory while importing the audio asset.");
    } catch (const std::exception& exception) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::Internal,
            std::string("Audio media import failed: ") + exception.what());
    } catch (...) {
        return core::Result<projects::MediaAssetReference>::failure(
            core::ErrorCode::Internal,
            "Audio media import failed with an unknown exception.");
    }
}

core::Result<void> AudioApplication::save_project() {
    try {
        auto snapshot = snapshot_project_document();
        if (!snapshot) {
            return core::Result<void>::failure(
                snapshot.error().code, snapshot.error().message);
        }
        auto updated_document = std::move(snapshot).value();
        const auto saved = projects::ProjectStore::save(project_file_, updated_document);
        if (!saved) return saved;

        project_document_ = std::move(updated_document);
        return core::Result<void>::success();
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to save project session: ") + exception.what());
    } catch (...) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Unable to save project session due to an unknown exception.");
    }
}

core::Result<exporting::WavExportResult> AudioApplication::export_project_wav(
    const std::filesystem::path& destination,
    exporting::WavExportOptions options,
    std::stop_token stop_token,
    exporting::WavExportProgressCallback progress) {
    const auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<exporting::WavExportResult>::failure(
            snapshot.error().code, snapshot.error().message);
    }

    return exporting::WavProjectExporter::export_project(
        destination,
        snapshot.value(),
        decoded_assets_,
        options,
        stop_token,
        std::move(progress));
}

core::Result<projects::ProjectDocument>
AudioApplication::snapshot_project_document() const {
    if (!project_document_ || project_file_.empty()) {
        return core::Result<projects::ProjectDocument>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    if (master_mixer_ == nullptr) {
        return core::Result<projects::ProjectDocument>::failure(
            core::ErrorCode::Internal,
            "The active project graph is missing its master mixer binding.");
    }

    try {
        auto document = *project_document_;
        document.master_mix.gain_db =
            std::clamp(master_mixer_->gain_db(), -90.0F, 12.0F);
        document.master_mix.pan =
            std::clamp(master_mixer_->pan(), -1.0F, 1.0F);
        document.master_mix.muted = master_mixer_->muted();

        for (auto& track : document.tracks) {
            const auto* binding = find_runtime_binding(track.id);
            if (binding == nullptr || binding->mixer == nullptr) {
                return core::Result<projects::ProjectDocument>::failure(
                    core::ErrorCode::Internal,
                    "A project track is missing its runtime mixer binding: " + track.id);
            }
            track.gain_db = std::clamp(binding->mixer->gain_db(), -90.0F, 12.0F);
            track.pan = std::clamp(binding->mixer->pan(), -1.0F, 1.0F);
            track.muted = binding->mixer->muted();
            track.solo = binding->mixer->solo();
            if (binding->equalizer == nullptr) {
                return core::Result<projects::ProjectDocument>::failure(
                    core::ErrorCode::Internal,
                    "A project track is missing its runtime equalizer binding: " + track.id);
            }
            for (std::size_t band_index = 0U;
                 band_index < projects::kProjectEqualizerBandCount;
                 ++band_index) {
                const auto settings = binding->equalizer->band(band_index);
                if (!settings.has_value()) {
                    return core::Result<projects::ProjectDocument>::failure(
                        core::ErrorCode::Internal,
                        "Unable to obtain a consistent EQ settings snapshot for track: " + track.id);
                }
                track.equalizer_bands[band_index] = {
                    settings->enabled,
                    settings->frequency_hz,
                    settings->gain_db,
                    settings->q
                };
            }
        }

        return core::Result<projects::ProjectDocument>::success(std::move(document));
    } catch (const std::exception& exception) {
        return core::Result<projects::ProjectDocument>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to snapshot project session: ") + exception.what());
    } catch (...) {
        return core::Result<projects::ProjectDocument>::failure(
            core::ErrorCode::Internal,
            "Unable to snapshot project session due to an unknown exception.");
    }
}

core::Result<void> AudioApplication::rebuild_project_session(
    projects::ProjectDocument document,
    audio::AudioDecodeOptions decode_options,
    std::size_t max_total_decoded_bytes) {
    if (!audio_service_ || !project_document_ || project_file_.empty()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "An existing project session is required before editing its timeline.");
    }
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before editing timeline regions.");
    }
    if (input_recorder_ && input_recorder_->has_session()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Finalize the active recording before rebuilding the project audio graph.");
    }

    try {
        const auto validation = projects::ProjectCodec::validate(document);
        if (!validation) {
            return validation;
        }

        auto decoded_assets = projects::ProjectMediaAssetLoader::load(
            project_file_.parent_path(),
            document,
            decode_options,
            max_total_decoded_bytes);
        if (!decoded_assets) {
            return core::Result<void>::failure(
                decoded_assets.error().code, decoded_assets.error().message);
        }

        auto runtime_graph = projects::ProjectAudioGraphFactory::build(
            document, decoded_assets.value());
        if (!runtime_graph) {
            return core::Result<void>::failure(
                runtime_graph.error().code, runtime_graph.error().message);
        }

        auto graph = std::move(runtime_graph).value();
        auto* replacement_graph = graph.processor.get();

        // Stage all potentially allocating state before destroying the old
        // engine/processor. Only non-throwing swaps remain after replacement.
        std::optional<projects::ProjectDocument> replacement_document(
            std::move(document));
        auto replacement_assets = std::move(decoded_assets).value();
        auto replacement_tracks = std::move(graph.tracks);
        auto* replacement_master = graph.master_mixer;

        if (application_.state() != core::ApplicationState::Stopped ||
            audio_state() != audio::AudioEngineState::Stopped) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState,
                "The audio engine started while the timeline edit was being prepared.");
        }

        const auto replaced = audio_service_->replace_processor(
            std::move(graph.processor));
        if (!replaced) {
            return replaced;
        }

        // Rebuilt media can differ from the prior decoded snapshot. Drop
        // in-flight and completed analyses tied to the previous snapshot.
        waveform_analysis_service_.reset();

        project_document_.swap(replacement_document);
        decoded_assets_.swap(replacement_assets);
        runtime_tracks_.swap(replacement_tracks);
        master_mixer_ = replacement_master;
        graph_processor_ = replacement_graph;
        waveform_session_generation_ = allocate_waveform_session_generation();
        return core::Result<void>::success();
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to rebuild edited project timeline: ") + exception.what());
    } catch (...) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Unable to rebuild edited project timeline due to an unknown exception.");
    }
}

core::Result<void> AudioApplication::add_track(
    projects::TrackDefinition track) {
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before changing project tracks.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<void>::failure(
            snapshot.error().code, snapshot.error().message);
    }
    auto document = std::move(snapshot).value();
    try {
        document.tracks.push_back(std::move(track));
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to stage a new project track: ") + exception.what());
    }

    return rebuild_project_session(std::move(document));
}

core::Result<void> AudioApplication::rename_track(
    std::string_view track_id, std::string name) {
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before changing project tracks.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<void>::failure(
            snapshot.error().code, snapshot.error().message);
    }
    auto document = std::move(snapshot).value();
    const auto track = std::find_if(
        document.tracks.begin(), document.tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == document.tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }

    track->name = std::move(name);
    return rebuild_project_session(std::move(document));
}

core::Result<void> AudioApplication::remove_track(std::string_view track_id) {
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before changing project tracks.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<void>::failure(
            snapshot.error().code, snapshot.error().message);
    }
    auto document = std::move(snapshot).value();
    const auto track = std::find_if(
        document.tracks.begin(), document.tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == document.tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }

    document.tracks.erase(track);
    return rebuild_project_session(std::move(document));
}

std::optional<std::string> AudioApplication::track_name(
    std::string_view track_id) const {
    if (!project_document_) return std::nullopt;
    const auto track = std::find_if(
        project_document_->tracks.begin(), project_document_->tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == project_document_->tracks.end()) return std::nullopt;
    return track->name;
}

core::Result<void> AudioApplication::add_timeline_region(
    std::string_view track_id,
    projects::ClipRegionDefinition region) {
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before editing timeline regions.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<void>::failure(
            snapshot.error().code, snapshot.error().message);
    }
    auto document = std::move(snapshot).value();
    const auto track = std::find_if(
        document.tracks.begin(), document.tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == document.tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }

    try {
        track->regions.push_back(std::move(region));
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to stage a new timeline region: ") + exception.what());
    }

    return rebuild_project_session(std::move(document));
}

core::Result<void> AudioApplication::update_timeline_region(
    std::string_view track_id,
    std::string_view region_id,
    std::uint64_t timeline_start_frame,
    std::uint64_t source_start_frame,
    std::uint64_t length_frames) {
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before editing timeline regions.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<void>::failure(
            snapshot.error().code, snapshot.error().message);
    }
    auto document = std::move(snapshot).value();
    const auto track = std::find_if(
        document.tracks.begin(), document.tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == document.tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }

    const auto region = std::find_if(
        track->regions.begin(), track->regions.end(),
        [region_id](const projects::ClipRegionDefinition& item) {
            return item.id == region_id;
        });
    if (region == track->regions.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested timeline region ID does not exist on this track.");
    }

    region->timeline_start_frame = timeline_start_frame;
    region->source_start_frame = source_start_frame;
    region->length_frames = length_frames;
    return rebuild_project_session(std::move(document));
}

core::Result<void> AudioApplication::set_timeline_region_processing(
    std::string_view track_id,
    std::string_view region_id,
    float gain_db,
    std::uint64_t fade_in_frames,
    std::uint64_t fade_out_frames) {
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before editing clip processing.");
    }

    if (!std::isfinite(gain_db) || gain_db < -90.0F || gain_db > 12.0F) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Clip region gain must be finite and within [-90, +12] dB.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<void>::failure(
            snapshot.error().code, snapshot.error().message);
    }
    auto document = std::move(snapshot).value();
    const auto track = std::find_if(
        document.tracks.begin(), document.tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == document.tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }

    const auto region = std::find_if(
        track->regions.begin(), track->regions.end(),
        [region_id](const projects::ClipRegionDefinition& item) {
            return item.id == region_id;
        });
    if (region == track->regions.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested timeline region ID does not exist on this track.");
    }

    region->gain_db = gain_db;
    region->fade_in_frames = fade_in_frames;
    region->fade_out_frames = fade_out_frames;
    return rebuild_project_session(std::move(document));
}

core::Result<void> AudioApplication::remove_timeline_region(
    std::string_view track_id,
    std::string_view region_id) {
    if (application_.state() != core::ApplicationState::Stopped ||
        audio_state() != audio::AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Stop the application and audio engine before editing timeline regions.");
    }

    auto snapshot = snapshot_project_document();
    if (!snapshot) {
        return core::Result<void>::failure(
            snapshot.error().code, snapshot.error().message);
    }
    auto document = std::move(snapshot).value();
    const auto track = std::find_if(
        document.tracks.begin(), document.tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == document.tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }

    const auto region = std::find_if(
        track->regions.begin(), track->regions.end(),
        [region_id](const projects::ClipRegionDefinition& item) {
            return item.id == region_id;
        });
    if (region == track->regions.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested timeline region ID does not exist on this track.");
    }
    track->regions.erase(region);
    return rebuild_project_session(std::move(document));
}

std::size_t AudioApplication::track_region_count(
    std::string_view track_id) const noexcept {
    if (!project_document_) return 0U;
    const auto track = std::find_if(
        project_document_->tracks.begin(), project_document_->tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    return track == project_document_->tracks.end() ? 0U : track->regions.size();
}

std::optional<projects::ClipRegionDefinition> AudioApplication::track_region(
    std::string_view track_id,
    std::string_view region_id) const {
    if (!project_document_) return std::nullopt;
    const auto track = std::find_if(
        project_document_->tracks.begin(), project_document_->tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == project_document_->tracks.end()) return std::nullopt;

    const auto region = std::find_if(
        track->regions.begin(), track->regions.end(),
        [region_id](const projects::ClipRegionDefinition& item) {
            return item.id == region_id;
        });
    if (region == track->regions.end()) return std::nullopt;
    return *region;
}

projects::RuntimeTrackBinding* AudioApplication::find_runtime_binding(
    std::string_view track_id) noexcept {
    const auto found = std::find_if(
        runtime_tracks_.begin(), runtime_tracks_.end(),
        [track_id](const projects::RuntimeTrackBinding& binding) {
            return binding.id == track_id;
        });
    return found == runtime_tracks_.end() ? nullptr : &*found;
}

const projects::RuntimeTrackBinding* AudioApplication::find_runtime_binding(
    std::string_view track_id) const noexcept {
    const auto found = std::find_if(
        runtime_tracks_.begin(), runtime_tracks_.end(),
        [track_id](const projects::RuntimeTrackBinding& binding) {
            return binding.id == track_id;
        });
    return found == runtime_tracks_.end() ? nullptr : &*found;
}

audio::AudioTimelineTrackProcessor* AudioApplication::find_timeline_track(
    std::string_view track_id) noexcept {
    const auto* binding = find_runtime_binding(track_id);
    return binding != nullptr ? binding->timeline : nullptr;
}

const audio::AudioTimelineTrackProcessor* AudioApplication::find_timeline_track(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    return binding != nullptr ? binding->timeline : nullptr;
}

core::Result<void> AudioApplication::play_track(std::string_view track_id) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    if (audio_state() != audio::AudioEngineState::Running) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "The audio engine must be running before a track can play.");
    }
    auto* timeline = find_timeline_track(track_id);
    if (timeline == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    return timeline->play();
}

core::Result<void> AudioApplication::pause_track(std::string_view track_id) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    if (audio_state() != audio::AudioEngineState::Running) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "The audio engine must be running before a track can pause.");
    }
    auto* timeline = find_timeline_track(track_id);
    if (timeline == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    return timeline->pause();
}

core::Result<void> AudioApplication::stop_track(std::string_view track_id) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    auto* timeline = find_timeline_track(track_id);
    if (timeline == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    timeline->stop();
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::seek_track_to_frame(
    std::string_view track_id, std::uint64_t frame) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    auto* timeline = find_timeline_track(track_id);
    if (timeline == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    return timeline->seek_to_frame(frame);
}

core::Result<void> AudioApplication::set_project_tempo(
    double beats_per_minute) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    if (!std::isfinite(beats_per_minute) ||
        beats_per_minute < 20.0 || beats_per_minute > 400.0) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Project tempo must be finite and between 20 and 400 BPM.");
    }
    project_document_->settings.tempo_bpm = beats_per_minute;
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::set_track_gain_db(
    std::string_view track_id, float decibels) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    if (!std::isfinite(decibels) || decibels < -90.0F || decibels > 12.0F) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Track gain must be finite and within the mixer range [-90, +12] dB.");
    }
    auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    binding->mixer->set_gain_db(decibels);
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::set_track_pan(
    std::string_view track_id, float pan) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    if (!std::isfinite(pan) || pan < -1.0F || pan > 1.0F) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Track pan must be finite and within [-1, +1].");
    }
    auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    binding->mixer->set_pan(pan);
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::set_track_muted(
    std::string_view track_id, bool muted) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    binding->mixer->set_muted(muted);
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::set_track_solo(
    std::string_view track_id, bool solo) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }
    auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    binding->mixer->set_solo(solo);
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::set_track_input_monitor(
    std::string_view track_id,
    bool enabled,
    std::uint32_t left_input_channel,
    std::uint32_t right_input_channel) {
    if (!project_document_ || graph_processor_ == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "A project audio graph is required before configuring input monitoring.");
    }
    const auto track = std::find_if(
        runtime_tracks_.begin(),
        runtime_tracks_.end(),
        [track_id](const projects::RuntimeTrackBinding& binding) {
            return binding.id == track_id;
        });
    if (track == runtime_tracks_.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist.");
    }
    const auto track_index = static_cast<std::size_t>(
        track - runtime_tracks_.begin());
    return graph_processor_->set_track_input_monitor(
        track_index, enabled, left_input_channel, right_input_channel);
}

std::optional<bool> AudioApplication::track_input_monitor_enabled(
    std::string_view track_id) const noexcept {
    if (graph_processor_ == nullptr) return std::nullopt;
    const auto track = std::find_if(
        runtime_tracks_.begin(),
        runtime_tracks_.end(),
        [track_id](const projects::RuntimeTrackBinding& binding) {
            return binding.id == track_id;
        });
    if (track == runtime_tracks_.end()) return std::nullopt;
    const auto track_index = static_cast<std::size_t>(
        track - runtime_tracks_.begin());
    return graph_processor_->track_input_monitor_enabled(track_index);
}

core::Result<void> AudioApplication::set_track_equalizer_band(
    std::string_view track_id,
    std::size_t band_index,
    const audio::ParametricEqBandSettings& settings) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState, "No project session is loaded.");
    }
    auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->equalizer == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist or has no equalizer.");
    }
    const float project_nyquist_limit = std::min(
        20000.0F,
        static_cast<float>(project_document_->settings.sample_rate) * 0.45F);
    if (settings.enabled && settings.frequency_hz > project_nyquist_limit) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "An enabled EQ band cannot exceed the project's safe Nyquist limit.");
    }
    const auto model_track = std::find_if(
        project_document_->tracks.begin(),
        project_document_->tracks.end(),
        [track_id](const projects::TrackDefinition& track) {
            return track.id == track_id;
        });
    if (model_track == project_document_->tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "The runtime EQ track is missing from the project document.");
    }

    const auto configured = binding->equalizer->set_band(band_index, settings);
    if (!configured) return configured;
    model_track->equalizer_bands[band_index] = {
        settings.enabled, settings.frequency_hz, settings.gain_db, settings.q
    };
    return core::Result<void>::success();
}

std::optional<audio::ParametricEqBandSettings>
AudioApplication::track_equalizer_band(
    std::string_view track_id, std::size_t band_index) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->equalizer == nullptr) return std::nullopt;
    return binding->equalizer->band(band_index);
}

core::Result<void> AudioApplication::set_track_compressor_settings(
    std::string_view track_id,
    const audio::CompressorSettings& settings) {
    if (!project_document_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState, "No project session is loaded.");
    }
    auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->compressor == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested project track ID does not exist or has no compressor.");
    }
    const auto model_track = std::find_if(
        project_document_->tracks.begin(),
        project_document_->tracks.end(),
        [track_id](const projects::TrackDefinition& track) {
            return track.id == track_id;
        });
    if (model_track == project_document_->tracks.end()) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "The runtime compressor track is missing from the project document.");
    }

    const auto configured = binding->compressor->set_settings(settings);
    if (!configured) return configured;
    model_track->compressor = {
        settings.enabled,
        settings.threshold_db,
        settings.ratio,
        settings.attack_ms,
        settings.release_ms,
        settings.knee_db,
        settings.makeup_gain_db
    };
    return core::Result<void>::success();
}

std::optional<audio::CompressorSettings> AudioApplication::track_compressor_settings(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->compressor == nullptr) return std::nullopt;
    return binding->compressor->settings();
}

std::optional<float> AudioApplication::track_gain_db(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) return std::nullopt;
    return binding->mixer->gain_db();
}

std::optional<float> AudioApplication::track_pan(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) return std::nullopt;
    return binding->mixer->pan();
}

std::optional<bool> AudioApplication::track_muted(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) return std::nullopt;
    return binding->mixer->muted();
}

std::optional<bool> AudioApplication::track_solo(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) return std::nullopt;
    return binding->mixer->solo();
}

core::Result<void> AudioApplication::set_master_gain_db(float decibels) {
    if (!project_document_ || master_mixer_ == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project master bus is loaded.");
    }
    if (!std::isfinite(decibels) || decibels < -90.0F || decibels > 12.0F) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Master gain must be finite and within [-90, +12] dB.");
    }
    master_mixer_->set_gain_db(decibels);
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::set_master_pan(float pan) {
    if (!project_document_ || master_mixer_ == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project master bus is loaded.");
    }
    if (!std::isfinite(pan) || pan < -1.0F || pan > 1.0F) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Master pan must be finite and within [-1, +1].");
    }
    master_mixer_->set_pan(pan);
    return core::Result<void>::success();
}

core::Result<void> AudioApplication::set_master_muted(bool muted) {
    if (!project_document_ || master_mixer_ == nullptr) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project master bus is loaded.");
    }
    master_mixer_->set_muted(muted);
    return core::Result<void>::success();
}

std::optional<float> AudioApplication::track_peak_level(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) return std::nullopt;
    return binding->mixer->peak_level();
}

std::optional<float> AudioApplication::track_rms_level(
    std::string_view track_id) const noexcept {
    const auto* binding = find_runtime_binding(track_id);
    if (binding == nullptr || binding->mixer == nullptr) return std::nullopt;
    return binding->mixer->rms_level();
}

std::optional<float> AudioApplication::master_gain_db() const noexcept {
    if (master_mixer_ == nullptr) return std::nullopt;
    return master_mixer_->gain_db();
}

std::optional<float> AudioApplication::master_pan() const noexcept {
    if (master_mixer_ == nullptr) return std::nullopt;
    return master_mixer_->pan();
}

std::optional<bool> AudioApplication::master_muted() const noexcept {
    if (master_mixer_ == nullptr) return std::nullopt;
    return master_mixer_->muted();
}

std::optional<float> AudioApplication::master_peak_level() const noexcept {
    if (master_mixer_ == nullptr) return std::nullopt;
    return master_mixer_->peak_level();
}

std::optional<float> AudioApplication::master_rms_level() const noexcept {
    if (master_mixer_ == nullptr) return std::nullopt;
    return master_mixer_->rms_level();
}

std::optional<float> AudioApplication::input_peak_level(
    std::size_t channel) const noexcept {
    if (graph_processor_ == nullptr) return std::nullopt;
    return graph_processor_->input_peak_level(channel);
}

std::optional<float> AudioApplication::input_rms_level(
    std::size_t channel) const noexcept {
    if (graph_processor_ == nullptr) return std::nullopt;
    return graph_processor_->input_rms_level(channel);
}

std::optional<std::uint64_t> AudioApplication::track_position_frames(
    std::string_view track_id) const noexcept {
    const auto* timeline = find_timeline_track(track_id);
    if (timeline == nullptr) return std::nullopt;
    return timeline->position_frames();
}

std::optional<std::uint64_t> AudioApplication::track_duration_frames(
    std::string_view track_id) const noexcept {
    const auto* timeline = find_timeline_track(track_id);
    if (timeline == nullptr) return std::nullopt;
    return timeline->duration_frames();
}

std::optional<audio::TimelinePlaybackState> AudioApplication::track_playback_state(
    std::string_view track_id) const noexcept {
    const auto* timeline = find_timeline_track(track_id);
    if (timeline == nullptr) return std::nullopt;
    return timeline->state();
}


std::optional<projects::MediaAssetReference> AudioApplication::media_asset(
    std::string_view asset_id) const {
    if (!project_document_) return std::nullopt;
    const auto asset = std::find_if(
        project_document_->assets.begin(), project_document_->assets.end(),
        [asset_id](const projects::MediaAssetReference& item) {
            return item.id == asset_id;
        });
    if (asset == project_document_->assets.end()) return std::nullopt;
    return *asset;
}

core::Result<audio::WaveformViewport>
AudioApplication::build_region_waveform_viewport(
    std::string_view track_id,
    std::string_view region_id,
    std::uint64_t visible_timeline_start_frame,
    std::uint64_t visible_timeline_end_frame,
    std::size_t pixel_width,
    const audio::WaveformAnalysisCompletion& analysis) const {
    if (!project_document_) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::InvalidState,
            "A project must be open before preparing a timeline waveform viewport.");
    }
    if (track_id.empty() || region_id.empty()) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::InvalidArgument,
            "Stable track and region IDs are required for a timeline waveform viewport.");
    }

    const auto track = std::find_if(
        project_document_->tracks.begin(), project_document_->tracks.end(),
        [track_id](const projects::TrackDefinition& item) {
            return item.id == track_id;
        });
    if (track == project_document_->tracks.end()) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested timeline waveform track does not exist.");
    }

    const auto region = std::find_if(
        track->regions.begin(), track->regions.end(),
        [region_id](const projects::ClipRegionDefinition& item) {
            return item.id == region_id;
        });
    if (region == track->regions.end()) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested timeline waveform region does not exist on this track.");
    }

    if (analysis.project_generation != waveform_session_generation_) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::Validation,
            "Waveform analysis belongs to a different project-session generation.");
    }
    if (analysis.state != audio::WaveformAnalysisJobState::Completed ||
        !analysis.waveform.has_value()) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::InvalidState,
            "A completed waveform analysis result is required to prepare the timeline viewport.");
    }
    if (analysis.asset_id.empty() || analysis.asset_id != region->asset_id) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::Validation,
            "Waveform analysis belongs to a different media asset than the timeline region.");
    }

    const auto decoded_asset = decoded_assets_.find(region->asset_id);
    if (decoded_asset == decoded_assets_.end() || !decoded_asset->second) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::InvalidState,
            "The timeline region's media asset is not decoded in the active project.");
    }

    const auto& clip = *decoded_asset->second;
    if (!clip.is_valid() ||
        analysis.waveform->sample_rate != clip.sample_rate ||
        analysis.waveform->channel_count != clip.channel_count ||
        analysis.waveform->frame_count != static_cast<std::uint64_t>(clip.frame_count)) {
        return core::Result<audio::WaveformViewport>::failure(
            core::ErrorCode::Validation,
            "Waveform analysis metadata does not match the decoded media referenced by this region.");
    }

    return audio::build_timeline_region_waveform_viewport(
        *analysis.waveform,
        {
            project_document_->settings.sample_rate,
            region->timeline_start_frame,
            region->source_start_frame,
            region->length_frames,
            visible_timeline_start_frame,
            visible_timeline_end_frame,
            pixel_width
        });
}

core::Result<audio::WaveformAnalysisJobId>
AudioApplication::request_waveform_analysis(
    std::string_view asset_id,
    audio::WaveformBuildOptions options) {
    if (!project_document_) {
        return core::Result<audio::WaveformAnalysisJobId>::failure(
            core::ErrorCode::InvalidState,
            "A project must be open before requesting waveform analysis.");
    }
    if (asset_id.empty()) {
        return core::Result<audio::WaveformAnalysisJobId>::failure(
            core::ErrorCode::InvalidArgument,
            "A media asset ID is required for waveform analysis.");
    }

    try {
        const auto asset = decoded_assets_.find(std::string(asset_id));
        if (asset == decoded_assets_.end() || !asset->second) {
            return core::Result<audio::WaveformAnalysisJobId>::failure(
                core::ErrorCode::InvalidState,
                "The asset is not decoded in the active runtime. Add it to a timeline region before requesting waveform analysis.");
        }

        if (!waveform_analysis_service_) {
            waveform_analysis_service_ =
                std::make_unique<audio::WaveformAnalysisService>(
                    project_file_.parent_path(),
                    2U,
                    waveform_session_generation_);
        }
        return waveform_analysis_service_->submit(
            std::string(asset_id), asset->second, options);
    } catch (const std::bad_alloc&) {
        return core::Result<audio::WaveformAnalysisJobId>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to schedule project waveform analysis.");
    } catch (const std::exception& exception) {
        return core::Result<audio::WaveformAnalysisJobId>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to schedule project waveform analysis: ") +
                exception.what());
    } catch (...) {
        return core::Result<audio::WaveformAnalysisJobId>::failure(
            core::ErrorCode::Internal,
            "Unable to schedule project waveform analysis due to an unknown exception.");
    }
}

bool AudioApplication::cancel_waveform_analysis(
    audio::WaveformAnalysisJobId job_id) {
    return waveform_analysis_service_ &&
        waveform_analysis_service_->cancel(job_id);
}

void AudioApplication::cancel_all_waveform_analyses() {
    if (waveform_analysis_service_) {
        waveform_analysis_service_->cancel_all();
    }
}

std::optional<audio::WaveformAnalysisCompletion>
AudioApplication::try_take_waveform_analysis() {
    if (!waveform_analysis_service_) return std::nullopt;
    return waveform_analysis_service_->try_take_completed();
}

std::optional<audio::WaveformAnalysisCompletion>
AudioApplication::wait_take_waveform_analysis(
    std::chrono::milliseconds timeout) {
    if (!waveform_analysis_service_) return std::nullopt;
    return waveform_analysis_service_->wait_take_completed(timeout);
}

core::ApplicationState AudioApplication::state() const noexcept {
    return application_.state();
}

audio::AudioEngineState AudioApplication::audio_state() const noexcept {
    return audio_service_ ? audio_service_->state() : audio::AudioEngineState::Stopped;
}

} // namespace vmsound::app
