#include "projects/project_codec.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <new>
#include <stdexcept>
#include <vector>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace vmsound::projects {
namespace {
using Json = nlohmann::json;
using core::ErrorCode;
using core::Result;

class ProjectJsonPreflightSax final : public Json::json_sax_t {
public:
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
    if (document.schema_version != kCurrentProjectSchemaVersion)
        return Result<void>::failure(ErrorCode::UnsupportedVersion, "Unsupported project schema version.");
    if (auto r = validate_text(document.id, 128, "Project id"); !r) return r;
    if (auto r = validate_text(document.name, 256, "Project name"); !r) return r;
    if (document.settings.sample_rate < 8000U || document.settings.sample_rate > 384000U)
        return Result<void>::failure(ErrorCode::Validation, "Project sample rate is out of range.");
    if (!std::isfinite(document.settings.tempo_bpm) ||
        document.settings.tempo_bpm < 20.0 || document.settings.tempo_bpm > 400.0)
        return Result<void>::failure(ErrorCode::Validation, "Project tempo must be between 20 and 400 BPM.");
    if (!std::isfinite(document.master_mix.gain_db) ||
        document.master_mix.gain_db < -90.0F || document.master_mix.gain_db > 12.0F)
        return Result<void>::failure(
            ErrorCode::Validation, "Master gain must be between -90 and +12 dB.");
    if (!std::isfinite(document.master_mix.pan) ||
        document.master_mix.pan < -1.0F || document.master_mix.pan > 1.0F)
        return Result<void>::failure(
            ErrorCode::Validation, "Master pan must be between -1 and +1.");
    if (document.tracks.size() > 512U)
        return Result<void>::failure(ErrorCode::Validation, "A project cannot contain more than 512 tracks.");
    if (document.assets.size() > 10000U)
        return Result<void>::failure(ErrorCode::Validation, "A project cannot contain more than 10000 media references.");

    std::unordered_set<std::string> track_ids;
    for (const auto& track : document.tracks) {
        if (auto r = validate_text(track.id, 128, "Track id"); !r) return r;
        if (auto r = validate_text(track.name, 128, "Track name"); !r) return r;
        if (!track_ids.insert(track.id).second)
            return Result<void>::failure(ErrorCode::Validation, "Track ids must be unique.");
        if (!std::isfinite(track.gain_db) || track.gain_db < -90.0F || track.gain_db > 12.0F)
            return Result<void>::failure(ErrorCode::Validation, "Track gain must be between -90 and +12 dB.");
        if (!std::isfinite(track.pan) || track.pan < -1.0F || track.pan > 1.0F)
            return Result<void>::failure(ErrorCode::Validation, "Track pan must be between -1 and +1.");
        for (const auto& band : track.equalizer_bands) {
            if (!std::isfinite(band.frequency_hz) ||
                !std::isfinite(band.gain_db) ||
                !std::isfinite(band.q) ||
                band.frequency_hz < 20.0F || band.frequency_hz > 20000.0F ||
                band.gain_db < -24.0F || band.gain_db > 24.0F ||
                band.q < 0.1F || band.q > 18.0F) {
                return Result<void>::failure(
                    ErrorCode::Validation,
                    "Track EQ frequency, gain or Q is outside the supported range.");
            }
            const float nyquist_limit = std::min(
                20000.0F, static_cast<float>(document.settings.sample_rate) * 0.45F);
            if (band.enabled && band.frequency_hz > nyquist_limit) {
                return Result<void>::failure(
                    ErrorCode::Validation,
                    "An enabled EQ frequency exceeds the safe Nyquist limit for this project sample rate.");
            }
        }

        const auto& compressor = track.compressor;
        if (!std::isfinite(compressor.threshold_db) ||
            compressor.threshold_db < -60.0F || compressor.threshold_db > 0.0F ||
            !std::isfinite(compressor.ratio) ||
            compressor.ratio < 1.0F || compressor.ratio > 20.0F ||
            !std::isfinite(compressor.attack_ms) ||
            compressor.attack_ms < 0.1F || compressor.attack_ms > 100.0F ||
            !std::isfinite(compressor.release_ms) ||
            compressor.release_ms < 10.0F || compressor.release_ms > 1000.0F ||
            !std::isfinite(compressor.knee_db) ||
            compressor.knee_db < 0.0F || compressor.knee_db > 24.0F ||
            !std::isfinite(compressor.makeup_gain_db) ||
            compressor.makeup_gain_db < -24.0F || compressor.makeup_gain_db > 24.0F) {
            return Result<void>::failure(
                ErrorCode::Validation,
                "Track compressor threshold, ratio, timing, knee or makeup gain is outside the supported range.");
        }
    }

    std::unordered_set<std::string> asset_ids;
    std::unordered_map<std::string, const MediaAssetReference*> assets_by_id;
    for (const auto& asset : document.assets) {
        if (auto r = validate_text(asset.id, 128, "Asset id"); !r) return r;
        if (!asset_ids.insert(asset.id).second)
            return Result<void>::failure(ErrorCode::Validation, "Media asset ids must be unique.");
        assets_by_id.emplace(asset.id, &asset);
        if (asset.relative_path.size() > 1024U || !is_safe_relative_path(asset.relative_path))
            return Result<void>::failure(ErrorCode::Validation,
                "Media asset paths must be safe relative paths without parent traversal.");
        if (asset.source_sample_rate > 384000U || asset.channels > 64U)
            return Result<void>::failure(ErrorCode::Validation, "Media asset audio metadata is out of range.");
        if (!std::isfinite(asset.duration_seconds) || asset.duration_seconds < 0.0 ||
            asset.duration_seconds > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
            return Result<void>::failure(ErrorCode::Validation, "Media asset duration is invalid.");
    }

    std::unordered_set<std::string> region_ids;
    std::size_t total_regions = 0U;
    for (const auto& track : document.tracks) {
        if (track.regions.size() > 10000U)
            return Result<void>::failure(
                ErrorCode::Validation, "A track cannot contain more than 10000 clip regions.");

        for (const auto& region : track.regions) {
            ++total_regions;
            if (total_regions > 100000U)
                return Result<void>::failure(
                    ErrorCode::Validation, "A project cannot contain more than 100000 clip regions.");
            if (auto r = validate_text(region.id, 128U, "Clip region id"); !r) return r;
            if (auto r = validate_text(region.asset_id, 128U, "Clip region asset id"); !r) return r;
            if (!region_ids.insert(region.id).second)
                return Result<void>::failure(
                    ErrorCode::Validation, "Clip region ids must be unique across the project.");
            if (!std::isfinite(region.gain_db) ||
                region.gain_db < -90.0F || region.gain_db > 12.0F) {
                return Result<void>::failure(
                    ErrorCode::Validation,
                    "Clip region gain must be finite and between -90 and +12 dB.");
            }
            if (region.fade_in_frames > region.length_frames ||
                region.fade_out_frames > region.length_frames - region.fade_in_frames) {
                return Result<void>::failure(
                    ErrorCode::Validation,
                    "Clip region fades must fit within its timeline duration without overlapping.");
            }
            if (region.length_frames == 0U ||
                region.timeline_start_frame > kMaximumProjectTimelineFrame ||
                region.length_frames >
                    kMaximumProjectTimelineFrame - region.timeline_start_frame) {
                return Result<void>::failure(
                    ErrorCode::Validation, "Clip region timeline range is invalid.");
            }

            const auto asset_iterator = assets_by_id.find(region.asset_id);
            if (asset_iterator == assets_by_id.end())
                return Result<void>::failure(
                    ErrorCode::Validation, "Clip region references an unknown media asset.");

            const auto& asset = *asset_iterator->second;
            if (asset.source_sample_rate == 0U || asset.channels == 0U ||
                !std::isfinite(asset.duration_seconds) || asset.duration_seconds <= 0.0) {
                return Result<void>::failure(
                    ErrorCode::Validation,
                    "Clip region references an asset without valid audio metadata.");
            }

            const long double available_source_frames =
                static_cast<long double>(asset.duration_seconds) *
                static_cast<long double>(asset.source_sample_rate);
            const long double required_source_end =
                static_cast<long double>(region.source_start_frame) +
                static_cast<long double>(region.length_frames) *
                    static_cast<long double>(asset.source_sample_rate) /
                    static_cast<long double>(document.settings.sample_rate);
            if (static_cast<long double>(region.source_start_frame) >=
                    available_source_frames ||
                required_source_end > available_source_frames + 1.0e-6L) {
                return Result<void>::failure(
                    ErrorCode::Validation,
                    "Clip region source range exceeds the referenced media asset.");
            }
        }
    }
    return Result<void>::success();
}

Result<std::string> ProjectCodec::encode(const ProjectDocument& document) {
    const auto validation = validate(document);
    if (!validation) return Result<std::string>::failure(validation.error().code, validation.error().message);
    try {
        Json root{
            {"schema_version", document.schema_version},
            {"project", {{"id", document.id}, {"name", document.name}}},
            {"settings", {{"sample_rate", document.settings.sample_rate}, {"tempo_bpm", document.settings.tempo_bpm}}},
            {"master", {
                {"gain_db", document.master_mix.gain_db},
                {"pan", document.master_mix.pan},
                {"muted", document.master_mix.muted}
            }},
            {"tracks", Json::array()},
            {"assets", Json::array()}
        };
        for (const auto& track : document.tracks) {
            Json track_json{
                {"id", track.id}, {"name", track.name}, {"gain_db", track.gain_db},
                {"pan", track.pan}, {"muted", track.muted}, {"solo", track.solo},
                {"regions", Json::array()},
                {"eq_bands", Json::array()},
                {"compressor", {
                    {"enabled", track.compressor.enabled},
                    {"threshold_db", track.compressor.threshold_db},
                    {"ratio", track.compressor.ratio},
                    {"attack_ms", track.compressor.attack_ms},
                    {"release_ms", track.compressor.release_ms},
                    {"knee_db", track.compressor.knee_db},
                    {"makeup_gain_db", track.compressor.makeup_gain_db}
                }}
            };
            for (const auto& band : track.equalizer_bands) {
                track_json["eq_bands"].push_back({
                    {"enabled", band.enabled},
                    {"frequency_hz", band.frequency_hz},
                    {"gain_db", band.gain_db},
                    {"q", band.q}
                });
            }
            for (const auto& region : track.regions) {
                track_json["regions"].push_back({
                    {"id", region.id},
                    {"asset_id", region.asset_id},
                    {"timeline_start_frame", region.timeline_start_frame},
                    {"source_start_frame", region.source_start_frame},
                    {"length_frames", region.length_frames},
                    {"gain_db", region.gain_db},
                    {"fade_in_frames", region.fade_in_frames},
                    {"fade_out_frames", region.fade_out_frames}
                });
            }
            root["tracks"].push_back(std::move(track_json));
        }
        for (const auto& asset : document.assets) {
            root["assets"].push_back({
                {"id", asset.id}, {"relative_path", asset.relative_path},
                {"source_sample_rate", asset.source_sample_rate},
                {"channels", asset.channels}, {"duration_seconds", asset.duration_seconds}
            });
        }
        return Result<std::string>::success(root.dump(2));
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
        const auto source_schema_version =
            root.at("schema_version").get<std::uint32_t>();
        if (source_schema_version < 1U ||
            source_schema_version > kCurrentProjectSchemaVersion) {
            return Result<ProjectDocument>::failure(
                ErrorCode::UnsupportedVersion,
                "This project was written with an unsupported schema version.");
        }

        // Schema 1 had no timeline regions; schema 2 added them. Schema 3
        // added master-mix settings. Schema 4 adds region gain/fades; schema 5
        // adds eight persistent EQ bands; schema 6 adds per-track compressor
        // settings. Older projects receive a disabled neutral compressor.
        document.schema_version = kCurrentProjectSchemaVersion;

        const auto& project = root.at("project");
        const auto& settings = root.at("settings");
        document.id = project.at("id").get<std::string>();
        document.name = project.at("name").get<std::string>();
        document.settings.sample_rate = settings.at("sample_rate").get<std::uint32_t>();
        document.settings.tempo_bpm = settings.at("tempo_bpm").get<double>();
        if (source_schema_version >= 3U) {
            const auto& master = root.at("master");
            document.master_mix.gain_db = master.at("gain_db").get<float>();
            document.master_mix.pan = master.at("pan").get<float>();
            document.master_mix.muted = master.at("muted").get<bool>();
        }
        for (const auto& item : root.at("tracks")) {
            TrackDefinition track{
                item.at("id").get<std::string>(),
                item.at("name").get<std::string>(),
                item.at("gain_db").get<float>(),
                item.at("pan").get<float>(),
                item.at("muted").get<bool>(),
                item.at("solo").get<bool>(),
                {}
            };
            if (source_schema_version >= 5U) {
                if (!item.contains("eq_bands") ||
                    !item.at("eq_bands").is_array() ||
                    item.at("eq_bands").size() != kProjectEqualizerBandCount) {
                    return Result<ProjectDocument>::failure(
                        ErrorCode::Parse,
                        "Schema 5 tracks must contain exactly eight EQ band settings.");
                }
                for (std::size_t band_index = 0U;
                     band_index < kProjectEqualizerBandCount;
                     ++band_index) {
                    const auto& band_item = item.at("eq_bands").at(band_index);
                    track.equalizer_bands[band_index] = {
                        band_item.at("enabled").get<bool>(),
                        band_item.at("frequency_hz").get<float>(),
                        band_item.at("gain_db").get<float>(),
                        band_item.at("q").get<float>()
                    };
                }
            }
            if (source_schema_version >= 6U) {
                if (!item.contains("compressor") || !item.at("compressor").is_object()) {
                    return Result<ProjectDocument>::failure(
                        ErrorCode::Parse,
                        "Schema 6 tracks must contain an object with compressor settings.");
                }
                const auto& compressor = item.at("compressor");
                track.compressor = {
                    compressor.at("enabled").get<bool>(),
                    compressor.at("threshold_db").get<float>(),
                    compressor.at("ratio").get<float>(),
                    compressor.at("attack_ms").get<float>(),
                    compressor.at("release_ms").get<float>(),
                    compressor.at("knee_db").get<float>(),
                    compressor.at("makeup_gain_db").get<float>()
                };
            }
            if (item.contains("regions") && !item.at("regions").is_null()) {
                for (const auto& region_item : item.at("regions")) {
                    ClipRegionDefinition region{
                        region_item.at("id").get<std::string>(),
                        region_item.at("asset_id").get<std::string>(),
                        region_item.at("timeline_start_frame").get<std::uint64_t>(),
                        region_item.at("source_start_frame").get<std::uint64_t>(),
                        region_item.at("length_frames").get<std::uint64_t>()
                    };
                    if (source_schema_version >= 4U) {
                        region.gain_db = region_item.at("gain_db").get<float>();
                        region.fade_in_frames =
                            region_item.at("fade_in_frames").get<std::uint64_t>();
                        region.fade_out_frames =
                            region_item.at("fade_out_frames").get<std::uint64_t>();
                    }
                    track.regions.push_back(std::move(region));
                }
            }
            document.tracks.push_back(std::move(track));
        }
        for (const auto& item : root.at("assets")) {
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
    } catch (const Json::exception& e) {
        return Result<ProjectDocument>::failure(ErrorCode::Parse, e.what());
    } catch (const std::exception& e) {
        return Result<ProjectDocument>::failure(ErrorCode::Parse, e.what());
    }
}
} // namespace vmsound::projects
