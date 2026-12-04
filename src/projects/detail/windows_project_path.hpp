#pragma once

#include "core/result.hpp"

#include <string>
#include <utility>
#include <vector>

namespace vmsound::projects::detail {

struct WindowsRootPath final {
    std::wstring native_root;
    // Normalized components below the drive/share root, including the file name.
    std::vector<std::wstring> components;
};

[[nodiscard]] inline bool starts_with_ascii_case_insensitive(
    const std::wstring& value,
    std::size_t offset,
    const std::wstring& prefix) noexcept {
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

[[nodiscard]] inline bool is_safe_windows_project_component(
    const std::wstring& component) {
    if (component.empty() || component == L"." || component == L".." ||
        component.front() == L' ' ||
        component.back() == L'.' || component.back() == L' ') {
        return false;
    }

    for (const wchar_t character : component) {
        if (character < 0x20 || character == L'<' || character == L'>' ||
            character == L':' || character == L'"' || character == L'/' ||
            character == L'\\' || character == L'|' || character == L'?' ||
            character == L'*') {
            return false;
        }
    }

    const auto extension = component.find(L'.');
    auto stem = component.substr(0U, extension);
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

[[nodiscard]] inline core::Result<WindowsRootPath> parse_windows_absolute_path(
    const std::wstring& full_path) {
    std::wstring native_root;
    std::size_t relative_start = 0U;

    const auto invalid_root = [] {
        return core::Result<WindowsRootPath>::failure(
            core::ErrorCode::InvalidArgument,
            "Unsupported or incomplete Windows project path root.");
    };
    if (full_path.empty() || full_path.back() == L'\\') return invalid_root();

    // A UNC share is the filesystem root. Parse server and share explicitly:
    // MSVC's path decomposition treats "\\\\server" as root_name and leaves
    // "share" in the relative suffix.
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
        return invalid_root();
    } else if (full_path.rfind(L"\\\\?\\", 0U) == 0U) {
        constexpr std::size_t prefix_length = 4U;
        if (full_path.size() >= prefix_length + 3U &&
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
               full_path[0U] == L'\\' && full_path[1U] == L'\\') {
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

    // Normalize only below the drive/share root; never permit traversal above it.
    std::vector<std::wstring> components;
    while (relative_start < full_path.size()) {
        while (relative_start < full_path.size() && full_path[relative_start] == L'\\') {
            ++relative_start;
        }
        if (relative_start >= full_path.size()) break;

        const auto separator = full_path.find(L'\\', relative_start);
        const auto end = separator == std::wstring::npos ? full_path.size() : separator;
        const auto component = full_path.substr(relative_start, end - relative_start);
        relative_start = separator == std::wstring::npos ? full_path.size() : separator + 1U;

        if (component.empty() || component == L".") continue;
        if (component == L"..") {
            if (components.empty()) return invalid_root();
            components.pop_back();
            continue;
        }
        if (!is_safe_windows_project_component(component)) {
            return core::Result<WindowsRootPath>::failure(
                core::ErrorCode::InvalidArgument,
                "Windows project path contains an unsafe component.");
        }
        components.push_back(component);
    }

    if (components.empty()) return invalid_root();
    return core::Result<WindowsRootPath>::success(
        WindowsRootPath{std::move(native_root), std::move(components)});
}

} // namespace vmsound::projects::detail
