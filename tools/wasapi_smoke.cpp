#include "audio/audio_engine.hpp"
#include "platform/windows/wasapi_render_backend.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <numbers>
#include <thread>

namespace {

class SineToneProcessor final : public vmsound::audio::IAudioProcessor {
public:
    void process(const vmsound::audio::AudioProcessContext& context) noexcept override {
        if (context.sample_rate <= 0.0) {
            silence(context);
            return;
        }

        // The negotiated rate is immutable while the callback is active.
        if (context.sample_rate != active_sample_rate_) {
            active_sample_rate_ = context.sample_rate;
            const double step = (2.0 * std::numbers::pi_v<double> * frequency_hz_) /
                                active_sample_rate_;
            sine_step_ = std::sin(step);
            cosine_step_ = std::cos(step);
        }

        for (std::uint32_t frame = 0; frame < context.frame_count; ++frame) {
            const float sample = amplitude_ * static_cast<float>(sine_);

            if (context.output_channels != nullptr) {
                for (std::uint32_t channel = 0; channel < context.output_channel_count; ++channel) {
                    if (context.output_channels[channel] != nullptr) {
                        context.output_channels[channel][frame] = sample;
                    }
                }
            }

            const double next_sine = (sine_ * cosine_step_) + (cosine_ * sine_step_);
            const double next_cosine = (cosine_ * cosine_step_) - (sine_ * sine_step_);
            sine_ = next_sine;
            cosine_ = next_cosine;
        }
    }

private:
    static void silence(const vmsound::audio::AudioProcessContext& context) noexcept {
        if (context.output_channels == nullptr) {
            return;
        }
        for (std::uint32_t channel = 0; channel < context.output_channel_count; ++channel) {
            if (context.output_channels[channel] == nullptr) {
                continue;
            }
            for (std::uint32_t frame = 0; frame < context.frame_count; ++frame) {
                context.output_channels[channel][frame] = 0.0F;
            }
        }
    }

    static constexpr double frequency_hz_{440.0};
    static constexpr float amplitude_{0.08F};

    double active_sample_rate_{0.0};
    double sine_step_{0.0};
    double cosine_step_{1.0};
    double sine_{0.0};
    double cosine_{1.0};
};

} // namespace

int main() {
    using namespace vmsound::audio;

    const auto enumeration = WasapiRenderBackend::enumerate_output_devices();
    if (!enumeration) {
        std::cerr << "WASAPI enumeration failed: " << enumeration.error().message << '\n';
        return 1;
    }

    const auto& devices = enumeration.value();
    if (devices.empty()) {
        std::cerr << "No active WASAPI render endpoint was found.\n";
        return 2;
    }

    for (const auto& device : devices) {
        std::wcout << (device.is_default ? L"* " : L"  ")
                   << device.friendly_name << L'\n';
    }

    const auto selected = std::find_if(
        devices.begin(), devices.end(),
        [](const WasapiDeviceInfo& device) { return device.is_default; }
    );
    const auto& device = selected != devices.end() ? *selected : devices.front();

    std::wcout << L"\nOpening: " << device.friendly_name << L'\n';

    WasapiRenderBackend backend(device.id);
    SineToneProcessor processor;
    AudioEngine engine(backend, processor);

    AudioDeviceConfig config;
    config.sample_rate = 48000.0;
    config.block_size = 512U;
    config.input_channels = 0U;
    config.output_channels = 2U;

    const auto started = engine.start(config);
    if (!started) {
        std::cerr << "WASAPI stream start failed: " << started.error().message << '\n';
        return 3;
    }

    std::wcout << L"Playing a low-level 440 Hz test tone for 3 seconds...\n";
    std::this_thread::sleep_for(std::chrono::seconds(3));

    const auto stopped = engine.stop();
    if (!stopped) {
        std::cerr << "WASAPI stream stop reported an error: " << stopped.error().message << '\n';
        return 4;
    }

    std::wcout << L"WASAPI render smoke test completed successfully.\n";
    return 0;
}
