#pragma once

#include "core/result.hpp"
#include "projects/project_document.hpp"

#include <cstdint>
#include <filesystem>

namespace vmsound::projects {

class ProjectStore final {
public:
    [[nodiscard]] static core::Result<void> save(
        const std::filesystem::path& destination,
        const ProjectDocument& document
    );

    [[nodiscard]] static core::Result<ProjectDocument> load(
        const std::filesystem::path& source
    );

    static constexpr std::uintmax_t kMaximumProjectFileBytes = 64U * 1024U * 1024U;
};

} // namespace vmsound::projects
