#pragma once

#include "audio/audio_engine.hpp"
#include "core/application.hpp"

#include <memory>

namespace vmsound::audio {

// Application-lifecycle adapter for the audio engine. The backend and processor
// are injected so the application layer does not depend on a platform API.
// This service owns both dependencies and guarantees AudioEngine is destroyed
// before either dependency.
class AudioRuntimeService final : public core::IService {
public:
    AudioRuntimeService(
        std::unique_ptr<IAudioDeviceBackend> backend,
        std::unique_ptr<IAudioProcessor> processor,
        AudioDeviceConfig config);

    ~AudioRuntimeService() override;

    AudioRuntimeService(const AudioRuntimeService&) = delete;
    AudioRuntimeService& operator=(const AudioRuntimeService&) = delete;

    [[nodiscard]] core::Result<void> start() override;
    [[nodiscard]] core::Result<void> stop() override;

    [[nodiscard]] AudioEngineState state() const noexcept;
    [[nodiscard]] AudioBackendFailureKind failure_kind() const noexcept;
    [[nodiscard]] bool device_change_pending() const noexcept;
    [[nodiscard]] AudioDeviceConfig active_config() const noexcept;

private:
    // Members are destroyed in reverse order: engine_ first, then processor_
    // and backend_. Their references therefore remain valid through shutdown.
    std::unique_ptr<IAudioDeviceBackend> backend_;
    std::unique_ptr<IAudioProcessor> processor_;
    std::unique_ptr<AudioEngine> engine_;
    AudioDeviceConfig config_;
};

} // namespace vmsound::audio
