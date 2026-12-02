#include "projects/project_store.hpp"

#include "projects/project_codec.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace vmsound::projects {
namespace {

using core::ErrorCode;
using core::Result;

std::atomic<std::uint64_t> g_temp_sequence{0};

[[nodiscard]] std::filesystem::path make_temp_path(const std::filesystem::path& destination) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto sequence = g_temp_sequence.fetch_add(1, std::memory_order_relaxed);
    auto temporary = destination;
    temporary += ".tmp." + std::to_string(stamp) + "." + std::to_string(sequence);
    return temporary;
}

[[nodiscard]] Result<void> replace_file(
    const std::filesystem::path& temporary,
    const std::filesystem::path& destination
) {
#ifdef _WIN32
    if (MoveFileExW(
            temporary.c_str(),
            destination.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH
        ) == 0) {
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to atomically replace project file. Win32 error: " +
                std::to_string(GetLastError())
        );
    }
#else
    std::error_code error;
    std::filesystem::rename(temporary, destination, error);
    if (error) {
        return Result<void>::failure(ErrorCode::Io, "Unable to replace project file: " + error.message());
    }
#endif
    return Result<void>::success();
}

} // namespace

Result<void> ProjectStore::save(
    const std::filesystem::path& destination,
    const ProjectDocument& document
) {
    if (destination.empty() || destination.filename().empty()) {
        return Result<void>::failure(ErrorCode::InvalidArgument, "A project destination file is required.");
    }

    const auto encoded = ProjectCodec::encode(document);
    if (!encoded) {
        return Result<void>::failure(encoded.error().code, encoded.error().message);
    }

    std::error_code filesystem_error;
    const auto parent = destination.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, filesystem_error);
        if (filesystem_error) {
            return Result<void>::failure(
                ErrorCode::Io,
                "Unable to create project directory: " + filesystem_error.message()
            );
        }
    }

    const auto temporary = make_temp_path(destination);
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::out | std::ios::trunc);
        if (!stream) {
            return Result<void>::failure(ErrorCode::Io, "Unable to create temporary project file.");
        }

        stream.write(encoded.value().data(), static_cast<std::streamsize>(encoded.value().size()));
        stream.flush();
        if (!stream) {
            stream.close();
            std::filesystem::remove(temporary, filesystem_error);
            return Result<void>::failure(ErrorCode::Io, "Failed while writing temporary project file.");
        }
    }

    const auto replace_result = replace_file(temporary, destination);
    if (!replace_result) {
        std::filesystem::remove(temporary, filesystem_error);
        return replace_result;
    }

    return Result<void>::success();
}

Result<ProjectDocument> ProjectStore::load(const std::filesystem::path& source) {
    if (source.empty()) {
        return Result<ProjectDocument>::failure(ErrorCode::InvalidArgument, "A project source file is required.");
    }

    std::error_code filesystem_error;
    const auto file_size = std::filesystem::file_size(source, filesystem_error);
    if (filesystem_error) {
        return Result<ProjectDocument>::failure(
            ErrorCode::Io,
            "Unable to inspect project file: " + filesystem_error.message()
        );
    }
    if (file_size > kMaximumProjectFileBytes) {
        return Result<ProjectDocument>::failure(ErrorCode::Validation, "Project file exceeds the 64 MiB safety limit.");
    }

    std::ifstream stream(source, std::ios::binary | std::ios::in);
    if (!stream) {
        return Result<ProjectDocument>::failure(ErrorCode::Io, "Unable to open project file.");
    }

    std::string contents(static_cast<std::size_t>(file_size), '\0');
    if (!contents.empty()) {
        stream.read(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!stream || static_cast<std::size_t>(stream.gcount()) != contents.size()) {
            return Result<ProjectDocument>::failure(ErrorCode::Io, "Project file could not be read completely.");
        }
    }

    return ProjectCodec::decode(contents);
}

} // namespace vmsound::projects
