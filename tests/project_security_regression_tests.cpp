#include "projects/project_codec.hpp"
#include "projects/project_store.hpp"
#include "projects/detail/windows_project_path.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <array>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <sddl.h>
#else
#include <cstdlib>
#include <sys/stat.h>
#endif

namespace {
vmsound::projects::ProjectDocument make_project() {
    using namespace vmsound::projects;
    ProjectDocument document;
    document.id = "vm-project-001";
    document.name = "Foundation Test";
    document.settings.sample_rate = 96000;
    document.settings.tempo_bpm = 128.0;
    document.tracks.push_back({"track-1", "Lead", -3.0F, -0.25F, false, true});
    document.assets.push_back({"asset-1", "Media/audio/lead.wav", 48000, 2, 12.5});
    return document;
}

class ScopedTestDirectory final {
public:
    ScopedTestDirectory() : path_(create_private_directory()) {}

    ~ScopedTestDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    ScopedTestDirectory(const ScopedTestDirectory&) = delete;
    ScopedTestDirectory& operator=(const ScopedTestDirectory&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    [[nodiscard]] static std::filesystem::path create_private_directory() {
#ifdef _WIN32
        // CreateDirectoryW is exclusive: a pre-existing file, directory or
        // reparse-point collision is never followed or reused. The protected
        // DACL grants full access to OWNER RIGHTS and does not inherit broad
        // permissions from the shared temporary parent directory.
        std::wstring temporary_root(MAX_PATH + 1U, L'\0');
        const DWORD root_length = GetTempPathW(
            static_cast<DWORD>(temporary_root.size()), temporary_root.data());
        if (root_length == 0U || root_length >= static_cast<DWORD>(temporary_root.size())) {
            throw std::runtime_error("Unable to resolve the Windows temporary directory.");
        }
        temporary_root.resize(root_length);

        std::random_device random;
        for (unsigned int attempt = 0U; attempt < 16U; ++attempt) {
            const auto suffix = std::to_wstring(random()) + L"-" +
                std::to_wstring(random()) + L"-" + std::to_wstring(random()) +
                L"-" + std::to_wstring(random());
            const auto candidate =
                std::filesystem::path(temporary_root) / (L"vmsound-foundation-" + suffix);
            PSECURITY_DESCRIPTOR security_descriptor = nullptr;
            if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    L"D:P(A;OICI;FA;;;OW)",
                    SDDL_REVISION_1,
                    &security_descriptor,
                    nullptr) == 0) {
                throw std::runtime_error("Unable to create the Windows test directory security descriptor.");
            }

            SECURITY_ATTRIBUTES security_attributes{
                sizeof(SECURITY_ATTRIBUTES), security_descriptor, FALSE};
            const BOOL created = CreateDirectoryW(candidate.c_str(), &security_attributes);
            const DWORD creation_error = created != 0 ? ERROR_SUCCESS : GetLastError();
            LocalFree(security_descriptor);

            if (created != 0) return candidate;
            if (creation_error != ERROR_ALREADY_EXISTS && creation_error != ERROR_FILE_EXISTS) {
                throw std::runtime_error("Unable to create a private Windows test directory.");
            }
        }
        throw std::runtime_error("Unable to allocate a unique Windows test directory.");
#else
        auto pattern = (std::filesystem::temp_directory_path() /
            "vmsound-foundation-XXXXXX").string();
        std::vector<char> writable_pattern(pattern.begin(), pattern.end());
        writable_pattern.push_back('\0');
        if (mkdtemp(writable_pattern.data()) == nullptr) {
            throw std::runtime_error("Unable to create a private test directory.");
        }
        return std::filesystem::path(writable_pattern.data());
#endif
    }

    std::filesystem::path path_;
};
} // namespace

#ifndef _WIN32
TEST_CASE("Project security regression — Project test directories are private in the shared temporary location") {
    const ScopedTestDirectory directory;
    struct stat information{};
    REQUIRE(::stat(directory.path().c_str(), &information) == 0);
    REQUIRE(S_ISDIR(information.st_mode));
    REQUIRE((information.st_mode & (S_IRWXG | S_IRWXO)) == 0);
}
#endif

TEST_CASE("Project security regression — Windows project path parser resolves drive and extended-drive roots") {
    using vmsound::projects::detail::parse_windows_absolute_path;

    const auto drive = parse_windows_absolute_path(
        LR"(C:\Users\Audio\Project.vmsproj)");
    REQUIRE(drive);
    REQUIRE(drive.value().native_root == LR"(\??\C:\)");
    REQUIRE((drive.value().components ==
        std::vector<std::wstring>{L"Users", L"Audio", L"Project.vmsproj"}));

    const auto extended = parse_windows_absolute_path(
        LR"(\\?\C:\Users\Audio\Project.vmsproj)");
    REQUIRE(extended);
    REQUIRE(extended.value().native_root == LR"(\??\C:\)");
    REQUIRE(extended.value().components == drive.value().components);
}

TEST_CASE("Project security regression — Windows project path parser treats UNC share as the root") {
    using vmsound::projects::detail::parse_windows_absolute_path;

    const auto unc = parse_windows_absolute_path(
        LR"(\\render-node\projects\Studio\Session.vmsproj)");
    REQUIRE(unc);
    REQUIRE(unc.value().native_root == LR"(\??\UNC\render-node\projects\)");
    REQUIRE((unc.value().components ==
        std::vector<std::wstring>{L"Studio", L"Session.vmsproj"}));

    const auto extended_unc = parse_windows_absolute_path(
        LR"(\\?\UNC\render-node\projects\Studio\Session.vmsproj)");
    REQUIRE(extended_unc);
    REQUIRE(extended_unc.value().native_root == unc.value().native_root);
    REQUIRE(extended_unc.value().components == unc.value().components);
}

TEST_CASE("Project security regression — Windows project path parser normalizes within but never above a share root") {
    using vmsound::projects::detail::parse_windows_absolute_path;

    const auto normalized = parse_windows_absolute_path(
        LR"(\\server\share\Projects\Temp\..\Session.vmsproj)");
    REQUIRE(normalized);
    REQUIRE(normalized.value().native_root == LR"(\??\UNC\server\share\)");
    REQUIRE((normalized.value().components ==
        std::vector<std::wstring>{L"Projects", L"Session.vmsproj"}));

    const auto escape_share = parse_windows_absolute_path(
        LR"(\\server\share\..\other-share\Session.vmsproj)");
    REQUIRE_FALSE(escape_share);
}

TEST_CASE("Project security regression — Windows project path parser supports volume GUID roots and case-insensitive UNC prefixes") {
    using vmsound::projects::detail::parse_windows_absolute_path;

    const auto volume = parse_windows_absolute_path(
        LR"(\\?\Volume{01234567-89AB-CDEF-0123-456789ABCDEF}\Projects\Session.vmsproj)");
    REQUIRE(volume);
    REQUIRE(volume.value().native_root ==
        LR"(\??\Volume{01234567-89AB-CDEF-0123-456789ABCDEF}\)");
    REQUIRE((volume.value().components ==
        std::vector<std::wstring>{L"Projects", L"Session.vmsproj"}));

    const auto mixed_case_unc = parse_windows_absolute_path(
        LR"(\\?\uNc\render-node\projects\Session.vmsproj)");
    REQUIRE(mixed_case_unc);
    REQUIRE(mixed_case_unc.value().native_root ==
        LR"(\??\UNC\render-node\projects\)");
}

TEST_CASE("Project security regression — Windows project path parser rejects device namespaces and reserved file names") {
    using vmsound::projects::detail::parse_windows_absolute_path;

    REQUIRE_FALSE(parse_windows_absolute_path(LR"(\\.\PhysicalDrive0)"));
    REQUIRE_FALSE(parse_windows_absolute_path(LR"(\\?\GLOBALROOT\Device\HarddiskVolume1\x.vmsproj)"));
    REQUIRE_FALSE(parse_windows_absolute_path(LR"(C:\Projects\CON.vmsproj)"));
    REQUIRE_FALSE(parse_windows_absolute_path(L"C:\\Projects\\COM\u00B9.vmsproj"));
    REQUIRE_FALSE(parse_windows_absolute_path(LR"(\\server\share)"));
    REQUIRE_FALSE(parse_windows_absolute_path(LR"(\\server\share\)"));
    REQUIRE_FALSE(parse_windows_absolute_path(LR"(C:\Projects\)"));
    REQUIRE_FALSE(parse_windows_absolute_path(LR"(C:\Projects\Session.vmsproj\)"));
    REQUIRE_FALSE(parse_windows_absolute_path(LR"(\\server\..\share\Session.vmsproj)"));
}

TEST_CASE("Project security regression — Project codec round-trips a versioned document") {
    const auto original = make_project();
    const auto encoded = vmsound::projects::ProjectCodec::encode(original);
    REQUIRE(encoded);
    const auto decoded = vmsound::projects::ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().schema_version == vmsound::projects::kCurrentProjectSchemaVersion);
    REQUIRE(decoded.value().id == original.id);
    REQUIRE(decoded.value().name == original.name);
    REQUIRE(decoded.value().settings.sample_rate == 96000);
    REQUIRE(decoded.value().tracks.size() == 1);
    REQUIRE(decoded.value().tracks.front().pan == -0.25F);
    REQUIRE(decoded.value().assets.front().relative_path == "Media/audio/lead.wav");
}

TEST_CASE("Project security regression — Project codec rejects unsupported versions and unsafe paths") {
    auto document = make_project();
    document.schema_version = 99;
    const auto wrong_version = vmsound::projects::ProjectCodec::encode(document);
    REQUIRE_FALSE(wrong_version);
    REQUIRE(wrong_version.error().code == vmsound::core::ErrorCode::UnsupportedVersion);
    document = make_project();
    document.assets.front().relative_path = "../outside.wav";
    const auto unsafe_path = vmsound::projects::ProjectCodec::validate(document);
    REQUIRE_FALSE(unsafe_path);
    REQUIRE(unsafe_path.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project security regression — Project codec rejects platform-independent unsafe media paths") {
    using namespace vmsound::projects;
    const std::array<std::string, 23U> unsafe_paths{
        R"(..\outside.wav)",
        R"(C:\outside.wav)",
        R"(\\server\share\audio.wav)",
        R"(/absolute/audio.wav)",
        R"(Media\..\..\outside.wav)",
        R"(.)",
        R"(Media//audio.wav)",
        R"(Media/CON)",
        R"(Media/NUL.wav)",
        R"(Media/PRN.txt)",
        R"(Media/AUX)",
        R"(Media/COM1.wav)",
        R"(Media/LPT9.wav)",
        R"(Media/conin$)",
        R"(Media/conout$)",
        "Media/ CON.wav",
        "Media/COM1 .wav",
        "Media/COM\xC2\xB9.wav",
        "Media/LPT\xC2\xB3.wav",
        R"(Media/trailing.)",
        R"(Media/trailing )",
        R"(Media/invalid?.wav)",
        R"(Media/alternate|stream.wav)"
    };

    for (const auto& path : unsafe_paths) {
        auto document = make_project();
        document.assets.front().relative_path = path;
        const auto validation = ProjectCodec::validate(document);
        INFO("Rejected unsafe path: " << path);
        REQUIRE_FALSE(validation);
        REQUIRE(validation.error().code == vmsound::core::ErrorCode::Validation);
    }

    auto document = make_project();
    document.assets.front().relative_path = R"(Media\audio\lead.wav)";
    REQUIRE(ProjectCodec::validate(document));
}

TEST_CASE("Project security regression — Project codec reports malformed JSON without throwing") {
    const auto decoded = vmsound::projects::ProjectCodec::decode("{not-json");
    REQUIRE_FALSE(decoded);
    REQUIRE(decoded.error().code == vmsound::core::ErrorCode::Parse);
}

TEST_CASE("Project security regression — Project codec requires object and array container types") {
    using namespace vmsound::projects;
    const std::array<std::string, 8U> malformed_documents{
        R"({"schema_version":1,"project":[],"settings":{},"tracks":[],"assets":[]})",
        R"({"schema_version":1,"project":"invalid","settings":{},"tracks":[],"assets":[]})",
        R"({"schema_version":1,"project":{},"settings":[],"tracks":[],"assets":[]})",
        R"({"schema_version":1,"project":{},"settings":42,"tracks":[],"assets":[]})",
        R"({"schema_version":1,"project":{},"settings":{},"tracks":{},"assets":[]})",
        R"({"schema_version":1,"project":{},"settings":{},"tracks":[],"assets":{}})",
        R"({"schema_version":1,"project":{},"settings":{},"tracks":{"ignored":[{},{},{}]},"assets":[]})",
        R"({"schema_version":1,"project":{},"settings":{},"tracks":[],"assets":42})"
    };

    for (const auto& json : malformed_documents) {
        const auto decoded = ProjectCodec::decode(json);
        INFO("Malformed project container: " << json);
        REQUIRE_FALSE(decoded);
        REQUIRE(decoded.error().code == vmsound::core::ErrorCode::Parse);
    }
}

TEST_CASE("Project security regression — Project codec enforces track and asset collection limits before copying items") {
    using namespace vmsound::projects;
    const auto make_collection_document = [](bool tracks, std::size_t count) {
        std::string json =
            R"({"schema_version":1,"project":{"id":"p","name":"p"},"settings":{"sample_rate":48000,"tempo_bpm":120},"tracks":[)";
        if (!tracks) json += "],\"assets\":[";
        for (std::size_t index = 0U; index < count; ++index) {
            if (index != 0U) json.push_back(',');
            json += "{}";
        }
        json += tracks ? R"(],"assets":[]})" : "]}";
        return json;
    };

    const auto too_many_tracks =
        ProjectCodec::decode(make_collection_document(true, ProjectCodec::kMaximumTracks + 1U));
    REQUIRE_FALSE(too_many_tracks);
    REQUIRE(too_many_tracks.error().code == vmsound::core::ErrorCode::Validation);

    const auto too_many_assets =
        ProjectCodec::decode(make_collection_document(false, ProjectCodec::kMaximumAssets + 1U));
    REQUIRE_FALSE(too_many_assets);
    REQUIRE(too_many_assets.error().code == vmsound::core::ErrorCode::Validation);

    auto escaped_track_key = make_collection_document(
        true, ProjectCodec::kMaximumTracks + 1U);
    const auto track_key_position = escaped_track_key.find(R"("tracks")");
    REQUIRE(track_key_position != std::string::npos);
    escaped_track_key.replace(track_key_position, 8U, R"("tr\u0061cks")");
    const auto too_many_escaped_tracks = ProjectCodec::decode(escaped_track_key);
    REQUIRE_FALSE(too_many_escaped_tracks);
    REQUIRE(too_many_escaped_tracks.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project security regression — Project codec accepts track and asset collections at their exact limits") {
    using namespace vmsound::projects;
    auto document = make_project();

    document.tracks.reserve(ProjectCodec::kMaximumTracks);
    while (document.tracks.size() < ProjectCodec::kMaximumTracks) {
        const auto index = document.tracks.size();
        document.tracks.push_back({
            "track-limit-" + std::to_string(index), "Track", 0.0F, 0.0F, false, false});
    }

    document.assets.reserve(ProjectCodec::kMaximumAssets);
    while (document.assets.size() < ProjectCodec::kMaximumAssets) {
        const auto index = document.assets.size();
        document.assets.push_back({
            "asset-limit-" + std::to_string(index),
            "Media/audio/asset-limit-" + std::to_string(index) + ".wav",
            48000U, 2U, 1.0});
    }

    const auto encoded = ProjectCodec::encode(document);
    REQUIRE(encoded);
    const auto decoded = ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().tracks.size() == ProjectCodec::kMaximumTracks);
    REQUIRE(decoded.value().assets.size() == ProjectCodec::kMaximumAssets);
}

TEST_CASE("Project security regression — Project codec rejects oversized JSON before parsing") {
    using namespace vmsound::projects;
    std::string oversized(ProjectCodec::kMaximumDocumentBytes + 1U, ' ');
    const auto decoded = ProjectCodec::decode(oversized);
    REQUIRE_FALSE(decoded);
    REQUIRE(decoded.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project security regression — Project codec rejects JSON nesting beyond the configured limit") {
    using namespace vmsound::projects;
    std::string nested;
    nested.append(ProjectCodec::kMaximumJsonNestingDepth + 1U, '[');
    nested.append(ProjectCodec::kMaximumJsonNestingDepth + 1U, ']');

    const auto decoded = ProjectCodec::decode(nested);
    REQUIRE_FALSE(decoded);
    REQUIRE(decoded.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project security regression — Project codec accepts JSON at the configured nesting limit") {
    using namespace vmsound::projects;
    const auto base = ProjectCodec::encode(make_project());
    REQUIRE(base);

    std::string document = base.value();
    REQUIRE_FALSE(document.empty());
    REQUIRE(document.back() == '}');
    document.pop_back();
    document += ",\"nested\":";

    constexpr std::size_t nested_array_depth =
        ProjectCodec::kMaximumJsonNestingDepth - 1U;
    document.append(nested_array_depth, '[');
    document += "null";
    document.append(nested_array_depth, ']');
    document.push_back('}');

    const auto decoded = ProjectCodec::decode(document);
    REQUIRE(decoded);
    REQUIRE(decoded.value().id == "vm-project-001");
}

TEST_CASE("Project security regression — Project codec ignores bracket characters inside JSON strings when checking nesting") {
    using namespace vmsound::projects;
    auto document = make_project();
    document.name = "escaped quote: \\\"";
    document.name.append(ProjectCodec::kMaximumJsonNestingDepth, '[');

    const auto encoded = ProjectCodec::encode(document);
    REQUIRE(encoded);
    const auto decoded = ProjectCodec::decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().name == document.name);
}

TEST_CASE("Project security regression — ProjectStore saves, atomically replaces and loads project data") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto path = directory.path() / "Session.vmsproj";
    const auto original = make_project();
    REQUIRE(ProjectStore::save(path, original));
    REQUIRE(std::filesystem::exists(path));
    auto replacement = original;
    replacement.name = "Updated Session";
    REQUIRE(ProjectStore::save(path, replacement));
    const auto loaded = ProjectStore::load(path);
    REQUIRE(loaded);
    REQUIRE(loaded.value().name == "Updated Session");
    REQUIRE(loaded.value().tracks.size() == 1);
}

TEST_CASE("Project security regression — ProjectStore removes temporary files when destination replacement fails") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto destination_directory = directory.path() / "ExistingDirectory.vmsproj";
    REQUIRE(std::filesystem::create_directory(destination_directory));

    const auto saved = ProjectStore::save(destination_directory, make_project());
    REQUIRE_FALSE(saved);
    REQUIRE(std::filesystem::is_directory(destination_directory));

    std::size_t temporary_files = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(directory.path())) {
        const auto filename = entry.path().filename().string();
        if (filename.starts_with(".vmsound-project-") && filename.ends_with(".tmp")) {
            ++temporary_files;
        }
    }
    REQUIRE(temporary_files == 0U);
}

TEST_CASE("Project security regression — ProjectStore normalizes user-selected parent traversal before safe directory walking") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto actual_directory = directory.path() / "Actual";
    REQUIRE(std::filesystem::create_directory(actual_directory));

    const auto destination = directory.path() / "Unused" / ".." /
        "Actual" / "Normalized.vmsproj";
    REQUIRE(ProjectStore::save(destination, make_project()));
    const auto loaded = ProjectStore::load(destination);
    REQUIRE(loaded);
    REQUIRE(loaded.value().name == "Foundation Test");
}

TEST_CASE("Project security regression — ProjectStore creates nested directories and saves through the opened directory chain") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto destination = directory.path() / "Projects" / "Session" / "Nested.vmsproj";

    REQUIRE(ProjectStore::save(destination, make_project()));
    REQUIRE(std::filesystem::is_regular_file(destination));
    const auto loaded = ProjectStore::load(destination);
    REQUIRE(loaded);
    REQUIRE(loaded.value().name == "Foundation Test");
}

#ifndef _WIN32
TEST_CASE("Project security regression — ProjectStore refuses a symbolic link in the destination parent chain") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto real_directory = directory.path() / "Real";
    const auto linked_directory = directory.path() / "Linked";
    REQUIRE(std::filesystem::create_directory(real_directory));
    const auto existing_project = real_directory / "Existing.vmsproj";
    REQUIRE(ProjectStore::save(existing_project, make_project()));

    std::error_code link_error;
    std::filesystem::create_directory_symlink(real_directory, linked_directory, link_error);
    if (link_error) SKIP("The test environment does not permit directory symlink creation.");

    const auto destination = linked_directory / "ShouldNotExist.vmsproj";
    const auto saved = ProjectStore::save(destination, make_project());
    REQUIRE_FALSE(saved);
    REQUIRE_FALSE(std::filesystem::exists(real_directory / destination.filename()));

    const auto loaded_through_link = ProjectStore::load(linked_directory / existing_project.filename());
    REQUIRE_FALSE(loaded_through_link);
    REQUIRE(loaded_through_link.error().code == vmsound::core::ErrorCode::Io);
}
#endif

#ifdef _WIN32
TEST_CASE("Project security regression — ProjectStore rejects reserved Windows project filenames") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const std::array<std::filesystem::path, 3U> reserved_names{
        L"CON.vmsproj", L"NUL.wav.vmsproj", L"COM\u00B9.vmsproj"
    };
    for (const auto& filename : reserved_names) {
        const auto saved = ProjectStore::save(directory.path() / filename, make_project());
        REQUIRE_FALSE(saved);
    }
}
#endif

#ifdef _WIN32
TEST_CASE("Project security regression — ProjectStore atomically replaces a project while a reader keeps the old handle open") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto path = directory.path() / L"SharedRead.vmsproj";
    REQUIRE(ProjectStore::save(path, make_project()));

    struct ScopedReaderHandle final {
        HANDLE value{INVALID_HANDLE_VALUE};
        ~ScopedReaderHandle() {
            if (value != INVALID_HANDLE_VALUE) (void)CloseHandle(value);
        }
    } reader{
        CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr)
    };
    REQUIRE(reader.value != INVALID_HANDLE_VALUE);

    auto replacement = make_project();
    replacement.name = "Replacement While Reader Open";
    const auto saved = ProjectStore::save(path, replacement);
    REQUIRE(saved);

    LARGE_INTEGER size{};
    REQUIRE(GetFileSizeEx(reader.value, &size) != 0);
    REQUIRE(size.QuadPart > 0);
    REQUIRE(size.QuadPart <= static_cast<LONGLONG>(ProjectStore::kMaximumProjectFileBytes));
    std::vector<char> old_contents(static_cast<std::size_t>(size.QuadPart));
    DWORD bytes_read = 0U;
    const BOOL read_succeeded = ReadFile(
        reader.value, old_contents.data(), static_cast<DWORD>(old_contents.size()),
        &bytes_read, nullptr);
    REQUIRE(read_succeeded != 0);
    REQUIRE(bytes_read == old_contents.size());
    REQUIRE(std::string(old_contents.data(), old_contents.size()).find("Foundation Test") !=
            std::string::npos);

    const auto loaded = ProjectStore::load(path);
    REQUIRE(loaded);
    REQUIRE(loaded.value().name == "Replacement While Reader Open");
}
#endif

#ifdef _WIN32
TEST_CASE("Project security regression — ProjectStore refuses Windows reparse points in the destination parent chain") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto real_directory = directory.path() / L"Real";
    const auto linked_directory = directory.path() / L"Linked";
    REQUIRE(std::filesystem::create_directory(real_directory));
    const auto existing_project = real_directory / L"Existing.vmsproj";
    REQUIRE(ProjectStore::save(existing_project, make_project()));

    DWORD flags = SYMBOLIC_LINK_FLAG_DIRECTORY;
#ifdef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
    flags |= SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
#endif
    if (CreateSymbolicLinkW(
            linked_directory.c_str(), real_directory.c_str(), flags) == FALSE) {
        SKIP("The Windows test environment does not permit directory symbolic links. Win32 error: " +
            std::to_string(GetLastError()));
    }

    const auto destination = linked_directory / L"ShouldNotExist.vmsproj";
    const auto saved = ProjectStore::save(destination, make_project());
    REQUIRE_FALSE(saved);
    REQUIRE_FALSE(std::filesystem::exists(real_directory / destination.filename()));

    const auto loaded = ProjectStore::load(linked_directory / existing_project.filename());
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Io);
}
#endif

#ifndef _WIN32
TEST_CASE("Project security regression — ProjectStore replaces a final symbolic link without modifying its target") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto target = directory.path() / "Target.vmsproj";
    const auto destination = directory.path() / "Linked.vmsproj";
    REQUIRE(ProjectStore::save(target, make_project()));

    std::error_code link_error;
    std::filesystem::create_symlink(target.filename(), destination, link_error);
    if (link_error) SKIP("The test environment does not permit symbolic-link creation.");

    auto replacement = make_project();
    replacement.name = "Replacement Project";
    REQUIRE(ProjectStore::save(destination, replacement));
    REQUIRE_FALSE(std::filesystem::is_symlink(destination));

    const auto target_document = ProjectStore::load(target);
    REQUIRE(target_document);
    REQUIRE(target_document.value().name == "Foundation Test");

    const auto destination_document = ProjectStore::load(destination);
    REQUIRE(destination_document);
    REQUIRE(destination_document.value().name == "Replacement Project");
}
#endif

#if defined(__linux__)
TEST_CASE("Project security regression — ProjectStore saves and loads through searchable parent directories without read access") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto restricted_parent = directory.path() / "SearchOnly";
    REQUIRE(std::filesystem::create_directory(restricted_parent));

    struct RestoreDirectoryPermissions final {
        std::filesystem::path path;
        ~RestoreDirectoryPermissions() {
            std::error_code ignored;
            std::filesystem::permissions(
                path,
                std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace,
                ignored);
        }
    } restore{restricted_parent};

    std::error_code permission_error;
    std::filesystem::permissions(
        restricted_parent,
        std::filesystem::perms::owner_write | std::filesystem::perms::owner_exec,
        std::filesystem::perm_options::replace,
        permission_error);
    if (permission_error) SKIP("The test environment cannot change directory permissions.");

    const auto path = restricted_parent / "Restricted.vmsproj";
    REQUIRE(ProjectStore::save(path, make_project()));

    const auto loaded = ProjectStore::load(path);
    REQUIRE(loaded);
    REQUIRE(loaded.value().name == "Foundation Test");
}
#endif

TEST_CASE("Project security regression — ProjectStore concurrent saves never expose a partial project") {
    using namespace vmsound::projects;
    constexpr std::size_t writer_count = 8U;
    const ScopedTestDirectory directory;
    const auto path = directory.path() / "Concurrent.vmsproj";
    std::array<bool, writer_count> saved{};
    std::array<std::jthread, writer_count> writers{};

    for (std::size_t index = 0U; index < writer_count; ++index) {
        writers[index] = std::jthread([&, index] {
            auto document = make_project();
            document.name = "Concurrent Session " + std::to_string(index);
            saved[index] = static_cast<bool>(ProjectStore::save(path, document));
        });
    }
    for (auto& writer : writers) writer.join();

    for (const bool succeeded : saved) REQUIRE(succeeded);
    const auto loaded = ProjectStore::load(path);
    REQUIRE(loaded);
    REQUIRE(loaded.value().name.starts_with("Concurrent Session "));
}

#ifdef _WIN32
TEST_CASE("Project security regression — ProjectStore replaces a final Windows symbolic link, not its target") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto target = directory.path() / L"Target.vmsproj";
    const auto destination = directory.path() / L"Linked.vmsproj";
    REQUIRE(ProjectStore::save(target, make_project()));

    DWORD flags = 0U;
#ifdef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
    flags |= SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
#endif
    if (CreateSymbolicLinkW(destination.c_str(), target.c_str(), flags) == FALSE) {
        SKIP("The Windows test environment does not permit file symbolic links. Win32 error: " +
            std::to_string(GetLastError()));
    }

    const auto symlink_load = ProjectStore::load(destination);
    REQUIRE_FALSE(symlink_load);

    auto replacement = make_project();
    replacement.name = "Replacement Project";
    REQUIRE(ProjectStore::save(destination, replacement));
    const DWORD attributes = GetFileAttributesW(destination.c_str());
    REQUIRE(attributes != INVALID_FILE_ATTRIBUTES);
    REQUIRE((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0U);

    const auto target_document = ProjectStore::load(target);
    REQUIRE(target_document);
    REQUIRE(target_document.value().name == "Foundation Test");
    const auto replacement_document = ProjectStore::load(destination);
    REQUIRE(replacement_document);
    REQUIRE(replacement_document.value().name == "Replacement Project");
}
#endif

#ifndef _WIN32
TEST_CASE("Project security regression — ProjectStore rejects FIFOs without blocking") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto fifo_path = directory.path() / "ProjectPipe.vmsproj";
    const int result = ::mkfifo(fifo_path.c_str(), S_IRUSR | S_IWUSR);
    if (result != 0) SKIP("The test environment does not permit FIFO creation.");

    const auto loaded = ProjectStore::load(fifo_path);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Validation);
}
#endif

#ifndef _WIN32
TEST_CASE("Project security regression — ProjectStore rejects symbolic links when loading project files") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto actual_path = directory.path() / "Actual.vmsproj";
    const auto link_path = directory.path() / "Linked.vmsproj";
    REQUIRE(ProjectStore::save(actual_path, make_project()));
    std::error_code link_error;
    std::filesystem::create_symlink(actual_path.filename(), link_path, link_error);
    if (link_error) SKIP("The test environment does not permit symbolic-link creation.");

    const auto loaded = ProjectStore::load(link_path);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Io);
}
#endif

TEST_CASE("Project security regression — ProjectStore rejects embedded NUL characters in paths") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    auto native_path = (directory.path() / "Embedded.vmsproj").native();
    native_path.push_back(std::filesystem::path::value_type{});
    native_path += std::filesystem::path("ignored-suffix").native();
    const std::filesystem::path invalid_path(native_path);

    const auto saved = ProjectStore::save(invalid_path, make_project());
    REQUIRE_FALSE(saved);
    REQUIRE(saved.error().code == vmsound::core::ErrorCode::InvalidArgument);

    const auto loaded = ProjectStore::load(invalid_path);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::InvalidArgument);
}

TEST_CASE("Project security regression — ProjectStore rejects project files larger than the configured limit") {
    using namespace vmsound::projects;
    const ScopedTestDirectory directory;
    const auto path = directory.path() / "Oversized.vmsproj";
    {
        std::ofstream output(path, std::ios::binary);
        REQUIRE(output.good());
        output.put('{');
        REQUIRE(output.good());
    }

    std::error_code resize_error;
    std::filesystem::resize_file(
        path, ProjectStore::kMaximumProjectFileBytes + 1U, resize_error);
    if (resize_error) SKIP("The test filesystem cannot create an oversized sparse project file.");

    const auto loaded = ProjectStore::load(path);
    REQUIRE_FALSE(loaded);
    REQUIRE(loaded.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Project security regression — ProjectStore rejects missing files") {
    const ScopedTestDirectory directory;
    const auto missing_path = directory.path() / "vmsound-no-such-project.vmsproj";
    const auto missing = vmsound::projects::ProjectStore::load(missing_path);
    REQUIRE_FALSE(missing);
    REQUIRE(missing.error().code == vmsound::core::ErrorCode::Io);
}
