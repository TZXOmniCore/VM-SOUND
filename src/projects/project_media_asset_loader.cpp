#include "projects/project_media_asset_loader.hpp"

#include "projects/project_codec.hpp"
#include "audio/audio_file_decoder.hpp"

#include <cmath>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace vmsound::projects {
namespace {

using core::ErrorCode;
using core::Result;

[[nodiscard]] Result<std::filesystem::path> resolve_project_media_path(
    const std::filesystem::path& canonical_root,
    const std::string& relative_path) {
    std::error_code error;
    const auto resolved = std::filesystem::canonical(
        canonical_root / std::filesystem::path(relative_path), error);
    if (error) {
        return Result<std::filesystem::path>::failure(
            ErrorCode::Io,
            "Unable to resolve project media file: " + relative_path +
                " (" + error.message() + ")");
    }

    const auto relative_to_root = resolved.lexically_relative(canonical_root);
    if (relative_to_root.empty() ||
        relative_to_root.is_absolute() ||
        relative_to_root.has_root_name() ||
        relative_to_root.has_root_directory()) {
        return Result<std::filesystem::path>::failure(
            ErrorCode::Validation,
            "Resolved media path is not contained by the project directory: " +
                relative_path);
    }

    for (const auto& component : relative_to_root) {
        if (component == "..") {
            return Result<std::filesystem::path>::failure(
                ErrorCode::Validation,
                "Resolved media path escapes the project directory: " +
                    relative_path);
        }
    }

    const bool is_regular_file = std::filesystem::is_regular_file(resolved, error);
    if (error || !is_regular_file) {
        return Result<std::filesystem::path>::failure(
            ErrorCode::Io,
            "Project media reference is not a regular file: " + relative_path);
    }

    return Result<std::filesystem::path>::success(resolved);
}

[[nodiscard]] Result<void> validate_decoded_asset(
    const MediaAssetReference& reference,
    const audio::DecodedAudioClip& clip) {
    if (!clip.is_valid() ||
        clip.sample_rate != reference.source_sample_rate ||
        clip.channel_count != reference.channels ||
        clip.channel_count == 0U ||
        clip.channel_count > 2U) {
        return Result<void>::failure(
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
        return Result<void>::failure(
            ErrorCode::Validation,
            "Decoded media duration does not match project asset: " + reference.id);
    }

    return Result<void>::success();
}

} // namespace

Result<DecodedAudioAssetMap> ProjectMediaAssetLoader::load(
    const std::filesystem::path& project_root,
    const ProjectDocument& document,
    audio::AudioDecodeOptions options,
    std::size_t max_total_decoded_bytes) {
    try {
        const auto validation = ProjectCodec::validate(document);
        if (!validation) {
            return Result<DecodedAudioAssetMap>::failure(
                validation.error().code, validation.error().message);
        }
        if (project_root.empty()) {
            return Result<DecodedAudioAssetMap>::failure(
                ErrorCode::InvalidArgument,
                "A project root directory is required to load media assets.");
        }
        if (options.max_file_bytes == 0U || options.max_decoded_bytes == 0U ||
            options.max_channels == 0U || max_total_decoded_bytes == 0U) {
            return Result<DecodedAudioAssetMap>::failure(
                ErrorCode::InvalidArgument,
                "Audio decode resource limits must be greater than zero.");
        }

        std::error_code root_error;
        const auto canonical_root =
            std::filesystem::canonical(project_root, root_error);
        if (root_error || !std::filesystem::is_directory(canonical_root, root_error) ||
            root_error) {
            return Result<DecodedAudioAssetMap>::failure(
                ErrorCode::Io,
                "Unable to resolve the project root directory.");
        }

        std::unordered_set<std::string> referenced_asset_ids;
        for (const auto& track : document.tracks) {
            for (const auto& region : track.regions) {
                referenced_asset_ids.insert(region.asset_id);
            }
        }

        DecodedAudioAssetMap decoded_assets;
        decoded_assets.reserve(referenced_asset_ids.size());

        // Different project asset IDs may point to the same media file.
        // Canonical-path caching shares the decoded sample buffer in that case.
        std::unordered_map<
            std::string,
            std::shared_ptr<const audio::DecodedAudioClip>> decoded_by_path;
        decoded_by_path.reserve(referenced_asset_ids.size());
        std::size_t total_decoded_bytes = 0U;

        for (const auto& reference : document.assets) {
            if (!referenced_asset_ids.contains(reference.id)) {
                continue;
            }

            auto resolved_path = resolve_project_media_path(
                canonical_root, reference.relative_path);
            if (!resolved_path) {
                return Result<DecodedAudioAssetMap>::failure(
                    resolved_path.error().code, resolved_path.error().message);
            }

            const auto path_key = resolved_path.value().generic_string();
            auto cached = decoded_by_path.find(path_key);
            std::shared_ptr<const audio::DecodedAudioClip> clip;

            if (cached != decoded_by_path.end()) {
                clip = cached->second;
            } else {
                auto decoded = audio::decode_audio_file(resolved_path.value(), options);
                if (!decoded) {
                    return Result<DecodedAudioAssetMap>::failure(
                        decoded.error().code,
                        "Unable to decode project asset " + reference.id +
                            ": " + decoded.error().message);
                }

                const auto sample_count =
                    decoded.value().interleaved_samples.size();
                const auto remaining_bytes =
                    max_total_decoded_bytes - total_decoded_bytes;
                if (sample_count > remaining_bytes / sizeof(float)) {
                    return Result<DecodedAudioAssetMap>::failure(
                        ErrorCode::Validation,
                        "Project media exceeds the configured aggregate decoded-audio memory limit.");
                }
                const auto decoded_bytes = sample_count * sizeof(float);
                clip = std::make_shared<const audio::DecodedAudioClip>(
                    std::move(decoded).value());
                decoded_by_path.emplace(path_key, clip);
                total_decoded_bytes += decoded_bytes;
            }

            const auto metadata_validation =
                validate_decoded_asset(reference, *clip);
            if (!metadata_validation) {
                return Result<DecodedAudioAssetMap>::failure(
                    metadata_validation.error().code,
                    metadata_validation.error().message);
            }

            decoded_assets.emplace(reference.id, std::move(clip));
        }

        return Result<DecodedAudioAssetMap>::success(std::move(decoded_assets));
    } catch (const std::bad_alloc&) {
        return Result<DecodedAudioAssetMap>::failure(
            ErrorCode::Internal,
            "Insufficient memory while loading project media assets.");
    } catch (const std::exception& exception) {
        return Result<DecodedAudioAssetMap>::failure(
            ErrorCode::Internal,
            std::string("Project media loading failed: ") + exception.what());
    } catch (...) {
        return Result<DecodedAudioAssetMap>::failure(
            ErrorCode::Internal,
            "Project media loading failed with an unknown exception.");
    }
}

} // namespace vmsound::projects
