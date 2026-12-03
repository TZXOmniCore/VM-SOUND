#include "app/audio_application.hpp"
#include "audio/clip_playback_processor.hpp"
#include "audio/wav_decoder.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>
#include <utility>

int wmain(int argc, wchar_t* argv[]) {
    if (argc != 2) {
        std::wcerr << L"Usage: vmsound_wav_playback_smoke <file.wav>\n";
        return 2;
    }

    const std::filesystem::path input_path(argv[1]);
    auto decoded = vmsound::audio::decode_wav_file(input_path);
    if (!decoded) {
        std::cerr << "WAV import failed: " << decoded.error().message << '\n';
        return 1;
    }

    const auto sample_rate = decoded.value().sample_rate;
    const auto channels = decoded.value().channel_count;
    const auto frame_count = decoded.value().frame_count;
    auto playback_result = vmsound::audio::AudioClipPlaybackProcessor::create(
        std::move(decoded).value());
    if (!playback_result) {
        std::cerr << "Playback processor creation failed: "
                  << playback_result.error().message << '\n';
        return 1;
    }

    auto playback = std::move(playback_result).value();
    auto* playback_view = playback.get();

    const vmsound::audio::AudioDeviceConfig config{
        static_cast<double>(sample_rate),
        256U,
        0U,
        2U
    };

    auto application_result = vmsound::app::AudioApplication::create_default(
        std::move(playback), config);
    if (!application_result) {
        std::cerr << "Audio application composition failed: "
                  << application_result.error().message << '\n';
        return 1;
    }

    auto application = std::move(application_result).value();

    std::wcout << L"File: " << input_path.filename().wstring() << L"\n"
               << L"Sample rate: " << sample_rate << L" Hz\n"
               << L"Channels: " << channels << L"\n"
               << L"Frames: " << frame_count << L"\n"
               << L"Duration: " << playback_view->duration_seconds() << L" s\n";

    const auto started = application->start();
    if (!started) {
        std::cerr << "Audio device start failed: " << started.error().message << '\n';
        return 1;
    }

    const auto play_result = playback_view->play();
    if (!play_result) {
        (void)application->stop();
        std::cerr << "Playback start failed: " << play_result.error().message << '\n';
        return 1;
    }

    std::wcout << L"Playing through the default Windows output device...\n";
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::duration<double>(playback_view->duration_seconds() + 10.0);
    while (playback_view->state() == vmsound::audio::ClipPlaybackState::Playing &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    const bool finished =
        playback_view->state() == vmsound::audio::ClipPlaybackState::Finished;
    const auto stopped = application->stop();
    if (!stopped) {
        std::cerr << "Audio device stop failed: " << stopped.error().message << '\n';
        return 1;
    }

    if (!finished) {
        std::cerr << "Playback did not reach end-of-file before the timeout.\n";
        return 1;
    }

    std::wcout << L"Playback completed successfully.\n";
    return 0;
}
