#include "app/audio_application.hpp"

#include "platform/audio_backend_factory.hpp"
#include "projects/project_codec.hpp"
#include "projects/project_store.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <string>
#include <system_error>
#include <utility>

namespace vmsound::app {
namespace {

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
    std::wstring endpoint_id) {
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

    auto backend = platform::create_default_audio_backend(std::move(endpoint_id));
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
    audio::WavDecodeOptions decode_options,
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
        auto composed = create(
            std::move(backend), std::move(graph.processor), config);
        if (!composed) {
            return composed;
        }

        auto application = std::move(composed).value();
        application->master_mixer_ = graph.master_mixer;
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
    audio::WavDecodeOptions decode_options,
    std::size_t max_total_decoded_bytes) {
    if (!config.is_valid()) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application configuration is invalid.");
    }

    auto backend = platform::create_default_audio_backend(std::move(endpoint_id));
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
    return application_.start();
}

core::Result<void> AudioApplication::stop() {
    return application_.stop();
}

core::Result<void> AudioApplication::replace_project(
    const std::filesystem::path& project_file,
    audio::WavDecodeOptions decode_options,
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

        // Stage every potentially allocating session value before the service
        // drops the old processor. The final swaps only publish prepared state.
        auto replacement_path = resolved_path.value();
        std::optional<projects::ProjectDocument> replacement_document(
            std::move(document).value());
        auto replacement_assets = std::move(decoded_assets).value();
        auto replacement_tracks = std::move(graph.tracks);
        auto* replacement_master = graph.master_mixer;

        const auto replaced = audio_service_->replace_processor(
            std::move(graph.processor));
        if (!replaced) {
            return replaced;
        }

        // The service has destroyed its stopped AudioEngine and now owns the
        // new graph. Publish the new non-owning pointers and staged session.
        project_file_.swap(replacement_path);
        project_document_.swap(replacement_document);
        decoded_assets_.swap(replacement_assets);
        runtime_tracks_.swap(replacement_tracks);
        master_mixer_ = replacement_master;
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

core::Result<void> AudioApplication::save_project() {
    if (!project_document_ || project_file_.empty()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "No project session is loaded.");
    }

    try {
        auto updated_document = *project_document_;
        if (master_mixer_ == nullptr) {
            return core::Result<void>::failure(
                core::ErrorCode::Internal,
                "The active project graph is missing its master mixer binding.");
        }
        updated_document.master_mix.gain_db =
            std::clamp(master_mixer_->gain_db(), -90.0F, 12.0F);
        updated_document.master_mix.pan =
            std::clamp(master_mixer_->pan(), -1.0F, 1.0F);
        updated_document.master_mix.muted = master_mixer_->muted();

        for (auto& track : updated_document.tracks) {
            const auto* binding = find_runtime_binding(track.id);
            if (binding == nullptr || binding->mixer == nullptr) {
                return core::Result<void>::failure(
                    core::ErrorCode::Internal,
                    "A project track is missing its runtime mixer binding: " + track.id);
            }

            track.gain_db = std::clamp(binding->mixer->gain_db(), -90.0F, 12.0F);
            track.pan = std::clamp(binding->mixer->pan(), -1.0F, 1.0F);
            track.muted = binding->mixer->muted();
            track.solo = binding->mixer->solo();
        }

        const auto saved = projects::ProjectStore::save(project_file_, updated_document);
        if (!saved) {
            return saved;
        }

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
    audio::WavDecodeOptions decode_options,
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

        project_document_.swap(replacement_document);
        decoded_assets_.swap(replacement_assets);
        runtime_tracks_.swap(replacement_tracks);
        master_mixer_ = replacement_master;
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

core::ApplicationState AudioApplication::state() const noexcept {
    return application_.state();
}

audio::AudioEngineState AudioApplication::audio_state() const noexcept {
    return audio_service_ ? audio_service_->state() : audio::AudioEngineState::Stopped;
}

} // namespace vmsound::app
