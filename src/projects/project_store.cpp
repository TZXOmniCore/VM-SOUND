#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "projects/project_store.hpp"
#include "projects/project_codec.hpp"
#include "projects/detail/windows_project_path.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <bcrypt.h>
#include <winternl.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/random.h>
#endif
#endif

namespace vmsound::projects {
namespace {
using core::ErrorCode;
using core::Result;

[[nodiscard]] bool contains_embedded_nul(const std::filesystem::path& path) {
    const auto native = path.native();
    return native.find(std::filesystem::path::value_type{}) != native.npos;
}

#ifndef _WIN32
[[nodiscard]] Result<void> fill_from_system_random_device(
    std::array<unsigned char, 16U>& bytes, std::size_t offset) {
    const int descriptor = ::open(
        "/dev/urandom", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (descriptor < 0) {
        const int error = errno;
        return Result<void>::failure(
            ErrorCode::Io, "Unable to open the system random source: " +
                std::error_code(error, std::generic_category()).message());
    }

    struct stat information{};
    if (::fstat(descriptor, &information) != 0) {
        const int error = errno;
        (void)::close(descriptor);
        return Result<void>::failure(
            ErrorCode::Io, "Unable to inspect the system random source: " +
                std::error_code(error, std::generic_category()).message());
    }
    if (!S_ISCHR(information.st_mode)) {
        (void)::close(descriptor);
        return Result<void>::failure(
            ErrorCode::Io, "The system random source is not a character device.");
    }

    while (offset < bytes.size()) {
        const auto received = ::read(
            descriptor, bytes.data() + offset, bytes.size() - offset);
        if (received < 0) {
            if (errno == EINTR) continue;
            const int error = errno;
            (void)::close(descriptor);
            return Result<void>::failure(
                ErrorCode::Io, "Unable to read the system random source: " +
                    std::error_code(error, std::generic_category()).message());
        }
        if (received == 0) {
            (void)::close(descriptor);
            return Result<void>::failure(
                ErrorCode::Io, "The system random source returned no data.");
        }
        offset += static_cast<std::size_t>(received);
    }

    if (::close(descriptor) != 0) {
        const int error = errno;
        return Result<void>::failure(
            ErrorCode::Io, "Unable to close the system random source: " +
                std::error_code(error, std::generic_category()).message());
    }
    return Result<void>::success();
}
#endif

[[nodiscard]] Result<std::string> make_temporary_project_name() {
    std::array<unsigned char, 16U> random_bytes{};
#ifdef _WIN32
    const NTSTATUS status = BCryptGenRandom(
        nullptr,
        random_bytes.data(),
        static_cast<ULONG>(random_bytes.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status < 0) {
        return Result<std::string>::failure(
            ErrorCode::Io,
            "Unable to generate a secure temporary project name. NTSTATUS: " +
                std::to_string(static_cast<unsigned long>(status)));
    }
#elif defined(__linux__)
    std::size_t offset = 0U;
    bool use_device_fallback = false;
    while (offset < random_bytes.size()) {
        const auto received = ::getrandom(
            random_bytes.data() + offset, random_bytes.size() - offset, 0U);
        if (received < 0) {
            if (errno == EINTR) continue;
            if (errno == ENOSYS) {
                use_device_fallback = true;
                break;
            }
            const int error = errno;
            return Result<std::string>::failure(
                ErrorCode::Io, "Unable to generate a secure temporary project name: " +
                    std::error_code(error, std::generic_category()).message());
        }
        if (received == 0) {
            return Result<std::string>::failure(
                ErrorCode::Io, "The system random source returned no data.");
        }
        offset += static_cast<std::size_t>(received);
    }
    if (use_device_fallback) {
        const auto fallback = fill_from_system_random_device(random_bytes, offset);
        if (!fallback) {
            return Result<std::string>::failure(fallback.error().code, fallback.error().message);
        }
    }
#else
    const auto random_result = fill_from_system_random_device(random_bytes, 0U);
    if (!random_result) {
        return Result<std::string>::failure(
            random_result.error().code, random_result.error().message);
    }
#endif

    constexpr char kHexDigits[] = "0123456789abcdef";
    std::string name;
    name.reserve(16U + random_bytes.size() * 2U + 4U);
    name.append(".vmsound-project-");
    for (const unsigned char byte : random_bytes) {
        name.push_back(kHexDigits[(byte >> 4U) & 0x0fU]);
        name.push_back(kHexDigits[byte & 0x0fU]);
    }
    name.append(".tmp");
    return Result<std::string>::success(std::move(name));
}

[[nodiscard]] bool try_resize_project_contents(
    std::string& contents, std::size_t expected_size) noexcept {
    try {
        contents.resize(expected_size);
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    } catch (const std::length_error&) {
        return false;
    }
}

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

#ifndef OBJ_DONT_REPARSE
#define OBJ_DONT_REPARSE 0x00001000L
#endif

struct WindowsProjectDestination final {
    ScopedFileHandle directory;
    std::wstring filename;

    WindowsProjectDestination(ScopedFileHandle&& directory_handle, std::wstring name)
        : directory(std::move(directory_handle)), filename(std::move(name)) {}
};

using NtCreateFileRoutine = NTSTATUS (NTAPI*)(
    PHANDLE,
    ACCESS_MASK,
    POBJECT_ATTRIBUTES,
    PIO_STATUS_BLOCK,
    PLARGE_INTEGER,
    ULONG,
    ULONG,
    ULONG,
    ULONG,
    PVOID,
    ULONG);

[[nodiscard]] NtCreateFileRoutine get_nt_create_file() noexcept {
    static const auto routine = []() noexcept -> NtCreateFileRoutine {
        const HMODULE module = GetModuleHandleW(L"ntdll.dll");
        if (module == nullptr) return nullptr;
        return reinterpret_cast<NtCreateFileRoutine>(
            GetProcAddress(module, "NtCreateFile"));
    }();
    return routine;
}

[[nodiscard]] std::string nt_status_text(NTSTATUS status) {
    return "NTSTATUS " + std::to_string(static_cast<unsigned long>(status));
}

[[nodiscard]] Result<ScopedFileHandle> open_nt_file(
    HANDLE root_directory,
    const std::wstring& name,
    ACCESS_MASK desired_access,
    ULONG file_attributes,
    ULONG share_access,
    ULONG disposition,
    ULONG create_options,
    bool dont_reparse = true) {
    if (name.empty() ||
        name.size() > (static_cast<std::size_t>(std::numeric_limits<USHORT>::max()) /
                       sizeof(wchar_t)) - 1U) {
        return Result<ScopedFileHandle>::failure(
            ErrorCode::InvalidArgument, "Windows project path component is empty or too long.");
    }

    const auto routine = get_nt_create_file();
    if (routine == nullptr) {
        return Result<ScopedFileHandle>::failure(
            ErrorCode::Internal, "NtCreateFile is unavailable in the Windows native API.");
    }

    UNICODE_STRING object_name{};
    object_name.Buffer = const_cast<PWSTR>(name.c_str());
    object_name.Length = static_cast<USHORT>(name.size() * sizeof(wchar_t));
    object_name.MaximumLength = static_cast<USHORT>(
        object_name.Length + sizeof(wchar_t));

    OBJECT_ATTRIBUTES attributes{};
    attributes.Length = sizeof(attributes);
    attributes.RootDirectory = root_directory;
    attributes.ObjectName = &object_name;
    // All descendants are opened one component at a time relative to a
    // previously verified directory handle. Keep OBJ_DONT_REPARSE here:
    // checking the path by name and reopening it would reintroduce TOCTOU.
    // The initial volume/share root is resolved from a fully qualified NT path.
    // Its DOS-device or UNC namespace mapping is part of selecting that root.
    // Every component below the opened root uses OBJ_DONT_REPARSE.
    attributes.Attributes = OBJ_CASE_INSENSITIVE |
        (dont_reparse ? OBJ_DONT_REPARSE : 0U);

    IO_STATUS_BLOCK io_status{};
    HANDLE raw_handle = INVALID_HANDLE_VALUE;
    const NTSTATUS status = routine(
        &raw_handle,
        desired_access,
        &attributes,
        &io_status,
        nullptr,
        file_attributes,
        share_access,
        disposition,
        create_options,
        nullptr,
        0U);
    if (status < 0) {
        return Result<ScopedFileHandle>::failure(
            ErrorCode::Io, "Unable to open project path component: " + nt_status_text(status));
    }
    if (raw_handle == nullptr || raw_handle == INVALID_HANDLE_VALUE) {
        return Result<ScopedFileHandle>::failure(
            ErrorCode::Io, "Windows native file open returned an invalid handle.");
    }
    return Result<ScopedFileHandle>::success(ScopedFileHandle(raw_handle));
}

class ScopedTemporaryFileHandle final {
public:
    explicit ScopedTemporaryFileHandle(ScopedFileHandle&& handle) noexcept
        : handle_(std::move(handle)) {}
    ~ScopedTemporaryFileHandle() { close(); }
    ScopedTemporaryFileHandle(const ScopedTemporaryFileHandle&) = delete;
    ScopedTemporaryFileHandle& operator=(const ScopedTemporaryFileHandle&) = delete;

    [[nodiscard]] HANDLE get() const noexcept { return handle_.get(); }
    void keep_file() noexcept { remove_on_close_ = false; }
    [[nodiscard]] BOOL close() noexcept {
        if (remove_on_close_ && handle_.get() != INVALID_HANDLE_VALUE) {
            FILE_DISPOSITION_INFO disposition{};
            disposition.DeleteFile = TRUE;
            (void)SetFileInformationByHandle(
                handle_.get(), FileDispositionInfo, &disposition, sizeof(disposition));
        }
        remove_on_close_ = false;
        return handle_.close();
    }

private:
    ScopedFileHandle handle_;
    bool remove_on_close_{true};
};

[[nodiscard]] Result<WindowsProjectDestination> open_windows_project_parent_directory(
    const std::filesystem::path& destination,
    bool create_missing_directories) {
    std::wstring absolute_path = destination.native();
    std::replace(absolute_path.begin(), absolute_path.end(), L'/', L'\\');

    const bool has_unc_or_device_root =
        absolute_path.size() >= 2U &&
        absolute_path[0U] == L'\\' && absolute_path[1U] == L'\\';
    const bool has_drive_root =
        absolute_path.size() >= 3U &&
        ((absolute_path[0U] >= L'A' && absolute_path[0U] <= L'Z') ||
         (absolute_path[0U] >= L'a' && absolute_path[0U] <= L'z')) &&
        absolute_path[1U] == L':' && absolute_path[2U] == L'\\';

    // Do not let GetFullPathNameW normalize a fully-qualified UNC path before
    // the share root is identified. The pure parser applies ".." only below
    // the share/volume root. Resolve only relative and drive-relative inputs.
    if (!has_unc_or_device_root && !has_drive_root) {
        const DWORD required = GetFullPathNameW(destination.c_str(), 0U, nullptr, nullptr);
        if (required == 0U) {
            const DWORD error = GetLastError();
            return Result<WindowsProjectDestination>::failure(
                ErrorCode::Io, "Unable to resolve Windows project destination. Win32 error: " +
                    std::to_string(error));
        }

        std::vector<wchar_t> full_path_buffer(static_cast<std::size_t>(required) + 1U);
        const DWORD path_length = GetFullPathNameW(
            destination.c_str(),
            static_cast<DWORD>(full_path_buffer.size()),
            full_path_buffer.data(),
            nullptr);
        if (path_length == 0U) {
            const DWORD error = GetLastError();
            return Result<WindowsProjectDestination>::failure(
                ErrorCode::Io, "Unable to normalize Windows project destination. Win32 error: " +
                    std::to_string(error));
        }
        if (path_length >= full_path_buffer.size()) {
            return Result<WindowsProjectDestination>::failure(
                ErrorCode::Io,
                "Unable to normalize Windows project destination: path changed during resolution.");
        }

        absolute_path.assign(full_path_buffer.data(), path_length);
        std::replace(absolute_path.begin(), absolute_path.end(), L'/', L'\\');
    }
    const auto root_path_result = detail::parse_windows_absolute_path(absolute_path);
    if (!root_path_result) {
        return Result<WindowsProjectDestination>::failure(
            root_path_result.error().code, root_path_result.error().message);
    }
    const auto& root_path = root_path_result.value();
    const auto& filename = root_path.components.back();

    constexpr ACCESS_MASK kDirectoryReadAccess =
        0x0020U /* FILE_TRAVERSE */ |
        0x0080U /* FILE_READ_ATTRIBUTES */ |
        SYNCHRONIZE;
    constexpr ACCESS_MASK kDirectoryCreateAccess =
        MAXIMUM_ALLOWED | kDirectoryReadAccess;
    // Existing ancestors may be traversable but not writable (for example,
    // C:\\Users). MAXIMUM_ALLOWED preserves the caller's actual grants on
    // each opened object; creating an entry still requires the real parent ACL.
    const ACCESS_MASK directory_access = create_missing_directories
        ? kDirectoryCreateAccess
        : kDirectoryReadAccess;
    constexpr ULONG kFileOpen = 0x00000001U;
    constexpr ULONG kFileOpenIf = 0x00000003U;
    constexpr ULONG kDirectoryFile = 0x00000001U;
    constexpr ULONG kSynchronousIoNonAlert = 0x00000020U;

    auto root_result = open_nt_file(
        nullptr,
        root_path.native_root,
        directory_access,
        FILE_ATTRIBUTE_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        kFileOpen,
        kDirectoryFile | kSynchronousIoNonAlert,
        false);
    if (!root_result) {
        return Result<WindowsProjectDestination>::failure(
            root_result.error().code, root_result.error().message);
    }
    auto current = std::move(root_result).value();

    FILE_ATTRIBUTE_TAG_INFO root_attributes{};
    FILE_STANDARD_INFO root_information{};
    if (GetFileInformationByHandleEx(
            current.get(), FileAttributeTagInfo, &root_attributes, sizeof(root_attributes)) == 0 ||
        GetFileInformationByHandleEx(
            current.get(), FileStandardInfo, &root_information, sizeof(root_information)) == 0) {
        const DWORD error = GetLastError();
        return Result<WindowsProjectDestination>::failure(
            ErrorCode::Io, "Unable to inspect Windows project root. Win32 error: " +
                std::to_string(error));
    }
    if ((root_attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U ||
        root_information.Directory == FALSE) {
        return Result<WindowsProjectDestination>::failure(
            ErrorCode::Validation, "Windows project root must be a real directory, not a reparse point.");
    }

    for (std::size_t index = 0U; index + 1U < root_path.components.size(); ++index) {
        const auto& component = root_path.components[index];
        if (!detail::is_safe_windows_project_component(component)) {
            return Result<WindowsProjectDestination>::failure(
                ErrorCode::InvalidArgument,
                "Windows project destination contains an unsafe directory component.");
        }

        auto next_result = open_nt_file(
            current.get(),
            component,
            directory_access,
            FILE_ATTRIBUTE_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            create_missing_directories ? kFileOpenIf : kFileOpen,
            kDirectoryFile | kSynchronousIoNonAlert);
        if (!next_result) {
            return Result<WindowsProjectDestination>::failure(
                next_result.error().code, next_result.error().message);
        }
        auto next = std::move(next_result).value();

        FILE_ATTRIBUTE_TAG_INFO attributes{};
        FILE_STANDARD_INFO information{};
        if (GetFileInformationByHandleEx(
                next.get(), FileAttributeTagInfo, &attributes, sizeof(attributes)) == 0 ||
            GetFileInformationByHandleEx(
                next.get(), FileStandardInfo, &information, sizeof(information)) == 0) {
            const DWORD error = GetLastError();
            return Result<WindowsProjectDestination>::failure(
                ErrorCode::Io, "Unable to inspect Windows project directory. Win32 error: " +
                    std::to_string(error));
        }
        if ((attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U ||
            information.Directory == FALSE) {
            return Result<WindowsProjectDestination>::failure(
                ErrorCode::Validation,
                "Windows project path contains a non-directory or reparse-point component.");
        }

        if (current.close() == 0) {
            return Result<WindowsProjectDestination>::failure(
                ErrorCode::Io, "Unable to close previous Windows project directory handle. Win32 error: " +
                    std::to_string(GetLastError()));
        }
        current = std::move(next);
    }

    return Result<WindowsProjectDestination>::success(
        WindowsProjectDestination(std::move(current), filename));
}
#else
[[nodiscard]] int posix_directory_handle_flags() noexcept {
#ifdef O_PATH
    // Linux O_PATH pins a directory for *at() operations without requiring
    // read/list permission on that directory.
    return O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#else
    return O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif
}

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
    const auto absolute_path = (destination.is_absolute()
        ? destination
        : std::filesystem::current_path(path_error) / destination).lexically_normal();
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

    const int root = ::open("/", posix_directory_handle_flags());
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
        const int flags = posix_directory_handle_flags();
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
        auto name_result = make_temporary_project_name();
        if (!name_result) {
            return Result<void>::failure(name_result.error().code, name_result.error().message);
        }
        temporary_name = std::move(name_result).value();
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
    if (::renameat(
            parent.directory.get(), temporary_name.c_str(),
            parent.directory.get(), parent.filename.c_str()) != 0) {
        const int error = errno;
        (void)::unlinkat(parent.directory.get(), temporary_name.c_str(), 0);
        return Result<void>::failure(
            ErrorCode::Io, "Unable to atomically replace project file: " +
                std::error_code(error, std::generic_category()).message());
    }
    // O_PATH directory handles intentionally avoid requiring read/list
    // permission. When listing is permitted, fsync the directory entry. When
    // it is not, Linux syncfs() on the still-open temporary file synchronizes
    // the containing filesystem, including the rename metadata.
    const int sync_directory = ::openat(
        parent.directory.get(), ".",
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (sync_directory >= 0) {
        const int sync_result = ::fsync(sync_directory);
        const int sync_error = sync_result == 0 ? 0 : errno;
        const int close_result = ::close(sync_directory);
        const int close_error = close_result == 0 ? 0 : errno;
        if (sync_result != 0 || close_result != 0) {
            const int error = sync_result != 0 ? sync_error : close_error;
            (void)temporary_file.close();
            return Result<void>::failure(
                ErrorCode::Io, "Project was replaced but its directory could not be synchronized: " +
                    std::error_code(error, std::generic_category()).message());
        }
    } else {
        const int open_error = errno;
#if defined(__linux__)
        if (open_error != EACCES || ::syncfs(temporary_file.get()) != 0) {
            const int error = open_error == EACCES ? errno : open_error;
            (void)temporary_file.close();
            return Result<void>::failure(
                ErrorCode::Io, "Project was replaced but its filesystem could not be synchronized: " +
                    std::error_code(error, std::generic_category()).message());
        }
#else
        (void)temporary_file.close();
        return Result<void>::failure(
            ErrorCode::Io, "Project was replaced but its directory could not be opened for synchronization: " +
                std::error_code(open_error, std::generic_category()).message());
#endif
    }

    if (temporary_file.close() != 0) {
        const int error = errno;
        return Result<void>::failure(
            ErrorCode::Io, "Project was replaced but the temporary file handle could not be closed: " +
                std::error_code(error, std::generic_category()).message());
    }
    return Result<void>::success();
}
#endif

#ifdef _WIN32
[[nodiscard]] Result<void> save_project_windows(
    const std::filesystem::path& destination, const std::string& contents) {
    auto parent_result = open_windows_project_parent_directory(destination, true);
    if (!parent_result) {
        return Result<void>::failure(parent_result.error().code, parent_result.error().message);
    }
    auto parent = std::move(parent_result).value();

    auto name_result = make_temporary_project_name();
    if (!name_result) {
        return Result<void>::failure(name_result.error().code, name_result.error().message);
    }
    std::wstring temporary_name(name_result.value().begin(), name_result.value().end());

    constexpr ULONG kFileCreate = 0x00000002U;
    constexpr ULONG kFileWriteThrough = 0x00000002U;
    constexpr ULONG kNonDirectoryFile = 0x00000040U;
    constexpr ULONG kSynchronousIoNonAlert = 0x00000020U;
    auto temporary_result = open_nt_file(
        parent.directory.get(),
        temporary_name,
        GENERIC_WRITE | DELETE | SYNCHRONIZE,
        FILE_ATTRIBUTE_TEMPORARY,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        kFileCreate,
        kNonDirectoryFile | kSynchronousIoNonAlert | kFileWriteThrough);
    if (!temporary_result) {
        return Result<void>::failure(
            temporary_result.error().code, temporary_result.error().message);
    }
    ScopedTemporaryFileHandle temporary(std::move(temporary_result).value());

    std::size_t offset = 0U;
    while (offset < contents.size()) {
        const auto chunk_size = static_cast<DWORD>(std::min<std::size_t>(
            contents.size() - offset,
            static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
        DWORD written = 0U;
        if (WriteFile(
                temporary.get(), contents.data() + offset, chunk_size, &written, nullptr) == 0) {
            const DWORD error = GetLastError();
            (void)temporary.close();
            return Result<void>::failure(
                ErrorCode::Io, "Unable to write temporary project file. Win32 error: " +
                    std::to_string(error));
        }
        if (written == 0U) {
            (void)temporary.close();
            return Result<void>::failure(
                ErrorCode::Io, "Unable to complete temporary project file write.");
        }
        offset += written;
    }

    if (FlushFileBuffers(temporary.get()) == 0) {
        const DWORD error = GetLastError();
        (void)temporary.close();
        return Result<void>::failure(
            ErrorCode::Io, "Unable to synchronize temporary project file. Win32 error: " +
                std::to_string(error));
    }

    // Derive an absolute destination from the already validated parent
    // directory handle. The original caller path is deliberately not reused:
    // every ancestor was opened component-by-component without following
    // reparse points before reaching this handle.
    const DWORD required_parent_path = GetFinalPathNameByHandleW(
        parent.directory.get(), nullptr, 0U,
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (required_parent_path == 0U) {
        const DWORD error = GetLastError();
        (void)temporary.close();
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to resolve the validated project directory handle. Win32 error: " +
                std::to_string(error));
    }

    std::vector<wchar_t> parent_path_buffer(
        static_cast<std::size_t>(required_parent_path) + 1U, L'\0');
    const DWORD parent_path_length = GetFinalPathNameByHandleW(
        parent.directory.get(),
        parent_path_buffer.data(),
        static_cast<DWORD>(parent_path_buffer.size()),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (parent_path_length == 0U ||
        parent_path_length >= parent_path_buffer.size()) {
        const DWORD error = parent_path_length == 0U
            ? GetLastError()
            : ERROR_INSUFFICIENT_BUFFER;
        (void)temporary.close();
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to obtain the absolute project directory path. Win32 error: " +
                std::to_string(error));
    }

    std::wstring absolute_parent(
        parent_path_buffer.data(), static_cast<std::size_t>(parent_path_length));
    while (absolute_parent.size() > 4U &&
           (absolute_parent.back() == L'\\' || absolute_parent.back() == L'/')) {
        absolute_parent.pop_back();
    }

    std::wstring absolute_target = absolute_parent;
    if (absolute_target.empty() ||
        (absolute_target.back() != L'\\' && absolute_target.back() != L'/')) {
        absolute_target.push_back(L'\\');
    }
    absolute_target.append(parent.filename);

    const auto filename_bytes = absolute_target.size() * sizeof(wchar_t);
    if (filename_bytes > std::numeric_limits<DWORD>::max() ||
        sizeof(FILE_RENAME_INFO) >
            std::numeric_limits<std::size_t>::max() - filename_bytes - sizeof(wchar_t)) {
        (void)temporary.close();
        return Result<void>::failure(
            ErrorCode::Validation,
            "Windows absolute project destination exceeds the supported rename buffer size.");
    }

    // FileNameLength is measured in bytes and excludes the terminating NUL.
    // Windows requires at least sizeof(FILE_RENAME_INFO) plus the
    // byte length of FileName. Keep one extra UTF-16 terminator for APIs and
    // debuggers that inspect the trailing variable-length member.
    const auto rename_buffer_size =
        sizeof(FILE_RENAME_INFO) + filename_bytes + sizeof(wchar_t);
    std::vector<std::byte> rename_buffer(rename_buffer_size, std::byte{0});
    auto* rename_information =
        reinterpret_cast<FILE_RENAME_INFO*>(rename_buffer.data());
    rename_information->RootDirectory = nullptr;
    rename_information->FileNameLength = static_cast<DWORD>(filename_bytes);
    std::memcpy(rename_information->FileName, absolute_target.data(), filename_bytes);

    constexpr DWORD kRenameReplaceIfExists = 0x00000001U;
    constexpr DWORD kRenamePosixSemantics = 0x00000002U;
    const DWORD rename_flags =
        kRenameReplaceIfExists | kRenamePosixSemantics;
    // The SDK exposes the leading union anonymously in C++; its storage is
    // the first DWORD of FILE_RENAME_INFO for FileRenameInfoEx.
    std::memcpy(rename_buffer.data(), &rename_flags, sizeof(rename_flags));

    BOOL renamed = SetFileInformationByHandle(
        temporary.get(),
        FileRenameInfoEx,
        rename_information,
        static_cast<DWORD>(rename_buffer.size()));
    const DWORD extended_rename_error =
        renamed != FALSE ? ERROR_SUCCESS : GetLastError();
    DWORD legacy_rename_error = ERROR_SUCCESS;
    DWORD move_file_error = ERROR_SUCCESS;

    if (renamed == FALSE &&
        (extended_rename_error == ERROR_INVALID_PARAMETER ||
         extended_rename_error == ERROR_NOT_SUPPORTED ||
         extended_rename_error == ERROR_INVALID_FUNCTION)) {
        // Older Windows/filesystem implementations use the first BOOLEAN of
        // the same union for FileRenameInfo (the Flags member is ignored).
        const BOOLEAN replace_if_exists = TRUE;
        // FileRenameInfo reads the BOOLEAN at offset zero of the same union.
        std::memcpy(rename_buffer.data(), &replace_if_exists, sizeof(replace_if_exists));
        renamed = SetFileInformationByHandle(
            temporary.get(),
            FileRenameInfo,
            rename_information,
            static_cast<DWORD>(rename_buffer.size()));
        legacy_rename_error = renamed != FALSE ? ERROR_SUCCESS : GetLastError();
    }

    if (renamed == FALSE) {
        const auto temporary_target = absolute_parent + L"\\" + temporary_name;
        if (MoveFileExW(
                temporary_target.c_str(),
                absolute_target.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE) {
            renamed = TRUE;
            move_file_error = ERROR_SUCCESS;
        } else {
            move_file_error = GetLastError();
        }
    }

    if (renamed == FALSE) {
        (void)temporary.close();
        const std::string diagnostic =
            "FileRenameInfoEx error: " + std::to_string(extended_rename_error) +
            "; FileRenameInfo error: " + std::to_string(legacy_rename_error) +
            "; MoveFileExW error: " + std::to_string(move_file_error);
        return Result<void>::failure(
            ErrorCode::Io, "Unable to atomically replace project file. " + diagnostic);
    }

    // The handle was opened with FILE_WRITE_THROUGH. On NTFS this requests
    // write-through for metadata changes (including this rename); flushing
    // again after the rename makes the durability barrier explicit before
    // reporting a successful save.
    if (FlushFileBuffers(temporary.get()) == 0) {
        const DWORD error = GetLastError();
        temporary.keep_file();
        (void)temporary.close();
        return Result<void>::failure(
            ErrorCode::Io, "Project was replaced but the write-through flush failed. Win32 error: " +
                std::to_string(error));
    }

    temporary.keep_file();
    if (temporary.close() == 0) {
        return Result<void>::failure(
            ErrorCode::Io, "Project was replaced but its file handle could not be closed. Win32 error: " +
                std::to_string(GetLastError()));
    }
    return Result<void>::success();
}
#endif
} // namespace

Result<void> ProjectStore::save(const std::filesystem::path& destination, const ProjectDocument& document) try {
    if (destination.empty() || destination.filename().empty() ||
        contains_embedded_nul(destination)) {
        return Result<void>::failure(
            ErrorCode::InvalidArgument, "A valid project destination file is required.");
    }

    const auto encoded = ProjectCodec::encode(document);
    if (!encoded) return Result<void>::failure(encoded.error().code, encoded.error().message);
#ifdef _WIN32
    return save_project_windows(destination, encoded.value());
#else
    return save_project_posix(destination, encoded.value());
#endif
} catch (const std::bad_alloc&) {
    return Result<void>::failure(ErrorCode::Io, "No memory");
} catch (const std::length_error&) {
    return Result<void>::failure(ErrorCode::Io, "Too large");
}

Result<ProjectDocument> ProjectStore::load(const std::filesystem::path& source) try {
    if (source.empty() || contains_embedded_nul(source)) {
        return Result<ProjectDocument>::failure(
            ErrorCode::InvalidArgument, "A valid project source file is required.");
    }

    std::string contents;
#ifdef _WIN32
    auto parent_result = open_windows_project_parent_directory(source, false);
    if (!parent_result) {
        return Result<ProjectDocument>::failure(
            parent_result.error().code, parent_result.error().message);
    }
    auto parent = std::move(parent_result).value();

    constexpr ULONG kFileOpen = 0x00000001U;
    constexpr ULONG kNonDirectoryFile = 0x00000040U;
    constexpr ULONG kSynchronousIoNonAlert = 0x00000020U;
    constexpr ULONG kOpenReparsePoint = 0x00200000U;
    auto file_result = open_nt_file(
        parent.directory.get(),
        parent.filename,
        GENERIC_READ | SYNCHRONIZE,
        FILE_ATTRIBUTE_NORMAL,
        // Permit an atomic rename over this directory entry while an existing
        // reader continues consuming the old file object through its handle.
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        kFileOpen,
        kNonDirectoryFile | kSynchronousIoNonAlert | kOpenReparsePoint);
    if (!file_result) {
        return Result<ProjectDocument>::failure(
            file_result.error().code, file_result.error().message);
    }
    auto file = std::move(file_result).value();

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
    if (!try_resize_project_contents(contents, expected_size)) {
        (void)file.close();
        return Result<ProjectDocument>::failure(
            ErrorCode::Io, "No memory");
    }
    std::size_t offset = 0U;
    bool read_succeeded = true;
    DWORD read_error = ERROR_SUCCESS;
    while (offset < expected_size) {
        const auto chunk_size = static_cast<DWORD>(std::min<std::size_t>(
            expected_size - offset,
            static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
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
    if (!try_resize_project_contents(contents, expected_size)) {
        (void)file.close();
        return Result<ProjectDocument>::failure(
            ErrorCode::Io, "Insufficient memory to load project contents.");
    }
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
} catch (const std::bad_alloc&) {
    return Result<ProjectDocument>::failure(ErrorCode::Io, "No memory");
} catch (const std::length_error&) {
    return Result<ProjectDocument>::failure(ErrorCode::Io, "Too large");
}
} // namespace vmsound::projects
