#pragma once

#include <cstdint>
#include <utility>

namespace vmsound::audio::detail {

enum class WasapiBufferReleaseMode : std::uint8_t {
    RenderedData,
    Silent
};

// A successful GetBuffer() acquires a render buffer that must be released,
// even when the data pointer is null or conversion fails. Failed acquisition
// must not call ReleaseBuffer().
template <typename Release>
[[nodiscard]] bool release_wasapi_buffer(
    bool buffer_acquired,
    bool rendered_successfully,
    Release&& release) {
    if (!buffer_acquired) return false;

    const auto mode = rendered_successfully
        ? WasapiBufferReleaseMode::RenderedData
        : WasapiBufferReleaseMode::Silent;
    return std::forward<Release>(release)(mode);
}

} // namespace vmsound::audio::detail
