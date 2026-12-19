#include "audio/audio_graph_processor.hpp"
#include "audio/audio_input_recorder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>

namespace {

class TemporaryRecordingDirectory final {
public:
    TemporaryRecordingDirectory() {
        static std::atomic<std::uint64_t> sequence{1U};
        for (std::uint32_t attempt = 0U; attempt < 32U; ++attempt) {
            const auto id = sequence.fetch_add(1U, std::memory_order_relaxed);
            path_ = std::filesystem::temp_directory_path() /
                ("vmsound-recorder-test-" + std::to_string(id));
            std::error_code error;
            if (std::filesystem::create_directory(path_, error)) {
#ifndef _WIN32
                std::filesystem::permissions(
                    path_,
                    std::filesystem::perms::owner_all,
                    std::filesystem::perm_options::replace,
                    error);
#endif
                if (!error) return;
                std::filesystem::remove_all(path_, error);
                path_.clear();
                throw std::runtime_error(
                    "Unable to restrict temporary recording test directory permissions.");
            }
            if (error && error != std::errc::file_exists) {
                throw std::runtime_error(
                    "Unable to create temporary recording test directory: " +
                    error.message());
            }
        }
        throw std::runtime_error("Unable to allocate a unique temporary test directory.");
    }

    ~TemporaryRecordingDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

[[nodiscard]] std::uint16_t read_u16(
    const std::array<char, 44U>& header,
    std::size_t offset) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(header.data() + offset);
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[0]) |
        (static_cast<std::uint16_t>(bytes[1]) << 8U));
}

[[nodiscard]] std::uint32_t read_u32(
    const std::array<char, 44U>& header,
    std::size_t offset) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(header.data() + offset);
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8U) |
        (static_cast<std::uint32_t>(bytes[2]) << 16U) |
        (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

class SilentProcessor final : public vmsound::audio::IAudioProcessor {
public:
    void process(const vmsound::audio::AudioProcessContext& context) noexcept override {
        if (context.output_channels == nullptr) return;
        for (std::uint32_t channel = 0U; channel < context.output_channel_count; ++channel) {
            if (context.output_channels[channel] != nullptr) {
                std::fill_n(context.output_channels[channel], context.frame_count, 0.0F);
            }
        }
    }
};

} // namespace

TEST_CASE("Audio input recorder writes interleaved IEEE float WAV outside the callback") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "take.wav";

    vmsound::audio::AudioInputRecorder recorder;
    REQUIRE(recorder.start(destination, 48000U, 2U));
    REQUIRE(recorder.is_recording());
    REQUIRE(recorder.has_session());

    const std::array<float, 5U> left{0.1F, -0.2F, 0.3F, -0.4F, 0.5F};
    const std::array<float, 5U> right{-0.6F, 0.7F, -0.8F, 0.9F, -1.0F};
    const float* inputs[]{left.data(), right.data()};
    recorder.capture({inputs, nullptr, 2U, 0U, 5U, 48000.0});

    const auto result = recorder.stop();
    REQUIRE(result);
    REQUIRE_FALSE(recorder.has_session());
    REQUIRE_FALSE(recorder.is_recording());
    REQUIRE(result.value().sample_rate == 48000U);
    REQUIRE(result.value().channel_count == 2U);
    REQUIRE(result.value().frame_count == 5U);
    REQUIRE(result.value().data_bytes == 5U * 2U * sizeof(float));
    REQUIRE(result.value().dropped_frames == 0U);
    REQUIRE(std::filesystem::is_regular_file(destination));

    std::ifstream file(destination, std::ios::binary);
    REQUIRE(file.good());
    std::array<char, 44U> header{};
    file.read(header.data(), static_cast<std::streamsize>(header.size()));
    REQUIRE(file.gcount() == static_cast<std::streamsize>(header.size()));
    REQUIRE(std::string(header.data(), 4U) == "RIFF");
    REQUIRE(std::string(header.data() + 8U, 4U) == "WAVE");
    REQUIRE(std::string(header.data() + 12U, 4U) == "fmt ");
    REQUIRE(read_u32(header, 16U) == 16U);
    REQUIRE(read_u16(header, 20U) == 3U);
    REQUIRE(read_u16(header, 22U) == 2U);
    REQUIRE(read_u32(header, 24U) == 48000U);
    REQUIRE(read_u32(header, 40U) == 5U * 2U * sizeof(float));

    std::array<float, 10U> interleaved{};
    file.read(
        reinterpret_cast<char*>(interleaved.data()),
        static_cast<std::streamsize>(sizeof(interleaved)));
    REQUIRE(file.gcount() == static_cast<std::streamsize>(sizeof(interleaved)));
    for (std::size_t frame = 0U; frame < left.size(); ++frame) {
        REQUIRE(interleaved[frame * 2U] == left[frame]);
        REQUIRE(interleaved[frame * 2U + 1U] == right[frame]);
    }
}

TEST_CASE("Audio input recorder rejects invalid input instead of publishing a damaged take") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "invalid-take.wav";

    vmsound::audio::AudioInputRecorder recorder;
    REQUIRE(recorder.start(destination, 44100U, 2U));

    const std::array<float, 8U> mono{};
    const float* inputs[]{mono.data()};
    recorder.capture({inputs, nullptr, 1U, 0U, 8U, 44100.0});

    const auto result = recorder.stop();
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Io);
    REQUIRE(result.error().message.find("8 frames") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("Audio input recorder serializes control-thread lifecycle and rejects a second active start") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "single-active-session.wav";

    vmsound::audio::AudioInputRecorder recorder;
    const auto first = recorder.start(destination, 48000U, 2U);
    REQUIRE(first);

    const auto second = recorder.start(destination, 48000U, 2U);
    REQUIRE_FALSE(second);
    REQUIRE(recorder.has_session());
    REQUIRE(recorder.is_recording());

    const auto stopped = recorder.stop();
    REQUIRE(stopped);
    REQUIRE_FALSE(recorder.has_session());
    REQUIRE_FALSE(recorder.is_recording());
    REQUIRE(std::filesystem::is_regular_file(destination));
}

TEST_CASE("Audio input recorder rejects a take when the capture timeline has a discontinuity") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "discontinuous-take.wav";

    vmsound::audio::AudioInputRecorder recorder;
    REQUIRE(recorder.start(destination, 48000U, 2U));

    const std::array<float, 4U> left{0.1F, 0.2F, 0.3F, 0.4F};
    const std::array<float, 4U> right{-0.1F, -0.2F, -0.3F, -0.4F};
    const float* inputs[]{left.data(), right.data()};
    recorder.capture({inputs, nullptr, 2U, 0U, 4U, 48000.0, true});

    // Once continuity is lost, later blocks are ignored rather than appended
    // to a take that could no longer be guaranteed gap-free.
    recorder.capture({inputs, nullptr, 2U, 0U, 4U, 48000.0});

    const auto result = recorder.stop();
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Io);
    REQUIRE(result.error().message.find("data discontinuity") != std::string::npos);
    REQUIRE_FALSE(recorder.has_session());
    REQUIRE_FALSE(recorder.is_recording());
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("Audio input recorder discards a take invalidated by a render backend failure") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "backend-failed-take.wav";

    vmsound::audio::AudioInputRecorder recorder;
    REQUIRE(recorder.start(destination, 48000U, 2U));

    const std::array<float, 4U> left{0.1F, 0.2F, 0.3F, 0.4F};
    const std::array<float, 4U> right{-0.1F, -0.2F, -0.3F, -0.4F};
    const float* inputs[]{left.data(), right.data()};
    recorder.capture({inputs, nullptr, 2U, 0U, 4U, 48000.0});

    recorder.invalidate_due_to_backend_failure();
    // Any callback that arrives after invalidation is ignored immediately.
    recorder.capture({inputs, nullptr, 2U, 0U, 4U, 48000.0});
    const auto result = recorder.stop();
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(result.error().message.find("audio engine failed") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("Audio input recorder never overwrites an existing destination") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "protected.wav";
    {
        std::ofstream existing(destination, std::ios::binary);
        existing << "keep-existing-data";
    }

    vmsound::audio::AudioInputRecorder recorder;
    const auto result = recorder.start(destination, 48000U, 2U);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Io);

    std::ifstream existing(destination, std::ios::binary);
    std::string content;
    existing >> content;
    REQUIRE(content == "keep-existing-data");
}

TEST_CASE("Audio graph sends each physical input callback to the recorder exactly once") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "graph-take.wav";

    vmsound::audio::AudioInputRecorder recorder;
    REQUIRE(recorder.start(destination, 48000U, 2U));

    vmsound::audio::AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<SilentProcessor>()));
    vmsound::audio::AudioDeviceConfig config{48000.0, 16U, 2U, 2U};
    REQUIRE(graph.prepare(config));
    graph.set_input_recorder(&recorder);

    const std::array<float, 20U> left_input{
        0.01F,0.02F,0.03F,0.04F,0.05F,0.06F,0.07F,0.08F,0.09F,0.10F,
        0.11F,0.12F,0.13F,0.14F,0.15F,0.16F,0.17F,0.18F,0.19F,0.20F
    };
    const std::array<float, 20U> right_input{
        -0.01F,-0.02F,-0.03F,-0.04F,-0.05F,-0.06F,-0.07F,-0.08F,-0.09F,-0.10F,
        -0.11F,-0.12F,-0.13F,-0.14F,-0.15F,-0.16F,-0.17F,-0.18F,-0.19F,-0.20F
    };
    const float* inputs[]{left_input.data(), right_input.data()};
    std::array<float, 20U> left_output{};
    std::array<float, 20U> right_output{};
    std::array<float*, 2U> outputs{left_output.data(), right_output.data()};
    graph.process({inputs, outputs.data(), 2U, 2U, 20U, 48000.0});

    graph.set_input_recorder(nullptr);
    graph.release();
    const auto result = recorder.stop();
    REQUIRE(result);
    REQUIRE(result.value().frame_count == 20U);
    REQUIRE(result.value().channel_count == 2U);
    REQUIRE(result.value().data_bytes == 20U * 2U * sizeof(float));
}

TEST_CASE("Audio graph forwards capture discontinuity and prevents publication of an incomplete take") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "graph-discontinuous-take.wav";

    vmsound::audio::AudioInputRecorder recorder;
    REQUIRE(recorder.start(destination, 48000U, 2U));

    vmsound::audio::AudioGraphProcessor graph;
    REQUIRE(graph.add_track(std::make_unique<SilentProcessor>()));
    REQUIRE(graph.prepare({48000.0, 16U, 2U, 2U}));
    graph.set_input_recorder(&recorder);

    const std::array<float, 4U> left{0.1F, 0.2F, 0.3F, 0.4F};
    const std::array<float, 4U> right{-0.1F, -0.2F, -0.3F, -0.4F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    graph.process({inputs, outputs, 2U, 2U, 4U, 48000.0, true});

    graph.set_input_recorder(nullptr);
    graph.release();
    const auto result = recorder.stop();
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("data discontinuity") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("Audio input recorder validates format and sample-rate boundaries") {
    TemporaryRecordingDirectory temporary;
    vmsound::audio::AudioInputRecorder recorder;

    REQUIRE_FALSE(recorder.start(temporary.path() / "bad.mp3", 48000U, 2U));
    REQUIRE_FALSE(recorder.start(temporary.path() / "bad.wav", 7000U, 2U));
    REQUIRE_FALSE(recorder.start(temporary.path() / "bad.wav", 48000U, 3U));
    REQUIRE(recorder.start(temporary.path() / "valid.wav", 96000U, 1U));
    const auto empty_take = recorder.stop();
    REQUIRE(empty_take);
    REQUIRE(empty_take.value().frame_count == 0U);
}


TEST_CASE("Audio input recorder sanitizes non-finite samples before writing WAV data") {
    TemporaryRecordingDirectory temporary;
    const auto destination = temporary.path() / "finite-output.wav";

    vmsound::audio::AudioInputRecorder recorder;
    REQUIRE(recorder.start(destination, 48000U, 1U));

    const std::array<float, 4U> input{
        0.25F,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()
    };
    const float* inputs[]{input.data()};
    recorder.capture({inputs, nullptr, 1U, 0U, 4U, 48000.0});

    const auto result = recorder.stop();
    REQUIRE(result);
    REQUIRE(result.value().frame_count == input.size());

    std::ifstream file(destination, std::ios::binary);
    REQUIRE(file.good());
    file.seekg(44, std::ios::beg);
    std::array<float, 4U> samples{};
    file.read(reinterpret_cast<char*>(samples.data()),
              static_cast<std::streamsize>(sizeof(samples)));
    REQUIRE(file.gcount() == static_cast<std::streamsize>(sizeof(samples)));

    REQUIRE(samples[0] == 0.25F);
    REQUIRE(samples[1] == 0.0F);
    REQUIRE(samples[2] == 0.0F);
    REQUIRE(samples[3] == 0.0F);
    for (const float sample : samples) {
        REQUIRE(std::isfinite(sample));
    }
}
