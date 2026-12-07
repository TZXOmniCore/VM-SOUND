#pragma once

#include "audio/audio_runtime_service.hpp"
#include "core/application.hpp"

#include <memory>
#include <string>

namespace vmsound::app {

// Owns the application lifecycle and the initial audio service composition.
// All lifecycle calls are control-thread operations; the audio callback never
// enters this object.
class AudioApplication final {
public:
    [[nodiscard]] static core::Result<std::unique_ptr<AudioApplication>> create(
        std::unique_ptr<audio::IAudioDeviceBackend> backend,
        std::unique_ptr<audio::IAudioProcessor> processor,
        audio::AudioDeviceConfig config);

    [[nodiscard]] static core::Result<std::unique_ptr<AudioApplication>> create_default(
        std::unique_ptr<audio::IAudioProcessor> processor,
        audio::AudioDeviceConfig config,
        std::wstring endpoint_id = {});

    ~AudioApplication();

    AudioApplication(const AudioApplication&) = delete;
    AudioApplication& operator=(const AudioApplication&) = delete;

    [[nodiscard]] core::Result<void> start();
    [[nodiscard]] core::Result<void> stop();

    [[nodiscard]] core::ApplicationState state() const noexcept;
    [[nodiscard]] audio::AudioEngineState audio_state() const noexcept;
    [[nodiscard]] audio::AudioBackendFailureKind audio_failure_kind() const noexcept;
    // Control-thread query; true after a relevant endpoint notification until reinitialization.
    [[nodiscard]] bool audio_device_change_pending() const noexcept;
    // Control-thread query; reports the device's negotiated format after start.
    [[nodiscard]] audio::AudioDeviceConfig audio_config() const noexcept;

private:
    AudioApplication() = default;

    core::Application application_;
    std::shared_ptr<audio::AudioRuntimeService> audio_service_;
};

} // namespace vmsound::app
