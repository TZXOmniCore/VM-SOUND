#pragma once

#include "audio/audio_types.hpp"
#include "core/result.hpp"

#include <atomic>

namespace vmsound::audio {

class IAudioProcessor {
public:
    virtual ~IAudioProcessor() = default;

    // AudioEngine invokes this on the control thread for each start, after the
    // backend has negotiated its actual format and before backend.start() can
    // invoke process(). The callback must be quiescent here. Implementations may
    // allocate immutable DSP state; process() must not allocate or lock.
    [[nodiscard]] virtual core::Result<void> prepare(const AudioDeviceConfig& config) {
        (void)config;
        return core::Result<void>::success();
    }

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
    // Appended to preserve the numeric values of the existing failure categories.
    DeviceUnavailable
};

class IAudioDeviceBackend {
public:
    virtual ~IAudioDeviceBackend() = default;

    // Backend lifecycle operations are control-thread-only. In particular,
    // stop()/shutdown() and destruction must never be initiated from the
    // audio callback/worker thread: a backend cannot join its own worker, and
    // returning before that worker exits would leave callback state in use.

    // Configure resources and retain the callback, but do not invoke it yet.
    // Callback delivery must remain quiescent until start() is called.
    [[nodiscard]] virtual core::Result<void> initialize(
        const AudioDeviceConfig& config, AudioCallback callback, void* user_data) = 0;

    // Begin callback delivery. AudioEngine prepares the processor immediately
    // before this call, using the negotiated format returned after initialize().
    [[nodiscard]] virtual core::Result<void> start() = 0;

    // The returned configuration is the format actually accepted by the device.
    // The default implementation means "the requested format was accepted".
    [[nodiscard]] virtual AudioDeviceConfig negotiated_config(
        const AudioDeviceConfig& requested) const noexcept {
        return requested;
    }

    // Must stop and join the callback thread before returning.
    [[nodiscard]] virtual core::Result<void> stop() = 0;
    // Must be safe after partial initialization and failed start. It must stop
    // and join any callback thread before returning; AudioEngine may call it
    // directly during start rollback or destruction from an asynchronous Failed state.
    virtual void shutdown() noexcept = 0;

    // Lock-free health flag for failures that occur after start() returns.
    // Detailed diagnostics remain available from stop() on the control thread.
    [[nodiscard]] virtual bool has_runtime_error() const noexcept { return false; }
    // Describes the most recent asynchronous backend failure, if any.
    [[nodiscard]] virtual AudioBackendFailureKind runtime_failure_kind() const noexcept {
        return AudioBackendFailureKind::None;
    }
    // Sticky notification signal raised when the active endpoint disappears,
    // becomes unavailable, or the followed default render endpoint changes.
    // It is reset when a valid backend initialization attempt begins.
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
        const auto current = state_.load(std::memory_order::seq_cst);
        return current == AudioEngineState::Running && backend_.has_runtime_error()
            ? AudioEngineState::Failed
            : current;
    }

    // Control-thread query. The negotiated configuration is immutable while running.
    [[nodiscard]] AudioDeviceConfig active_config() const noexcept {
        return active_config_;
    }

    [[nodiscard]] AudioBackendFailureKind failure_kind() const noexcept {
        return backend_.runtime_failure_kind();
    }

    [[nodiscard]] bool device_change_pending() const noexcept {
        return backend_.has_device_change_pending();
    }

private:
    static void audio_callback(void* user_data, const AudioCallbackData& data) noexcept;

    IAudioDeviceBackend& backend_;
    IAudioProcessor& processor_; // Must outlive this engine.
    std::atomic<AudioEngineState> state_{AudioEngineState::Stopped};

    // Written before callback delivery is enabled, then immutable until the
    // backend has joined its callback thread.
    AudioDeviceConfig active_config_{};
    // Keeps callbacks silent throughout initialize()/prepare() and closes the
    // gate before stop/shutdown begins.
    std::atomic<bool> callback_ready_{false};

    bool backend_initialized_{false}; // Control-thread-only.
};

} // namespace vmsound::audio
