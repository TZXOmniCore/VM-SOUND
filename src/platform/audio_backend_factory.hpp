#pragma once

#include "audio/audio_engine.hpp"

#include <memory>
#include <string>

namespace vmsound::platform {

// Creates the native render backend without opening an endpoint. An empty
// endpoint ID selects the operating-system default output device. The caller
// owns the backend and decides when AudioRuntimeService starts it.
[[nodiscard]] core::Result<std::unique_ptr<audio::IAudioDeviceBackend>>
create_default_audio_backend(std::wstring endpoint_id = {});

} // namespace vmsound::platform
