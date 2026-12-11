#pragma once
#include "core/result.hpp"
#include "projects/project_codec.hpp"
#include "projects/project_document.hpp"
#include <cstdint>
#include <filesystem>

namespace vmsound::projects {
class ProjectStore final {
public:
    [[nodiscard]] static core::Result<void> save(
        const std::filesystem::path& destination, const ProjectDocument& document);
    [[nodiscard]] static core::Result<ProjectDocument> load(const std::filesystem::path& source);
    static constexpr std::uintmax_t kMaximumProjectFileBytes = ProjectCodec::kMaximumDocumentBytes;
};
} // namespace vmsound::projects
