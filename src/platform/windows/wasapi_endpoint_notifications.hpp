#pragma once

#include <string_view>

namespace vmsound::audio::detail {

enum class WasapiEndpointNotificationKind {
    DefaultRenderConsoleChanged,
    DefaultCaptureConsoleChanged,
    ActiveEndpointRemoved,
    ActiveEndpointUnavailable
};

// Default-device changes matter only when the stream follows the Windows
// default endpoint. Removal/state changes matter only for the endpoint that
// was actually opened by this stream.
[[nodiscard]] constexpr bool wasapi_endpoint_notification_affects_stream(
    WasapiEndpointNotificationKind kind,
    bool follows_default_endpoint,
    bool notification_matches_active_endpoint) noexcept {
    switch (kind) {
    case WasapiEndpointNotificationKind::DefaultRenderConsoleChanged:
    case WasapiEndpointNotificationKind::DefaultCaptureConsoleChanged:
        return follows_default_endpoint;
    case WasapiEndpointNotificationKind::ActiveEndpointRemoved:
    case WasapiEndpointNotificationKind::ActiveEndpointUnavailable:
        return notification_matches_active_endpoint;
    }
    return false;
}

[[nodiscard]] constexpr bool wasapi_endpoint_id_matches(
    std::wstring_view active_endpoint_id,
    std::wstring_view notified_endpoint_id) noexcept {
    return !active_endpoint_id.empty() &&
           !notified_endpoint_id.empty() &&
           active_endpoint_id == notified_endpoint_id;
}

} // namespace vmsound::audio::detail
