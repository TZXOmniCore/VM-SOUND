#include "projects/project_store.hpp"
#include "projects/project_codec.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <cstring>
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

[[nodiscard]] bool contains_embedded_nul(const std::filesystem::path& path) {
    const auto native = path.native();
    return native.find(std::filesystem::path::value_type{}) != native.npos;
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
    ULONG create_options) {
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
    attributes.Attributes = OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE;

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

[[nodiscard]] bool is_safe_windows_project_filename(const std::wstring& filename) {
    if (filename.empty() || filename == L"." || filename == L".." ||
        filename.back() == L'.' || filename.back() == L' ') {
        return false;
    }

    for (const wchar_t character : filename) {
        if (character < 0x20 || character == L'<' || character == L'>' ||
            character == L':' || character == L'"' || character == L'/' ||
            character == L'\\' || character == L'|' || character == L'?' ||
            character == L'*') {
            return false;
        }
    }

    const auto extension = filename.find(L'.');
    auto stem = filename.substr(0U, extension);
    while (!stem.empty() && (stem.back() == L'.' || stem.back() == L' ')) {
        stem.pop_back();
    }
    std::wstring uppercase;
    uppercase.reserve(stem.size());
    for (const wchar_t character : stem) {
        if (character >= L'a' && character <= L'z') {
            uppercase.push_back(static_cast<wchar_t>(character - (L'a' - L'A')));
        } else {
            uppercase.push_back(character);
        }
    }

    if (uppercase == L"CON" || uppercase == L"PRN" || uppercase == L"AUX" ||
        uppercase == L"NUL" || uppercase == L"CONIN$" || uppercase == L"CONOUT$") {
        return false;
    }
    if (uppercase == L"COM\u00B9" || uppercase == L"COM\u00B2" ||
        uppercase == L"COM\u00B3" || uppercase == L"LPT\u00B9" ||
        uppercase == L"LPT\u00B2" || uppercase == L"LPT\u00B3") {
        return false;
    }
    if (uppercase.size() == 4U &&
        (uppercase.compare(0U, 3U, L"COM") == 0 ||
         uppercase.compare(0U, 3U, L"LPT") == 0) &&
        uppercase[3] >= L'1' && uppercase[3] <= L'9') {
        return false;
    }
    return true;
}

struct WindowsRootPath final {
    std::wstring native_root;
    std::filesystem::path relative_path;
};

[[nodiscard]] bool starts_with_ascii_case_insensitive(
    const std::wstring& value, std::size_t offset, const std::wstring& prefix) noexcept {
    if (offset > value.size() || prefix.size() > value.size() - offset) return false;
    for (std::size_t index = 0U; index < prefix.size(); ++index) {
        wchar_t actual = value[offset + index];
        wchar_t expected = prefix[index];
        if (actual >= L'a' && actual <= L'z') actual -= (L'a' - L'A');
        if (expected >= L'a' && expected <= L'z') expected -= (L'a' - L'A');
        if (actual != expected) return false;
    }
    return true;
}

[[nodiscard]] Result<WindowsRootPath> parse_windows_absolute_path(
    const std::wstring& full_path) {
    std::wstring native_root;
    std::size_t relative_start = 0U;

    const auto invalid_root = [] {
        return Result<WindowsRootPath>::failure(
            ErrorCode::InvalidArgument, "Unsupported or incomplete Windows project path root.");
    };

    // UNC shares are filesystem roots. MSVC's path decomposition treats
    // "\server" as root_name and leaves "share" in relative_path, so parse
    // the server/share pair explicitly before normalizing the remaining path.
    if (starts_with_ascii_case_insensitive(full_path, 0U, L"\\\\?\\UNC\\")) {
        constexpr std::size_t prefix_length = 8U;
        const auto server_end = full_path.find(L'\\', prefix_length);
        if (server_end == std::wstring::npos || server_end == prefix_length) return invalid_root();
        const auto share_start = server_end + 1U;
        const auto share_end = full_path.find(L'\\', share_start);
        if (share_end == std::wstring::npos || share_end == share_start) return invalid_root();

        const auto server = full_path.substr(prefix_length, server_end - prefix_length);
        const auto share = full_path.substr(share_start, share_end - share_start);
        if (server == L"." || server == L".." || share == L"." || share == L"..") {
            return invalid_root();
        }
        native_root = L"\\??\\UNC\\" + server + L"\\" + share + L"\\";
        relative_start = share_end + 1U;
    } else if (full_path.rfind(L"\\\\.\\", 0U) == 0U) {
        // Win32 device namespace paths are not ordinary project paths.
        return invalid_root();
    } else if (full_path.rfind(L"\\\\?\\", 0U) == 0U) {
        constexpr std::size_t prefix_length = 4U;
        if (starts_with_ascii_case_insensitive(full_path, prefix_length, L"UNC\\")) {
            const auto server_start = prefix_length + 4U;
            const auto server_end = full_path.find(L'\\', server_start);
            if (server_end == std::wstring::npos || server_end == server_start) return invalid_root();
            const auto share_start = server_end + 1U;
            const auto share_end = full_path.find(L'\\', share_start);
            if (share_end == std::wstring::npos || share_end == share_start) return invalid_root();

            const auto server = full_path.substr(server_start, server_end - server_start);
            const auto share = full_path.substr(share_start, share_end - share_start);
            if (server == L"." || server == L".." || share == L"." || share == L"..") {
                return invalid_root();
            }
            native_root = L"\\??\\UNC\\" + server + L"\\" + share + L"\\";
            relative_start = share_end + 1U;
        } else if (full_path.size() >= prefix_length + 3U &&
                   ((full_path[prefix_length] >= L'A' && full_path[prefix_length] <= L'Z') ||
                    (full_path[prefix_length] >= L'a' && full_path[prefix_length] <= L'z')) &&
                   full_path[prefix_length + 1U] == L':' &&
                   full_path[prefix_length + 2U] == L'\\') {
            native_root = L"\\??\\" + full_path.substr(prefix_length, 3U);
            relative_start = prefix_length + 3U;
        } else if (starts_with_ascii_case_insensitive(
                       full_path, prefix_length, L"Volume{")) {
            const auto closing_brace = full_path.find(L'}', prefix_length);
            if (closing_brace == std::wstring::npos ||
                closing_brace + 1U >= full_path.size() ||
                full_path[closing_brace + 1U] != L'\\') {
                return invalid_root();
            }
            const auto root_end = closing_brace + 2U;
            native_root = L"\\??\\" + full_path.substr(prefix_length, root_end - prefix_length);
            relative_start = root_end;
        } else {
            // Reject GLOBALROOT and other device namespaces.
            return invalid_root();
        }
    } else if (full_path.size() >= 2U &&
               full_path[0U] == L'\\\\' && full_path[1U] == L'\\\\') {
        constexpr std::size_t prefix_length = 2U;
        const auto server_end = full_path.find(L'\\', prefix_length);
        if (server_end == std::wstring::npos || server_end == prefix_length) return invalid_root();
        const auto share_start = server_end + 1U;
        const auto share_end = full_path.find(L'\\', share_start);
        if (share_end == std::wstring::npos || share_end == share_start) return invalid_root();

        const auto server = full_path.substr(prefix_length, server_end - prefix_length);
        const auto share = full_path.substr(share_start, share_end - share_start);
        if (server == L"." || server == L".." || share == L"." || share == L"..") {
            return invalid_root();
        }
        native_root = L"\\??\\UNC\\" + server + L"\\" + share + L"\\";
        relative_start = share_end + 1U;
    } else if (full_path.size() >= 3U &&
               ((full_path[0U] >= L'A' && full_path[0U] <= L'Z') ||
                (full_path[0U] >= L'a' && full_path[0U] <= L'z')) &&
               full_path[1U] == L':' && full_path[2U] == L'\\') {
        native_root = L"\\??\\" + full_path.substr(0U, 3U);
        relative_start = 3U;
    } else {
        return invalid_root();
    }

    while (relative_start < full_path.size() && full_path[relative_start] == L'\\') {
        ++relative_start;
    }
    if (relative_start >= full_path.size()) return invalid_root();

    // Normalize only below the drive/share root. This prevents ".." from
    // being interpreted as moving above a UNC share into another share.
    auto relative_path =
        std::filesystem::path(full_path.substr(relative_start)).lexically_normal();
    if (relative_path.empty() || relative_path.has_root_path() ||
        relative_path.filename().empty()) {
        return invalid_root();
    }

    const auto filename = relative_path.filename().native();
    if (!is_safe_windows_project_filename(filename)) {
        return Result<WindowsRootPath>::failure(
            ErrorCode::InvalidArgument, "Windows project filename is not a safe ordinary file name.");
    }

    return Result<WindowsRootPath>::success(
        WindowsRootPath{std::move(native_root), std::move(relative_path)});
}
[[nodiscard]] Result<WindowsProjectDestination> open_windows_project_parent_directory(
    const std::filesystem::path& destination,
    bool create_missing_directories) {
    const DWORD required = GetFullPathNameW(destination.c_str(), 0U, nullptr, nullptr);
    if (required == 0U) {
        return Result<WindowsProjectDestination>::failure(
            ErrorCode::Io, "Unable to resolve Windows project destination. Win32 error: " +
                std::to_string(GetLastError()));
    }

    std::vector<wchar_t> full_path_buffer(static_cast<std::size_t>(required) + 1U);
    const DWORD path_length = GetFullPathNameW(
        destination.c_str(),
        static_cast<DWORD>(full_path_buffer.size()),
        full_path_buffer.data(),
        nullptr);
    if (path_length == 0U || path_length >= full_path_buffer.size()) {
        return Result<WindowsProjectDestination>::failure(
            ErrorCode::Io, "Unable to normalize Windows project destination. Win32 error: " +
                std::to_string(GetLastError()));
    }

    const std::filesystem::path absolute_path =
        std::filesystem::path(
            std::wstring(full_path_buffer.data(), path_length)).lexically_normal();
    const auto filename = absolute_path.filename().native();
    if (!is_safe_windows_project_filename(filename)) {
        return Result<WindowsProjectDestination>::failure(
            ErrorCode::InvalidArgument, "Windows project filename is not a safe ordinary file name.");
    }

    auto native_root_result = get_native_windows_root(absolute_path.root_path());
    if (!native_root_result) {
        return Result<WindowsProjectDestination>::failure(
            native_root_result.error().code, native_root_result.error().message);
    }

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
        native_root_result.value(),
        directory_access,
        FILE_ATTRIBUTE_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        kFileOpen,
        kDirectoryFile | kSynchronousIoNonAlert);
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

    for (const auto& component_path : absolute_path.parent_path().relative_path()) {
        const auto component = component_path.native();
        if (component.empty() || component == L".") continue;
        if (component == L".." || !is_safe_windows_project_filename(component)) {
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
[[nodiscard]] Result<void> save_project_windows(
    const std::filesystem::path& destination, const std::string& contents) {
    auto parent_result = open_windows_project_parent_directory(destination, true);
    if (!parent_result) {
        return Result<void>::failure(parent_result.error().code, parent_result.error().message);
    }
    auto parent = std::move(parent_result).value();

    const auto sequence = g_temp_sequence.fetch_add(1U, std::memory_order_relaxed);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::wstring temporary_name =
        L".vmsound-project-" + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetCurrentThreadId()) + L"." + std::to_wstring(stamp) + L"." +
        std::to_wstring(sequence) + L".tmp";

    constexpr ULONG kFileCreate = 0x00000002U;
    constexpr ULONG kNonDirectoryFile = 0x00000040U;
    constexpr ULONG kSynchronousIoNonAlert = 0x00000020U;
    auto temporary_result = open_nt_file(
        parent.directory.get(),
        temporary_name,
        GENERIC_WRITE | DELETE | SYNCHRONIZE,
        FILE_ATTRIBUTE_TEMPORARY,
        FILE_SHARE_READ,
        kFileCreate,
        kNonDirectoryFile | kSynchronousIoNonAlert);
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

    const auto filename_bytes = parent.filename.size() * sizeof(wchar_t);
    const auto rename_buffer_size = offsetof(FILE_RENAME_INFO, FileName) + filename_bytes;
    std::vector<std::byte> rename_buffer(rename_buffer_size);
    auto* rename_information =
        reinterpret_cast<FILE_RENAME_INFO*>(rename_buffer.data());
    rename_information->ReplaceIfExists = TRUE;
    rename_information->RootDirectory = parent.directory.get();
    rename_information->FileNameLength = static_cast<DWORD>(filename_bytes);
    std::memcpy(rename_information->FileName, parent.filename.data(), filename_bytes);

    if (SetFileInformationByHandle(
            temporary.get(),
            FileRenameInfo,
            rename_information,
            static_cast<DWORD>(rename_buffer.size())) == 0) {
        const DWORD error = GetLastError();
        (void)temporary.close();
        return Result<void>::failure(
            ErrorCode::Io, "Unable to atomically replace project file. Win32 error: " +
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

Result<void> ProjectStore::save(const std::filesystem::path& destination, const ProjectDocument& document) {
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
}

Result<ProjectDocument> ProjectStore::load(const std::filesystem::path& source) {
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
    contents.resize(expected_size);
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
