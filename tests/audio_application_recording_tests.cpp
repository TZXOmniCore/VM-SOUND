#include "app/audio_application.hpp"
#include "projects/project_store.hpp"
#include "support/temporary_directory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <limits>
#include <stdexcept>

namespace {

class CaptureTestBackend final : public vmsound::audio::IAudioDeviceBackend {
public:
    vmsound::core::Result<void> initialize(
        const vmsound::audio::AudioDeviceConfig& config,
        vmsound::audio::AudioCallback callback,
        void* user_data) override {
        config_ = config;
        callback_ = callback;
        user_data_ = user_data;
        return vmsound::core::Result<void>::success();
    }

    vmsound::core::Result<void> start() override {
        running_ = true;
        return vmsound::core::Result<void>::success();
    }

    vmsound::core::Result<void> stop() override {
        running_ = false;
        return vmsound::core::Result<void>::success();
    }

    void shutdown() noexcept override { running_ = false; }

    [[nodiscard]] bool has_runtime_error() const noexcept override {
        return failed_;
    }

    [[nodiscard]] vmsound::audio::AudioBackendFailureKind
    runtime_failure_kind() const noexcept override {
        return failed_
            ? vmsound::audio::AudioBackendFailureKind::Other
            : vmsound::audio::AudioBackendFailureKind::None;
    }

    void signal_runtime_failure() noexcept { failed_ = true; }

    void emit(
        const float* const* inputs,
        float* const* outputs,
        std::uint32_t frames,
        bool input_discontinuity = false) noexcept {
        if (!running_ || callback_ == nullptr) return;
        callback_(
            user_data_,
            {inputs, outputs, config_.input_channels,
             config_.output_channels, frames, input_discontinuity});
    }

private:
    vmsound::audio::AudioDeviceConfig config_{};
    vmsound::audio::AudioCallback callback_{nullptr};
    void* user_data_{nullptr};
    bool running_{false};
    bool failed_{false};
};

[[nodiscard]] std::filesystem::path create_empty_recording_project(
    const std::filesystem::path& root,
    std::uint32_t sample_rate = 48000U) {
    vmsound::projects::ProjectDocument document;
    document.id = "recording-project";
    document.name = "Recording Project";
    document.settings.sample_rate = sample_rate;
    document.tracks.push_back({
        "input-track", "Input", 0.0F, 0.0F, false, false, {}
    });

    const auto project_file = root / "Recording.vmsproj";
    const auto saved = vmsound::projects::ProjectStore::save(
        project_file, document);
    if (!saved) throw std::runtime_error(saved.error().message);
    return project_file;
}

} // namespace

TEST_CASE("AudioApplication records capture buffers from a capture-capable backend") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-application");
    const auto project_file = create_empty_recording_project(temporary.path());
    const auto destination = temporary.path() / "Take.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE_FALSE(application->is_recording());
    REQUIRE(application->start_audio_recording(destination));
    REQUIRE(application->is_recording());

    const std::array<float, 4U> left{0.1F, 0.2F, 0.3F, 0.4F};
    const std::array<float, 4U> right{-0.1F, -0.2F, -0.3F, -0.4F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 4U);

    const auto result = application->stop_audio_recording();
    REQUIRE(result);
    REQUIRE_FALSE(application->is_recording());
    REQUIRE(result.value().sample_rate == 48000U);
    REQUIRE(result.value().channel_count == 2U);
    REQUIRE(result.value().frame_count == 4U);
    REQUIRE(std::filesystem::is_regular_file(destination));
    REQUIRE(application->stop());
}

TEST_CASE("AudioApplication keeps playback alive when capture reports data discontinuity and rejects the take") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-data-discontinuity");
    const auto project_file = create_empty_recording_project(temporary.path());
    const auto destination = temporary.path() / "DiscontinuousTake.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->start_audio_recording(destination));

    const std::array<float, 4U> left{0.1F, 0.2F, 0.3F, 0.4F};
    const std::array<float, 4U> right{-0.1F, -0.2F, -0.3F, -0.4F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 4U);
    backend_view->emit(inputs, outputs, 4U, true);

    // Capture integrity is separate from render-device health.
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Running);
    const auto recording = application->stop_audio_recording();
    REQUIRE_FALSE(recording);
    REQUIRE(recording.error().message.find("data discontinuity") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(destination));
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Running);
    REQUIRE(application->stop());
}

TEST_CASE("AudioApplication rejects recording when the device exposes no capture input") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-no-input");
    const auto project_file = create_empty_recording_project(temporary.path());

    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::make_unique<CaptureTestBackend>(),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 0U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();
    REQUIRE(application->start());

    const auto result = application->start_audio_recording(
        temporary.path() / "NoInput.wav");
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE_FALSE(application->is_recording());
    REQUIRE(application->stop());
}


TEST_CASE("AudioApplication finalizes an active take when the project stops") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-stop");
    const auto project_file = create_empty_recording_project(temporary.path());
    const auto destination = temporary.path() / "StoppedTake.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->start_audio_recording(destination));

    const std::array<float, 3U> left{0.25F, 0.5F, 0.75F};
    const std::array<float, 3U> right{-0.25F, -0.5F, -0.75F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 3U> output_left{};
    std::array<float, 3U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 3U);

    REQUIRE(application->stop());
    REQUIRE_FALSE(application->is_recording());
    REQUIRE(std::filesystem::is_regular_file(destination));
}


TEST_CASE("AudioApplication maps a recorded take to a lower-rate project timeline") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-rate-map");
    const auto project_file = create_empty_recording_project(temporary.path(), 44100U);
    const auto destination = temporary.path() / "RateMappedTake.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->start_audio_recording(destination));
    const std::array<float, 10U> left{
        0.1F,0.2F,0.3F,0.4F,0.5F,0.6F,0.7F,0.8F,0.9F,1.0F
    };
    const std::array<float, 10U> right{
        -0.1F,-0.2F,-0.3F,-0.4F,-0.5F,-0.6F,-0.7F,-0.8F,-0.9F,-1.0F
    };
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 10U> output_left{};
    std::array<float, 10U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 10U);

    const auto asset = application->stop_audio_recording_to_track(
        "input-track", "rate-mapped-region", 1000U);
    REQUIRE(asset);
    const auto region = application->track_region("input-track", "rate-mapped-region");
    REQUIRE(region.has_value());
    REQUIRE(region->length_frames == 9U);
    REQUIRE(region->timeline_start_frame == 1000U);

    const auto persisted = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(persisted);
    REQUIRE(persisted.value().assets.size() == 1U);
    REQUIRE(persisted.value().tracks.front().regions.size() == 1U);
}


TEST_CASE("AudioApplication rejects invalid record positions before importing media") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-invalid-position");
    const auto project_file = create_empty_recording_project(temporary.path());
    const auto destination = temporary.path() / "UnplacedTake.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->start_audio_recording(destination));
    const std::array<float, 4U> left{0.1F,0.2F,0.3F,0.4F};
    const std::array<float, 4U> right{-0.1F,-0.2F,-0.3F,-0.4F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 4U);

    const auto result = application->stop_audio_recording_to_track(
        "input-track",
        "out-of-range-region",
        std::numeric_limits<std::uint64_t>::max());
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Validation);
    REQUIRE_FALSE(application->is_recording());
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Stopped);
    REQUIRE(std::filesystem::is_regular_file(destination));

    const auto persisted = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(persisted);
    REQUIRE(persisted.value().assets.empty());
    REQUIRE(persisted.value().tracks.front().regions.empty());
}


TEST_CASE("AudioApplication never inserts a take after the capture backend fails") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-backend-failure");
    const auto project_file = create_empty_recording_project(temporary.path());
    const auto destination = temporary.path() / "InterruptedTake.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->start_audio_recording(destination));

    const std::array<float, 4U> left{0.1F,0.2F,0.3F,0.4F};
    const std::array<float, 4U> right{-0.1F,-0.2F,-0.3F,-0.4F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 4U);
    backend_view->signal_runtime_failure();

    const auto result = application->stop_audio_recording_to_track(
        "input-track", "interrupted-region", 0U);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(result.error().message.find("audio engine failed") != std::string::npos);
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Stopped);
    REQUIRE_FALSE(std::filesystem::exists(destination));

    const auto persisted = vmsound::projects::ProjectStore::load(project_file);
    REQUIRE(persisted);
    REQUIRE(persisted.value().assets.empty());
    REQUIRE(persisted.value().tracks.front().regions.empty());
}


TEST_CASE("AudioApplication discards a standalone take when the render backend fails") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-render-failure");
    const auto project_file = create_empty_recording_project(temporary.path());
    const auto destination = temporary.path() / "render-failed-take.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->start_audio_recording(destination));

    const std::array<float, 4U> left{0.1F, 0.2F, 0.3F, 0.4F};
    const std::array<float, 4U> right{-0.1F, -0.2F, -0.3F, -0.4F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 4U);
    backend_view->signal_runtime_failure();

    const auto result = application->stop_audio_recording();
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == vmsound::core::ErrorCode::Backend);
    REQUIRE(result.error().message.find("audio engine failed") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(destination));
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Stopped);
}

TEST_CASE("AudioApplication shutdown discards an active take after render backend failure") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-shutdown-render-failure");
    const auto project_file = create_empty_recording_project(temporary.path());
    const auto destination = temporary.path() / "shutdown-render-failed-take.wav";

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE(application->start());
    REQUIRE(application->start_audio_recording(destination));
    backend_view->signal_runtime_failure();

    const auto stopped = application->stop();
    REQUIRE_FALSE(stopped);
    REQUIRE(stopped.error().message.find("audio engine failed") != std::string::npos);
    REQUIRE(application->audio_state() == vmsound::audio::AudioEngineState::Stopped);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("AudioApplication exposes live microphone input peak and RMS levels") {
    vmsound::test::TemporaryDirectory temporary("vmsound-recording-input-meters");
    const auto project_file = create_empty_recording_project(temporary.path());

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE_FALSE(application->input_peak_level(0U).has_value());
    REQUIRE(application->start());

    const std::array<float, 4U> left{0.25F, -0.5F, 0.75F, -1.0F};
    const std::array<float, 4U> right{0.5F, -0.5F, 0.25F, -0.25F};
    const float* inputs[]{left.data(), right.data()};
    std::array<float, 4U> output_left{};
    std::array<float, 4U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 4U);

    REQUIRE(application->input_peak_level(0U).has_value());
    REQUIRE(application->input_rms_level(1U).has_value());
    REQUIRE(std::fabs(*application->input_peak_level(0U) - 1.0F) < 1.0e-6F);
    REQUIRE(std::fabs(*application->input_peak_level(1U) - 0.5F) < 1.0e-6F);
    REQUIRE(std::fabs(*application->input_rms_level(0U) - std::sqrt(0.46875F)) < 1.0e-6F);
    REQUIRE(std::fabs(*application->input_rms_level(1U) - std::sqrt(0.15625F)) < 1.0e-6F);

    REQUIRE(application->stop());
    REQUIRE_FALSE(application->input_peak_level(0U).has_value());
}


TEST_CASE("AudioApplication controls per-track input monitoring using project track IDs") {
    vmsound::test::TemporaryDirectory temporary("vmsound-track-input-monitor");
    const auto project_file = create_empty_recording_project(temporary.path());

    auto backend = std::make_unique<CaptureTestBackend>();
    auto* backend_view = backend.get();
    auto opened = vmsound::app::AudioApplication::create_for_project(
        std::move(backend),
        project_file,
        vmsound::audio::AudioDeviceConfig{48000.0, 16U, 2U, 2U});
    REQUIRE(opened);
    auto application = std::move(opened).value();

    REQUIRE_FALSE(application->track_input_monitor_enabled("input-track").value_or(false));
    REQUIRE(application->start());
    REQUIRE(application->set_track_input_monitor("input-track", true, 1U, 0U));
    REQUIRE(application->track_input_monitor_enabled("input-track") == true);

    const std::array<float, 3U> input_left{0.1F,0.2F,0.3F};
    const std::array<float, 3U> input_right{-0.1F,-0.2F,-0.3F};
    const float* inputs[]{input_left.data(), input_right.data()};
    std::array<float, 3U> output_left{};
    std::array<float, 3U> output_right{};
    float* outputs[]{output_left.data(), output_right.data()};
    backend_view->emit(inputs, outputs, 3U);

    REQUIRE(std::fabs(output_left[0] - input_right[0]) < 1.0e-6F);
    REQUIRE(std::fabs(output_right[0] - input_left[0]) < 1.0e-6F);

    REQUIRE(application->set_track_input_monitor("input-track", false));
    REQUIRE(application->track_input_monitor_enabled("input-track") == false);
    REQUIRE(application->stop());
}
