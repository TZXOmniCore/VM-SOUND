#pragma once

#ifdef _WIN32

#include "audio/audio_engine.hpp"

#include <Windows.h>
#include <audioclient.h>

namespace vmsound::audio::detail {

[[nodiscard]] inline AudioBackendFailureKind classify_wasapi_failure(HRESULT result) noexcept {
    switch (result) {
    case AUDCLNT_E_DEVICE_INVALIDATED:
        return AudioBackendFailureKind::DeviceInvalidated;
    case AUDCLNT_E_RESOURCES_INVALIDATED:
        return AudioBackendFailureKind::ResourcesInvalidated;
    case AUDCLNT_E_SERVICE_NOT_RUNNING:
        return AudioBackendFailureKind::ServiceNotRunning;
    case HRESULT_FROM_WIN32(ERROR_NOT_FOUND):
        return AudioBackendFailureKind::DeviceUnavailable;
    default:
        return AudioBackendFailureKind::Other;
    }
}

} // namespace vmsound::audio::detail

#endif // _WIN32
