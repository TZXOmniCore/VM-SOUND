#include "projects/project_store.hpp"
#include "projects/project_codec.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winternl.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vmsound::projects {
namespace {
using core::ErrorCode;
using core::Result;

std::atomic<std::uint64_t> g_temp_sequence{0};

#ifdef _WIN32
class ScopedFileHandle final {
public:
    explicit ScopedFileHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~ScopedFileHandle() { if (handle_ != INVALID_HANDLE_VALUE) (void)CloseHandle(handle_); }
    ScopedFileHandle(const ScopedFileHandle&) = delete;
    ScopedFileHandle& operator=(const ScopedFileHandle&) = delete;
    ScopedFileHandle(ScopedFileHandle&& other) noexcept
        : handle_(std::exchange(other.handle_, INVALID_HANDLE_VALUE)) {}
    ScopedFileHandle& operator=(ScopedFileHandle&& other) noexcept {
        if (this != &other) {
            if (handle_ != INVALID_HANDLE_VALUE) (void)CloseHandle(handle_);
            handle_ = std::exchange(other.handle_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }
    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] BOOL close() noexcept {
        if (handle_ == INVALID_HANDLE_VALUE) return TRUE;
        const HANDLE handle = std::exchange(handle_, INVALID_HANDLE_VALUE);
        return CloseHandle(handle);
    }
private:
    HANDLE handle_;
};
#else
class ScopedFileDescriptor final {
public:
    explicit ScopedFileDescriptor(int descriptor) noexcept : descriptor_(descriptor) {}
    ~ScopedFileDescriptor() { if (descriptor_ >= 0) (void)::close(descriptor_); }
    ScopedFileDescriptor(const ScopedFileDescriptor&) = delete;
    ScopedFileDescriptor& operator=(const ScopedFileDescriptor&) = delete;
    ScopedFileDescriptor(ScopedFileDescriptor&& other) noexcept
        : descriptor_(std::exchange(other.descriptor_, -1)) {}
    ScopedFileDescriptor& operator=(ScopedFileDescriptor&& other) noexcept {
        if (this != &other) {
            if (descriptor_ >= 0) (void)::close(descriptor_);
            descriptor_ = std::exchange(other.descriptor_, -1);
        }
        return *this;
    }
    [[nodiscard]] int get() const noexcept { return descriptor_; }
    [[nodiscard]] int close() noexcept {
        if (descriptor_ < 0) return 0;
        const int descriptor = std::exchange(descriptor_, -1);
        return ::close(descriptor);
    }
private:
    int descriptor_;
};

struct PosixProjectDestination final {
    ScopedFileDescriptor directory;
    std::string filename;

    PosixProjectDestination(ScopedFileDescriptor&& directory_handle, std::string name)
        : directory(std::move(directory_handle)), filename(std::move(name)) {}
};

[[nodiscard]] Result<PosixProjectDestination> open_project_parent_directory(
    const std::filesystem::path& destination, bool create_missing_directories) {
    std::error_code path_error;
    const auto absolute_path = destination.is_absolute()
        ? destination
        : std::filesystem::current_path(path_error) / destination;
    if (path_error) {
        return Result<PosixProjectDestination>::failure(
            ErrorCode::Io, "Unable to resolve project destination: " + path_error.message());
    }

    const auto filename_path = absolute_path.filename();
    const auto filename = filename_path.native();
    if (filename.empty() || filename == "." || filename == "..") {
        return Result<PosixProjectDestination>::failure(
            ErrorCode::InvalidArgument, "A project destination file name is required.");
    }

    const int root = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root < 0) {
        const int error = errno;
        return Result<PosixProjectDestination>::failure(
            ErrorCode::Io, "Unable to open filesystem root: " +
                std::error_code(error, std::generic_category()).message());
    }
    ScopedFileDescriptor current(root);

    for (const auto& component_path : absolute_path.parent_path().relative_path()) {
        const auto component = component_path.native();
        if (component.empty() || component == ".") continue;
        if (component == "..") {
            return Result<PosixProjectDestination>::failure(
                ErrorCode::InvalidArgument,
                "Project destination must not contain parent-directory traversal.");
        }

        // Resolve every ordinary component relative to the already-open
        // directory handle. O_NOFOLLOW prevents symlink traversal at each step.
        const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
        int next = ::openat(current.get(), component.c_str(), flags);
        if (next < 0 && errno == ENOENT && create_missing_directories) {
            if (::mkdirat(current.get(), component.c_str(), S_IRWXU) != 0 && errno != EEXIST) {
                const int error = errno;
                return Result<PosixProjectDestination>::failure(
                    ErrorCode::Io, "Unable to create project directory: " +
                        std::error_code(error, std::generic_category()).message());
            }
            next = ::openat(current.get(), component.c_str(), flags);
        }
        if (next < 0) {
            const int error = errno;
            return Result<PosixProjectDestination>::failure(
                ErrorCode::Io, "Project directory contains an inaccessible or linked component: " +
                    std::error_code(error, std::generic_category()).message());
        }

        struct stat information{};
        const int stat_result = ::fstat(next, &information);
        if (stat_result != 0 || !S_ISDIR(information.st_mode)) {
            const int error = stat_result != 0 ? errno : ENOTDIR;
            (void)::close(next);
            return Result<PosixProjectDestination>::failure(
                ErrorCode::Io, "Project destination component is not a directory: " +
                    std::error_code(error, std::generic_category()).message());
        }
        if (current.close() != 0) {
            const int error = errno;
            (void)::close(next);
            return Result<PosixProjectDestination>::failure(
                ErrorCode::Io, "Unable to close previous project directory handle: " +
                    std::error_code(error, std::generic_category()).message());
        }
        current = ScopedFileDescriptor(next);
    }

    return Result<PosixProjectDestination>::success(
        PosixProjectDestination(std::move(current), filename));
}

[[nodiscard]] Result<void> save_project_posix(
    const std::filesystem::path& destination, const std::string& contents) {
    auto parent_result = open_project_parent_directory(destination, true);
    if (!parent_result) {
        return Result<void>::failure(parent_result.error().code, parent_result.error().message);
    }
    auto parent = std::move(parent_result).value();

    constexpr unsigned int maximum_attempts = 32U;
    std::string temporary_name;
    ScopedFileDescriptor temporary_file(-1);
    for (unsigned int attempt = 0U; attempt < maximum_attempts; ++attempt) {
        const auto sequence = g_temp_sequence.fetch_add(1U, std::memory_order_relaxed);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        temporary_name = ".vmsound-project-" + std::to_string(stamp) + "." +
            std::to_string(sequence) + ".tmp";
        const int descriptor = ::openat(
            parent.directory.get(), temporary_name.c_str(),
            O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
            S_IRUSR | S_IWUSR);
        if (descriptor >= 0) {
            temporary_file = ScopedFileDescriptor(descriptor);
            break;
        }
        const int error = errno;
        if (error != EEXIST) {
            return Result<void>::failure(
                ErrorCode::Io, "Unable to exclusively create temporary project file: " +
                    std::error_code(error, std::generic_category()).message());
        }
    }
    if (temporary_file.get() < 0) {
        return Result<void>::failure(
            ErrorCode::Io, "Unable to allocate a unique temporary project file.");
    }

    std::size_t offset = 0U;
    while (offset < contents.size()) {
        const auto written = ::write(
            temporary_file.get(), contents.data() + offset, contents.size() - offset);
        if (written < 0) {
            if (errno == EINTR) continue;
            const int error = errno;
            (void)::unlinkat(parent.directory.get(), temporary_name.c_str(), 0);
            return Result<void>::failure(
                ErrorCode::Io, "Unable to write temporary project file: " +
                    std::error_code(error, std::generic_category()).message());
        }
        if (written == 0) {
            (void)::unlinkat(parent.directory.get(), temporary_name.c_str(), 0);
            return Result<void>::failure(
                ErrorCode::Io, "Unable to complete temporary project file write.");
        }
        offset += static_cast<std::size_t>(written);
    }

    if (::fsync(temporary_file.get()) != 0) {
        const int error = errno;
        (void)::unlinkat(parent.directory.get(), temporary_name.c_str(), 0);
        return Result<void>::failure(
            ErrorCode::Io, "Unable to synchronize temporary project file: " +
                std::error_code(error, std::generic_category()).message());
    }
    if (temporary_file.close() != 0) {
        const int error = errno;
        (void)::unlinkat(parent.directory.get(), temporary_name.c_str(), 0);
        return Result<void>::failure(
            ErrorCode::Io, "Unable to close temporary project file: " +
                std::error_code(error, std::generic_category()).message());
    }

    if (::renameat(
            parent.directory.get(), temporary_name.c_str(),
            parent.directory.get(), parent.filename.c_str()) != 0) {
        const int error = errno;
        (void)::unlinkat(parent.directory.get(), temporary_name.c_str(), 0);
        return Result<void>::failure(
            ErrorCode::Io, "Unable to atomically replace project file: " +
                std::error_code(error, std::generic_category()).message());
    }
    if (::fsync(parent.directory.get()) != 0) {
        const int error = errno;
        return Result<void>::failure(
            ErrorCode::Io, "Project was replaced but its directory could not be synchronized: " +
                std::error_code(error, std::generic_category()).message());
    }
    return Result<void>::success();
}
#endif

#ifdef _WIN32
[[nodiscard]] std::filesystem::path make_temp_path(
    const std::filesystem::path& destination,
    std::uint64_t sequence) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto temporary = destination;
    temporary += ".tmp." + std::to_string(stamp) + "." + std::to_string(sequence);
    return temporary;
}

[[nodiscard]] Result<std::filesystem::path> write_temporary_file(
    const std::filesystem::path& destination,
    const std::string& contents) {
    constexpr unsigned int maximum_attempts = 32U;

    for (unsigned int attempt = 0U; attempt < maximum_attempts; ++attempt) {
        const auto sequence = g_temp_sequence.fetch_add(1U, std::memory_order_relaxed);
        const auto temporary = make_temp_path(destination, sequence);

#ifdef _WIN32
        const HANDLE file = CreateFileW(
            temporary.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_NEW,
            FILE_ATTRIBUTE_TEMPORARY,
            nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
            return Result<std::filesystem::path>::failure(
                ErrorCode::Io,
                "Unable to exclusively create temporary project file. Win32 error: " +
                    std::to_string(error));
        }

        bool write_succeeded = true;
        std::size_t offset = 0U;
        while (offset < contents.size()) {
            const auto remaining = contents.size() - offset;
            const auto chunk_size = static_cast<DWORD>(std::min<std::size_t>(
                remaining, static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
            DWORD written = 0U;
            if (WriteFile(file, contents.data() + offset, chunk_size, &written, nullptr) == 0) {
                write_succeeded = false;
                break;
            }
            if (written == 0U) {
                write_succeeded = false;
                SetLastError(ERROR_WRITE_FAULT);
                break;
            }
            offset += written;
        }

        if (write_succeeded && FlushFileBuffers(file) == 0) write_succeeded = false;
        const DWORD write_error = write_succeeded ? ERROR_SUCCESS : GetLastError();
        const BOOL closed = CloseHandle(file);
        const DWORD close_error = closed == 0 ? GetLastError() : ERROR_SUCCESS;
        if (write_succeeded && closed != 0) {
            return Result<std::filesystem::path>::success(temporary);
        }

        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return Result<std::filesystem::path>::failure(
            ErrorCode::Io,
            "Failed while writing temporary project file. Win32 error: " +
                std::to_string(write_succeeded ? close_error : write_error));
#else
        int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
        const int file = ::open(temporary.c_str(), flags, S_IRUSR | S_IWUSR);
        if (file < 0) {
            const int error = errno;
            if (error == EEXIST) continue;
            return Result<std::filesystem::path>::failure(
                ErrorCode::Io,
                "Unable to exclusively create temporary project file: " +
                    std::error_code(error, std::generic_category()).message());
        }

        bool write_succeeded = true;
        int write_error = 0;
        std::size_t offset = 0U;
        while (offset < contents.size()) {
            const auto remaining = contents.size() - offset;
            const auto chunk_size = std::min<std::size_t>(
                remaining, static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));
            const auto written = ::write(file, contents.data() + offset, chunk_size);
            if (written < 0) {
                if (errno == EINTR) continue;
                write_succeeded = false;
                write_error = errno;
                break;
            }
            if (written == 0) {
                write_succeeded = false;
                write_error = EIO;
                break;
            }
            offset += static_cast<std::size_t>(written);
        }

        if (write_succeeded && ::fsync(file) != 0) {
            write_succeeded = false;
            write_error = errno;
        }
        if (::close(file) != 0 && write_succeeded) {
            write_succeeded = false;
            write_error = errno;
        }
        if (write_succeeded) {
            return Result<std::filesystem::path>::success(temporary);
        }

        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return Result<std::filesystem::path>::failure(
            ErrorCode::Io,
            "Failed while writing temporary project file: " +
                std::error_code(write_error, std::generic_category()).message());
#endif
    }

    return Result<std::filesystem::path>::failure(
        ErrorCode::Io, "Unable to allocate a unique temporary project file.");
}

[[nodiscard]] Result<void> replace_file(
    const std::filesystem::path& temporary, const std::filesystem::path& destination) {
#ifdef _WIN32
    if (MoveFileExW(temporary.c_str(), destination.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        return Result<void>::failure(ErrorCode::Io,
            "Unable to atomically replace project file. Win32 error: " + std::to_string(GetLastError()));
    }
#else
    std::error_code error;
    std::filesystem::rename(temporary, destination, error);
    if (error) return Result<void>::failure(ErrorCode::Io, "Unable to replace project file: " + error.message());
#endif
    return Result<void>::success();
}
#endif
} // namespace

Result<void> ProjectStore::save(const std::filesystem::path& destination, const ProjectDocument& document) {
    if (destination.empty() || destination.filename().empty())
        return Result<void>::failure(ErrorCode::InvalidArgument, "A project destination file is required.");

    const auto encoded = ProjectCodec::encode(document);
    if (!encoded) return Result<void>::failure(encoded.error().code, encoded.error().message);
#ifndef _WIN32
    return save_project_posix(destination, encoded.value());
#else

    std::error_code fs_error;
    const auto parent = destination.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, fs_error);
        if (fs_error)
            return Result<void>::failure(ErrorCode::Io, "Unable to create project directory: " + fs_error.message());
    }

    const auto temporary_result = write_temporary_file(destination, encoded.value());
    if (!temporary_result) {
        return Result<void>::failure(
            temporary_result.error().code, temporary_result.error().message);
    }
    const auto& temporary = temporary_result.value();

    const auto replaced = replace_file(temporary, destination);
    if (!replaced) {
        std::filesystem::remove(temporary, fs_error);
        return replaced;
    }
    return Result<void>::success();
#endif
}

Result<ProjectDocument> ProjectStore::load(const std::filesystem::path& source) {
    if (source.empty())
        return Result<ProjectDocument>::failure(ErrorCode::InvalidArgument, "A project source file is required.");

    std::string contents;
#ifdef _WIN32
    const HANDLE raw_file = CreateFileW(
        source.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (raw_file == INVALID_HANDLE_VALUE) {
        return Result<ProjectDocument>::failure(
            ErrorCode::Io, "Unable to open project file. Win32 error: " +
                std::to_string(GetLastError()));
    }

    ScopedFileHandle file(raw_file);
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    FILE_STANDARD_INFO information{};
    DWORD metadata_error = ERROR_SUCCESS;
    if (GetFileInformationByHandleEx(
            file.get(), FileAttributeTagInfo, &attributes, sizeof(attributes)) == 0) {
        metadata_error = GetLastError();
    } else if (GetFileInformationByHandleEx(
                   file.get(), FileStandardInfo, &information, sizeof(information)) == 0) {
        metadata_error = GetLastError();
    } else if ((attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U ||
               information.Directory != FALSE ||
               information.EndOfFile.QuadPart < 0 ||
               static_cast<std::uint64_t>(information.EndOfFile.QuadPart) >
                   kMaximumProjectFileBytes) {
        metadata_error = ERROR_INVALID_DATA;
    }

    if (metadata_error != ERROR_SUCCESS) {
        (void)file.close();
        return Result<ProjectDocument>::failure(
            ErrorCode::Validation,
            "Project source must be a regular non-reparse file no larger than 64 MiB. Win32 error: " +
                std::to_string(metadata_error));
    }

    const auto expected_size = static_cast<std::size_t>(information.EndOfFile.QuadPart);
    contents.resize(expected_size);
    std::size_t offset = 0U;
    bool read_succeeded = true;
    DWORD read_error = ERROR_SUCCESS;
    while (offset < expected_size) {
        const auto chunk_size = static_cast<DWORD>(std::min<std::size_t>(
            expected_size - offset, static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
        DWORD bytes_read = 0U;
        if (ReadFile(file.get(), contents.data() + offset, chunk_size, &bytes_read, nullptr) == 0) {
            read_succeeded = false;
            read_error = GetLastError();
            break;
        }
        if (bytes_read == 0U) {
            read_succeeded = false;
            read_error = ERROR_HANDLE_EOF;
            break;
        }
        offset += bytes_read;
    }

    char extra_byte = 0;
    DWORD extra_bytes_read = 0U;
    if (read_succeeded) {
        if (ReadFile(file.get(), &extra_byte, 1U, &extra_bytes_read, nullptr) == 0) {
            read_succeeded = false;
            read_error = GetLastError();
        } else if (extra_bytes_read != 0U) {
            read_succeeded = false;
            read_error = ERROR_FILE_INVALID;
        }
    }
    const BOOL closed = file.close();
    const DWORD close_error = closed == 0 ? GetLastError() : ERROR_SUCCESS;
    if (!read_succeeded || closed == 0) {
        const DWORD error = read_succeeded ? close_error : read_error;
        return Result<ProjectDocument>::failure(
            ErrorCode::Io, "Project file changed or could not be read completely. Win32 error: " +
                std::to_string(error));
    }
#else
    auto parent_result = open_project_parent_directory(source, false);
    if (!parent_result) {
        return Result<ProjectDocument>::failure(
            parent_result.error().code, parent_result.error().message);
    }
    auto parent = std::move(parent_result).value();

    const int raw_file = ::openat(
        parent.directory.get(), parent.filename.c_str(),
        O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (raw_file < 0) {
        const int error = errno;
        return Result<ProjectDocument>::failure(
            ErrorCode::Io, "Unable to safely open project file: " +
                std::error_code(error, std::generic_category()).message());
    }

    ScopedFileDescriptor file(raw_file);
    struct stat information{};
    if (::fstat(file.get(), &information) != 0) {
        const int error = errno;
        (void)file.close();
        return Result<ProjectDocument>::failure(
            ErrorCode::Io, "Unable to inspect project file: " +
                std::error_code(error, std::generic_category()).message());
    }
    if (!S_ISREG(information.st_mode) || information.st_size < 0 ||
        static_cast<std::uint64_t>(information.st_size) > kMaximumProjectFileBytes) {
        (void)file.close();
        return Result<ProjectDocument>::failure(
            ErrorCode::Validation,
            "Project source must be a regular non-symlink file no larger than 64 MiB.");
    }

    const auto expected_size = static_cast<std::size_t>(information.st_size);
    contents.resize(expected_size);
    std::size_t offset = 0U;
    bool read_succeeded = true;
    int read_error = 0;
    while (offset < expected_size) {
        const auto bytes_read = ::read(file.get(), contents.data() + offset, expected_size - offset);
        if (bytes_read < 0) {
            if (errno == EINTR) continue;
            read_succeeded = false;
            read_error = errno;
            break;
        }
        if (bytes_read == 0) {
            read_succeeded = false;
            read_error = EIO;
            break;
        }
        offset += static_cast<std::size_t>(bytes_read);
    }

    char extra_byte = 0;
    ssize_t extra_bytes_read = 0;
    if (read_succeeded) {
        do {
            extra_bytes_read = ::read(file.get(), &extra_byte, 1U);
        } while (extra_bytes_read < 0 && errno == EINTR);
        if (extra_bytes_read != 0) {
            read_succeeded = false;
            read_error = extra_bytes_read < 0 ? errno : EFBIG;
        }
    }
    if (file.close() != 0 && read_succeeded) {
        read_succeeded = false;
        read_error = errno;
    }
    if (!read_succeeded) {
        return Result<ProjectDocument>::failure(
            ErrorCode::Io, "Project file changed or could not be read completely: " +
                std::error_code(read_error, std::generic_category()).message());
    }
#endif
    return ProjectCodec::decode(contents);
}
} // namespace vmsound::projects
