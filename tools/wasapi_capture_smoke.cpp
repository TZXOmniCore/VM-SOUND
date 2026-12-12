#include "audio/audio_engine.hpp"
#include "platform/windows/wasapi_render_backend.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cwchar>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace {

class CaptureMetricsProcessor final : public vmsound::audio::IAudioProcessor {
public:
    [[nodiscard]] vmsound::core::Result<void> prepare(
        const vmsound::audio::AudioDeviceConfig& config) override {
        if (!config.is_valid() ||
            config.input_channels == 0U ||
            config.input_channels > 2U ||
            config.output_channels != 2U) {
            return vmsound::core::Result<void>::failure(
                vmsound::core::ErrorCode::Validation,
                "The WASAPI capture smoke test requires one/two input channels and stereo output.");
        }
        expected_input_channels_ = config.input_channels;
        captured_frames_ = 0U;
        sample_count_ = 0U;
        invalid_samples_ = 0U;
        peak_ = 0.0F;
        sum_squares_ = 0.0;
        sample_rate_ = config.sample_rate;
        return vmsound::core::Result<void>::success();
    }

    void process(
        const vmsound::audio::AudioProcessContext& context) noexcept override {
        if (context.output_channels != nullptr) {
            for (std::uint32_t channel = 0U;
                 channel < context.output_channel_count;
                 ++channel) {
                if (context.output_channels[channel] != nullptr) {
                    std::fill_n(
                        context.output_channels[channel],
                        context.frame_count,
                        0.0F);
                }
            }
        }

        if (context.sample_rate != sample_rate_ ||
            context.input_channels == nullptr ||
            context.input_channel_count != expected_input_channels_) {
            ++invalid_callbacks_;
            return;
        }

        for (std::uint32_t channel = 0U;
             channel < expected_input_channels_;
             ++channel) {
            const auto* input = context.input_channels[channel];
            if (input == nullptr) {
                ++invalid_callbacks_;
                return;
            }
        }

        for (std::uint32_t frame = 0U; frame < context.frame_count; ++frame) {
            for (std::uint32_t channel = 0U;
                 channel < expected_input_channels_;
                 ++channel) {
                const float sample = context.input_channels[channel][frame];
                if (!std::isfinite(sample)) {
                    ++invalid_samples_;
                    continue;
                }
                peak_ = std::max(peak_, std::fabs(sample));
                const double wide_sample = static_cast<double>(sample);
                sum_squares_ += wide_sample * wide_sample;
                ++sample_count_;
            }
        }
        captured_frames_ += context.frame_count;
    }

    [[nodiscard]] std::uint64_t captured_frames() const noexcept {
        return captured_frames_;
    }
    [[nodiscard]] std::uint64_t sample_count() const noexcept {
        return sample_count_;
    }
    [[nodiscard]] std::uint64_t invalid_callbacks() const noexcept {
        return invalid_callbacks_;
    }
    [[nodiscard]] std::uint64_t invalid_samples() const noexcept {
        return invalid_samples_;
    }
    [[nodiscard]] float peak() const noexcept { return peak_; }
    [[nodiscard]] double rms() const noexcept {
        return sample_count_ == 0U
            ? 0.0
            : std::sqrt(sum_squares_ / static_cast<double>(sample_count_));
    }

private:
    std::uint32_t expected_input_channels_{0U};
    double sample_rate_{0.0};
    std::uint64_t captured_frames_{0U};
    std::uint64_t sample_count_{0U};
    std::uint64_t invalid_callbacks_{0U};
    std::uint64_t invalid_samples_{0U};
    float peak_{0.0F};
    double sum_squares_{0.0};
};

[[nodiscard]] bool parse_unsigned(
    const wchar_t* text,
    std::uint32_t minimum,
    std::uint32_t maximum,
    std::uint32_t& value) noexcept {
    if (text == nullptr || *text == L'\0') return false;

    errno = 0;
    wchar_t* end = nullptr;
    const auto parsed = std::wcstoul(text, &end, 10);
    if (errno != 0 || end == text || *end != L'\0' ||
        parsed < minimum || parsed > maximum) {
        return false;
    }
    value = static_cast<std::uint32_t>(parsed);
    return true;
}

[[nodiscard]] std::wstring selected_endpoint_id(
    const std::vector<vmsound::audio::WasapiDeviceInfo>& devices,
    const wchar_t* requested_id) {
    if (requested_id != nullptr && *requested_id != L'\0' &&
        std::wstring(requested_id) != L"-") {
        return requested_id;
    }

    const auto selected = std::find_if(
        devices.begin(),
        devices.end(),
        [](const vmsound::audio::WasapiDeviceInfo& device) {
            return device.is_default;
        });
    if (selected != devices.end()) return selected->id;
    return devices.empty() ? std::wstring{} : devices.front().id;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    using namespace vmsound::audio;

    std::uint32_t input_channels = 2U;
    std::uint32_t sample_rate = 48000U;
    std::uint32_t duration_seconds = 5U;
    if (argc > 1 && !parse_unsigned(argv[1], 1U, 2U, input_channels)) {
        std::wcerr << L"Invalid input channel count. Use 1 or 2.\n";
        return 1;
    }
    if (argc > 2 && !parse_unsigned(argv[2], 8000U, 384000U, sample_rate)) {
        std::wcerr << L"Invalid sample rate. Use 8000..384000.\n";
        return 1;
    }
    if (argc > 3 && !parse_unsigned(argv[3], 1U, 600U, duration_seconds)) {
        std::wcerr << L"Invalid duration. Use 1..600 seconds.\n";
        return 1;
    }

    const auto output_devices = WasapiRenderBackend::enumerate_output_devices();
    if (!output_devices) {
        std::cerr << "WASAPI output enumeration failed: "
                  << output_devices.error().message << '\n';
        return 2;
    }
    const auto input_devices = WasapiRenderBackend::enumerate_capture_devices();
    if (!input_devices) {
        std::cerr << "WASAPI capture enumeration failed: "
                  << input_devices.error().message << '\n';
        return 2;
    }
    if (output_devices.value().empty()) {
        std::wcerr << L"No active WASAPI render endpoint was found.\n";
        return 2;
    }
    if (input_devices.value().empty()) {
        std::wcerr << L"No active WASAPI capture endpoint was found.\n";
        return 2;
    }

    const std::wstring output_id = selected_endpoint_id(
        output_devices.value(), argc > 4 ? argv[4] : nullptr);
    const std::wstring input_id = selected_endpoint_id(
        input_devices.value(), argc > 5 ? argv[5] : nullptr);
    if (output_id.empty() || input_id.empty()) {
        std::wcerr << L"Unable to select both a render and capture endpoint.\n";
        return 2;
    }

    std::wcout << L"Render endpoints:\n";
    for (const auto& device : output_devices.value()) {
        std::wcout << (device.id == output_id ? L"> " : L"  ")
                   << (device.is_default ? L"[default] " : L"")
                   << device.friendly_name << L'\n';
    }
    std::wcout << L"Capture endpoints:\n";
    for (const auto& device : input_devices.value()) {
        std::wcout << (device.id == input_id ? L"> " : L"  ")
                   << (device.is_default ? L"[default] " : L"")
                   << device.friendly_name << L'\n';
    }

    WasapiRenderBackend backend(output_id, input_id);
    CaptureMetricsProcessor processor;
    AudioEngine engine(backend, processor);

    AudioDeviceConfig config;
    config.sample_rate = static_cast<double>(sample_rate);
    config.block_size = 256U;
    config.input_channels = input_channels;
    config.output_channels = 2U;

    const auto started = engine.start(config);
    if (!started) {
        std::cerr << "WASAPI duplex start failed: " << started.error().message << '\n';
        return 3;
    }

    std::wcout << L"\nCapturing for " << duration_seconds
               << L" seconds. Speak into the selected input device.\n";
    bool runtime_failed = false;
    for (std::uint32_t elapsed_ms = 0U;
         elapsed_ms < duration_seconds * 1000U;
         elapsed_ms += 100U) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (engine.state() == AudioEngineState::Failed) {
            runtime_failed = true;
            break;
        }
    }

    const auto stopped = engine.stop();
    if (!stopped) {
        std::cerr << "WASAPI duplex stop reported an error: "
                  << stopped.error().message << '\n';
        return 4;
    }
    if (runtime_failed) {
        std::cerr << "WASAPI failed during the capture interval.\n";
        return 5;
    }

    const double rms = processor.rms();
    const double rms_dbfs = rms > 0.0
        ? 20.0 * std::log10(rms)
        : -std::numeric_limits<double>::infinity();

    std::cout << std::fixed << std::setprecision(6)
              << "Captured frames: " << processor.captured_frames() << '\n'
              << "Input samples: " << processor.sample_count() << '\n'
              << "Peak: " << processor.peak() << '\n'
              << "RMS: " << rms << " (" << rms_dbfs << " dBFS)\n"
              << "Invalid callbacks: " << processor.invalid_callbacks() << '\n'
              << "Non-finite input samples: " << processor.invalid_samples() << '\n';

    if (processor.captured_frames() == 0U ||
        processor.invalid_callbacks() != 0U ||
        processor.invalid_samples() != 0U) {
        std::cerr << "WASAPI capture smoke test did not meet input integrity checks.\n";
        return 6;
    }
    if (processor.peak() <= 1.0e-5F) {
        std::cerr << "No usable microphone signal was detected. Check the selected "
                     "endpoint, privacy permission and input gain, then repeat while speaking.\n";
        return 7;
    }

    std::wcout << L"WASAPI duplex capture smoke test completed.\n";
    return 0;
}
