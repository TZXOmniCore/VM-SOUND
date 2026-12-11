#include "app/audio_application.hpp"
#include "audio/clip_playback_processor.hpp"
#include "audio/wav_decoder.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>
#include <utility>

namespace {

template <typename Value>
[[nodiscard]] bool succeeded(
    const vmsound::core::Result<Value>& result,
    const char* operation) {
    if (result) return true;
    std::cerr << operation << ": " << result.error().message << '\n';
    return false;
}

[[nodiscard]] bool is_playback_active(
    vmsound::audio::ClipPlaybackState state) noexcept {
    return state == vmsound::audio::ClipPlaybackState::Playing ||
        state == vmsound::audio::ClipPlaybackState::Finishing;
}

enum class PlaybackWaitResult {
    Finished,
    BackendFailed,
    TimedOut
};

[[nodiscard]] PlaybackWaitResult wait_for_playback(
    const vmsound::audio::AudioClipPlaybackProcessor& playback,
    const vmsound::app::AudioApplication& application) {
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::duration<double>(playback.duration_seconds() + 10.0);
    auto state = playback.state();
    while (is_playback_active(state) && std::chrono::steady_clock::now() < deadline) {
        if (application.audio_state() == vmsound::audio::AudioEngineState::Failed) {
            return PlaybackWaitResult::BackendFailed;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        state = playback.state();
    }
    if (application.audio_state() == vmsound::audio::AudioEngineState::Failed) {
        return PlaybackWaitResult::BackendFailed;
    }
    return state == vmsound::audio::ClipPlaybackState::Finished
        ? PlaybackWaitResult::Finished
        : PlaybackWaitResult::TimedOut;
}

void wait_for_render_buffer_drain(
    const vmsound::audio::AudioDeviceConfig& active_config) {
    const auto buffered_seconds =
        static_cast<double>(active_config.block_size) / active_config.sample_rate;
    const auto drain_time = std::chrono::duration<double>(buffered_seconds) +
        std::chrono::milliseconds(20);
    std::this_thread::sleep_for(drain_time);
}

[[nodiscard]] int play_wav_file(const std::filesystem::path& input_path) {
    auto decoded = vmsound::audio::decode_wav_file(input_path);
    if (!succeeded(decoded, "WAV import failed")) return 1;

    const auto sample_rate = decoded.value().sample_rate;
    const auto channels = decoded.value().channel_count;
    const auto frame_count = decoded.value().frame_count;
    auto playback_result = vmsound::audio::AudioClipPlaybackProcessor::create(
        std::move(decoded).value());
    if (!succeeded(playback_result, "Playback processor creation failed")) return 1;

    auto playback = std::move(playback_result).value();
    auto* playback_view = playback.get();
    const vmsound::audio::AudioDeviceConfig config{
        static_cast<double>(sample_rate), 256U, 0U, 2U
    };

    auto application_result = vmsound::app::AudioApplication::create_default(
        std::move(playback), config);
    if (!succeeded(application_result, "Audio application composition failed")) return 1;
    auto application = std::move(application_result).value();

    std::wcout << L"File: " << input_path.filename().wstring() << L"\n"
               << L"Sample rate: " << sample_rate << L" Hz\n"
               << L"Channels: " << channels << L"\n"
               << L"Frames: " << frame_count << L"\n"
               << L"Duration: " << playback_view->duration_seconds() << L" s\n";

    const auto started = application->start();
    if (!succeeded(started, "Audio device start failed")) return 1;

    const auto play_result = playback_view->play();
    if (!succeeded(play_result, "Playback start failed")) {
        (void)application->stop();
        return 1;
    }

    std::wcout << L"Playing through the default Windows output device...\n";
    const auto wait_result = wait_for_playback(*playback_view, *application);
    if (wait_result == PlaybackWaitResult::Finished) {
        wait_for_render_buffer_drain(application->audio_config());
    }
    const auto stopped = application->stop();
    if (!succeeded(stopped, "Audio device stop failed")) return 1;

    if (wait_result == PlaybackWaitResult::BackendFailed) {
        std::cerr << "Audio backend failed during WAV playback.\n";
        return 1;
    }
    if (wait_result == PlaybackWaitResult::TimedOut) {
        std::cerr << "Playback did not reach end-of-file before the timeout.\n";
        return 1;
    }

    std::wcout << L"Playback completed successfully.\n";
    return 0;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc != 2) {
        std::wcerr << L"Usage: vmsound_wav_playback_smoke <file.wav>\n";
        return 2;
    }
    return play_wav_file(std::filesystem::path(argv[1]));
}
