#include "projects/project_codec.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <unordered_set>

namespace vmsound::projects {
namespace {

using Json = nlohmann::json;
using core::ErrorCode;
using core::Result;

[[nodiscard]] Result<void> validate_text(
    const std::string& value,
    std::size_t maximum_length,
    const char* field_name
) {
    if (value.empty() || value.size() > maximum_length) {
        return Result<void>::failure(
            ErrorCode::Validation,
            std::string(field_name) + " must be non-empty and within its length limit."
        );
    }
    return Result<void>::success();
}

[[nodiscard]] bool is_safe_relative_path(const std::string& value) {
    if (value.empty()) {
        return false;
    }

    const std::filesystem::path path(value);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) {
        return false;
    }
    for (const auto& component : path) {
        if (component == "..") {
            return false;
        }
    }
    return true;
}

} // namespace

Result<void> ProjectCodec::validate(const ProjectDocument& document) {
    if (document.schema_version != kCurrentProjectSchemaVersion) {
        return Result<void>::failure(ErrorCode::UnsupportedVersion, "Unsupported project schema version.");
    }
    if (auto result = validate_text(document.id, 128, "Project id"); !result) {
        return result;
    }
    if (auto result = validate_text(document.name, 256, "Project name"); !result) {
        return result;
    }

    if (document.settings.sample_rate < 8000U || document.settings.sample_rate > 384000U) {
        return Result<void>::failure(ErrorCode::Validation, "Project sample rate is out of range.");
    }
    if (!std::isfinite(document.settings.tempo_bpm) ||
        document.settings.tempo_bpm < 20.0 || document.settings.tempo_bpm > 400.0) {
        return Result<void>::failure(ErrorCode::Validation, "Project tempo must be between 20 and 400 BPM.");
    }
    if (document.tracks.size() > 512U) {
        return Result<void>::failure(ErrorCode::Validation, "A project cannot contain more than 512 tracks.");
    }
    if (document.assets.size() > 10000U) {
        return Result<void>::failure(ErrorCode::Validation, "A project cannot contain more than 10000 media references.");
    }

    std::unordered_set<std::string> track_ids;
    for (const auto& track : document.tracks) {
        if (auto result = validate_text(track.id, 128, "Track id"); !result) {
            return result;
        }
        if (auto result = validate_text(track.name, 128, "Track name"); !result) {
            return result;
        }
        if (!track_ids.insert(track.id).second) {
            return Result<void>::failure(ErrorCode::Validation, "Track ids must be unique.");
        }
        if (!std::isfinite(track.gain_db) || track.gain_db < -120.0F || track.gain_db > 24.0F) {
            return Result<void>::failure(ErrorCode::Validation, "Track gain must be between -120 and +24 dB.");
        }
        if (!std::isfinite(track.pan) || track.pan < -1.0F || track.pan > 1.0F) {
            return Result<void>::failure(ErrorCode::Validation, "Track pan must be between -1 and +1.");
        }
    }

    std::unordered_set<std::string> asset_ids;
    for (const auto& asset : document.assets) {
        if (auto result = validate_text(asset.id, 128, "Asset id"); !result) {
            return result;
        }
        if (!asset_ids.insert(asset.id).second) {
            return Result<void>::failure(ErrorCode::Validation, "Media asset ids must be unique.");
        }
        if (asset.relative_path.size() > 1024U || !is_safe_relative_path(asset.relative_path)) {
            return Result<void>::failure(
                ErrorCode::Validation,
                "Media asset paths must be safe relative paths without parent traversal."
            );
        }
        if (asset.source_sample_rate > 384000U || asset.channels > 64U) {
            return Result<void>::failure(ErrorCode::Validation, "Media asset audio metadata is out of range.");
        }
        if (!std::isfinite(asset.duration_seconds) || asset.duration_seconds < 0.0 ||
            asset.duration_seconds > static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
            return Result<void>::failure(ErrorCode::Validation, "Media asset duration is invalid.");
        }
    }

    return Result<void>::success();
}

Result<std::string> ProjectCodec::encode(const ProjectDocument& document) {
    const auto validation = validate(document);
    if (!validation) {
        return Result<std::string>::failure(validation.error().code, validation.error().message);
    }

    try {
        Json root{
            {"schema_version", document.schema_version},
            {"project", {{"id", document.id}, {"name", document.name}}},
            {"settings", {
                {"sample_rate", document.settings.sample_rate},
                {"tempo_bpm", document.settings.tempo_bpm}
            }},
            {"tracks", Json::array()},
            {"assets", Json::array()}
        };

        for (const auto& track : document.tracks) {
            root["tracks"].push_back({
                {"id", track.id}, {"name", track.name},
                {"gain_db", track.gain_db}, {"pan", track.pan},
                {"muted", track.muted}, {"solo", track.solo}
            });
        }
        for (const auto& asset : document.assets) {
            root["assets"].push_back({
                {"id", asset.id}, {"relative_path", asset.relative_path},
                {"source_sample_rate", asset.source_sample_rate},
                {"channels", asset.channels}, {"duration_seconds", asset.duration_seconds}
            });
        }

        return Result<std::string>::success(root.dump(2));
    } catch (const Json::exception& exception) {
        return Result<std::string>::failure(ErrorCode::Parse, exception.what());
    }
}

Result<ProjectDocument> ProjectCodec::decode(std::string_view json_text) {
    try {
        const auto root = Json::parse(json_text);
        if (!root.is_object() || !root.contains("schema_version")) {
            return Result<ProjectDocument>::failure(ErrorCode::Parse, "Project root or schema_version is missing.");
        }

        ProjectDocument document;
        document.schema_version = root.at("schema_version").get<std::uint32_t>();
        if (document.schema_version != kCurrentProjectSchemaVersion) {
            return Result<ProjectDocument>::failure(
                ErrorCode::UnsupportedVersion,
                "This project was written with an unsupported schema version."
            );
        }

        const auto& project = root.at("project");
        const auto& settings = root.at("settings");
        document.id = project.at("id").get<std::string>();
        document.name = project.at("name").get<std::string>();
        document.settings.sample_rate = settings.at("sample_rate").get<std::uint32_t>();
        document.settings.tempo_bpm = settings.at("tempo_bpm").get<double>();

        for (const auto& item : root.at("tracks")) {
            document.tracks.push_back({
                item.at("id").get<std::string>(),
                item.at("name").get<std::string>(),
                item.at("gain_db").get<float>(),
                item.at("pan").get<float>(),
                item.at("muted").get<bool>(),
                item.at("solo").get<bool>()
            });
        }
        for (const auto& item : root.at("assets")) {
            document.assets.push_back({
                item.at("id").get<std::string>(),
                item.at("relative_path").get<std::string>(),
                item.at("source_sample_rate").get<std::uint32_t>(),
                item.at("channels").get<std::uint32_t>(),
                item.at("duration_seconds").get<double>()
            });
        }

        const auto validation = validate(document);
        if (!validation) {
            return Result<ProjectDocument>::failure(validation.error().code, validation.error().message);
        }
        return Result<ProjectDocument>::success(std::move(document));
    } catch (const Json::exception& exception) {
        return Result<ProjectDocument>::failure(ErrorCode::Parse, exception.what());
    } catch (const std::exception& exception) {
        return Result<ProjectDocument>::failure(ErrorCode::Parse, exception.what());
    }
}

} // namespace vmsound::projects
