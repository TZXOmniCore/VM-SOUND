#pragma once

#include <array>
#include <cerrno>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <objbase.h>
#else
#include <stdlib.h>
#endif

namespace vmsound::test {

// Creates an exclusively reserved directory under the operating-system temp
// root. POSIX uses mkdtemp (mode 0700); Windows uses a GUID name and the atomic
// CreateDirectoryW operation. The directory is removed when this object dies.
class TemporaryDirectory final {
public:
    explicit TemporaryDirectory(std::string_view prefix) {
        create(prefix);
    }

    ~TemporaryDirectory() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(path_, ignored);
        }
    }

    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    TemporaryDirectory(TemporaryDirectory&&) = delete;
    TemporaryDirectory& operator=(TemporaryDirectory&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    [[nodiscard]] static std::string sanitize_prefix(std::string_view prefix) {
        std::string sanitized;
        sanitized.reserve(prefix.size());
        for (const char raw_character : prefix) {
            const auto character = static_cast<unsigned char>(raw_character);
            const bool allowed =
                (character >= static_cast<unsigned char>('a') &&
                 character <= static_cast<unsigned char>('z')) ||
                (character >= static_cast<unsigned char>('A') &&
                 character <= static_cast<unsigned char>('Z')) ||
                (character >= static_cast<unsigned char>('0') &&
                 character <= static_cast<unsigned char>('9')) ||
                character == static_cast<unsigned char>('-') ||
                character == static_cast<unsigned char>('_');
            sanitized.push_back(allowed ? static_cast<char>(character) : '-');
        }
        if (sanitized.empty()) {
            sanitized = "vmsound-test";
        }
        if (sanitized.size() > 48U) {
            sanitized.resize(48U);
        }
        return sanitized;
    }

    void create(std::string_view prefix) {
        std::error_code error;
        const auto temporary_root = std::filesystem::temp_directory_path(error);
        if (error) {
            throw std::system_error(error, "Unable to resolve the OS temporary directory");
        }

        const auto sanitized = sanitize_prefix(prefix);
#ifdef _WIN32
        const std::wstring wide_prefix(sanitized.begin(), sanitized.end());
        for (std::size_t attempt = 0U; attempt < 64U; ++attempt) {
            GUID identifier{};
            const HRESULT guid_result = CoCreateGuid(&identifier);
            if (FAILED(guid_result)) {
                throw std::runtime_error("Unable to generate a unique temporary directory identifier.");
            }

            std::array<wchar_t, 40U> guid_text{};
            if (StringFromGUID2(
                    identifier, guid_text.data(),
                    static_cast<int>(guid_text.size())) == 0) {
                throw std::runtime_error("Unable to format a temporary directory identifier.");
            }

            path_ = temporary_root / (wide_prefix + L"-" + guid_text.data());
            if (CreateDirectoryW(path_.c_str(), nullptr) != 0) {
                return;
            }

            const auto create_error = GetLastError();
            path_.clear();
            if (create_error != ERROR_ALREADY_EXISTS) {
                throw std::system_error(
                    static_cast<int>(create_error), std::system_category(),
                    "Unable to reserve a private Windows temporary directory");
            }
        }
        throw std::runtime_error("Unable to reserve a unique Windows temporary directory.");
#else
        auto pattern = (temporary_root / (sanitized + "-XXXXXX")).string();
        std::vector<char> writable_pattern(pattern.begin(), pattern.end());
        writable_pattern.push_back('\0');
        const auto* created = ::mkdtemp(writable_pattern.data());
        if (created == nullptr) {
            throw std::system_error(
                errno, std::generic_category(),
                "Unable to reserve a private POSIX temporary directory");
        }
        path_ = std::filesystem::path(created);
#endif
    }

    std::filesystem::path path_;
};

} // namespace vmsound::test
