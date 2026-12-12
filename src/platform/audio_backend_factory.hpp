#pragma once

#include "audio/audio_engine.hpp"

#include <memory>
#include <string>

namespace vmsound::platform {

// Creates the native backend without opening endpoints. Empty IDs select the
// operating-system default render/capture endpoints; capture is used when requested
// by AudioDeviceConfig. The caller owns the backend until the runtime is started.
[[nodiscard]] core::Result<std::unique_ptr<audio::IAudioDeviceBackend>>
create_default_audio_backend(
    std::wstring endpoint_id = {},
    std::wstring capture_endpoint_id = {});

} // namespace vmsound::platform
