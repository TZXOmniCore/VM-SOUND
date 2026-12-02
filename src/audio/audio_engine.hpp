#pragma once

#include "audio/audio_types.hpp"
#include "core/result.hpp"

#include <atomic>

namespace vmsound::audio {

class IAudioProcessor {
public:
    virtual ~IAudioProcessor() = default;

    // Real-time contract: no allocation, locks, I/O, logging, exceptions or
    // unbounded work. Implementations must honor this in every callback.
    virtual void process(const AudioProcessContext& context) noexcept = 0;
};

using AudioCallback = void (*)(void* user_data, const AudioCallbackData& data) noexcept;

class IAudioDeviceBackend {
public:
    virtual ~IAudioDeviceBackend() = default;

    // Control-thread operations; never called by the audio callback.
    [[nodiscard]] virtual core::Result<void> initialize(
        const AudioDeviceConfig& config, AudioCallback callback, void* user_data
    ) = 0;
    [[nodiscard]] virtual core::Result<void> start() = 0;
    [[nodiscard]] virtual core::Result<void> stop() = 0;
    virtual void shutdown() noexcept = 0;
};

enum class AudioEngineState { Stopped, Starting, Running, Stopping };

class AudioEngine final {
public:
    AudioEngine(IAudioDeviceBackend& backend, IAudioProcessor& processor) noexcept;
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    [[nodiscard]] core::Result<void> start(const AudioDeviceConfig& config);
    [[nodiscard]] core::Result<void> stop();

    [[nodiscard]] AudioEngineState state() const noexcept {
        return state_.load(std::memory_order_acquire);
    }

private:
    static void audio_callback(void* user_data, const AudioCallbackData& data) noexcept;

    IAudioDeviceBackend& backend_;
    IAudioProcessor& processor_; // Must outlive this engine.
    std::atomic<AudioEngineState> state_{AudioEngineState::Stopped};
    std::atomic<double> active_sample_rate_{48000.0};
    bool backend_initialized_{false}; // Control-thread-only.
};

} // namespace vmsound::audio
