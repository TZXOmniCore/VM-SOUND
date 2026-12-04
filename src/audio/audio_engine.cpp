#include "audio/audio_engine.hpp"

#include <exception>
#include <string>
#include <utility>

namespace vmsound::audio {
namespace {

template <typename Callable>
[[nodiscard]] core::Result<void> invoke_backend(Callable&& callable, const char* operation) {
    try {
        return callable();
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Backend,
            std::string("Audio backend ") + operation + " threw: " + exception.what());
    } catch (...) {
        return core::Result<void>::failure(
            core::ErrorCode::Backend,
            std::string("Audio backend ") + operation + " threw a non-standard exception.");
    }
}

} // namespace

using core::ErrorCode;
using core::Result;

AudioEngine::AudioEngine(IAudioDeviceBackend& backend, IAudioProcessor& processor) noexcept
    : backend_(backend), processor_(processor) {}

AudioEngine::~AudioEngine() {
    if (state() == AudioEngineState::Running) {
        (void)stop();
    } else if (backend_initialized_) {
        // Failed engines may still own a live worker. shutdown() must stop and
        // join callback delivery itself because this path cannot rely on stop().
        callback_ready_.store(false, std::memory_order_release);
        backend_.shutdown();
        backend_initialized_ = false;
    }
}

Result<void> AudioEngine::start(const AudioDeviceConfig& config) {
    if (!config.is_valid()) {
        return Result<void>::failure(ErrorCode::InvalidArgument, "Audio device configuration is invalid.");
    }

    auto expected = AudioEngineState::Stopped;
    if (!state_.compare_exchange_strong(expected, AudioEngineState::Starting, std::memory_order::seq_cst)) {
        return Result<void>::failure(ErrorCode::InvalidState, "Audio engine is not stopped.");
    }
    callback_ready_.store(false, std::memory_order_release);

    const auto initialized = invoke_backend(
        [this, &config] {
            return backend_.initialize(config, &AudioEngine::audio_callback, this);
        },
        "initialize"
    );
    if (!initialized) {
        // shutdown() is required to be safe after partial initialization.
        backend_.shutdown();
        backend_initialized_ = false;
        state_.store(AudioEngineState::Stopped, std::memory_order::seq_cst);
        return Result<void>::failure(initialized.error().code, initialized.error().message);
    }
    backend_initialized_ = true;

    const auto actual_config = backend_.negotiated_config(config);
    if (!actual_config.is_valid()) {
        backend_.shutdown();
        backend_initialized_ = false;
        state_.store(AudioEngineState::Stopped, std::memory_order::seq_cst);
        return Result<void>::failure(
            ErrorCode::Backend,
            "The audio backend returned an invalid negotiated configuration."
        );
    }

    // Prepare processor-owned DSP state using the real device format. This
    // runs after backend initialization/negotiation but before start() can
    // release the callback thread.
    const auto prepared = [&]() -> Result<void> {
        try {
            return processor_.prepare(actual_config);
        } catch (const std::exception& exception) {
            return Result<void>::failure(
                ErrorCode::Internal,
                std::string("Audio processor preparation threw: ") + exception.what());
        } catch (...) {
            return Result<void>::failure(
                ErrorCode::Internal,
                "Audio processor preparation threw a non-standard exception.");
        }
    }();
    if (!prepared) {
        backend_.shutdown();
        backend_initialized_ = false;
        state_.store(AudioEngineState::Stopped, std::memory_order_seq_cst);
        return Result<void>::failure(prepared.error().code, prepared.error().message);
    }

    // The release store publishes the negotiated format and every DSP-state
    // write performed by processor.prepare(). The callback's acquire load
    // synchronizes before it can enter process().
    active_config_ = actual_config;
    callback_ready_.store(true, std::memory_order_release);

    const auto started = invoke_backend([this] { return backend_.start(); }, "start");
    if (!started) {
        callback_ready_.store(false, std::memory_order_release);
        backend_.shutdown();
        backend_initialized_ = false;
        state_.store(AudioEngineState::Stopped, std::memory_order::seq_cst);
        return Result<void>::failure(started.error().code, started.error().message);
    }

    state_.store(AudioEngineState::Running, std::memory_order::seq_cst);
    return Result<void>::success();
}

Result<void> AudioEngine::stop() {
    // A backend may fail asynchronously after start() has returned. state()
    // exposes that condition as Failed, while the internal lifecycle remains
    // Running until this control-thread stop path quiesces and joins the worker.
    auto expected = AudioEngineState::Running;
    if (!state_.compare_exchange_strong(expected, AudioEngineState::Stopping, std::memory_order::seq_cst)) {
        if (expected == AudioEngineState::Stopped) {
            return Result<void>::success();
        }
        return Result<void>::failure(ErrorCode::InvalidState, "Audio engine cannot stop from its current state.");
    }

    // Close the callback gate before asking the backend to stop. In-flight
    // callbacks that already passed the gate are joined by backend.stop().
    callback_ready_.store(false, std::memory_order_release);

    // Even when stop reports/throws an error, shutdown must quiesce callbacks.
    // Backend contract: shutdown is safe after partial stop and is noexcept.
    const auto stopped = invoke_backend([this] { return backend_.stop(); }, "stop");
    backend_.shutdown();
    backend_initialized_ = false;
    state_.store(AudioEngineState::Stopped, std::memory_order::seq_cst);

    if (!stopped) {
        return Result<void>::failure(stopped.error().code, stopped.error().message);
    }
    return Result<void>::success();
}

void AudioEngine::audio_callback(void* user_data, const AudioCallbackData& data) noexcept {
    auto* engine = static_cast<AudioEngine*>(user_data);
    if (engine == nullptr ||
        !engine->callback_ready_.load(std::memory_order_acquire)) {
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
        engine->active_config_.sample_rate
    };
    engine->processor_.process(context);
}

} // namespace vmsound::audio
