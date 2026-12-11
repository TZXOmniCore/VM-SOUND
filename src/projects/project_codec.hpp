#pragma once

#include "core/result.hpp"
#include "projects/project_document.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace vmsound::projects {

class ProjectCodec final {
public:
    static constexpr std::size_t kMaximumDocumentBytes = 64U * 1024U * 1024U;
    static constexpr std::size_t kMaximumJsonNestingDepth = 128U;
    static constexpr std::size_t kMaximumTracks = 512U;
    static constexpr std::size_t kMaximumAssets = 10000U;

    [[nodiscard]] static core::Result<void> validate(const ProjectDocument& document);
    [[nodiscard]] static core::Result<std::string> encode(const ProjectDocument& document);
    [[nodiscard]] static core::Result<ProjectDocument> decode(std::string_view json_text);
};

} // namespace vmsound::projects
