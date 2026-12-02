#include "audio/audio_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>

namespace {

class DoublingProcessor final : public vmsound::audio::IAudioProcessor {
public:
    void process(const vmsound::audio::AudioProcessContext& context) noexcept override {
        last_sample_rate = context.sample_rate;
        for (std::uint32_t channel = 0; channel < context.output_channel_count; ++channel) {
            auto* output = context.output_channels[channel];
            const auto* input = channel < context.input_channel_count
                ? context.input_channels[channel] : nullptr;
            for (std::uint32_t frame = 0; frame < context.frame_count; ++frame) {
                output[frame] = input != nullptr ? input[frame] * 2.0F : 0.0F;
            }
        }
        ++calls;
    }

    double last_sample_rate{0.0};
    std::uint32_t calls{0};
};

class FakeAudioBackend final : public vmsound::audio::IAudioDeviceBackend {
public:
    [[nodiscard]] vmsound::core::Result<void> initialize(
        const vmsound::audio::AudioDeviceConfig& config,
        vmsound::audio::AudioCallback callback,
        void* user_data
    ) override {
        received_config = config;
        callback_ = callback;
        user_data_ = user_data;
        initialized = true;
        return vmsound::core::Result<void>::success();
    }

    [[nodiscard]] vmsound::core::Result<void> start() override {
        running = true;
        return vmsound::core::Result<void>::success();
    }

    [[nodiscard]] vmsound::core::Result<void> stop() override {
        running = false;
        return vmsound::core::Result<void>::success();
    }

    void shutdown() noexcept override {
        initialized = false;
        running = false;
        ++shutdown_count;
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

private:
    vmsound::audio::AudioCallback callback_{nullptr};
    void* user_data_{nullptr};
};

} // namespace

TEST_CASE("Audio engine validates configuration and manages backend lifecycle") {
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

TEST_CASE("Audio callback forwards non-owning buffers to the processor") {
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
