#include "projects/project_audio_graph_factory.hpp"

#include "audio/stereo_mixer.hpp"
#include "projects/project_codec.hpp"

#include <cmath>
#include <exception>
#include <new>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

namespace vmsound::projects {
namespace {

using core::ErrorCode;
using core::Result;

[[nodiscard]] Result<std::shared_ptr<const audio::DecodedAudioClip>>
resolve_asset(
    const MediaAssetReference& reference,
    const DecodedAudioAssetMap& decoded_assets) {
    const auto iterator = decoded_assets.find(reference.id);
    if (iterator == decoded_assets.end() || iterator->second == nullptr) {
        return Result<std::shared_ptr<const audio::DecodedAudioClip>>::failure(
            ErrorCode::Io,
            "Decoded media asset is missing: " + reference.id);
    }

    const auto& clip = *iterator->second;
    if (!clip.is_valid() ||
        clip.sample_rate != reference.source_sample_rate ||
        clip.channel_count != reference.channels ||
        clip.channel_count == 0U ||
        clip.channel_count > 2U) {
        return Result<std::shared_ptr<const audio::DecodedAudioClip>>::failure(
            ErrorCode::Validation,
            "Decoded media metadata does not match project asset: " + reference.id);
    }

    const double decoded_duration =
        static_cast<double>(clip.frame_count) /
        static_cast<double>(clip.sample_rate);
    const double duration_tolerance =
        1.0 / static_cast<double>(clip.sample_rate);
    if (!std::isfinite(reference.duration_seconds) ||
        std::fabs(decoded_duration - reference.duration_seconds) > duration_tolerance) {
        return Result<std::shared_ptr<const audio::DecodedAudioClip>>::failure(
            ErrorCode::Validation,
            "Decoded media duration does not match project asset: " + reference.id);
    }

    return Result<std::shared_ptr<const audio::DecodedAudioClip>>::success(
        iterator->second);
}

} // namespace

Result<ProjectAudioGraph> ProjectAudioGraphFactory::build(
    const ProjectDocument& document,
    const DecodedAudioAssetMap& decoded_assets) {
    try {
        const auto document_validation = ProjectCodec::validate(document);
        if (!document_validation) {
            return Result<ProjectAudioGraph>::failure(
                document_validation.error().code,
                document_validation.error().message);
        }

        if (document.tracks.size() > audio::maximum_mixer_channels) {
            return Result<ProjectAudioGraph>::failure(
                ErrorCode::Validation,
                "The current real-time graph supports at most 32 tracks; "
                "the project format may store up to 512 for future expansion.");
        }

        ProjectAudioGraph result;
        result.processor = std::make_unique<audio::AudioGraphProcessor>();
        result.tracks.reserve(document.tracks.size());

        auto& master_channel = result.processor->master_channel();
        master_channel.set_gain_db(document.master_mix.gain_db);
        master_channel.set_pan(document.master_mix.pan);
        master_channel.set_muted(document.master_mix.muted);
        result.master_mixer = &master_channel;

        std::unordered_map<std::string, const MediaAssetReference*> assets_by_id;
        assets_by_id.reserve(document.assets.size());
        for (const auto& asset : document.assets) {
            assets_by_id.emplace(asset.id, &asset);
        }

        for (const auto& track_definition : document.tracks) {
            auto timeline = std::make_unique<audio::AudioTimelineTrackProcessor>(
                document.settings.sample_rate);
            auto* timeline_view = timeline.get();

            for (const auto& region_definition : track_definition.regions) {
                const auto asset_iterator = assets_by_id.find(
                    region_definition.asset_id);
                if (asset_iterator == assets_by_id.end()) {
                    return Result<ProjectAudioGraph>::failure(
                        ErrorCode::Validation,
                        "Timeline region references an unknown asset: " +
                            region_definition.asset_id);
                }

                auto resolved_asset = resolve_asset(*asset_iterator->second, decoded_assets);
                if (!resolved_asset) {
                    return Result<ProjectAudioGraph>::failure(
                        resolved_asset.error().code,
                        resolved_asset.error().message);
                }

                const auto added_region = timeline->add_region(
                    std::move(resolved_asset).value(),
                    region_definition.timeline_start_frame,
                    region_definition.source_start_frame,
                    region_definition.length_frames,
                    region_definition.gain_db,
                    region_definition.fade_in_frames,
                    region_definition.fade_out_frames);
                if (!added_region) {
                    return Result<ProjectAudioGraph>::failure(
                        added_region.error().code,
                        "Unable to construct region " + region_definition.id +
                            " on track " + track_definition.id + ": " +
                            added_region.error().message);
                }
            }

            auto* raw_processor = timeline_view;
            const auto added_track = result.processor->add_track(std::move(timeline));
            if (!added_track) {
                return Result<ProjectAudioGraph>::failure(
                    added_track.error().code,
                    "Unable to construct project track " + track_definition.id +
                        ": " + added_track.error().message);
            }

            auto& channel = result.processor->track_channel(added_track.value());
            channel.set_gain_db(track_definition.gain_db);
            channel.set_pan(track_definition.pan);
            channel.set_muted(track_definition.muted);
            channel.set_solo(track_definition.solo);

            auto& compressor = result.processor->track_compressor(added_track.value());
            const auto& compressor_settings = track_definition.compressor;
            const auto compressor_configured = compressor.set_settings({
                compressor_settings.enabled,
                compressor_settings.threshold_db,
                compressor_settings.ratio,
                compressor_settings.attack_ms,
                compressor_settings.release_ms,
                compressor_settings.knee_db,
                compressor_settings.makeup_gain_db
            });
            if (!compressor_configured) {
                return Result<ProjectAudioGraph>::failure(
                    compressor_configured.error().code,
                    "Unable to restore compressor settings for track " +
                        track_definition.id + ": " +
                        compressor_configured.error().message);
            }

            auto& equalizer = result.processor->track_equalizer(added_track.value());
            for (std::size_t band_index = 0U;
                 band_index < kProjectEqualizerBandCount;
                 ++band_index) {
                const auto& band = track_definition.equalizer_bands[band_index];
                const auto configured = equalizer.set_band(band_index, {
                    band.enabled, band.frequency_hz, band.gain_db, band.q
                });
                if (!configured) {
                    return Result<ProjectAudioGraph>::failure(
                        configured.error().code,
                        "Unable to configure EQ band " + std::to_string(band_index) +
                            " on track " + track_definition.id + ": " +
                            configured.error().message);
                }
            }

            result.tracks.push_back({
                track_definition.id,
                track_definition.name,
                raw_processor,
                &channel,
                &result.processor->track_equalizer(added_track.value()),
                &result.processor->track_compressor(added_track.value())
            });
        }

        return Result<ProjectAudioGraph>::success(std::move(result));
    } catch (const std::bad_alloc&) {
        return Result<ProjectAudioGraph>::failure(
            ErrorCode::Internal,
            "Insufficient memory to construct the project audio graph.");
    } catch (const std::exception& exception) {
        return Result<ProjectAudioGraph>::failure(
            ErrorCode::Internal,
            std::string("Project audio graph construction failed: ") +
                exception.what());
    } catch (...) {
        return Result<ProjectAudioGraph>::failure(
            ErrorCode::Internal,
            "Project audio graph construction failed with an unknown exception.");
    }
}

} // namespace vmsound::projects
