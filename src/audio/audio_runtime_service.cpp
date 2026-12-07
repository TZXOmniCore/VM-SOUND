#include "audio/audio_runtime_service.hpp"

#include <exception>
#include <string>
#include <utility>

namespace vmsound::audio {

AudioRuntimeService::AudioRuntimeService(
    std::unique_ptr<IAudioDeviceBackend> backend,
    std::unique_ptr<IAudioProcessor> processor,
    AudioDeviceConfig config)
    : backend_(std::move(backend)),
      processor_(std::move(processor)),
      config_(config) {}

AudioRuntimeService::~AudioRuntimeService() {
    (void)stop();
}

core::Result<void> AudioRuntimeService::start() {
    if (!backend_ || !processor_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio runtime service requires both a device backend and a processor.");
    }

    if (!config_.is_valid()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio runtime service configuration is invalid.");
    }

    if (engine_ && engine_->state() != AudioEngineState::Stopped) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Audio runtime service is already active or changing state.");
    }

    try {
        if (!engine_) {
            engine_ = std::make_unique<AudioEngine>(*backend_, *processor_);
        }
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to create audio engine: ") + exception.what());
    } catch (...) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Unable to create audio engine due to an unknown exception.");
    }

    return engine_->start(config_);
}

core::Result<void> AudioRuntimeService::stop() {
    if (!engine_) {
        return core::Result<void>::success();
    }
    return engine_->stop();
}

AudioEngineState AudioRuntimeService::state() const noexcept {
    return engine_ ? engine_->state() : AudioEngineState::Stopped;
}

AudioBackendFailureKind AudioRuntimeService::failure_kind() const noexcept {
    return engine_ ? engine_->failure_kind() : AudioBackendFailureKind::None;
}

bool AudioRuntimeService::device_change_pending() const noexcept {
    return engine_ && engine_->device_change_pending();
}

AudioDeviceConfig AudioRuntimeService::active_config() const noexcept {
    return engine_ ? engine_->active_config() : config_;
}

} // namespace vmsound::audio
