#include "app/audio_application.hpp"

#include "platform/audio_backend_factory.hpp"

#include <exception>
#include <string>
#include <utility>

namespace vmsound::app {

core::Result<std::unique_ptr<AudioApplication>> AudioApplication::create(
    std::unique_ptr<audio::IAudioDeviceBackend> backend,
    std::unique_ptr<audio::IAudioProcessor> processor,
    audio::AudioDeviceConfig config) {
    if (!backend || !processor) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application requires both a device backend and a processor.");
    }
    if (!config.is_valid()) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application configuration is invalid.");
    }

    try {
        auto application = std::unique_ptr<AudioApplication>(new AudioApplication());
        application->audio_service_ = std::make_shared<audio::AudioRuntimeService>(
            std::move(backend), std::move(processor), config);

        const auto registration = application->application_.add_service(
            application->audio_service_);
        if (!registration) {
            return core::Result<std::unique_ptr<AudioApplication>>::failure(
                registration.error().code, registration.error().message);
        }

        return core::Result<std::unique_ptr<AudioApplication>>::success(
            std::move(application));
    } catch (const std::exception& exception) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to compose audio application: ") + exception.what());
    } catch (...) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::Internal,
            "Unable to compose audio application due to an unknown exception.");
    }
}

core::Result<std::unique_ptr<AudioApplication>> AudioApplication::create_default(
    std::unique_ptr<audio::IAudioProcessor> processor,
    audio::AudioDeviceConfig config,
    std::wstring endpoint_id) {
    if (!processor) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application requires a processor.");
    }
    if (!config.is_valid()) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio application configuration is invalid.");
    }

    auto backend = platform::create_default_audio_backend(std::move(endpoint_id));
    if (!backend) {
        return core::Result<std::unique_ptr<AudioApplication>>::failure(
            backend.error().code, backend.error().message);
    }

    return create(std::move(backend).value(), std::move(processor), config);
}

AudioApplication::~AudioApplication() {
    (void)stop();
}

core::Result<void> AudioApplication::start() {
    return application_.start();
}

core::Result<void> AudioApplication::stop() {
    return application_.stop();
}

core::ApplicationState AudioApplication::state() const noexcept {
    return application_.state();
}

audio::AudioEngineState AudioApplication::audio_state() const noexcept {
    return audio_service_ ? audio_service_->state() : audio::AudioEngineState::Stopped;
}

audio::AudioBackendFailureKind AudioApplication::audio_failure_kind() const noexcept {
    return audio_service_
        ? audio_service_->failure_kind()
        : audio::AudioBackendFailureKind::None;
}

bool AudioApplication::audio_device_change_pending() const noexcept {
    return audio_service_ && audio_service_->device_change_pending();
}

audio::AudioDeviceConfig AudioApplication::audio_config() const noexcept {
    return audio_service_ ? audio_service_->active_config() : audio::AudioDeviceConfig{};
}

} // namespace vmsound::app
