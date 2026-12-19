#include "audio/audio_graph_processor.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace core = vmsound::core;

using namespace vmsound::audio;

namespace {

class ConstantProcessor final : public IAudioProcessor {
public:
    ConstantProcessor(float left, float right) noexcept
        : left_(left), right_(right) {}

    core::Result<void> prepare(const AudioDeviceConfig& config) override {
        ++prepare_calls;
        prepared_block_size = config.block_size;
        return core::Result<void>::success();
    }

    void process(const AudioProcessContext& context) noexcept override {
        ++process_calls;
        if (context.output_channels == nullptr ||
            context.output_channel_count < 2U) {
            return;
        }
        for (std::uint32_t frame = 0U; frame < context.frame_count; ++frame) {
            if (context.output_channels[0] != nullptr) {
                context.output_channels[0][frame] = left_;
            }
            if (context.output_channels[1] != nullptr) {
                context.output_channels[1][frame] = right_;
            }
        }
    }

    std::uint32_t prepare_calls{0U};
    std::uint32_t process_calls{0U};
    std::uint32_t prepared_block_size{0U};
    std::uint32_t release_calls{0U};

    void release() noexcept override { ++release_calls; }

private:
    float left_;
    float right_;
};

class InputMeterSilenceProcessor final : public IAudioProcessor {
public:
    void process(const AudioProcessContext& context) noexcept override {
        if (context.output_channels == nullptr) return;
        for (std::uint32_t channel = 0U;
             channel < context.output_channel_count;
             ++channel) {
            if (context.output_channels[channel] != nullptr) {
                std::fill_n(
                    context.output_channels[channel], context.frame_count, 0.0F);
            }
        }
    }
};

class InputDiscontinuityProbeProcessor final : public IAudioProcessor {
public:
    void process(const AudioProcessContext& context) noexcept override {
        last_discontinuity = context.input_discontinuity;
        if (context.output_channels == nullptr) return;
        for (std::uint32_t channel = 0U;
             channel < context.output_channel_count;
             ++channel) {
            if (context.output_channels[channel] != nullptr) {
                std::fill_n(context.output_channels[channel], context.frame_count, 0.0F);
            }
        }
    }

    bool last_discontinuity{false};
};

class FailingPrepareProcessor final : public IAudioProcessor {
public:
    core::Result<void> prepare(const AudioDeviceConfig&) override {
        return core::Result<void>::failure(
            core::ErrorCode::Backend, "Synthetic child preparation failure.");
    }

    void release() noexcept override { ++release_calls; }
    void process(const AudioProcessContext&) noexcept override {}

    std::uint32_t release_calls{0U};
};

class FirstBlockThenSilenceProcessor final : public IAudioProcessor {
public:
    void process(const AudioProcessContext& context) noexcept override {
        const float value = process_calls == 0U ? 1.0F : 0.0F;
        ++process_calls;
        if (context.output_channels == nullptr || context.output_channel_count < 2U) {
            return;
        }
        for (std::uint32_t frame = 0U; frame < context.frame_count; ++frame) {
            context.output_channels[0][frame] = value;
            context.output_channels[1][frame] = value;
        }
    }

    std::uint32_t process_calls{0U};
};

class PassthroughProcessor final : public IAudioProcessor {
public:
    void process(const AudioProcessContext& context) noexcept override {
        ++process_calls;
        if (context.input_channels == nullptr ||
            context.input_channel_count == 0U ||
            context.input_channels[0] == nullptr ||
            context.output_channels == nullptr) {
            return;
        }
        for (std::uint32_t frame = 0U; frame < context.frame_count; ++frame) {
            const float sample = context.input_channels[0][frame];
            context.output_channels[0][frame] = sample;
            context.output_channels[1][frame] = sample;
        }
    }

    std::uint32_t process_calls{0U};
};

[[nodiscard]] AudioDeviceConfig stereo_config(
    std::uint32_t block_size = 16U,
    std::uint32_t input_channels = 0U,
    std::uint32_t output_channels = 2U) {
    AudioDeviceConfig config{};
    config.block_size = block_size;
    config.input_channels = input_channels;
    config.output_channels = output_channels;
    return config;
}

} // namespace

TEST_CASE("Audio graph propagates capture discontinuity to every track processor") {
    AudioGraphProcessor graph;
    auto probe = std::make_unique<InputDiscontinuityProbeProcessor>();
    auto* probe_view = probe.get();
    REQUIRE(graph.add_track(std::move(probe)));
    REQUIRE(graph.prepare(stereo_config(16U, 2U, 2U)));

    std::array<float, 4U> input_left{0.1F, 0.2F, 0.3F, 0.4F};
    std::array<float, 4U> input_right{-0.1F, -0.2F, -0.3F, -0.4F};
    const float* inputs[]{input_left.data(), input_right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    std::array<float*, 2U> outputs{output_left.data(), output_right.data()};

    graph.process({inputs, outputs.data(), 2U, 2U, 4U, 48000.0, true});
    REQUIRE(probe_view->last_discontinuity);

    graph.process({inputs, outputs.data(), 2U, 2U, 4U, 48000.0, false});
    REQUIRE_FALSE(probe_view->last_discontinuity);
}

TEST_CASE("Audio graph prepares and sums independent stereo source tracks") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.25F, -0.25F)));
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.5F, 0.125F)));
    REQUIRE(graph.prepare(stereo_config()));

    std::array<float, 8U> left{};
    std::array<float, 8U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    const AudioProcessContext context{
        nullptr, outputs.data(), 0U, 2U,
        static_cast<std::uint32_t>(left.size()), 48000.0
    };

    graph.process(context);

    for (std::size_t frame = 0U; frame < left.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - 0.75F) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame] + 0.125F) < 1.0e-6F);
    }
}

TEST_CASE("Audio graph applies independent track gain pan mute and solo controls") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.5F, 0.5F)));
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.25F, 0.25F)));
    REQUIRE(graph.prepare(stereo_config()));

    graph.track_channel(0U).set_pan(1.0F);
    graph.track_channel(1U).set_muted(true);

    std::array<float, 1U> left{};
    std::array<float, 1U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 1U, 48000.0});

    REQUIRE(std::fabs(left[0]) < 1.0e-6F);
    REQUIRE(std::fabs(right[0] - 0.5F) < 1.0e-6F);

    graph.track_channel(1U).set_muted(false);
    graph.track_channel(0U).set_solo(true);
    graph.process({nullptr, outputs.data(), 0U, 2U, 1U, 48000.0});

    REQUIRE(std::fabs(left[0]) < 1.0e-6F);
    REQUIRE(std::fabs(right[0] - 0.5F) < 1.0e-6F);
}

TEST_CASE("Audio graph applies independent master gain after track summing") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.5F, 0.25F)));
    REQUIRE(graph.prepare(stereo_config()));
    graph.master_channel().set_gain_db(-6.0205999F);

    std::array<float, 1U> left{};
    std::array<float, 1U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 1U, 48000.0});

    REQUIRE(std::fabs(left[0] - 0.25F) < 1.0e-5F);
    REQUIRE(std::fabs(right[0] - 0.125F) < 1.0e-5F);
    REQUIRE(std::fabs(graph.master_channel().peak_level() - 0.25F) < 1.0e-5F);
}

TEST_CASE("Audio graph master mute and pan control the final stereo bus") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.4F, 0.2F)));
    REQUIRE(graph.prepare(stereo_config()));

    graph.master_channel().set_pan(1.0F);
    std::array<float, 1U> left{};
    std::array<float, 1U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 1U, 48000.0});

    REQUIRE(std::fabs(left[0]) < 1.0e-6F);
    REQUIRE(std::fabs(right[0] - 0.2F) < 1.0e-6F);

    graph.master_channel().set_muted(true);
    graph.process({nullptr, outputs.data(), 0U, 2U, 1U, 48000.0});
    REQUIRE(left[0] == 0.0F);
    REQUIRE(right[0] == 0.0F);
    REQUIRE(graph.master_channel().peak_level() == 0.0F);
}

TEST_CASE("Audio graph chunks callbacks larger than the prepared block size") {
    AudioGraphProcessor graph;
    auto processor = std::make_unique<ConstantProcessor>(0.125F, -0.25F);
    auto* processor_view = processor.get();
    REQUIRE(graph.add_track(std::move(processor)));
    REQUIRE(graph.prepare(stereo_config(16U)));

    std::array<float, 37U> left{};
    std::array<float, 37U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 37U, 48000.0});

    REQUIRE(processor_view->process_calls == 3U);
    for (std::size_t frame = 0U; frame < left.size(); ++frame) {
        REQUIRE(std::fabs(left[frame] - 0.125F) < 1.0e-6F);
        REQUIRE(std::fabs(right[frame] + 0.25F) < 1.0e-6F);
    }
}

TEST_CASE("Audio graph meters aggregate all chunks in one device callback") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<FirstBlockThenSilenceProcessor>()));
    REQUIRE(graph.prepare(stereo_config(16U)));

    std::array<float, 32U> left{};
    std::array<float, 32U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 32U, 48000.0});

    REQUIRE(left[0] == 1.0F);
    REQUIRE(left[16] == 0.0F);
    REQUIRE(std::fabs(graph.track_channel(0U).peak_level() - 1.0F) < 1.0e-6F);
    REQUIRE(std::fabs(graph.master_channel().peak_level() - 1.0F) < 1.0e-6F);
    REQUIRE(std::fabs(graph.track_channel(0U).rms_level() - std::sqrt(0.5F)) < 1.0e-6F);
    REQUIRE(std::fabs(graph.master_channel().rms_level() - std::sqrt(0.5F)) < 1.0e-6F);
}

TEST_CASE("Audio graph forwards correctly offset capture input to every track") {
    AudioGraphProcessor graph;
    auto processor = std::make_unique<PassthroughProcessor>();
    auto* processor_view = processor.get();
    REQUIRE(graph.add_track(std::move(processor)));
    REQUIRE(graph.prepare(stereo_config(16U, 1U, 2U)));

    std::array<float, 20U> input{};
    std::array<float, 20U> left{};
    std::array<float, 20U> right{};
    for (std::size_t i = 0U; i < input.size(); ++i) {
        input[i] = static_cast<float>(i) * 0.01F;
    }

    const float* inputs[]{input.data()};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({inputs, outputs.data(), 1U, 2U, 20U, 48000.0});

    REQUIRE(processor_view->process_calls == 2U);
    for (std::size_t frame = 0U; frame < input.size(); ++frame) {
        REQUIRE(left[frame] == input[frame]);
        REQUIRE(right[frame] == input[frame]);
    }
}

TEST_CASE("Audio graph blocks topology changes while prepared and allows them after release") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.0F, 0.0F)));
    REQUIRE(graph.prepare(stereo_config()));

    const auto rejected = graph.add_track(
        std::make_unique<ConstantProcessor>(0.0F, 0.0F));
    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error().code == vmsound::core::ErrorCode::InvalidState);

    graph.release();
    REQUIRE_FALSE(graph.is_prepared());
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.0F, 0.0F)));
    REQUIRE(graph.track_count() == 2U);
}

TEST_CASE("Audio graph removes tracks and preserves the shifted track controls") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.1F, 0.1F)));
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.4F, 0.4F)));
    graph.track_channel(1U).set_pan(1.0F);
    graph.track_channel(1U).set_gain_db(-6.0205999F);

    REQUIRE(graph.remove_track(0U));
    REQUIRE(graph.track_count() == 1U);
    REQUIRE(std::fabs(graph.track_channel(0U).pan() - 1.0F) < 1.0e-6F);
    REQUIRE(std::fabs(graph.track_channel(0U).gain_db() + 6.0206F) < 1.0e-3F);
    REQUIRE(graph.prepare(stereo_config()));

    std::array<float, 1U> left{};
    std::array<float, 1U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 1U, 48000.0});

    REQUIRE(std::fabs(left[0]) < 1.0e-6F);
    REQUIRE(std::fabs(right[0] - 0.2F) < 1.0e-5F);
}

TEST_CASE("Audio graph resets stale meters after track removal") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.5F, 0.5F)));
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.25F, 0.25F)));
    REQUIRE(graph.prepare(stereo_config()));

    std::array<float, 1U> left{};
    std::array<float, 1U> right{};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 1U, 48000.0});
    REQUIRE(graph.track_channel(1U).peak_level() > 0.0F);

    graph.release();
    REQUIRE(graph.remove_track(0U));
    REQUIRE(graph.track_channel(0U).peak_level() == 0.0F);
    REQUIRE(graph.track_channel(0U).rms_level() == 0.0F);
}

TEST_CASE("Audio graph rejects remove operations while prepared and invalid indices") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.0F, 0.0F)));
    const auto out_of_range = graph.remove_track(1U);
    REQUIRE_FALSE(out_of_range);
    REQUIRE(out_of_range.error().code == vmsound::core::ErrorCode::InvalidArgument);

    REQUIRE(graph.prepare(stereo_config()));
    const auto while_prepared = graph.remove_track(0U);
    REQUIRE_FALSE(while_prepared);
    REQUIRE(while_prepared.error().code == vmsound::core::ErrorCode::InvalidState);
}

TEST_CASE("Audio graph rejects null processors and track overflow") {
    AudioGraphProcessor graph;
    const auto null_track = graph.add_track(nullptr);
    REQUIRE_FALSE(null_track);
    REQUIRE(null_track.error().code == vmsound::core::ErrorCode::InvalidArgument);

    for (std::size_t i = 0U; i < maximum_mixer_channels; ++i) {
        REQUIRE(graph.add_track(
            std::make_unique<ConstantProcessor>(0.0F, 0.0F)));
    }
    const auto overflow = graph.add_track(
        std::make_unique<ConstantProcessor>(0.0F, 0.0F));
    REQUIRE_FALSE(overflow);
    REQUIRE(overflow.error().code == vmsound::core::ErrorCode::InvalidArgument);
}

TEST_CASE("Audio graph releases every child after a partial preparation failure") {
    AudioGraphProcessor graph;
    auto first = std::make_unique<ConstantProcessor>(0.0F, 0.0F);
    auto failing = std::make_unique<FailingPrepareProcessor>();
    auto* first_view = first.get();
    auto* failing_view = failing.get();
    REQUIRE(graph.add_track(std::move(first)));
    REQUIRE(graph.add_track(std::move(failing)));

    const auto result = graph.prepare(stereo_config());
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(result.error().message.find("track 1") != std::string::npos);
    REQUIRE_FALSE(graph.is_prepared());
    REQUIRE(first_view->release_calls == 1U);
    REQUIRE(failing_view->release_calls == 1U);
}

TEST_CASE("Audio graph releases prepared children exactly once per preparation cycle") {
    AudioGraphProcessor graph;
    auto child = std::make_unique<ConstantProcessor>(0.25F, 0.25F);
    auto* child_view = child.get();
    REQUIRE(graph.add_track(std::move(child)));

    REQUIRE(graph.prepare(stereo_config()));
    graph.release();
    REQUIRE(child_view->release_calls == 1U);

    graph.release();
    REQUIRE(child_view->release_calls == 1U);

    REQUIRE(graph.prepare(stereo_config()));
    graph.release();
    REQUIRE(child_view->release_calls == 2U);
}

TEST_CASE("Audio graph refuses a second prepare without an explicit release") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.25F, 0.25F)));
    REQUIRE(graph.prepare(stereo_config()));
    const auto second_prepare = graph.prepare(stereo_config());
    REQUIRE_FALSE(second_prepare);
    REQUIRE(second_prepare.error().code == vmsound::core::ErrorCode::InvalidState);
    REQUIRE(graph.is_prepared());
    graph.release();
    REQUIRE(graph.prepare(stereo_config()));
}

TEST_CASE("Audio graph rejects input channel count changes after prepare") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(1.0F, 1.0F)));
    REQUIRE(graph.prepare(stereo_config(16U, 1U, 2U)));

    std::array<float, 2U> left{5.0F, 5.0F};
    std::array<float, 2U> right{5.0F, 5.0F};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 2U, 48000.0});

    REQUIRE(left[0] == 0.0F);
    REQUIRE(left[1] == 0.0F);
    REQUIRE(right[0] == 0.0F);
    REQUIRE(right[1] == 0.0F);
}

TEST_CASE("Audio graph silences output when a configured capture buffer is missing") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(1.0F, 1.0F)));
    REQUIRE(graph.prepare(stereo_config(16U, 1U, 2U)));

    std::array<float, 2U> left{5.0F, 5.0F};
    std::array<float, 2U> right{5.0F, 5.0F};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    const float* inputs[]{nullptr};
    graph.process({inputs, outputs.data(), 1U, 2U, 2U, 48000.0});

    REQUIRE(left[0] == 0.0F);
    REQUIRE(left[1] == 0.0F);
    REQUIRE(right[0] == 0.0F);
    REQUIRE(right[1] == 0.0F);
}

TEST_CASE("Audio graph rejects non-stereo device configurations") {
    AudioGraphProcessor graph;
    const auto result = graph.prepare(stereo_config(16U, 0U, 1U));
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("Audio graph clears outputs when runtime context differs from prepared format") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(1.0F, 1.0F)));
    REQUIRE(graph.prepare(stereo_config()));

    std::array<float, 4U> left{9.0F, 9.0F, 9.0F, 9.0F};
    std::array<float, 4U> right{9.0F, 9.0F, 9.0F, 9.0F};
    std::array<float*, 2U> outputs{left.data(), right.data()};
    graph.process({nullptr, outputs.data(), 0U, 2U, 4U, 44100.0});

    for (std::size_t frame = 0U; frame < left.size(); ++frame) {
        REQUIRE(left[frame] == 0.0F);
        REQUIRE(right[frame] == 0.0F);
    }
}

TEST_CASE("Audio graph reports invalid track channel indices") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.0F, 0.0F)));
    REQUIRE_THROWS_AS(graph.track_channel(1U), std::out_of_range);
    const AudioGraphProcessor& const_graph = graph;
    REQUIRE_THROWS_AS(const_graph.track_channel(1U), std::out_of_range);
}


TEST_CASE("Audio graph publishes per-channel input peak and RMS meters atomically") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<InputMeterSilenceProcessor>()));
    REQUIRE(graph.prepare(AudioDeviceConfig{48000.0, 16U, 2U, 2U}));

    const std::array<float, 4U> left_input{0.25F, -0.5F, 0.75F, -1.0F};
    const std::array<float, 4U> right_input{0.5F, -0.5F, 0.25F, -0.25F};
    const float* inputs[]{left_input.data(), right_input.data()};
    std::array<float, 4U> left_output{};
    std::array<float, 4U> right_output{};
    float* outputs[]{left_output.data(), right_output.data()};

    graph.process({inputs, outputs, 2U, 2U, 4U, 48000.0});

    REQUIRE(graph.input_peak_level(0U).has_value());
    REQUIRE(graph.input_peak_level(1U).has_value());
    REQUIRE(std::fabs(*graph.input_peak_level(0U) - 1.0F) < 1.0e-6F);
    REQUIRE(std::fabs(*graph.input_peak_level(1U) - 0.5F) < 1.0e-6F);
    REQUIRE(std::fabs(*graph.input_rms_level(0U) - std::sqrt(0.46875F)) < 1.0e-6F);
    REQUIRE(std::fabs(*graph.input_rms_level(1U) - std::sqrt(0.15625F)) < 1.0e-6F);
    REQUIRE_FALSE(graph.input_peak_level(2U).has_value());

    graph.release();
    REQUIRE_FALSE(graph.input_peak_level(0U).has_value());
    REQUIRE_FALSE(graph.input_rms_level(1U).has_value());
}


TEST_CASE("Audio graph routes live input through the selected track before EQ and mixer") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.1F, 0.2F)));
    REQUIRE(graph.prepare(stereo_config(16U, 2U, 2U)));

    REQUIRE(graph.set_track_input_monitor(0U, true, 1U, 0U));
    REQUIRE(graph.track_input_monitor_enabled(0U));

    const std::array<float, 4U> input_left{0.25F,0.5F,0.75F,1.0F};
    const std::array<float, 4U> input_right{-0.25F,-0.5F,-0.75F,-1.0F};
    const float* inputs[]{input_left.data(), input_right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};

    graph.process({inputs, outputs, 2U, 2U, 4U, 48000.0});
    for (std::size_t frame = 0U; frame < 4U; ++frame) {
        REQUIRE(std::fabs(output_left[frame] - (0.1F + input_right[frame])) < 1.0e-6F);
        REQUIRE(std::fabs(output_right[frame] - (0.2F + input_left[frame])) < 1.0e-6F);
    }

    REQUIRE(graph.set_track_input_monitor(0U, false));
    REQUIRE_FALSE(graph.track_input_monitor_enabled(0U));
    graph.process({inputs, outputs, 2U, 2U, 4U, 48000.0});
    for (std::size_t frame = 0U; frame < 4U; ++frame) {
        REQUIRE(std::fabs(output_left[frame] - 0.1F) < 1.0e-6F);
        REQUIRE(std::fabs(output_right[frame] - 0.2F) < 1.0e-6F);
    }
}

TEST_CASE("Audio graph rejects track input monitor routes that are not present on the device") {
    AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<ConstantProcessor>(0.0F, 0.0F)));
    REQUIRE(graph.prepare(stereo_config(16U, 1U, 2U)));

    REQUIRE_FALSE(graph.set_track_input_monitor(0U, true, 0U, 1U));
    REQUIRE_FALSE(graph.set_track_input_monitor(1U, true, 0U, 0U));
    REQUIRE(graph.set_track_input_monitor(0U, false));
}
