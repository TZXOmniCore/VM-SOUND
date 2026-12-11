#include "projects/project_codec.hpp"
#include <nlohmann/json.hpp>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

namespace vmsound::projects {
namespace {
using Json = nlohmann::json;
using core::ErrorCode;
using core::Result;

class ProjectJsonPreflightSax final : public Json::json_sax_t {
public:
    static constexpr std::size_t kMaximumDocumentBytes = 64U * 1024U * 1024U;
    static constexpr std::size_t kMaximumJsonNestingDepth = 128U;
    static constexpr std::size_t kMaximumTracks = 512U;
    static constexpr std::size_t kMaximumAssets = 10000U;
    using string_t = Json::string_t;
    using binary_t = Json::binary_t;
    using exception_t = Json::exception;
    using number_integer_t = Json::number_integer_t;
    using number_unsigned_t = Json::number_unsigned_t;
    using number_float_t = Json::number_float_t;

    [[nodiscard]] bool too_many_tracks() const noexcept { return too_many_tracks_; }
    [[nodiscard]] bool too_many_assets() const noexcept { return too_many_assets_; }
    [[nodiscard]] bool invalid_root_container_type() const noexcept {
        return invalid_root_container_type_;
    }

    bool null() override { return accept_scalar_value(); }
    bool boolean(bool) override { return accept_scalar_value(); }
    bool number_integer(number_integer_t) override { return accept_scalar_value(); }
    bool number_unsigned(number_unsigned_t) override { return accept_scalar_value(); }
    bool number_float(number_float_t, const string_t&) override { return accept_scalar_value(); }
    bool string(string_t&) override { return accept_scalar_value(); }
    bool binary(binary_t&) override { return accept_scalar_value(); }

    bool start_object(std::size_t) override {
        if (is_root_array_property()) {
            invalid_root_container_type_ = true;
            return false;
        }
        if (!accept_value()) return false;
        frames_.push_back({ContainerKind::Object, frames_.empty(), false, 0U, 0U});
        return true;
    }

    bool key(string_t& value) override {
        if (frames_.size() == 1U && frames_.front().is_root_object) {
            if (value == "project") {
                root_property_ = RootProperty::Project;
            } else if (value == "settings") {
                root_property_ = RootProperty::Settings;
            } else if (value == "tracks") {
                root_property_ = RootProperty::Tracks;
            } else if (value == "assets") {
                root_property_ = RootProperty::Assets;
            } else {
                root_property_ = RootProperty::None;
            }
        }
        return true;
    }

    bool end_object() override {
        if (frames_.empty() || frames_.back().kind != ContainerKind::Object) return false;
        frames_.pop_back();
        return true;
    }

    bool start_array(std::size_t) override {
        if (is_root_object_property()) {
            invalid_root_container_type_ = true;
            return false;
        }
        if (!accept_value()) return false;
        const bool is_tracks = is_root_tracks();
        const bool is_assets = is_root_assets();
        const bool is_limited_collection = is_tracks || is_assets;
        const std::size_t limit = is_tracks
            ? ProjectCodec::kMaximumTracks
            : (is_assets ? ProjectCodec::kMaximumAssets : 0U);
        frames_.push_back({
            ContainerKind::Array, false, is_limited_collection, limit, 0U});
        return true;
    }

    bool end_array() override {
        if (frames_.empty() || frames_.back().kind != ContainerKind::Array) return false;
        frames_.pop_back();
        return true;
    }

    bool parse_error(
        std::size_t, const std::string&, const exception_t&) override {
        return false;
    }

private:
    enum class ContainerKind { Object, Array };
    enum class RootProperty { None, Project, Settings, Tracks, Assets };

    struct ContainerFrame final {
        ContainerKind kind;
        bool is_root_object;
        bool is_limited_collection;
        std::size_t limit;
        std::size_t item_count;
    };

    [[nodiscard]] bool is_root_tracks() const noexcept {
        return frames_.size() == 1U &&
            frames_.front().kind == ContainerKind::Object &&
            frames_.front().is_root_object &&
            root_property_ == RootProperty::Tracks;
    }

    [[nodiscard]] bool is_root_assets() const noexcept {
        return frames_.size() == 1U &&
            frames_.front().kind == ContainerKind::Object &&
            frames_.front().is_root_object &&
            root_property_ == RootProperty::Assets;
    }

    [[nodiscard]] bool is_root_object_property() const noexcept {
        return frames_.size() == 1U &&
            frames_.front().kind == ContainerKind::Object &&
            frames_.front().is_root_object &&
            (root_property_ == RootProperty::Project ||
             root_property_ == RootProperty::Settings);
    }

    [[nodiscard]] bool is_root_array_property() const noexcept {
        return frames_.size() == 1U &&
            frames_.front().kind == ContainerKind::Object &&
            frames_.front().is_root_object &&
            (root_property_ == RootProperty::Tracks ||
             root_property_ == RootProperty::Assets);
    }

    [[nodiscard]] bool accept_scalar_value() noexcept {
        if (frames_.size() == 1U && frames_.front().is_root_object &&
            root_property_ != RootProperty::None) {
            invalid_root_container_type_ = true;
            return false;
        }
        return accept_value();
    }

    [[nodiscard]] bool accept_value() noexcept {
        if (frames_.empty() || !frames_.back().is_limited_collection) return true;
        auto& collection = frames_.back();
        ++collection.item_count;
        if (collection.item_count <= collection.limit) return true;

        if (collection.limit == ProjectCodec::kMaximumTracks) {
            too_many_tracks_ = true;
        } else {
            too_many_assets_ = true;
        }
        return false;
    }

    std::vector<ContainerFrame> frames_;
    RootProperty root_property_{RootProperty::None};
    bool too_many_tracks_{false};
    bool too_many_assets_{false};
    bool invalid_root_container_type_{false};
};

[[nodiscard]] Result<void> validate_text(const std::string& value, std::size_t maximum_length, const char* field) {
    if (value.empty() || value.size() > maximum_length)
        return Result<void>::failure(ErrorCode::Validation,
            std::string(field) + " must be non-empty and within its length limit.");
    return Result<void>::success();
}

[[nodiscard]] bool is_windows_reserved_component(const std::string& component) {
    // Windows reserves device names even when an extension is present (for
    // example, NUL.wav). Compare the stem case-insensitively and in ASCII.
    const auto extension = component.find('.');
    auto stem = component.substr(0U, extension);
    while (!stem.empty() && (stem.back() == '.' || stem.back() == ' ')) {
        stem.pop_back();
    }
    std::string uppercase;
    uppercase.reserve(stem.size());
    for (const unsigned char character : stem) {
        if (character >= static_cast<unsigned char>('a') &&
            character <= static_cast<unsigned char>('z')) {
            uppercase.push_back(static_cast<char>(character - ('a' - 'A')));
        } else {
            uppercase.push_back(static_cast<char>(character));
        }
    }

    if (uppercase == "CON" || uppercase == "PRN" || uppercase == "AUX" ||
        uppercase == "NUL" || uppercase == "CONIN$" || uppercase == "CONOUT$") {
        return true;
    }
    if (uppercase == "COM\xC2\xB9" || uppercase == "COM\xC2\xB2" ||
        uppercase == "COM\xC2\xB3" || uppercase == "LPT\xC2\xB9" ||
        uppercase == "LPT\xC2\xB2" || uppercase == "LPT\xC2\xB3") {
        return true;
    }
    if (uppercase.size() == 4U &&
        (uppercase.compare(0U, 3U, "COM") == 0 ||
         uppercase.compare(0U, 3U, "LPT") == 0) &&
        uppercase[3] >= '1' && uppercase[3] <= '9') {
        return true;
    }
    return false;
}

[[nodiscard]] bool has_excessive_json_nesting(std::string_view json_text) noexcept {
    std::size_t depth = 0U;
    bool inside_string = false;
    bool escaped = false;

    for (const char character : json_text) {
        if (inside_string) {
            if (escaped) {
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                inside_string = false;
            }
            continue;
        }

        if (character == '"') {
            inside_string = true;
        } else if (character == '{' || character == '[') {
            ++depth;
            if (depth > ProjectCodec::kMaximumJsonNestingDepth) {
                return true;
            }
        } else if ((character == '}' || character == ']') && depth > 0U) {
            --depth;
        }
    }
    return false;
}

[[nodiscard]] bool is_safe_relative_path(const std::string& value) {
    // Project paths are portable: validate both separator styles regardless
    // of host OS, including Windows filename rules, before resolving them.
    if (value.empty() || value.front() == '/' || value.front() == '\\') return false;
    if (value.find(':') != std::string::npos) return false; // drive roots and NTFS alternate streams

    std::size_t component_start = 0U;
    for (std::size_t index = 0U; index <= value.size(); ++index) {
        if (index < value.size()) {
            const auto character = static_cast<unsigned char>(value[index]);
            if (character == 0U || character < 0x20U) return false;
            if (value[index] != '/' && value[index] != '\\') {
                // These characters are not legal in ordinary Win32 file names.
                if (value[index] == '<' || value[index] == '>' || value[index] == '"' ||
                    value[index] == '|' || value[index] == '?' || value[index] == '*') {
                    return false;
                }
                continue;
            }
        }

        const auto component = value.substr(component_start, index - component_start);
        if (component.empty() || component == "." || component == ".." ||
            component.front() == ' ' ||
            component.back() == '.' || component.back() == ' ' ||
            is_windows_reserved_component(component)) {
            return false;
        }
        component_start = index + 1U;
    }
    return true;
}
} // namespace

Result<void> ProjectCodec::validate(const ProjectDocument& document) {
    try {
        if (document.schema_version != kCurrentProjectSchemaVersion)
            return Result<void>::failure(ErrorCode::UnsupportedVersion, "Unsupported project schema version.");
        if (auto r = validate_text(document.id, 128, "Project id"); !r) return r;
        if (auto r = validate_text(document.name, 256, "Project name"); !r) return r;
        if (document.settings.sample_rate < 8000U || document.settings.sample_rate > 384000U)
            return Result<void>::failure(ErrorCode::Validation, "Project sample rate is out of range.");
        if (!std::isfinite(document.settings.tempo_bpm) ||
            document.settings.tempo_bpm < 20.0 || document.settings.tempo_bpm > 400.0)
            return Result<void>::failure(ErrorCode::Validation, "Project tempo must be between 20 and 400 BPM.");
        if (document.tracks.size() > kMaximumTracks)
            return Result<void>::failure(ErrorCode::Validation, "A project cannot contain more than 512 tracks.");
        if (document.assets.size() > kMaximumAssets)
            return Result<void>::failure(ErrorCode::Validation, "A project cannot contain more than 10000 media references.");

        std::unordered_set<std::string> track_ids;
        for (const auto& track : document.tracks) {
            if (auto r = validate_text(track.id, 128, "Track id"); !r) return r;
            if (auto r = validate_text(track.name, 128, "Track name"); !r) return r;
            if (!track_ids.insert(track.id).second)
                return Result<void>::failure(ErrorCode::Validation, "Track ids must be unique.");
            if (!std::isfinite(track.gain_db) || track.gain_db < -120.0F || track.gain_db > 24.0F)
                return Result<void>::failure(ErrorCode::Validation, "Track gain must be between -120 and +24 dB.");
            if (!std::isfinite(track.pan) || track.pan < -1.0F || track.pan > 1.0F)
                return Result<void>::failure(ErrorCode::Validation, "Track pan must be between -1 and +1.");
        }

        std::unordered_set<std::string> asset_ids;
        for (const auto& asset : document.assets) {
            if (auto r = validate_text(asset.id, 128, "Asset id"); !r) return r;
            if (!asset_ids.insert(asset.id).second)
                return Result<void>::failure(ErrorCode::Validation, "Media asset ids must be unique.");
            if (asset.relative_path.size() > 1024U || !is_safe_relative_path(asset.relative_path))
                return Result<void>::failure(ErrorCode::Validation,
                    "Media asset paths must be safe portable relative paths without traversal or reserved names.");
            if (asset.source_sample_rate > 384000U || asset.channels > 64U)
                return Result<void>::failure(ErrorCode::Validation, "Media asset audio metadata is out of range.");
            if (!std::isfinite(asset.duration_seconds) || asset.duration_seconds < 0.0 ||
                asset.duration_seconds > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
                return Result<void>::failure(ErrorCode::Validation, "Media asset duration is invalid.");
        }
        return Result<void>::success();
    } catch (const std::bad_alloc&) {
        return Result<void>::failure(ErrorCode::Io, "No memory");
    } catch (const std::length_error&) {
        return Result<void>::failure(ErrorCode::Io, "Too large");
    }
}

Result<std::string> ProjectCodec::encode(const ProjectDocument& document) {
    const auto validation = validate(document);
    if (!validation) return Result<std::string>::failure(validation.error().code, validation.error().message);
    try {
        Json root{
            {"schema_version", document.schema_version},
            {"project", {{"id", document.id}, {"name", document.name}}},
            {"settings", {{"sample_rate", document.settings.sample_rate}, {"tempo_bpm", document.settings.tempo_bpm}}},
            {"tracks", Json::array()},
            {"assets", Json::array()}
        };
        for (const auto& track : document.tracks) {
            root["tracks"].push_back({
                {"id", track.id}, {"name", track.name}, {"gain_db", track.gain_db},
                {"pan", track.pan}, {"muted", track.muted}, {"solo", track.solo}
            });
        }
        for (const auto& asset : document.assets) {
            root["assets"].push_back({
                {"id", asset.id}, {"relative_path", asset.relative_path},
                {"source_sample_rate", asset.source_sample_rate},
                {"channels", asset.channels}, {"duration_seconds", asset.duration_seconds}
            });
        }
        auto encoded = root.dump(2);
        if (encoded.size() > kMaximumDocumentBytes) {
            return Result<std::string>::failure(
                ErrorCode::Validation, "Encoded project exceeds the 64 MiB document limit.");
        }
        return Result<std::string>::success(std::move(encoded));
    } catch (const std::bad_alloc&) {
        return Result<std::string>::failure(ErrorCode::Io, "No memory");
    } catch (const std::length_error&) {
        return Result<std::string>::failure(ErrorCode::Io, "Too large");
    } catch (const Json::exception& e) {
        return Result<std::string>::failure(ErrorCode::Parse, e.what());
    }
}

Result<ProjectDocument> ProjectCodec::decode(std::string_view json_text) {
    if (json_text.size() > kMaximumDocumentBytes) {
        return Result<ProjectDocument>::failure(
            ErrorCode::Validation, "Project document exceeds the 64 MiB size limit.");
    }
    if (has_excessive_json_nesting(json_text)) {
        return Result<ProjectDocument>::failure(
            ErrorCode::Validation, "Project JSON nesting exceeds the configured depth limit.");
    }
    try {
        ProjectJsonPreflightSax preflight;
        (void)Json::sax_parse(json_text, &preflight);
        if (preflight.too_many_tracks()) {
            return Result<ProjectDocument>::failure(
                ErrorCode::Validation, "A project cannot contain more than 512 tracks.");
        }
        if (preflight.too_many_assets()) {
            return Result<ProjectDocument>::failure(
                ErrorCode::Validation, "A project cannot contain more than 10000 media references.");
        }
        if (preflight.invalid_root_container_type()) {
            return Result<ProjectDocument>::failure(
                ErrorCode::Parse,
                "Project, settings, tracks and assets have invalid JSON container types.");
        }

        const auto root = Json::parse(json_text);
        if (!root.is_object() || !root.contains("schema_version"))
            return Result<ProjectDocument>::failure(ErrorCode::Parse, "Project root or schema_version is missing.");

        ProjectDocument document;
        document.schema_version = root.at("schema_version").get<std::uint32_t>();
        if (document.schema_version != kCurrentProjectSchemaVersion)
            return Result<ProjectDocument>::failure(ErrorCode::UnsupportedVersion,
                "This project was written with an unsupported schema version.");

        const auto& project = root.at("project");
        const auto& settings = root.at("settings");
        const auto& tracks = root.at("tracks");
        const auto& assets = root.at("assets");
        if (!project.is_object() || !settings.is_object() ||
            !tracks.is_array() || !assets.is_array()) {
            return Result<ProjectDocument>::failure(
                ErrorCode::Parse,
                "Project, settings, tracks and assets have invalid JSON container types.");
        }
        if (tracks.size() > kMaximumTracks) {
            return Result<ProjectDocument>::failure(
                ErrorCode::Validation, "A project cannot contain more than 512 tracks.");
        }
        if (assets.size() > kMaximumAssets) {
            return Result<ProjectDocument>::failure(
                ErrorCode::Validation, "A project cannot contain more than 10000 media references.");
        }

        document.id = project.at("id").get<std::string>();
        document.name = project.at("name").get<std::string>();
        document.settings.sample_rate = settings.at("sample_rate").get<std::uint32_t>();
        document.settings.tempo_bpm = settings.at("tempo_bpm").get<double>();
        for (const auto& item : tracks) {
            document.tracks.push_back({
                item.at("id").get<std::string>(), item.at("name").get<std::string>(),
                item.at("gain_db").get<float>(), item.at("pan").get<float>(),
                item.at("muted").get<bool>(), item.at("solo").get<bool>()
            });
        }
        for (const auto& item : assets) {
            document.assets.push_back({
                item.at("id").get<std::string>(), item.at("relative_path").get<std::string>(),
                item.at("source_sample_rate").get<std::uint32_t>(), item.at("channels").get<std::uint32_t>(),
                item.at("duration_seconds").get<double>()
            });
        }
        const auto validation = validate(document);
        if (!validation)
            return Result<ProjectDocument>::failure(validation.error().code, validation.error().message);
        return Result<ProjectDocument>::success(std::move(document));
    } catch (const std::bad_alloc&) {
        return Result<ProjectDocument>::failure(ErrorCode::Io, "No memory");
    } catch (const std::length_error&) {
        return Result<ProjectDocument>::failure(ErrorCode::Io, "Too large");
    } catch (const Json::exception& e) {
        return Result<ProjectDocument>::failure(ErrorCode::Parse, e.what());
    } catch (const std::exception& e) {
        return Result<ProjectDocument>::failure(ErrorCode::Parse, e.what());
    }
}
} // namespace vmsound::projects
