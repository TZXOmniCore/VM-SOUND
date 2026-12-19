#pragma once

#include "audio/audio_types.hpp"
#include "core/result.hpp"

#include <atomic>

namespace vmsound::audio {

class IAudioProcessor {
public:
    virtual ~IAudioProcessor() = default;

    // Called on the control thread after the backend has negotiated its actual
    // format and before callback delivery starts. Implementations may allocate
    // immutable DSP state here; process() must remain real-time safe.
    [[nodiscard]] virtual core::Result<void> prepare(const AudioDeviceConfig& config) {
        (void)config;
        return core::Result<void>::success();
    }

    // Called on the control thread after callback delivery has been stopped and
    // joined. Must be idempotent and safe after a partially failed prepare().
    // Implementations release resources allocated by prepare().
    virtual void release() noexcept {}

    // Describes the signal presented to a downstream mixer. A true mono signal
    // uses the mixer's constant-power mono pan law; stereo processors retain
    // left/right balance semantics. This property is immutable while processing.
    [[nodiscard]] virtual bool is_mono_output() const noexcept { return false; }

    // Real-time contract: no allocation, locks, I/O, logging, exceptions or unbounded work.
    virtual void process(const AudioProcessContext& context) noexcept = 0;
};

using AudioCallback = void (*)(void* user_data, const AudioCallbackData& data) noexcept;

enum class AudioBackendFailureKind {
    None,
    DeviceInvalidated,
    ResourcesInvalidated,
    ServiceNotRunning,
    Other,
    DeviceUnavailable
};

class IAudioDeviceBackend {
public:
    virtual ~IAudioDeviceBackend() = default;

    // Retain the callback during initialize(), but do not deliver it until start().
    // This keeps processor preparation quiescent and permits callback-owned state
    // to be published immediately before callback delivery is enabled.
    [[nodiscard]] virtual core::Result<void> initialize(
        const AudioDeviceConfig& config, AudioCallback callback, void* user_data) = 0;
    [[nodiscard]] virtual core::Result<void> start() = 0;

    // The returned configuration is the format actually accepted by the device.
    // The default implementation means "the requested format was accepted".
    [[nodiscard]] virtual AudioDeviceConfig negotiated_config(
        const AudioDeviceConfig& requested) const noexcept {
        return requested;
    }

    // Must stop and join the callback thread before returning.
    [[nodiscard]] virtual core::Result<void> stop() = 0;
    // Must also be safe after partial initialization.
    virtual void shutdown() noexcept = 0;

    // Lock-free health queries for failures and endpoint changes that occur
    // asynchronously after start() has returned. Existing test/fake backends
    // remain source-compatible through neutral defaults.
    [[nodiscard]] virtual bool has_runtime_error() const noexcept { return false; }
    [[nodiscard]] virtual AudioBackendFailureKind runtime_failure_kind() const noexcept {
        return AudioBackendFailureKind::None;
    }
    [[nodiscard]] virtual bool has_device_change_pending() const noexcept { return false; }
};

enum class AudioEngineState { Stopped, Starting, Running, Failed, Stopping };

class AudioEngine final {
public:
    AudioEngine(IAudioDeviceBackend& backend, IAudioProcessor& processor) noexcept;
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    [[nodiscard]] core::Result<void> start(const AudioDeviceConfig& config);
    [[nodiscard]] core::Result<void> stop();

    [[nodiscard]] AudioEngineState state() const noexcept {
        const auto current = state_.load(std::memory_order_seq_cst);
        return current == AudioEngineState::Running && backend_.has_runtime_error()
            ? AudioEngineState::Failed
            : current;
    }

    [[nodiscard]] AudioBackendFailureKind failure_kind() const noexcept {
        return backend_.runtime_failure_kind();
    }

    [[nodiscard]] bool device_change_pending() const noexcept {
        return backend_.has_device_change_pending();
    }

    // Control-thread query; immutable while callbacks are running.
    [[nodiscard]] AudioDeviceConfig active_config() const noexcept {
        return active_config_;
    }

private:
    static void audio_callback(void* user_data, const AudioCallbackData& data) noexcept;

    IAudioDeviceBackend& backend_;
    IAudioProcessor& processor_; // Must outlive this engine.
    std::atomic<AudioEngineState> state_{AudioEngineState::Stopped};

    // Release/acquire gate keeps callbacks silent through initialize()/prepare()
    // and is closed before stop()/shutdown() begins.
    std::atomic<bool> callback_ready_{false};

    // Written before callback_ready_ is released, then immutable until the
    // backend has joined the callback thread.
    double active_sample_rate_{48000.0};
    AudioDeviceConfig active_config_{};

    bool backend_initialized_{false}; // Control-thread-only.
};

} // namespace vmsound::audio
