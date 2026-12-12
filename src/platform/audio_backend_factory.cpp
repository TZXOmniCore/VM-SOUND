#include "platform/audio_backend_factory.hpp"

#include <exception>
#include <string>
#include <utility>

#ifdef _WIN32
#include "platform/windows/wasapi_render_backend.hpp"
#endif

namespace vmsound::platform {

core::Result<std::unique_ptr<audio::IAudioDeviceBackend>>
create_default_audio_backend(
    std::wstring endpoint_id,
    std::wstring capture_endpoint_id) {
#ifdef _WIN32
    try {
        std::unique_ptr<audio::IAudioDeviceBackend> backend =
            std::make_unique<audio::WasapiRenderBackend>(
                std::move(endpoint_id), std::move(capture_endpoint_id));
        return core::Result<std::unique_ptr<audio::IAudioDeviceBackend>>::success(
            std::move(backend));
    } catch (const std::exception& exception) {
        return core::Result<std::unique_ptr<audio::IAudioDeviceBackend>>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to create the default Windows audio backend: ") + exception.what());
    } catch (...) {
        return core::Result<std::unique_ptr<audio::IAudioDeviceBackend>>::failure(
            core::ErrorCode::Internal,
            "Unable to create the default Windows audio backend due to an unknown exception.");
    }
#else
    (void)endpoint_id;
    (void)capture_endpoint_id;
    return core::Result<std::unique_ptr<audio::IAudioDeviceBackend>>::failure(
        core::ErrorCode::Backend,
        "No default audio output backend is implemented for this platform.");
#endif
}

} // namespace vmsound::platform
