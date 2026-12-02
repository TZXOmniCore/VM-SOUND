#include "audio/audio_engine.hpp"

namespace vmsound::audio {

using core::ErrorCode;
using core::Result;

AudioEngine::AudioEngine(IAudioDeviceBackend& backend, IAudioProcessor& processor) noexcept
    : backend_(backend), processor_(processor) {}

AudioEngine::~AudioEngine() {
    if (state() == AudioEngineState::Running) {
        (void)stop();
    } else if (backend_initialized_) {
        backend_.shutdown();
        backend_initialized_ = false;
    }
}

Result<void> AudioEngine::start(const AudioDeviceConfig& config) {
    if (!config.is_valid()) {
        return Result<void>::failure(ErrorCode::InvalidArgument, "Audio device configuration is invalid.");
    }

    auto expected = AudioEngineState::Stopped;
    if (!state_.compare_exchange_strong(expected, AudioEngineState::Starting, std::memory_order_acq_rel)) {
        return Result<void>::failure(ErrorCode::InvalidState, "Audio engine is not stopped.");
    }

    const auto initialized = backend_.initialize(config, &AudioEngine::audio_callback, this);
    if (!initialized) {
        backend_.shutdown();
        backend_initialized_ = false;
        state_.store(AudioEngineState::Stopped, std::memory_order_release);
        return Result<void>::failure(initialized.error().code, initialized.error().message);
    }
    backend_initialized_ = true;

    const auto actual_config = backend_.negotiated_config(config);
    if (!actual_config.is_valid()) {
        backend_.shutdown();
        backend_initialized_ = false;
        state_.store(AudioEngineState::Stopped, std::memory_order_release);
        return Result<void>::failure(
            ErrorCode::Backend,
            "The audio backend returned an invalid negotiated configuration."
        );
    }

    // Published before the backend may invoke the callback and immutable until
    // stop() has joined the backend's audio thread.
    active_sample_rate_ = actual_config.sample_rate;

    const auto started = backend_.start();
    if (!started) {
        backend_.shutdown();
        backend_initialized_ = false;
        state_.store(AudioEngineState::Stopped, std::memory_order_release);
        return Result<void>::failure(started.error().code, started.error().message);
    }

    state_.store(AudioEngineState::Running, std::memory_order_release);
    return Result<void>::success();
}

Result<void> AudioEngine::stop() {
    auto expected = AudioEngineState::Running;
    if (!state_.compare_exchange_strong(expected, AudioEngineState::Stopping, std::memory_order_acq_rel)) {
        if (expected == AudioEngineState::Stopped) {
            return Result<void>::success();
        }
        return Result<void>::failure(ErrorCode::InvalidState, "Audio engine cannot stop from its current state.");
    }

    // Backend stop contract: quiesce and join all callback invocations before return.
    const auto stopped = backend_.stop();
    backend_.shutdown();
    backend_initialized_ = false;
    state_.store(AudioEngineState::Stopped, std::memory_order_release);

    if (!stopped) {
        return Result<void>::failure(stopped.error().code, stopped.error().message);
    }
    return Result<void>::success();
}

void AudioEngine::audio_callback(void* user_data, const AudioCallbackData& data) noexcept {
    auto* engine = static_cast<AudioEngine*>(user_data);
    if (engine == nullptr) {
        if (data.output_channels != nullptr) {
            for (std::uint32_t channel = 0; channel < data.output_channel_count; ++channel) {
                if (data.output_channels[channel] != nullptr) {
                    for (std::uint32_t frame = 0; frame < data.frame_count; ++frame) {
                        data.output_channels[channel][frame] = 0.0F;
                    }
                }
            }
        }
        return;
    }

    const AudioProcessContext context{
        data.input_channels,
        data.output_channels,
        data.input_channel_count,
        data.output_channel_count,
        data.frame_count,
        engine->active_sample_rate_
    };
    engine->processor_.process(context);
}

} // namespace vmsound::audio
