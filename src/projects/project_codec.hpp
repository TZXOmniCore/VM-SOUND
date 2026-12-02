#pragma once

#include "core/result.hpp"
#include "projects/project_document.hpp"

#include <string>
#include <string_view>

namespace vmsound::projects {

class ProjectCodec final {
public:
    [[nodiscard]] static core::Result<void> validate(const ProjectDocument& document);
    [[nodiscard]] static core::Result<std::string> encode(const ProjectDocument& document);
    [[nodiscard]] static core::Result<ProjectDocument> decode(std::string_view json_text);
};

} // namespace vmsound::projects
