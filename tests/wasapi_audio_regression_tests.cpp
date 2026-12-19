#include "app/audio_application.hpp"
#include "audio/audio_engine.hpp"
#include "audio/clip_playback_processor.hpp"
#include "audio/audio_runtime_service.hpp"
#include "audio/pcm_conversion.hpp"
#include "platform/windows/wasapi_lifecycle.hpp"
#include "platform/windows/wasapi_buffer_lifecycle.hpp"
#include "platform/windows/wasapi_endpoint_notifications.hpp"
#include "audio/wav_decoder.hpp"
#include "platform/audio_backend_factory.hpp"
#ifdef _WIN32
#include "platform/windows/wasapi_render_backend.hpp"
#include "platform/windows/wasapi_failure_classification.hpp"
#include "platform/windows/wasapi_format.hpp"
#endif

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#else
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

class DoublingProcessor final : public vmsound::audio::IAudioProcessor {
public:
    [[nodiscard]] vmsound::core::Result<void> prepare(
        const vmsound::audio::AudioDeviceConfig& config) override {
        prepared_config = config;
        ++prepare_calls;
        prepared = true;
        if (throw_on_preparation) {
            throw std::runtime_error("simulated prepare exception");
        }
        if (fail_preparation) {
            return vmsound::core::Result<void>::failure(
                vmsound::core::ErrorCode::Internal,
                "simulated processor preparation failure");
        }
        return vmsound::core::Result<void>::success();
    }

    void process(const vmsound::audio::AudioProcessContext& context) noexcept override {
        last_sample_rate = context.sample_rate;
        prepared_rate_matches_callback = prepared_config.sample_rate == context.sample_rate;
        for (std::uint32_t channel = 0; channel < context.output_channel_count; ++channel) {
            auto* output = context.output_channels[channel];
            const auto* input = channel < context.input_channel_count ? context.input_channels[channel] : nullptr;
            for (std::uint32_t frame = 0; frame < context.frame_count; ++frame) {
                output[frame] = input != nullptr ? input[frame] * 2.0F : 0.0F;
            }
        }
        ++calls;
    }

    double last_sample_rate{0.0};
    bool prepared_rate_matches_callback{false};
    std::uint32_t calls{0};
    vmsound::audio::AudioDeviceConfig prepared_config{};
    std::uint32_t prepare_calls{0U};
    bool prepared{false};
    bool fail_preparation{false};
    bool throw_on_preparation{false};
};

class FakeAudioBackend final : public vmsound::audio::IAudioDeviceBackend {
public:
    [[nodiscard]] vmsound::core::Result<void> initialize(
        const vmsound::audio::AudioDeviceConfig& config,
        vmsound::audio::AudioCallback callback,
        void* user_data) override {
        received_config = config;
        callback_ = callback;
        user_data_ = user_data;
        runtime_failed = false;
        runtime_failure = vmsound::audio::AudioBackendFailureKind::None;
        device_change_pending = false;
        initialized = true;
        if (throw_on_initialize) {
            throw std::runtime_error("simulated initialize failure");
        }
        if (invoke_callback_during_initialize && callback_ != nullptr) {
            std::array<float, 2U> early_output{9.0F, 9.0F};
            float* early_channels[]{early_output.data()};
            const vmsound::audio::AudioCallbackData early_callback{
                nullptr, early_channels, 0U, 1U, 2U};
            callback_(user_data_, early_callback);
            initialization_callback_output = early_output;
            ++initialization_callback_calls;
        }
        if (fail_on_initialize) {
            return vmsound::core::Result<void>::failure(
                vmsound::core::ErrorCode::Backend,
                "simulated initialize result failure");
        }
        return vmsound::core::Result<void>::success();
    }

    [[nodiscard]] vmsound::audio::AudioDeviceConfig negotiated_config(
        const vmsound::audio::AudioDeviceConfig& requested) const noexcept override {
        return override_negotiated_config ? negotiated_config_value : requested;
    }

    [[nodiscard]] vmsound::core::Result<void> start() override {
        ++start_calls;
        processor_prepared_before_start =
            processor_prepared_flag != nullptr && *processor_prepared_flag;
        running = true;
        if (invoke_callback_during_start && callback_ != nullptr) {
            std::array<float, 2U> start_output{9.0F, 9.0F};
            float* start_channels[]{start_output.data()};
            const vmsound::audio::AudioCallbackData start_callback{
                nullptr, start_channels, 0U, 1U, 2U};
            callback_(user_data_, start_callback);
            start_callback_output = start_output;
            ++start_callback_calls;
        }
        if (throw_on_start) {
            throw std::runtime_error("simulated start failure");
        }
        if (fail_on_start) {
            return vmsound::core::Result<void>::failure(
                vmsound::core::ErrorCode::Backend,
                "simulated start result failure");
        }
        return vmsound::core::Result<void>::success();
    }

    [[nodiscard]] vmsound::core::Result<void> stop() override {
        if (throw_on_stop) {
            throw std::runtime_error("simulated stop failure");
        }
        if (invoke_callback_during_stop && callback_ != nullptr) {
            std::array<float, 2U> stop_output{9.0F, 9.0F};
            float* stop_channels[]{stop_output.data()};
            const vmsound::audio::AudioCallbackData stop_callback{
                nullptr, stop_channels, 0U, 1U, 2U};
            callback_(user_data_, stop_callback);
            stop_callback_output = stop_output;
            ++stop_callback_calls;
        }
        running = false;
        if (runtime_failed) {
            return vmsound::core::Result<void>::failure(
                vmsound::core::ErrorCode::Backend,
                "simulated asynchronous backend failure");
        }
        return vmsound::core::Result<void>::success();
    }

    void shutdown() noexcept override {
        if (invoke_callback_during_shutdown && callback_ != nullptr) {
            std::array<float, 2U> shutdown_output{9.0F, 9.0F};
            float* shutdown_channels[]{shutdown_output.data()};
            const vmsound::audio::AudioCallbackData shutdown_callback{
                nullptr, shutdown_channels, 0U, 1U, 2U};
            callback_(user_data_, shutdown_callback);
            shutdown_callback_output = shutdown_output;
            ++shutdown_callback_calls;
        }
        initialized = false;
        running = false;
        ++shutdown_count;
    }

    [[nodiscard]] bool has_runtime_error() const noexcept override {
        return runtime_failed;
    }

    [[nodiscard]] vmsound::audio::AudioBackendFailureKind runtime_failure_kind() const noexcept override {
        return runtime_failure;
    }

    [[nodiscard]] bool has_device_change_pending() const noexcept override {
        return device_change_pending;
    }

    void trigger(const vmsound::audio::AudioCallbackData& data) noexcept {
        if (callback_ != nullptr && running) {
            callback_(user_data_, data);
        }
    }

    vmsound::audio::AudioDeviceConfig received_config{};
    bool initialized{false};
    bool running{false};
    int shutdown_count{0};
    bool throw_on_initialize{false};
    bool fail_on_initialize{false};
    bool invoke_callback_during_start{false};
    std::array<float, 2U> start_callback_output{9.0F, 9.0F};
    std::uint32_t start_callback_calls{0U};
    bool invoke_callback_during_initialize{false};
    std::array<float, 2U> initialization_callback_output{9.0F, 9.0F};
    std::uint32_t initialization_callback_calls{0U};
    bool invoke_callback_during_stop{false};
    std::array<float, 2U> stop_callback_output{9.0F, 9.0F};
    std::uint32_t stop_callback_calls{0U};
    bool invoke_callback_during_shutdown{false};
    std::array<float, 2U> shutdown_callback_output{9.0F, 9.0F};
    std::uint32_t shutdown_callback_calls{0U};
    bool throw_on_start{false};
    bool fail_on_start{false};
    bool throw_on_stop{false};
    bool runtime_failed{false};
    bool device_change_pending{false};
    vmsound::audio::AudioBackendFailureKind runtime_failure{
        vmsound::audio::AudioBackendFailureKind::None};
    bool override_negotiated_config{false};
    vmsound::audio::AudioDeviceConfig negotiated_config_value{};
    std::uint32_t start_calls{0U};
    bool* processor_prepared_flag{nullptr};
    bool processor_prepared_before_start{false};

private:
    vmsound::audio::AudioCallback callback_{nullptr};
    void* user_data_{nullptr};
};

void append_tag(std::vector<std::byte>& bytes, std::string_view tag) {
    for (const char character : tag) {
        bytes.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(character)));
    }
}

void append_u16(std::vector<std::byte>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::byte>(value & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
}

void append_u24(std::vector<std::byte>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::byte>(value & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
}

void append_u32(std::vector<std::byte>& bytes, std::uint32_t value) {
    for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
    }
}

void append_chunk(
    std::vector<std::byte>& destination,
    std::string_view tag,
    const std::vector<std::byte>& payload) {
    append_tag(destination, tag);
    append_u32(destination, static_cast<std::uint32_t>(payload.size()));
    destination.insert(destination.end(), payload.begin(), payload.end());
    if ((payload.size() & 1U) != 0U) destination.push_back(std::byte{0});
}

std::vector<std::byte> make_wav(
    std::uint16_t format_tag,
    std::uint16_t channels,
    std::uint32_t sample_rate,
    std::uint16_t container_bits,
    const std::vector<std::byte>& sample_data,
    bool data_before_format = false,
    bool insert_odd_unknown_chunk = false,
    std::uint16_t valid_bits = 0U,
    std::uint16_t block_align_override = 0U) {
    const auto bytes_per_sample = static_cast<std::uint16_t>(container_bits / 8U);
    const auto expected_align = static_cast<std::uint16_t>(channels * bytes_per_sample);
    const auto block_align = block_align_override == 0U ? expected_align : block_align_override;
    const auto byte_rate = sample_rate * static_cast<std::uint32_t>(block_align);

    std::vector<std::byte> format;
    append_u16(format, format_tag);
    append_u16(format, channels);
    append_u32(format, sample_rate);
    append_u32(format, byte_rate);
    append_u16(format, block_align);
    append_u16(format, container_bits);

    if (format_tag == 0xFFFEU) {
        append_u16(format, 22U); // WAVEFORMATEXTENSIBLE extension size
        append_u16(format, valid_bits == 0U ? container_bits : valid_bits);
        append_u32(format, 0U); // Speaker mask is intentionally unspecified in this fixture.
        constexpr std::uint8_t pcm_guid[16]{
            0x01U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x10U, 0x00U,
            0x80U, 0x00U, 0x00U, 0xAAU, 0x00U, 0x38U, 0x9BU, 0x71U
        };
        for (const auto value : pcm_guid) format.push_back(static_cast<std::byte>(value));
    }

    std::vector<std::byte> body;
    append_tag(body, "WAVE");
    const std::vector<std::byte> odd_chunk{std::byte{0x5AU}};

    if (data_before_format) {
        append_chunk(body, "data", sample_data);
        if (insert_odd_unknown_chunk) append_chunk(body, "JUNK", odd_chunk);
        append_chunk(body, "fmt ", format);
    } else {
        append_chunk(body, "fmt ", format);
        if (insert_odd_unknown_chunk) append_chunk(body, "JUNK", odd_chunk);
        append_chunk(body, "data", sample_data);
    }

    std::vector<std::byte> file;
    append_tag(file, "RIFF");
    append_u32(file, static_cast<std::uint32_t>(body.size()));
    file.insert(file.end(), body.begin(), body.end());
    return file;
}

[[nodiscard]] std::filesystem::path create_secure_temporary_file() {
#ifdef _WIN32
    std::array<wchar_t, MAX_PATH + 1U> directory{};
    const auto directory_length = GetTempPathW(
        static_cast<DWORD>(directory.size()), directory.data());
    if (directory_length == 0U || directory_length >= directory.size()) {
        throw std::runtime_error("Unable to obtain the Windows temporary directory.");
    }

    std::array<wchar_t, MAX_PATH + 1U> file_name{};
    if (GetTempFileNameW(directory.data(), L"vms", 0U, file_name.data()) == 0U) {
        throw std::runtime_error("Unable to create a unique Windows temporary file.");
    }
    return std::filesystem::path(file_name.data());
#else
    auto pattern = (std::filesystem::temp_directory_path() / "vmsound-wav-XXXXXX").string();
    std::vector<char> writable_pattern(pattern.begin(), pattern.end());
    writable_pattern.push_back('\0');
    const int descriptor = ::mkstemp(writable_pattern.data());
    if (descriptor < 0) {
        throw std::runtime_error("Unable to create a unique POSIX temporary file.");
    }
    if (::close(descriptor) != 0) {
        std::error_code error;
        std::filesystem::remove(std::filesystem::path(writable_pattern.data()), error);
        throw std::runtime_error("Unable to close the newly created temporary file.");
    }
    return std::filesystem::path(writable_pattern.data());
#endif
}

struct ScopedTemporaryFile final {
    std::filesystem::path path;
    ~ScopedTemporaryFile() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
};

} // namespace

TEST_CASE("WASAPI regression — Audio engine validates config and manages backend lifecycle") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);

    AudioDeviceConfig invalid;
    invalid.sample_rate = 0.0;
    REQUIRE_FALSE(engine.start(invalid));
    REQUIRE(engine.state() == AudioEngineState::Stopped);

    AudioDeviceConfig config;
    config.sample_rate = 96000.0;
    config.block_size = 128;
    REQUIRE(engine.start(config));
    REQUIRE(engine.state() == AudioEngineState::Running);
    REQUIRE(backend.initialized);
    REQUIRE(backend.received_config.sample_rate == 96000.0);

    REQUIRE(engine.stop());
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE(backend.shutdown_count == 1);
}

TEST_CASE("WASAPI regression — Audio engine shuts down partial initialization after a returned backend failure and remains retryable") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.fail_on_initialize = true;
    backend.invoke_callback_during_initialize = true;
    backend.invoke_callback_during_shutdown = true;
    DoublingProcessor processor;
    backend.processor_prepared_flag = &processor.prepared;
    AudioEngine engine(backend, processor);
    const AudioDeviceConfig config{48000.0, 256U, 0U, 2U};

    const auto first_attempt = engine.start(config);
    REQUIRE_FALSE(first_attempt);
    REQUIRE(first_attempt.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(first_attempt.error().message == "simulated initialize result failure");
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE_FALSE(backend.running);
    REQUIRE(backend.start_calls == 0U);
    REQUIRE(backend.shutdown_count == 1);
    REQUIRE(backend.initialization_callback_calls == 1U);
    REQUIRE(backend.initialization_callback_output[0] == 0.0F);
    REQUIRE(backend.initialization_callback_output[1] == 0.0F);
    REQUIRE(backend.shutdown_callback_calls == 1U);
    REQUIRE(backend.shutdown_callback_output[0] == 0.0F);
    REQUIRE(backend.shutdown_callback_output[1] == 0.0F);
    REQUIRE(processor.prepare_calls == 0U);
    REQUIRE(processor.calls == 0U);

    // A returned initialization error must leave the engine reusable, just like
    // an exception from initialize(); the next attempt must run the full path.
    backend.fail_on_initialize = false;
    backend.invoke_callback_during_shutdown = false;
    REQUIRE(engine.start(config));
    REQUIRE(engine.state() == AudioEngineState::Running);
    REQUIRE(processor.prepare_calls == 1U);
    REQUIRE(backend.start_calls == 1U);
    REQUIRE(engine.stop());
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE(backend.shutdown_count == 2);
}

TEST_CASE("WASAPI regression — Audio engine rolls back a returned backend start failure and permits retry") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.fail_on_start = true;
    backend.invoke_callback_during_start = true;
    backend.invoke_callback_during_shutdown = true;
    DoublingProcessor processor;
    backend.processor_prepared_flag = &processor.prepared;
    AudioEngine engine(backend, processor);
    const AudioDeviceConfig config{48000.0, 256U, 0U, 2U};

    const auto first_attempt = engine.start(config);
    REQUIRE_FALSE(first_attempt);
    REQUIRE(first_attempt.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(first_attempt.error().message == "simulated start result failure");
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE(processor.prepare_calls == 1U);
    REQUIRE(processor.calls == 1U);
    REQUIRE(backend.processor_prepared_before_start);
    REQUIRE(backend.start_calls == 1U);
    REQUIRE(backend.start_callback_calls == 1U);
    REQUIRE(backend.shutdown_callback_calls == 1U);
    REQUIRE(backend.shutdown_callback_output[0] == 0.0F);
    REQUIRE(backend.shutdown_callback_output[1] == 0.0F);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE_FALSE(backend.running);
    REQUIRE(backend.shutdown_count == 1);

    // The failed start may have partially activated a backend. shutdown must
    // quiesce it, and a fresh start must not inherit its failure state.
    backend.fail_on_start = false;
    backend.invoke_callback_during_start = false;
    backend.invoke_callback_during_shutdown = false;
    REQUIRE(engine.start(config));
    REQUIRE(engine.state() == AudioEngineState::Running);
    REQUIRE(backend.start_calls == 2U);
    REQUIRE(processor.prepare_calls == 2U);
    REQUIRE(engine.stop());
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE(backend.shutdown_count == 2);
}

TEST_CASE("WASAPI regression — Audio engine closes callback gate before shutdown after backend start failure") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.throw_on_start = true;
    backend.invoke_callback_during_shutdown = true;
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);

    const auto started = engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 2U});
    REQUIRE_FALSE(started);
    REQUIRE(started.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(processor.prepare_calls == 1U);
    REQUIRE(processor.calls == 0U);
    REQUIRE(backend.shutdown_callback_calls == 1U);
    REQUIRE(backend.shutdown_callback_output[0] == 0.0F);
    REQUIRE(backend.shutdown_callback_output[1] == 0.0F);
    REQUIRE(backend.start_calls == 1U);
    REQUIRE(backend.shutdown_count == 1);
    REQUIRE(engine.state() == AudioEngineState::Stopped);
}

TEST_CASE("WASAPI regression — Audio engine prepares processor with negotiated format before backend start") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    DoublingProcessor processor;
    backend.override_negotiated_config = true;
    backend.negotiated_config_value = AudioDeviceConfig{44100.0, 128U, 0U, 2U};
    backend.processor_prepared_flag = &processor.prepared;
    AudioEngine engine(backend, processor);

    const AudioDeviceConfig requested{48000.0, 512U, 0U, 2U};
    REQUIRE(engine.start(requested));

    REQUIRE(processor.prepare_calls == 1U);
    REQUIRE(processor.prepared_config.sample_rate == 44100.0);
    REQUIRE(processor.prepared_config.block_size == 128U);
    REQUIRE(backend.processor_prepared_before_start);
    REQUIRE(backend.start_calls == 1U);
    REQUIRE(engine.active_config().sample_rate == 44100.0);
    REQUIRE(engine.stop());
}

TEST_CASE("WASAPI regression — Audio engine accepts the actual stereo capture channel count negotiated from a mono request") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.override_negotiated_config = true;
    backend.negotiated_config_value = AudioDeviceConfig{48000.0, 128U, 2U, 2U};
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);

    const AudioDeviceConfig requested{48000.0, 512U, 1U, 2U};
    REQUIRE(engine.start(requested));

    REQUIRE(backend.received_config.input_channels == 1U);
    REQUIRE(processor.prepared_config.input_channels == 2U);
    REQUIRE(engine.active_config().input_channels == 2U);

    std::array<float, 4U> input_left{0.10F, 0.20F, 0.30F, 0.40F};
    std::array<float, 4U> input_right{0.15F, 0.25F, 0.35F, 0.45F};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    const float* input_channels[]{input_left.data(), input_right.data()};
    float* output_channels[]{output_left.data(), output_right.data()};
    const AudioCallbackData callback_data{
        input_channels, output_channels, 2U, 2U, 4U
    };
    backend.trigger(callback_data);

    REQUIRE(output_left[0] == 0.20F);
    REQUIRE(output_right[0] == 0.30F);
    REQUIRE(output_left[3] == 0.80F);
    REQUIRE(output_right[3] == 0.90F);
    REQUIRE(engine.stop());
}

TEST_CASE("WASAPI regression — Audio engine rejects invalid negotiated configuration before processor preparation") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.override_negotiated_config = true;
    backend.negotiated_config_value = AudioDeviceConfig{0.0, 128U, 0U, 2U};
    backend.invoke_callback_during_initialize = true;
    backend.invoke_callback_during_shutdown = true;
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);

    const auto started = engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 2U});
    REQUIRE_FALSE(started);
    REQUIRE(started.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(processor.prepare_calls == 0U);
    REQUIRE(processor.calls == 0U);
    REQUIRE(backend.initialization_callback_calls == 1U);
    REQUIRE(backend.initialization_callback_output[0] == 0.0F);
    REQUIRE(backend.initialization_callback_output[1] == 0.0F);
    REQUIRE(backend.shutdown_callback_calls == 1U);
    REQUIRE(backend.shutdown_callback_output[0] == 0.0F);
    REQUIRE(backend.shutdown_callback_output[1] == 0.0F);
    REQUIRE(backend.start_calls == 0U);
    REQUIRE(backend.shutdown_count == 1);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE(engine.state() == AudioEngineState::Stopped);
}

TEST_CASE("WASAPI regression — Audio engine shuts down backend when processor preparation fails") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.invoke_callback_during_shutdown = true;
    DoublingProcessor processor;
    processor.fail_preparation = true;
    AudioEngine engine(backend, processor);

    const auto started = engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 2U});
    REQUIRE_FALSE(started);
    REQUIRE(started.error().code == vmsound::core::ErrorCode::Internal);
    REQUIRE(started.error().message == "simulated processor preparation failure");
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.running);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE(backend.start_calls == 0U);
    REQUIRE(backend.shutdown_callback_calls == 1U);
    REQUIRE(backend.shutdown_callback_output[0] == 0.0F);
    REQUIRE(backend.shutdown_callback_output[1] == 0.0F);
    REQUIRE(processor.calls == 0U);
    REQUIRE(backend.shutdown_count == 1);
}

TEST_CASE("WASAPI regression — Audio engine prepares clip playback for the negotiated device sample rate") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.override_negotiated_config = true;
    backend.negotiated_config_value = AudioDeviceConfig{44100.0, 128U, 0U, 1U};

    auto playback_result = AudioClipPlaybackProcessor::create(
        DecodedAudioClip{48000U, 1U, 4U, {0.5F, 0.5F, 0.5F, 0.5F}});
    REQUIRE(playback_result);
    auto playback = std::move(playback_result).value();
    auto* playback_view = playback.get();
    AudioEngine engine(backend, *playback_view);

    REQUIRE(engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 1U}));
    REQUIRE(engine.active_config().sample_rate == 44100.0);
    REQUIRE(playback_view->play());

    std::array<float, 2> output{};
    float* output_channels[] = {output.data()};
    const AudioCallbackData callback_data{
        nullptr, output_channels, 0U, 1U, 2U};
    backend.trigger(callback_data);

    REQUIRE(output[0] > 0.49F);
    REQUIRE(output[0] < 0.51F);
    REQUIRE(output[1] > 0.49F);
    REQUIRE(output[1] < 0.51F);
    REQUIRE(playback_view->position_frames() == 2U);
    REQUIRE(engine.stop());
}

TEST_CASE("WASAPI regression — Audio engine contains processor preparation exceptions and shuts down backend") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    DoublingProcessor processor;
    processor.throw_on_preparation = true;
    AudioEngine engine(backend, processor);

    const auto started = engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 2U});
    REQUIRE_FALSE(started);
    REQUIRE(started.error().code == vmsound::core::ErrorCode::Internal);
    REQUIRE(started.error().message ==
        "Audio processor preparation threw: simulated prepare exception");
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.running);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE(backend.start_calls == 0U);
    REQUIRE(backend.shutdown_count == 1);
}

TEST_CASE("WASAPI regression — Audio engine gates callbacks until processor preparation is complete") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    backend.invoke_callback_during_initialize = true;
    backend.invoke_callback_during_start = true;
    backend.override_negotiated_config = true;
    backend.negotiated_config_value = AudioDeviceConfig{44100.0, 128U, 0U, 2U};
    DoublingProcessor processor;
    backend.processor_prepared_flag = &processor.prepared;
    AudioEngine engine(backend, processor);

    REQUIRE(engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 2U}));
    REQUIRE(backend.initialization_callback_calls == 1U);
    REQUIRE(backend.initialization_callback_output[0] == 0.0F);
    REQUIRE(backend.initialization_callback_output[1] == 0.0F);
    REQUIRE(processor.calls == 1U);
    REQUIRE(processor.prepare_calls == 1U);
    REQUIRE(processor.prepared_config.sample_rate == 44100.0);
    REQUIRE(processor.prepared_config.block_size == 128U);
    REQUIRE(backend.processor_prepared_before_start);
    REQUIRE(backend.start_callback_calls == 1U);
    REQUIRE(processor.prepared_rate_matches_callback);
    REQUIRE(processor.last_sample_rate == 44100.0);
    REQUIRE(engine.active_config().sample_rate == 44100.0);
    REQUIRE(backend.start_callback_output[0] == 0.0F);
    REQUIRE(backend.start_callback_output[1] == 0.0F);

    std::array<float, 2U> running_output{9.0F, 9.0F};
    float* running_channels[]{running_output.data()};
    const AudioCallbackData running_callback{
        nullptr, running_channels, 0U, 1U, 2U};
    backend.trigger(running_callback);

    REQUIRE(processor.calls == 2U);
    REQUIRE(processor.prepared_rate_matches_callback);
    REQUIRE(processor.last_sample_rate == 44100.0);
    REQUIRE(running_output[0] == 0.0F);
    REQUIRE(running_output[1] == 0.0F);

    backend.invoke_callback_during_stop = true;
    REQUIRE(engine.stop());
    REQUIRE(backend.stop_callback_calls == 1U);
    REQUIRE(backend.stop_callback_output[0] == 0.0F);
    REQUIRE(backend.stop_callback_output[1] == 0.0F);
    REQUIRE(processor.calls == 2U);
}

TEST_CASE("WASAPI regression — Audio engine destructor closes callback gate before backend cleanup") {
    using namespace vmsound::audio;

    SECTION("running engine quiesces callbacks through stop") {
        FakeAudioBackend backend;
        backend.invoke_callback_during_stop = true;
        DoublingProcessor processor;

        {
            AudioEngine engine(backend, processor);
            REQUIRE(engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 2U}));
        }

        REQUIRE(backend.stop_callback_calls == 1U);
        REQUIRE(backend.stop_callback_output[0] == 0.0F);
        REQUIRE(backend.stop_callback_output[1] == 0.0F);
        REQUIRE(processor.calls == 0U);
        REQUIRE(backend.shutdown_count == 1);
        REQUIRE_FALSE(backend.initialized);
    }

    SECTION("failed engine closes the gate before direct shutdown") {
        FakeAudioBackend backend;
        backend.invoke_callback_during_shutdown = true;
        DoublingProcessor processor;

        {
            AudioEngine engine(backend, processor);
            REQUIRE(engine.start(AudioDeviceConfig{48000.0, 256U, 0U, 2U}));
            backend.runtime_failed = true;
            backend.runtime_failure = AudioBackendFailureKind::DeviceInvalidated;
            REQUIRE(engine.state() == AudioEngineState::Failed);
        }

        REQUIRE(backend.shutdown_callback_calls == 1U);
        REQUIRE(backend.shutdown_callback_output[0] == 0.0F);
        REQUIRE(backend.shutdown_callback_output[1] == 0.0F);
        REQUIRE(processor.calls == 0U);
        REQUIRE(backend.shutdown_count == 1);
        REQUIRE_FALSE(backend.initialized);
    }
}

TEST_CASE("WASAPI regression — Audio callback forwards non-owning buffers to the processor") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);

    AudioDeviceConfig config;
    config.sample_rate = 44100.0;
    REQUIRE(engine.start(config));

    std::array<float, 4> input{0.1F, -0.2F, 0.25F, -0.5F};
    std::array<float, 4> output{};
    const float* input_channels[] = {input.data()};
    float* output_channels[] = {output.data()};
    const AudioCallbackData callback_data{input_channels, output_channels, 1U, 1U, 4U};

    backend.trigger(callback_data);

    REQUIRE(processor.calls == 1U);
    REQUIRE(processor.last_sample_rate == 44100.0);
    REQUIRE(output[0] == 0.2F);
    REQUIRE(output[1] == -0.4F);
    REQUIRE(output[2] == 0.5F);
    REQUIRE(output[3] == -1.0F);
    REQUIRE(engine.stop());
}

TEST_CASE("WASAPI regression — PCM16 conversion interleaves planar stereo and saturates endpoints") {
    using namespace vmsound::audio;

    const std::array<float, 3> left{-1.0F, 0.0F, 1.0F};
    const std::array<float, 3> right{0.5F, -0.5F, 0.0F};
    const float* inputs[] = {left.data(), right.data()};
    std::array<std::byte, 12> output{};

    REQUIRE(convert_planar_float_to_interleaved(
        inputs, 2U, 3U, {PcmEncoding::Signed16, 2U}, output.data(), output.size()));

    const std::array<std::uint8_t, 12> expected{
        0x00U, 0x80U, 0x00U, 0x40U,
        0x00U, 0x00U, 0x00U, 0xC0U,
        0xFFU, 0x7FU, 0x00U, 0x00U
    };
    for (std::size_t i = 0; i < output.size(); ++i) {
        REQUIRE(std::to_integer<std::uint8_t>(output[i]) == expected[i]);
    }
}

TEST_CASE("WASAPI regression — PCM24 conversion produces signed 24-bit little-endian samples") {
    using namespace vmsound::audio;

    const std::array<float, 3> mono{-1.0F, 0.0F, 1.0F};
    const float* inputs[] = {mono.data()};
    std::array<std::byte, 9> output{};

    REQUIRE(convert_planar_float_to_interleaved(
        inputs, 1U, 3U, {PcmEncoding::Signed24, 3U}, output.data(), output.size()));

    const std::array<std::uint8_t, 9> expected{
        0x00U, 0x00U, 0x80U,
        0x00U, 0x00U, 0x00U,
        0xFFU, 0xFFU, 0x7FU
    };
    for (std::size_t i = 0; i < output.size(); ++i) {
        REQUIRE(std::to_integer<std::uint8_t>(output[i]) == expected[i]);
    }
}

TEST_CASE("WASAPI regression — PCM extensible conversion left-aligns 24 valid bits in a 32-bit container") {
    using namespace vmsound::audio;

    const std::array<float, 3> mono{-1.0F, 0.0F, 1.0F};
    const float* inputs[] = {mono.data()};
    std::array<std::byte, 12> output{};

    REQUIRE(convert_planar_float_to_interleaved(
        inputs, 1U, 3U, {PcmEncoding::Signed32, 4U, 24U}, output.data(), output.size()));

    const std::array<std::uint8_t, 12> expected{
        0x00U, 0x00U, 0x00U, 0x80U,
        0x00U, 0x00U, 0x00U, 0x00U,
        0x00U, 0xFFU, 0xFFU, 0x7FU
    };
    for (std::size_t i = 0; i < output.size(); ++i) {
        REQUIRE(std::to_integer<std::uint8_t>(output[i]) == expected[i]);
    }
}

TEST_CASE("WASAPI regression — PCM extensible conversion left-aligns 20 valid bits in a 24-bit container") {
    using namespace vmsound::audio;

    const std::array<float, 3> mono{-1.0F, 0.0F, 1.0F};
    const float* inputs[] = {mono.data()};
    std::array<std::byte, 9> output{};

    REQUIRE(convert_planar_float_to_interleaved(
        inputs, 1U, 3U, {PcmEncoding::Signed24, 3U, 20U}, output.data(), output.size()));

    const std::array<std::uint8_t, 9> expected{
        0x00U, 0x00U, 0x80U,
        0x00U, 0x00U, 0x00U,
        0xF0U, 0xFFU, 0x7FU
    };
    for (std::size_t i = 0; i < output.size(); ++i) {
        REQUIRE(std::to_integer<std::uint8_t>(output[i]) == expected[i]);
    }
}

TEST_CASE("WASAPI regression — PCM conversion rejects valid-bit counts outside the sample container") {
    using namespace vmsound::audio;

    const std::array<float, 1> mono{0.5F};
    const float* inputs[] = {mono.data()};
    std::array<std::byte, 4> output{};

    REQUIRE_FALSE(convert_planar_float_to_interleaved(
        inputs, 1U, 1U, {PcmEncoding::Signed24, 3U, 25U}, output.data(), output.size()));
    REQUIRE_FALSE(convert_planar_float_to_interleaved(
        inputs, 1U, 1U, {PcmEncoding::Float32, 4U, 24U}, output.data(), output.size()));
}

TEST_CASE("WASAPI regression — PCM conversion rejects insufficient output memory and null channels") {
    using namespace vmsound::audio;

    const std::array<float, 2> mono{0.25F, -0.25F};
    const float* inputs[] = {mono.data()};
    std::array<std::byte, 3> too_small{};

    REQUIRE_FALSE(convert_planar_float_to_interleaved(
        inputs, 1U, 2U, {PcmEncoding::Signed16, 2U}, too_small.data(), too_small.size()));

    const float* null_inputs[] = {nullptr};
    std::array<std::byte, 4> output{};
    REQUIRE_FALSE(convert_planar_float_to_interleaved(
        null_inputs, 1U, 2U, {PcmEncoding::Signed16, 2U}, output.data(), output.size()));
}

TEST_CASE("WASAPI regression — Float32 conversion preserves headroom and sanitizes non-finite samples") {
    using namespace vmsound::audio;

    const std::array<float, 4> mono{
        1.25F,
        -1.5F,
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::quiet_NaN()
    };
    const float* inputs[] = {mono.data()};
    std::array<std::byte, 16> output{};

    REQUIRE(convert_planar_float_to_interleaved(
        inputs, 1U, 4U, {PcmEncoding::Float32, 4U}, output.data(), output.size()));

    for (std::size_t sample = 0; sample < mono.size(); ++sample) {
        const float finite_sample = std::isfinite(mono[sample]) ? mono[sample] : 0.0F;
        const auto expected_bits = std::bit_cast<std::uint32_t>(finite_sample);
        for (std::size_t byte = 0; byte < 4U; ++byte) {
            const auto expected = static_cast<std::uint8_t>((expected_bits >> (byte * 8U)) & 0xFFU);
            REQUIRE(std::to_integer<std::uint8_t>(output[sample * 4U + byte]) == expected);
        }
    }
}

TEST_CASE("WASAPI regression — PCM32 conversion saturates signed 32-bit integer endpoints") {
    using namespace vmsound::audio;

    const std::array<float, 3> mono{-1.0F, 0.5F, 1.0F};
    const float* inputs[] = {mono.data()};
    std::array<std::byte, 12> output{};

    REQUIRE(convert_planar_float_to_interleaved(
        inputs, 1U, 3U, {PcmEncoding::Signed32, 4U}, output.data(), output.size()));

    const std::array<std::uint8_t, 12> expected{
        0x00U, 0x00U, 0x00U, 0x80U,
        0x00U, 0x00U, 0x00U, 0x40U,
        0xFFU, 0xFFU, 0xFFU, 0x7FU
    };
    for (std::size_t i = 0; i < output.size(); ++i) {
        REQUIRE(std::to_integer<std::uint8_t>(output[i]) == expected[i]);
    }
}

TEST_CASE("WASAPI regression — WAV decoder converts unsigned PCM8 and interleaved PCM16") {
    using namespace vmsound::audio;

    const std::vector<std::byte> pcm8{
        std::byte{0x00}, std::byte{0x80}, std::byte{0xFF}
    };
    const auto decoded8 = decode_wav(make_wav(1U, 1U, 48000U, 8U, pcm8));
    REQUIRE(decoded8);
    REQUIRE(decoded8.value().is_valid());
    REQUIRE(decoded8.value().frame_count == 3U);
    REQUIRE(decoded8.value().channel_count == 1U);
    REQUIRE(decoded8.value().interleaved_samples[0] == -1.0F);
    REQUIRE(decoded8.value().interleaved_samples[1] == 0.0F);
    REQUIRE(std::fabs(decoded8.value().interleaved_samples[2] - (127.0F / 128.0F)) < 1.0e-6F);

    std::vector<std::byte> pcm16;
    append_u16(pcm16, 0x8000U);
    append_u16(pcm16, 0x4000U);
    append_u16(pcm16, 0x0000U);
    append_u16(pcm16, 0xC000U);
    const auto decoded16 = decode_wav(make_wav(1U, 2U, 44100U, 16U, pcm16));
    REQUIRE(decoded16);
    REQUIRE(decoded16.value().frame_count == 2U);
    REQUIRE(decoded16.value().channel_count == 2U);
    REQUIRE(decoded16.value().interleaved_samples[0] == -1.0F);
    REQUIRE(decoded16.value().interleaved_samples[1] == 0.5F);
    REQUIRE(decoded16.value().interleaved_samples[2] == 0.0F);
    REQUIRE(decoded16.value().interleaved_samples[3] == -0.5F);
}

TEST_CASE("WASAPI regression — WAV decoder sign-extends PCM24 and PCM32 samples") {
    using namespace vmsound::audio;

    std::vector<std::byte> pcm24;
    append_u24(pcm24, 0x800000U);
    append_u24(pcm24, 0x000000U);
    append_u24(pcm24, 0x7FFFFFU);
    const auto decoded24 = decode_wav(make_wav(1U, 1U, 48000U, 24U, pcm24));
    REQUIRE(decoded24);
    REQUIRE(decoded24.value().interleaved_samples[0] == -1.0F);
    REQUIRE(decoded24.value().interleaved_samples[1] == 0.0F);
    REQUIRE(decoded24.value().interleaved_samples[2] > 0.999999F);

    std::vector<std::byte> pcm32;
    append_u32(pcm32, 0x80000000U);
    append_u32(pcm32, 0x00000000U);
    append_u32(pcm32, 0x7FFFFFFFU);
    const auto decoded32 = decode_wav(make_wav(1U, 1U, 48000U, 32U, pcm32));
    REQUIRE(decoded32);
    REQUIRE(decoded32.value().interleaved_samples[0] == -1.0F);
    REQUIRE(decoded32.value().interleaved_samples[1] == 0.0F);
    REQUIRE(decoded32.value().interleaved_samples[2] > 0.999999F);
}

TEST_CASE("WASAPI regression — WAV decoder preserves Float32 headroom and sanitizes non-finite samples") {
    using namespace vmsound::audio;

    std::vector<std::byte> float_data;
    append_u32(float_data, std::bit_cast<std::uint32_t>(1.25F));
    append_u32(float_data, std::bit_cast<std::uint32_t>(-1.5F));
    append_u32(float_data, 0x7F800000U); // positive infinity
    append_u32(float_data, 0x7FC00000U); // quiet NaN

    const auto decoded = decode_wav(make_wav(3U, 1U, 48000U, 32U, float_data));
    REQUIRE(decoded);
    REQUIRE(decoded.value().interleaved_samples[0] == 1.25F);
    REQUIRE(decoded.value().interleaved_samples[1] == -1.5F);
    REQUIRE(decoded.value().interleaved_samples[2] == 0.0F);
    REQUIRE(decoded.value().interleaved_samples[3] == 0.0F);
}

TEST_CASE("WASAPI regression — WAV decoder handles extensible valid bits, data-first chunks and odd padding") {
    using namespace vmsound::audio;

    std::vector<std::byte> samples;
    append_u32(samples, 0x80000000U); // 24-bit signed minimum, left-aligned in 32 bits
    append_u32(samples, 0x7FFFFF00U); // 24-bit signed maximum, left-aligned in 32 bits

    const auto file = make_wav(
        0xFFFEU, 1U, 48000U, 32U, samples,
        true, true, 24U);
    const auto decoded = decode_wav(file);
    REQUIRE(decoded);
    REQUIRE(decoded.value().frame_count == 2U);
    REQUIRE(decoded.value().interleaved_samples[0] == -1.0F);
    REQUIRE(decoded.value().interleaved_samples[1] > 0.999999F);
}

TEST_CASE("WASAPI regression — WAV decoder rejects truncated, malformed and unsupported input") {
    using namespace vmsound::audio;

    const std::array<std::byte, 4> truncated{
        static_cast<std::byte>('R'), static_cast<std::byte>('I'),
        static_cast<std::byte>('F'), static_cast<std::byte>('F')
    };
    const auto short_result = decode_wav(truncated);
    REQUIRE_FALSE(short_result);
    REQUIRE(short_result.error().code == vmsound::core::ErrorCode::Parse);

    const std::vector<std::byte> one_sample{std::byte{0x00}, std::byte{0x00}};
    auto bad_boundary = make_wav(1U, 1U, 48000U, 16U, one_sample);
    bad_boundary[4] = std::byte{0xFF};
    bad_boundary[5] = std::byte{0xFF};
    bad_boundary[6] = std::byte{0xFF};
    bad_boundary[7] = std::byte{0x7F};
    const auto boundary_result = decode_wav(bad_boundary);
    REQUIRE_FALSE(boundary_result);
    REQUIRE(boundary_result.error().code == vmsound::core::ErrorCode::Parse);

    const std::vector<std::byte> misaligned_data{
        std::byte{0x00}, std::byte{0x00}, std::byte{0x01}
    };
    const auto misaligned = decode_wav(make_wav(1U, 1U, 48000U, 16U, misaligned_data));
    REQUIRE_FALSE(misaligned);
    REQUIRE(misaligned.error().code == vmsound::core::ErrorCode::Parse);

    const auto unsupported = decode_wav(make_wav(6U, 1U, 48000U, 16U, one_sample));
    REQUIRE_FALSE(unsupported);
    REQUIRE(unsupported.error().code == vmsound::core::ErrorCode::Validation);

    const auto bad_alignment = decode_wav(make_wav(1U, 2U, 48000U, 16U, one_sample, false, false, 0U, 2U));
    REQUIRE_FALSE(bad_alignment);
    REQUIRE(bad_alignment.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("WASAPI regression — WAV decoder enforces file and decoded-memory limits") {
    using namespace vmsound::audio;

    std::vector<std::byte> samples;
    append_u16(samples, 0x0000U);
    append_u16(samples, 0x7FFFU);
    const auto file = make_wav(1U, 1U, 48000U, 16U, samples);

    WavDecodeOptions input_limit;
    input_limit.max_file_bytes = file.size() - 1U;
    const auto input_result = decode_wav(file, input_limit);
    REQUIRE_FALSE(input_result);
    REQUIRE(input_result.error().code == vmsound::core::ErrorCode::Validation);

    WavDecodeOptions output_limit;
    output_limit.max_decoded_bytes = sizeof(float);
    const auto output_result = decode_wav(file, output_limit);
    REQUIRE_FALSE(output_result);
    REQUIRE(output_result.error().code == vmsound::core::ErrorCode::Validation);
}

#ifndef _WIN32
TEST_CASE("WASAPI regression — WAV file loader rejects FIFOs without blocking") {
    using namespace vmsound::audio;

    ScopedTemporaryFile temporary;
    temporary.path = create_secure_temporary_file();
    REQUIRE(std::filesystem::remove(temporary.path));
    REQUIRE(::mkfifo(temporary.path.c_str(), S_IRUSR | S_IWUSR) == 0);

    // Run the potentially blocking operation in a child process. If a future
    // regression removes O_NONBLOCK, SIGALRM bounds the failure instead of
    // hanging the complete CTest process indefinitely.
    const pid_t child = ::fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        (void)::alarm(3U);
        const auto decoded = decode_wav_file(temporary.path);
        const bool rejected_fifo = !decoded &&
            decoded.error().code == vmsound::core::ErrorCode::Validation;
        ::_exit(rejected_fifo ? 0 : 1);
    }

    int child_status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(child, &child_status, 0);
    } while (waited < 0 && errno == EINTR);

    REQUIRE(waited == child);
    REQUIRE(WIFEXITED(child_status));
    REQUIRE(WEXITSTATUS(child_status) == 0);
}
#endif

TEST_CASE("WASAPI regression — WAV file loader reads a file outside the audio callback path") {
    using namespace vmsound::audio;

    std::vector<std::byte> samples;
    append_u16(samples, 0x8000U);
    append_u16(samples, 0x7FFFU);
    const auto file_bytes = make_wav(1U, 1U, 48000U, 16U, samples);

    ScopedTemporaryFile temporary;
    temporary.path = create_secure_temporary_file();
    {
        std::ofstream stream(temporary.path, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.good());
        stream.write(
            reinterpret_cast<const char*>(file_bytes.data()),
            static_cast<std::streamsize>(file_bytes.size()));
        REQUIRE(stream.good());
    }

    const auto decoded = decode_wav_file(temporary.path);
    REQUIRE(decoded);
    REQUIRE(decoded.value().frame_count == 2U);
    REQUIRE(decoded.value().interleaved_samples[0] == -1.0F);
    REQUIRE(decoded.value().interleaved_samples[1] > 0.999F);

    const auto missing = decode_wav_file(temporary.path.string() + ".missing");
    REQUIRE_FALSE(missing);
    REQUIRE(missing.error().code == vmsound::core::ErrorCode::Io);

    WavDecodeOptions file_limit;
    file_limit.max_file_bytes = file_bytes.size() - 1U;
    const auto oversized_file = decode_wav_file(temporary.path, file_limit);
    REQUIRE_FALSE(oversized_file);
    REQUIRE(oversized_file.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("WASAPI regression — WAV file loader rejects paths containing embedded NUL characters") {
    using namespace vmsound::audio;

    std::filesystem::path::string_type native_path;
    native_path.push_back(static_cast<std::filesystem::path::value_type>('v'));
    native_path.push_back(static_cast<std::filesystem::path::value_type>('m'));
    native_path.push_back(static_cast<std::filesystem::path::value_type>('s'));
    native_path.push_back(std::filesystem::path::value_type{});
    native_path.push_back(static_cast<std::filesystem::path::value_type>('x'));

    const std::filesystem::path embedded_nul_path(native_path);
    const auto decoded = decode_wav_file(embedded_nul_path);

    REQUIRE_FALSE(decoded);
    REQUIRE(decoded.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE(decoded.error().message ==
        "WAV path must not contain embedded NUL characters.");
}

TEST_CASE("WASAPI regression — AudioApplication composes the audio runtime and supports lifecycle restart") {
    using vmsound::app::AudioApplication;
    using namespace vmsound::audio;

    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_view = backend.get();
    backend_view->override_negotiated_config = true;
    backend_view->negotiated_config_value = AudioDeviceConfig{44100.0, 1024U, 0U, 2U};
    auto result = AudioApplication::create(
        std::move(backend),
        std::make_unique<DoublingProcessor>(),
        AudioDeviceConfig{48000.0, 256U, 0U, 2U});

    REQUIRE(result);
    auto application = std::move(result).value();
    REQUIRE(application->state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(application->audio_state() == AudioEngineState::Stopped);

    REQUIRE(application->start());
    REQUIRE(application->state() == vmsound::core::ApplicationState::Running);
    REQUIRE(application->audio_state() == AudioEngineState::Running);
    REQUIRE_FALSE(application->audio_device_change_pending());
    REQUIRE(backend_view->initialized);
    REQUIRE(application->audio_config().sample_rate == 44100.0);
    REQUIRE(application->audio_config().block_size == 1024U);
    REQUIRE_FALSE(application->start());

    REQUIRE(application->stop());
    REQUIRE(application->state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(application->audio_state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend_view->initialized);
    REQUIRE(backend_view->shutdown_count == 1);

    REQUIRE(application->start());
    REQUIRE(application->audio_state() == AudioEngineState::Running);
    REQUIRE(application->audio_failure_kind() == AudioBackendFailureKind::None);

    // A topology change is a separate condition from stream failure: it is
    // surfaced to the controller without prematurely changing engine state.
    backend_view->device_change_pending = true;
    REQUIRE(application->audio_device_change_pending());
    REQUIRE(application->audio_state() == AudioEngineState::Running);
    backend_view->device_change_pending = false;

    // The application facade must expose the asynchronous backend diagnostic.
    backend_view->runtime_failure = AudioBackendFailureKind::DeviceInvalidated;
    backend_view->runtime_failed = true;
    REQUIRE(application->audio_state() == AudioEngineState::Failed);
    REQUIRE(application->audio_failure_kind() == AudioBackendFailureKind::DeviceInvalidated);

    // Stopping quiesces the backend but retains the last failure for diagnostics.
    const auto failed_stop = application->stop();
    REQUIRE_FALSE(failed_stop);
    REQUIRE(failed_stop.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(failed_stop.error().message == "simulated asynchronous backend failure");
    REQUIRE(application->state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(application->audio_state() == AudioEngineState::Stopped);
    REQUIRE(application->audio_failure_kind() == AudioBackendFailureKind::DeviceInvalidated);
    REQUIRE(backend_view->shutdown_count == 2);

    // A successful restart resets the backend's previous failure state.
    REQUIRE(application->start());
    REQUIRE(application->audio_state() == AudioEngineState::Running);
    REQUIRE(application->audio_failure_kind() == AudioBackendFailureKind::None);
    REQUIRE_FALSE(application->audio_device_change_pending());
    REQUIRE(application->stop());
    REQUIRE(backend_view->shutdown_count == 3);
}

TEST_CASE("WASAPI regression — AudioApplication recovers after backend startup failure") {
    using vmsound::app::AudioApplication;
    using namespace vmsound::audio;

    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_view = backend.get();
    backend_view->throw_on_initialize = true;

    auto result = AudioApplication::create(
        std::move(backend),
        std::make_unique<DoublingProcessor>(),
        AudioDeviceConfig{48000.0, 256U, 0U, 2U});
    REQUIRE(result);
    auto application = std::move(result).value();

    const auto failed_start = application->start();
    REQUIRE_FALSE(failed_start);
    REQUIRE(application->state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(application->audio_state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend_view->initialized);
    REQUIRE(backend_view->shutdown_count == 1);

    backend_view->throw_on_initialize = false;
    REQUIRE(application->start());
    REQUIRE(application->audio_state() == AudioEngineState::Running);
    REQUIRE(application->stop());
    REQUIRE(backend_view->shutdown_count == 2);
}

TEST_CASE("WASAPI regression — AudioApplication validates its composition dependencies and configuration") {
    using vmsound::app::AudioApplication;
    using namespace vmsound::audio;

    const auto missing_backend = AudioApplication::create(
        nullptr,
        std::make_unique<DoublingProcessor>(),
        AudioDeviceConfig{});
    REQUIRE_FALSE(missing_backend);
    REQUIRE(missing_backend.error().code == vmsound::core::ErrorCode::InvalidArgument);

    auto missing_processor_backend = std::make_unique<FakeAudioBackend>();
    const auto missing_processor = AudioApplication::create(
        std::move(missing_processor_backend),
        nullptr,
        AudioDeviceConfig{});
    REQUIRE_FALSE(missing_processor);
    REQUIRE(missing_processor.error().code == vmsound::core::ErrorCode::InvalidArgument);

    const auto invalid_config = AudioApplication::create(
        std::make_unique<FakeAudioBackend>(),
        std::make_unique<DoublingProcessor>(),
        AudioDeviceConfig{0.0, 256U, 0U, 2U});
    REQUIRE_FALSE(invalid_config);
    REQUIRE(invalid_config.error().code == vmsound::core::ErrorCode::InvalidArgument);
}

TEST_CASE("WASAPI regression — AudioApplication default composition is platform-selected without opening hardware") {
    auto result = vmsound::app::AudioApplication::create_default(
        std::make_unique<DoublingProcessor>(),
        vmsound::audio::AudioDeviceConfig{48000.0, 256U, 0U, 2U});
#ifdef _WIN32
    REQUIRE(result);
    REQUIRE(result.value() != nullptr);
    REQUIRE(result.value()->state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(result.value()->audio_state() == vmsound::audio::AudioEngineState::Stopped);
#else
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
#endif
}

TEST_CASE("WASAPI regression — Default platform audio backend factory constructs without opening a device") {
    const auto result = vmsound::platform::create_default_audio_backend();
#ifdef _WIN32
    REQUIRE(result);
    REQUIRE(result.value() != nullptr);
    REQUIRE(dynamic_cast<vmsound::audio::WasapiRenderBackend*>(result.value().get()) != nullptr);
#else
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
#endif
}

TEST_CASE("WASAPI regression — WASAPI endpoint notifications are filtered to the active stream") {
    using namespace vmsound::audio::detail;

    SECTION("default render role changes affect only streams following the default endpoint") {
        REQUIRE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::DefaultRenderConsoleChanged, true, false));
        REQUIRE_FALSE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::DefaultRenderConsoleChanged, false, false));
    }

    SECTION("default capture role changes affect only streams following the default endpoint") {
        REQUIRE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::DefaultCaptureConsoleChanged, true, false));
        REQUIRE_FALSE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::DefaultCaptureConsoleChanged, false, false));
    }

    SECTION("endpoint removal and unavailable state affect only the active endpoint") {
        REQUIRE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::ActiveEndpointRemoved, false, true));
        REQUIRE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::ActiveEndpointUnavailable, true, true));
        REQUIRE_FALSE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::ActiveEndpointRemoved, true, false));
        REQUIRE_FALSE(wasapi_endpoint_notification_affects_stream(
            WasapiEndpointNotificationKind::ActiveEndpointUnavailable, false, false));
    }

    SECTION("endpoint IDs are exact, non-empty matches") {
        REQUIRE(wasapi_endpoint_id_matches(L"endpoint-A", L"endpoint-A"));
        REQUIRE_FALSE(wasapi_endpoint_id_matches(L"endpoint-A", L"endpoint-B"));
        REQUIRE_FALSE(wasapi_endpoint_id_matches(L"", L"endpoint-A"));
        REQUIRE_FALSE(wasapi_endpoint_id_matches(L"endpoint-A", L""));
    }
}

TEST_CASE("WASAPI regression — WASAPI completion waits recheck after a missed emergency notification") {
    using namespace vmsound::audio::detail;

    SECTION("initialization wait eventually observes the lock-free failure flag") {
        bool initialization_completed = false;
        bool worker_failed = false;
        int wait_calls = 0;

        wait_for_wasapi_completion(
            [&] {
                return wasapi_initialization_wait_completed(
                    initialization_completed, worker_failed);
            },
            [&] {
                ++wait_calls;
                // First wait models a notification lost before the waiter
                // actually sleeps. The next timed wait exposes the atomic flag.
                if (wait_calls == 2) worker_failed = true;
            });

        REQUIRE(worker_failed);
        REQUIRE(wait_calls == 2);
    }

    SECTION("start wait eventually observes the lock-free failure flag") {
        bool start_completed = false;
        bool diagnostic_available = false;
        bool worker_failed = false;
        int wait_calls = 0;

        wait_for_wasapi_completion(
            [&] {
                return wasapi_start_wait_completed(
                    start_completed, diagnostic_available, worker_failed);
            },
            [&] {
                ++wait_calls;
                if (wait_calls == 2) worker_failed = true;
            });

        REQUIRE(worker_failed);
        REQUIRE(wait_calls == 2);
    }

    SECTION("worker start-request wait observes stop after a missed notification") {
        bool start_requested = false;
        bool stop_requested = false;
        int wait_calls = 0;

        wait_for_wasapi_completion(
            [&] {
                return wasapi_start_request_wait_completed(start_requested, stop_requested);
            },
            [&] {
                ++wait_calls;
                // Model stop being published between predicate evaluation and
                // the condition-variable sleep; the next timed recheck sees it.
                if (wait_calls == 2) stop_requested = true;
            });

        REQUIRE(stop_requested);
        REQUIRE_FALSE(start_requested);
        REQUIRE(wait_calls == 2);
    }

    SECTION("worker start-request wait returns immediately for an existing start request") {
        int wait_calls = 0;
        wait_for_wasapi_completion(
            [] { return wasapi_start_request_wait_completed(true, false); },
            [&] { ++wait_calls; });
        REQUIRE(wait_calls == 0);
    }
}

TEST_CASE("WASAPI regression — WASAPI initialization wait observes emergency worker failure without a diagnostic") {
    using vmsound::audio::detail::wasapi_initialization_wait_completed;

    REQUIRE_FALSE(wasapi_initialization_wait_completed(false, false));
    REQUIRE(wasapi_initialization_wait_completed(true, false));

    // The worker's emergency publisher may fail to acquire the mutex that
    // protects initialization_completed. Its atomic runtime_failed signal
    // must still release initialize_backend() rather than hanging forever.
    REQUIRE(wasapi_initialization_wait_completed(false, true));
}

#ifdef _WIN32
TEST_CASE("WASAPI regression — WASAPI backend releases its worker after an invalid endpoint") {
    using namespace vmsound::audio;

    WasapiRenderBackend backend(L"VM-SOUND-NONEXISTENT-RENDER-ENDPOINT");
    AudioDeviceConfig config;
    config.sample_rate = 48000.0;
    config.input_channels = 0U;
    config.output_channels = 2U;

    const auto first_attempt = backend.initialize(config, nullptr, nullptr);
    REQUIRE_FALSE(first_attempt);
    REQUIRE(first_attempt.error().code == vmsound::core::ErrorCode::Backend);
    INFO("WASAPI initialization diagnostic: " << first_attempt.error().message);
    const auto first_failure_kind = backend.runtime_failure_kind();
    REQUIRE(first_failure_kind != AudioBackendFailureKind::None);
    backend.shutdown();
    REQUIRE(backend.runtime_failure_kind() == first_failure_kind);

    // The host may fail before endpoint resolution (for example, if its audio
    // service is unavailable). The pure HRESULT classifier is tested below;
    // this lifecycle regression focuses on joining and releasing the worker.
    // A second attempt must not be rejected as "already initialized".
    const auto second_attempt = backend.initialize(config, nullptr, nullptr);
    REQUIRE_FALSE(second_attempt);
    REQUIRE(second_attempt.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(backend.runtime_failure_kind() != AudioBackendFailureKind::None);
    backend.shutdown();
}
TEST_CASE("WASAPI regression — WASAPI wave format decoder validates endpoint descriptors without COM") {
    using namespace vmsound::audio;
    using vmsound::audio::detail::decode_wasapi_wave_format;

    SECTION("accepts supported PCM and Float32 layouts") {
        WAVEFORMATEX pcm16{};
        pcm16.wFormatTag = WAVE_FORMAT_PCM;
        pcm16.nChannels = 2U;
        pcm16.nSamplesPerSec = 48000U;
        pcm16.wBitsPerSample = 16U;
        pcm16.nBlockAlign = 4U;
        pcm16.nAvgBytesPerSec = 192000U;

        PcmSampleFormat decoded{};
        std::uint32_t channels = 0U;
        REQUIRE(decode_wasapi_wave_format(&pcm16, decoded, channels));
        REQUIRE(decoded.encoding == PcmEncoding::Signed16);
        REQUIRE(decoded.bytes_per_sample == 2U);
        REQUIRE(decoded.valid_bits == 16U);
        REQUIRE(channels == 2U);

        WAVEFORMATEXTENSIBLE float32{};
        float32.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        float32.Format.nChannels = 2U;
        float32.Format.nSamplesPerSec = 48000U;
        float32.Format.wBitsPerSample = 32U;
        float32.Format.nBlockAlign = 8U;
        float32.Format.nAvgBytesPerSec = 384000U;
        float32.Format.cbSize = static_cast<WORD>(
            sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
        float32.Samples.wValidBitsPerSample = 32U;
        float32.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

        REQUIRE(decode_wasapi_wave_format(&float32.Format, decoded, channels));
        REQUIRE(decoded.encoding == PcmEncoding::Float32);
        REQUIRE(decoded.bytes_per_sample == 4U);
        REQUIRE(decoded.valid_bits == 32U);

        WAVEFORMATEX pcm24{};
        pcm24.wFormatTag = WAVE_FORMAT_PCM;
        pcm24.nChannels = 2U;
        pcm24.nSamplesPerSec = 48000U;
        pcm24.wBitsPerSample = 24U;
        pcm24.nBlockAlign = 6U;
        pcm24.nAvgBytesPerSec = 288000U;
        REQUIRE(decode_wasapi_wave_format(&pcm24, decoded, channels));
        REQUIRE(decoded.encoding == PcmEncoding::Signed24);
        REQUIRE(decoded.bytes_per_sample == 3U);
        REQUIRE(decoded.valid_bits == 24U);

        WAVEFORMATEX pcm32{};
        pcm32.wFormatTag = WAVE_FORMAT_PCM;
        pcm32.nChannels = 2U;
        pcm32.nSamplesPerSec = 48000U;
        pcm32.wBitsPerSample = 32U;
        pcm32.nBlockAlign = 8U;
        pcm32.nAvgBytesPerSec = 384000U;
        REQUIRE(decode_wasapi_wave_format(&pcm32, decoded, channels));
        REQUIRE(decoded.encoding == PcmEncoding::Signed32);
        REQUIRE(decoded.bytes_per_sample == 4U);
        REQUIRE(decoded.valid_bits == 32U);
    }

    SECTION("preserves valid precision in extensible PCM containers") {
        WAVEFORMATEXTENSIBLE pcm{};
        pcm.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        pcm.Format.nChannels = 2U;
        pcm.Format.nSamplesPerSec = 48000U;
        pcm.Format.wBitsPerSample = 32U;
        pcm.Format.nBlockAlign = 8U;
        pcm.Format.nAvgBytesPerSec = 384000U;
        pcm.Format.cbSize = static_cast<WORD>(
            sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
        pcm.Samples.wValidBitsPerSample = 24U;
        pcm.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;

        PcmSampleFormat decoded{};
        std::uint32_t channels = 0U;
        REQUIRE(decode_wasapi_wave_format(&pcm.Format, decoded, channels));
        REQUIRE(decoded.encoding == PcmEncoding::Signed32);
        REQUIRE(decoded.bytes_per_sample == 4U);
        REQUIRE(decoded.valid_bits == 24U);

        pcm.Format.wBitsPerSample = 24U;
        pcm.Format.nBlockAlign = 6U;
        pcm.Format.nAvgBytesPerSec = 288000U;
        pcm.Samples.wValidBitsPerSample = 20U;
        REQUIRE(decode_wasapi_wave_format(&pcm.Format, decoded, channels));
        REQUIRE(decoded.encoding == PcmEncoding::Signed24);
        REQUIRE(decoded.bytes_per_sample == 3U);
        REQUIRE(decoded.valid_bits == 20U);
    }

    SECTION("rejects malformed, unsupported and inconsistent descriptors") {
        PcmSampleFormat decoded{};
        std::uint32_t channels = 0U;
        REQUIRE_FALSE(decode_wasapi_wave_format(nullptr, decoded, channels));

        WAVEFORMATEX invalid{};
        invalid.wFormatTag = WAVE_FORMAT_PCM;
        invalid.nChannels = 2U;
        invalid.nSamplesPerSec = 48000U;
        invalid.wBitsPerSample = 16U;
        invalid.nBlockAlign = 3U;
        invalid.nAvgBytesPerSec = 144000U;
        REQUIRE_FALSE(decode_wasapi_wave_format(&invalid, decoded, channels));

        invalid.nBlockAlign = 4U;
        invalid.nAvgBytesPerSec = 192000U;
        invalid.nChannels = 0U;
        REQUIRE_FALSE(decode_wasapi_wave_format(&invalid, decoded, channels));
        invalid.nChannels = 2U;
        invalid.nSamplesPerSec = 0U;
        REQUIRE_FALSE(decode_wasapi_wave_format(&invalid, decoded, channels));

        WAVEFORMATEXTENSIBLE malformed{};
        malformed.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        malformed.Format.nChannels = 2U;
        malformed.Format.nSamplesPerSec = 48000U;
        malformed.Format.wBitsPerSample = 24U;
        malformed.Format.nBlockAlign = 6U;
        malformed.Format.nAvgBytesPerSec = 288000U;
        malformed.Format.cbSize = 0U;
        malformed.Samples.wValidBitsPerSample = 20U;
        malformed.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
        REQUIRE_FALSE(decode_wasapi_wave_format(&malformed.Format, decoded, channels));

        malformed.Format.cbSize = static_cast<WORD>(
            sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
        malformed.Samples.wValidBitsPerSample = 0U;
        REQUIRE_FALSE(decode_wasapi_wave_format(&malformed.Format, decoded, channels));
        malformed.Samples.wValidBitsPerSample = 25U;
        REQUIRE_FALSE(decode_wasapi_wave_format(&malformed.Format, decoded, channels));
        malformed.Samples.wValidBitsPerSample = 20U;
        malformed.Format.nBlockAlign = 6U;
        malformed.Format.nAvgBytesPerSec = 287999U;
        REQUIRE_FALSE(decode_wasapi_wave_format(&malformed.Format, decoded, channels));
        malformed.Format.nAvgBytesPerSec = 288000U;
        malformed.Format.nBlockAlign = 5U;
        REQUIRE_FALSE(decode_wasapi_wave_format(&malformed.Format, decoded, channels));
    }
}

TEST_CASE("WASAPI regression — WASAPI startup wait observes worker failure even without a diagnostic") {
    using vmsound::audio::detail::wasapi_start_wait_completed;

    REQUIRE_FALSE(wasapi_start_wait_completed(false, false, false));

    // Emergency publication intentionally avoids allocating a diagnostic.
    // Its atomic runtime_failed signal must still release start_backend().
    REQUIRE(wasapi_start_wait_completed(false, false, true));

    // The ordinary completion and diagnostic paths remain valid as well.
    REQUIRE(wasapi_start_wait_completed(true, false, false));
    REQUIRE(wasapi_start_wait_completed(false, true, false));
}

TEST_CASE("WASAPI regression — WASAPI HRESULT failure classification preserves distinct failure categories") {
    using vmsound::audio::AudioBackendFailureKind;
    using vmsound::audio::detail::classify_wasapi_failure;

    REQUIRE(classify_wasapi_failure(AUDCLNT_E_DEVICE_INVALIDATED) ==
        AudioBackendFailureKind::DeviceInvalidated);
    REQUIRE(classify_wasapi_failure(AUDCLNT_E_RESOURCES_INVALIDATED) ==
        AudioBackendFailureKind::ResourcesInvalidated);
    REQUIRE(classify_wasapi_failure(AUDCLNT_E_SERVICE_NOT_RUNNING) ==
        AudioBackendFailureKind::ServiceNotRunning);
    REQUIRE(classify_wasapi_failure(HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) == AudioBackendFailureKind::DeviceUnavailable);
    REQUIRE(classify_wasapi_failure(E_FAIL) == AudioBackendFailureKind::Other);
}
#endif

TEST_CASE("WASAPI regression — Audio runtime service participates in Application lifecycle and supports restart") {
    using namespace vmsound::audio;

    auto backend = std::make_unique<FakeAudioBackend>();
    auto* backend_view = backend.get();
    auto processor = std::make_unique<DoublingProcessor>();
    auto service = std::make_shared<AudioRuntimeService>(
        std::move(backend),
        std::move(processor),
        AudioDeviceConfig{48000.0, 256U, 0U, 2U}
    );

    vmsound::core::Application application;
    REQUIRE(application.add_service(service));
    REQUIRE(application.start());
    REQUIRE(service->state() == AudioEngineState::Running);
    REQUIRE(backend_view->initialized);
    REQUIRE_FALSE(service->start());

    REQUIRE(application.stop());
    REQUIRE(service->state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend_view->initialized);
    REQUIRE(backend_view->shutdown_count == 1);

    REQUIRE(application.start());
    REQUIRE(service->state() == AudioEngineState::Running);

    // A runtime worker failure must be visible through the service and recover
    // through the ordinary application stop/start lifecycle.
    backend_view->runtime_failure = AudioBackendFailureKind::DeviceInvalidated;
    backend_view->runtime_failed = true;
    REQUIRE(service->state() == AudioEngineState::Failed);
    REQUIRE(service->failure_kind() == AudioBackendFailureKind::DeviceInvalidated);
    const auto failed_stop = application.stop();
    REQUIRE_FALSE(failed_stop);
    REQUIRE(failed_stop.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(failed_stop.error().message == "simulated asynchronous backend failure");
    REQUIRE(application.state() == vmsound::core::ApplicationState::Stopped);
    REQUIRE(service->state() == AudioEngineState::Stopped);
    REQUIRE(service->failure_kind() == AudioBackendFailureKind::DeviceInvalidated);
    REQUIRE(backend_view->shutdown_count == 2);

    REQUIRE(application.start());
    REQUIRE(service->state() == AudioEngineState::Running);
    REQUIRE(service->failure_kind() == AudioBackendFailureKind::None);
    REQUIRE(application.stop());
    REQUIRE(backend_view->shutdown_count == 3);
}

TEST_CASE("WASAPI regression — Audio runtime service rejects missing dependencies and invalid configuration") {
    using namespace vmsound::audio;

    AudioRuntimeService missing_backend(
        nullptr,
        std::make_unique<DoublingProcessor>(),
        AudioDeviceConfig{}
    );
    const auto missing_result = missing_backend.start();
    REQUIRE_FALSE(missing_result);
    REQUIRE(missing_result.error().code == vmsound::core::ErrorCode::InvalidArgument);

    AudioRuntimeService invalid_config(
        std::make_unique<FakeAudioBackend>(),
        std::make_unique<DoublingProcessor>(),
        AudioDeviceConfig{0.0, 256U, 0U, 2U}
    );
    const auto config_result = invalid_config.start();
    REQUIRE_FALSE(config_result);
    REQUIRE(config_result.error().code == vmsound::core::ErrorCode::InvalidArgument);
    REQUIRE(invalid_config.state() == AudioEngineState::Stopped);
}

TEST_CASE("WASAPI regression — Audio engine exposes asynchronous backend failure and remains stoppable") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);
    const AudioDeviceConfig config{48000.0, 256U, 0U, 2U};

    REQUIRE(engine.start(config));
    REQUIRE(engine.state() == AudioEngineState::Running);
    REQUIRE(engine.failure_kind() == AudioBackendFailureKind::None);

    // Simulate a WASAPI worker failure after start() has already returned.
    backend.runtime_failure = AudioBackendFailureKind::DeviceInvalidated;
    backend.runtime_failed = true;
    REQUIRE(engine.state() == AudioEngineState::Failed);
    REQUIRE(engine.failure_kind() == AudioBackendFailureKind::DeviceInvalidated);

    // stop() must still join/shut down the backend and return its diagnostic.
    const auto failed_stop = engine.stop();
    REQUIRE_FALSE(failed_stop);
    REQUIRE(failed_stop.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(failed_stop.error().message == "simulated asynchronous backend failure");
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE(backend.shutdown_count == 1);
}

TEST_CASE("WASAPI regression — Audio engine can reinitialize after an asynchronous backend failure") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);
    const AudioDeviceConfig config{48000.0, 256U, 0U, 2U};

    REQUIRE(engine.start(config));
    REQUIRE(engine.state() == AudioEngineState::Running);

    // An asynchronous worker failure changes the externally visible state,
    // but stop() must still use the internal Running lifecycle to join it.
    backend.runtime_failure = AudioBackendFailureKind::DeviceInvalidated;
    backend.runtime_failed = true;
    REQUIRE(engine.state() == AudioEngineState::Failed);

    const auto failed_stop = engine.stop();
    REQUIRE_FALSE(failed_stop);
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE_FALSE(backend.running);
    REQUIRE(backend.shutdown_count == 1);

    // initialize() must reset the old backend failure and the engine must
    // accept a fresh start after the previous worker has been shut down.
    REQUIRE(engine.start(config));
    REQUIRE(engine.state() == AudioEngineState::Running);
    REQUIRE(engine.failure_kind() == AudioBackendFailureKind::None);
    REQUIRE(backend.initialized);
    REQUIRE(backend.running);
    REQUIRE(backend.start_calls == 2);

    REQUIRE(engine.stop());
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE(backend.shutdown_count == 2);
}

TEST_CASE("WASAPI regression — Audio engine contains backend exceptions and restores a retryable state") {
    using namespace vmsound::audio;

    FakeAudioBackend backend;
    DoublingProcessor processor;
    AudioEngine engine(backend, processor);
    AudioDeviceConfig config{48000.0, 256U, 0U, 2U};

    backend.throw_on_initialize = true;
    const auto initialize_result = engine.start(config);
    REQUIRE_FALSE(initialize_result);
    REQUIRE(initialize_result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE_FALSE(backend.running);
    REQUIRE(backend.shutdown_count == 1);

    backend.throw_on_initialize = false;
    backend.throw_on_start = true;
    const auto start_result = engine.start(config);
    REQUIRE_FALSE(start_result);
    REQUIRE(start_result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE_FALSE(backend.running);
    REQUIRE(backend.shutdown_count == 2);

    backend.throw_on_start = false;
    REQUIRE(engine.start(config));
    REQUIRE(engine.state() == AudioEngineState::Running);

    backend.throw_on_stop = true;
    const auto stop_result = engine.stop();
    REQUIRE_FALSE(stop_result);
    REQUIRE(stop_result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(engine.state() == AudioEngineState::Stopped);
    REQUIRE_FALSE(backend.initialized);
    REQUIRE_FALSE(backend.running);
    REQUIRE(backend.shutdown_count == 3);

    backend.throw_on_stop = false;
    REQUIRE(engine.start(config));
    REQUIRE(engine.stop());
    REQUIRE(backend.shutdown_count == 4);
}

TEST_CASE("WASAPI regression — WASAPI render buffer release policy handles every acquisition outcome") {
    using vmsound::audio::detail::WasapiBufferReleaseMode;
    using vmsound::audio::detail::release_wasapi_buffer;

    int release_calls = 0;
    WasapiBufferReleaseMode observed_mode = WasapiBufferReleaseMode::RenderedData;
    const auto release = [&](WasapiBufferReleaseMode mode) {
        ++release_calls;
        observed_mode = mode;
        return true;
    };

    SECTION("failed GetBuffer acquisition never calls ReleaseBuffer") {
        REQUIRE_FALSE(release_wasapi_buffer(false, false, release));
        REQUIRE(release_calls == 0);
    }

    SECTION("successfully rendered data is released without the silent flag") {
        REQUIRE(release_wasapi_buffer(true, true, release));
        REQUIRE(release_calls == 1);
        REQUIRE(observed_mode == WasapiBufferReleaseMode::RenderedData);
    }

    SECTION("a null data pointer after successful acquisition is released silently") {
        // The caller passes acquired=true because GetBuffer succeeded, even
        // though it returned an invalid data pointer.
        REQUIRE(release_wasapi_buffer(true, false, release));
        REQUIRE(release_calls == 1);
        REQUIRE(observed_mode == WasapiBufferReleaseMode::Silent);
    }

    SECTION("conversion failure releases the acquired buffer silently") {
        REQUIRE(release_wasapi_buffer(true, false, release));
        REQUIRE(release_calls == 1);
        REQUIRE(observed_mode == WasapiBufferReleaseMode::Silent);
    }

    SECTION("a ReleaseBuffer failure is propagated to the caller") {
        int failed_release_calls = 0;
        WasapiBufferReleaseMode failed_release_mode = WasapiBufferReleaseMode::Silent;
        const bool released = release_wasapi_buffer(
            true,
            true,
            [&](WasapiBufferReleaseMode mode) {
                ++failed_release_calls;
                failed_release_mode = mode;
                return false;
            });
        REQUIRE_FALSE(released);
        REQUIRE(failed_release_calls == 1);
        REQUIRE(failed_release_mode == WasapiBufferReleaseMode::RenderedData);
    }
}


TEST_CASE("WASAPI regression — WASAPI startup records the running client before publishing the result") {
    using vmsound::audio::detail::record_wasapi_start_result;

    SECTION("successful Start marks the client before notifying the control thread") {
        bool client_started = false;
        bool publication_observed_started = false;
        const bool started = record_wasapi_start_result(
            true,
            client_started,
            [&] { publication_observed_started = client_started; });

        REQUIRE(started);
        REQUIRE(client_started);
        REQUIRE(publication_observed_started);
    }

    SECTION("a publication exception does not erase the obligation to Stop the client") {
        bool client_started = false;
        bool publication_threw = false;
        try {
            (void)record_wasapi_start_result(
                true,
                client_started,
                [] { throw std::runtime_error("simulated publication failure"); });
        } catch (const std::runtime_error&) {
            publication_threw = true;
        }

        REQUIRE(publication_threw);
        REQUIRE(client_started);

        // Worker cleanup uses this state to decide whether IAudioClient::Stop
        // must be called, even when result publication throws.
        int stop_calls = 0;
        if (client_started) ++stop_calls;
        REQUIRE(stop_calls == 1);
    }

    SECTION("failed Start leaves the client unstarted but still publishes the result") {
        bool client_started = false;
        bool publication_called = false;
        const bool started = record_wasapi_start_result(
            false,
            client_started,
            [&] { publication_called = true; });

        REQUIRE_FALSE(started);
        REQUIRE_FALSE(client_started);
        REQUIRE(publication_called);
        int stop_calls = 0;
        if (client_started) ++stop_calls;
        REQUIRE(stop_calls == 0);
    }
}


TEST_CASE("WASAPI regression — WASAPI failure retention never overwrites the first published failure") {
    using vmsound::audio::AudioBackendFailureKind;
    using vmsound::audio::detail::record_wasapi_failure_once;

    SECTION("an emergency failure without a diagnostic still owns the first-failure slot") {
        bool runtime_failed = true;
        std::string runtime_error;
        auto failure_kind = AudioBackendFailureKind::Other;

        const bool cleanup_failure_recorded = record_wasapi_failure_once(
            runtime_failed,
            [&] {
                runtime_error = "IAudioClient::Stop failed";
                failure_kind = AudioBackendFailureKind::DeviceInvalidated;
            });

        REQUIRE_FALSE(cleanup_failure_recorded);
        REQUIRE(runtime_error.empty());
        REQUIRE(failure_kind == AudioBackendFailureKind::Other);
    }

    SECTION("a later worker exception cannot replace an emergency typed category") {
        bool runtime_failed = true;
        std::string runtime_error;
        auto failure_kind = AudioBackendFailureKind::DeviceInvalidated;

        const bool exception_recorded = record_wasapi_failure_once(
            runtime_failed,
            [&] {
                runtime_error = "WASAPI worker exception";
                failure_kind = AudioBackendFailureKind::Other;
            });

        REQUIRE_FALSE(exception_recorded);
        REQUIRE(runtime_error.empty());
        REQUIRE(failure_kind == AudioBackendFailureKind::DeviceInvalidated);
    }

    SECTION("a later cleanup HRESULT cannot replace an earlier diagnostic or category") {
        bool runtime_failed = false;
        std::string runtime_error;
        auto failure_kind = AudioBackendFailureKind::None;

        const bool first_failure_recorded = record_wasapi_failure_once(
            runtime_failed,
            [&] {
                runtime_error = "IAudioClient::GetCurrentPadding failed";
                failure_kind = AudioBackendFailureKind::ResourcesInvalidated;
            });
        runtime_failed = true;

        const bool cleanup_failure_recorded = record_wasapi_failure_once(
            runtime_failed,
            [&] {
                runtime_error = "IAudioClient::Stop failed";
                failure_kind = AudioBackendFailureKind::ServiceNotRunning;
            });

        REQUIRE(first_failure_recorded);
        REQUIRE_FALSE(cleanup_failure_recorded);
        REQUIRE(runtime_error == "IAudioClient::GetCurrentPadding failed");
        REQUIRE(failure_kind == AudioBackendFailureKind::ResourcesInvalidated);
    }

    SECTION("a cleanup failure cannot replace a typed initialization failure") {
        std::atomic<AudioBackendFailureKind> failure_kind{AudioBackendFailureKind::None};

        REQUIRE(vmsound::audio::detail::publish_wasapi_failure_kind_once(
            failure_kind, AudioBackendFailureKind::DeviceInvalidated));
        REQUIRE_FALSE(vmsound::audio::detail::publish_wasapi_failure_kind_once(
            failure_kind, AudioBackendFailureKind::Other));
        REQUIRE(failure_kind.load(std::memory_order_acquire) ==
            AudioBackendFailureKind::DeviceInvalidated);
    }
}


TEST_CASE("WASAPI regression — WASAPI render worker exits when either stop signal is observed") {
    using vmsound::audio::detail::wasapi_should_stop_render_worker;

    REQUIRE_FALSE(wasapi_should_stop_render_worker(false, false));
    REQUIRE(wasapi_should_stop_render_worker(true, false));
    REQUIRE(wasapi_should_stop_render_worker(false, true));
    REQUIRE(wasapi_should_stop_render_worker(true, true));
}


TEST_CASE("WASAPI regression — WASAPI wait result classification separates all worker outcomes") {
    using vmsound::audio::detail::WasapiWaitOutcome;
    using vmsound::audio::detail::classify_wasapi_wait_result;

    constexpr std::uint32_t stop_object = 0U;
    constexpr std::uint32_t render_object = 1U;
    constexpr std::uint32_t timeout_result = 258U;
    constexpr std::uint32_t failed_result = 0xFFFFFFFFU;

    REQUIRE(classify_wasapi_wait_result(
        stop_object, stop_object, render_object, timeout_result, failed_result) ==
        WasapiWaitOutcome::StopSignaled);
    REQUIRE(classify_wasapi_wait_result(
        render_object, stop_object, render_object, timeout_result, failed_result) ==
        WasapiWaitOutcome::RenderSignaled);
    REQUIRE(classify_wasapi_wait_result(
        timeout_result, stop_object, render_object, timeout_result, failed_result) ==
        WasapiWaitOutcome::Timeout);
    REQUIRE(classify_wasapi_wait_result(
        failed_result, stop_object, render_object, timeout_result, failed_result) ==
        WasapiWaitOutcome::Failed);
    REQUIRE(classify_wasapi_wait_result(
        0x80U, stop_object, render_object, timeout_result, failed_result) ==
        WasapiWaitOutcome::Unexpected);
}


TEST_CASE("WASAPI regression — WASAPI cleanup wrapper contains failures in noexcept worker cleanup") {
    using vmsound::audio::detail::run_wasapi_cleanup_noexcept;

    SECTION("successful cleanup does not report a failure") {
        int cleanup_calls = 0;
        int failure_calls = 0;
        const bool succeeded = run_wasapi_cleanup_noexcept(
            [&] {
                ++cleanup_calls;
                return true;
            },
            [&] { ++failure_calls; });

        REQUIRE(succeeded);
        REQUIRE(cleanup_calls == 1);
        REQUIRE(failure_calls == 0);
    }

    SECTION("failed cleanup reports exactly once and returns failure") {
        int cleanup_calls = 0;
        int failure_calls = 0;
        const bool succeeded = run_wasapi_cleanup_noexcept(
            [&] {
                ++cleanup_calls;
                return false;
            },
            [&] { ++failure_calls; });

        REQUIRE_FALSE(succeeded);
        REQUIRE(cleanup_calls == 1);
        REQUIRE(failure_calls == 1);
    }

    SECTION("an exception from cleanup is contained and reported") {
        int cleanup_calls = 0;
        int failure_calls = 0;
        const bool succeeded = run_wasapi_cleanup_noexcept(
            [&]() -> bool {
                ++cleanup_calls;
                throw std::runtime_error("simulated cleanup exception");
            },
            [&] { ++failure_calls; });

        REQUIRE_FALSE(succeeded);
        REQUIRE(cleanup_calls == 1);
        REQUIRE(failure_calls == 1);
    }

    SECTION("an exception from diagnostic reporting cannot escape cleanup") {
        int failure_calls = 0;
        const bool succeeded = run_wasapi_cleanup_noexcept(
            [] { return false; },
            [&] {
                ++failure_calls;
                throw std::runtime_error("simulated diagnostic allocation failure");
            });

        REQUIRE_FALSE(succeeded);
        REQUIRE(failure_calls == 1);
    }
}



TEST_CASE("WASAPI regression — capture PCM conversion deinterleaves Float32, PCM16 and PCM24") {
    using namespace vmsound::audio;

    SECTION("Float32 preserves stereo channel order and sanitizes non-finite values") {
        const std::array<float, 6U> interleaved{
            0.25F, -0.5F, 0.75F, -1.25F,
            std::numeric_limits<float>::quiet_NaN(), 1.0F
        };
        const auto* bytes = reinterpret_cast<const std::byte*>(interleaved.data());
        std::array<float, 3U> left{};
        std::array<float, 3U> right{};
        float* outputs[]{left.data(), right.data()};

        REQUIRE(convert_interleaved_to_planar_float(
            bytes, 2U, 3U, {PcmEncoding::Float32, 4U, 32U},
            outputs, left.size()));
        REQUIRE(left[0] == 0.25F);
        REQUIRE(left[1] == 0.75F);
        REQUIRE(left[2] == 0.0F);
        REQUIRE(right[0] == -0.5F);
        REQUIRE(right[1] == -1.25F);
        REQUIRE(right[2] == 1.0F);
    }

    SECTION("PCM16 decodes signed extrema to normalized float") {
        const std::array<std::byte, 6U> interleaved{
            std::byte{0x00}, std::byte{0x80},
            std::byte{0xFF}, std::byte{0x7F},
            std::byte{0x00}, std::byte{0x00}
        };
        std::array<float, 3U> mono{};
        float* outputs[]{mono.data()};
        REQUIRE(convert_interleaved_to_planar_float(
            interleaved.data(), 1U, 3U,
            {PcmEncoding::Signed16, 2U, 16U}, outputs, mono.size()));
        REQUIRE(mono[0] == -1.0F);
        REQUIRE(std::abs(mono[1] - (32767.0F / 32768.0F)) < 1.0e-6F);
        REQUIRE(mono[2] == 0.0F);
    }

    SECTION("PCM24 handles sign extension and left-aligned valid bits") {
        const std::array<std::byte, 9U> interleaved{
            std::byte{0x00}, std::byte{0x00}, std::byte{0x80},
            std::byte{0xFF}, std::byte{0xFF}, std::byte{0x7F},
            std::byte{0x00}, std::byte{0x00}, std::byte{0x00}
        };
        std::array<float, 3U> mono{};
        float* outputs[]{mono.data()};
        REQUIRE(convert_interleaved_to_planar_float(
            interleaved.data(), 1U, 3U,
            {PcmEncoding::Signed24, 3U, 24U}, outputs, mono.size()));
        REQUIRE(mono[0] == -1.0F);
        REQUIRE(std::abs(mono[1] - (8388607.0F / 8388608.0F)) < 1.0e-6F);
        REQUIRE(mono[2] == 0.0F);
    }

    SECTION("PCM with fewer valid bits is left-shifted in the container") {
        const std::array<std::byte, 2U> left_aligned_12_bit{
            std::byte{0x00}, std::byte{0x80}
        };
        std::array<float, 1U> mono{};
        float* outputs[]{mono.data()};
        REQUIRE(convert_interleaved_to_planar_float(
            left_aligned_12_bit.data(), 1U, 1U,
            {PcmEncoding::Signed16, 2U, 12U}, outputs, mono.size()));
        REQUIRE(mono[0] == -1.0F);
    }

    SECTION("invalid format and undersized destination are rejected") {
        const std::array<std::byte, 8U> input{};
        std::array<float, 2U> mono{};
        float* outputs[]{mono.data()};
        REQUIRE_FALSE(convert_interleaved_to_planar_float(
            input.data(), 1U, 2U,
            {PcmEncoding::Signed16, 4U, 16U}, outputs, mono.size()));
        REQUIRE_FALSE(convert_interleaved_to_planar_float(
            input.data(), 1U, 2U,
            {PcmEncoding::Signed16, 2U, 16U}, outputs, 1U));
    }
}


TEST_CASE("WASAPI regression — platform audio factory accepts distinct render and capture endpoint IDs") {
    const auto result = vmsound::platform::create_default_audio_backend(
        L"VM-SOUND-TEST-RENDER-ENDPOINT",
        L"VM-SOUND-TEST-CAPTURE-ENDPOINT");
#ifdef _WIN32
    REQUIRE(result);
    REQUIRE(result.value() != nullptr);
    REQUIRE(dynamic_cast<vmsound::audio::WasapiRenderBackend*>(result.value().get()) != nullptr);
#else
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
#endif
}
