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

    // Replaces the processor only after the engine has stopped and joined its
    // callback. The next start() creates a fresh AudioEngine bound to it.
    [[nodiscard]] core::Result<void> replace_processor(
        std::unique_ptr<IAudioProcessor> processor);

    [[nodiscard]] AudioEngineState state() const noexcept;
    [[nodiscard]] AudioBackendFailureKind failure_kind() const noexcept {
        return engine_ ? engine_->failure_kind() : AudioBackendFailureKind::None;
    }
    [[nodiscard]] bool device_change_pending() const noexcept {
        return engine_ && engine_->device_change_pending();
    }
    [[nodiscard]] AudioDeviceConfig active_config() const noexcept {
        return engine_ ? engine_->active_config() : config_;
    }

private:
    // Members are destroyed in reverse order: engine_ first, then processor_
    // and backend_. Their references therefore remain valid through shutdown.
    std::unique_ptr<IAudioDeviceBackend> backend_;
    std::unique_ptr<IAudioProcessor> processor_;
    std::unique_ptr<AudioEngine> engine_;
    AudioDeviceConfig config_;
};

} // namespace vmsound::audio
