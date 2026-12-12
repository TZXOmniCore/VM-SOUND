#pragma once

#ifdef _WIN32

#include "audio/audio_engine.hpp"

#include <memory>
#include <string>
#include <vector>

namespace vmsound::audio {

struct WasapiDeviceInfo {
    std::wstring id;
    std::wstring friendly_name;
    bool is_default{false};
};

// Shared-mode WASAPI renderer with optional default-capture input. When capture
// is requested, both clients are serviced by the same COM worker thread.
class WasapiRenderBackend final : public IAudioDeviceBackend {
public:
    explicit WasapiRenderBackend(
        std::wstring endpoint_id = {},
        std::wstring capture_endpoint_id = {});
    ~WasapiRenderBackend() override;

    WasapiRenderBackend(const WasapiRenderBackend&) = delete;
    WasapiRenderBackend& operator=(const WasapiRenderBackend&) = delete;

    [[nodiscard]] static core::Result<std::vector<WasapiDeviceInfo>> enumerate_output_devices();
    [[nodiscard]] static core::Result<std::vector<WasapiDeviceInfo>> enumerate_capture_devices();

    [[nodiscard]] core::Result<void> initialize(
        const AudioDeviceConfig& config, AudioCallback callback, void* user_data) override;
    [[nodiscard]] core::Result<void> start() override;
    [[nodiscard]] AudioDeviceConfig negotiated_config(
        const AudioDeviceConfig& requested) const noexcept override;
    [[nodiscard]] core::Result<void> stop() override;
    void shutdown() noexcept override;
    [[nodiscard]] bool has_runtime_error() const noexcept override;
    [[nodiscard]] AudioBackendFailureKind runtime_failure_kind() const noexcept override;
    [[nodiscard]] bool has_device_change_pending() const noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vmsound::audio

#endif // _WIN32
