#include "audio/audio_input_recorder.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <ostream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace vmsound::audio {
namespace {

std::atomic<std::uint64_t> staging_sequence{1U};
constexpr std::uint64_t maximum_riff_data_bytes =
    static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) - 36U;

void write_u16(std::ostream& stream, std::uint16_t value) {
    const char bytes[2]{
        static_cast<char>(value & 0xFFU),
        static_cast<char>((value >> 8U) & 0xFFU)
    };
    stream.write(bytes, 2);
}

void write_u32(std::ostream& stream, std::uint32_t value) {
    const char bytes[4]{
        static_cast<char>(value & 0xFFU),
        static_cast<char>((value >> 8U) & 0xFFU),
        static_cast<char>((value >> 16U) & 0xFFU),
        static_cast<char>((value >> 24U) & 0xFFU)
    };
    stream.write(bytes, 4);
}

void write_wav_header(
    std::ostream& stream,
    std::uint32_t sample_rate,
    std::uint32_t channels,
    std::uint32_t data_bytes) {
    const auto block_align = static_cast<std::uint16_t>(channels * sizeof(float));
    const auto byte_rate = sample_rate * static_cast<std::uint32_t>(block_align);

    stream.write("RIFF", 4);
    write_u32(stream, 36U + data_bytes);
    stream.write("WAVE", 4);
    stream.write("fmt ", 4);
    write_u32(stream, 16U);
    write_u16(stream, 3U); // WAVE_FORMAT_IEEE_FLOAT
    write_u16(stream, static_cast<std::uint16_t>(channels));
    write_u32(stream, sample_rate);
    write_u32(stream, byte_rate);
    write_u16(stream, block_align);
    write_u16(stream, 32U);
    stream.write("data", 4);
    write_u32(stream, data_bytes);
}

[[nodiscard]] bool has_wav_extension(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    std::transform(
        extension.begin(), extension.end(), extension.begin(),
        [](unsigned char value) {
            return static_cast<char>(std::tolower(value));
        });
    return extension == ".wav";
}

[[nodiscard]] bool publish_without_replace(
    const std::filesystem::path& temporary_file,
    const std::filesystem::path& destination,
    std::error_code& error) {
#ifdef _WIN32
    if (MoveFileW(temporary_file.c_str(), destination.c_str()) != 0) {
        error.clear();
        return true;
    }
    error = std::error_code(
        static_cast<int>(GetLastError()), std::system_category());
    return false;
#else
    // create_hard_link has atomic no-replace semantics. The staging file and
    // destination share a directory/filesystem, so publication cannot cross volumes.
    std::filesystem::create_hard_link(temporary_file, destination, error);
    if (error) return false;
    std::error_code ignored;
    std::filesystem::remove(temporary_file, ignored);
    return true;
#endif
}

} // namespace

AudioInputRecorder::~AudioInputRecorder() {
    if (has_session()) {
        (void)stop();
    }
}

core::Result<void> AudioInputRecorder::start(
    const std::filesystem::path& destination,
    std::uint32_t sample_rate,
    std::uint32_t channel_count) {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
    using core::ErrorCode;
    using core::Result;

    if (has_session() || worker_.joinable()) {
        return Result<void>::failure(
            ErrorCode::InvalidState,
            "The audio input recorder already owns an active or unfinalized take.");
    }
    if (destination.empty() || destination.filename().empty() ||
        !has_wav_extension(destination)) {
        return Result<void>::failure(
            ErrorCode::InvalidArgument,
            "Recording destination must be a file path with a .wav extension.");
    }
    if (sample_rate < 8000U || sample_rate > 384000U ||
        channel_count == 0U || channel_count > maximum_channels) {
        return Result<void>::failure(
            ErrorCode::Validation,
            "Recording supports 8000-384000 Hz and one or two input channels.");
    }

    std::error_code error;
    auto absolute_destination = std::filesystem::absolute(destination, error);
    if (error) {
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to resolve recording destination: " + error.message());
    }
    absolute_destination = absolute_destination.lexically_normal();

    auto parent = absolute_destination.parent_path();
    if (parent.empty()) parent = std::filesystem::current_path(error);
    if (error || !std::filesystem::is_directory(parent, error) || error) {
        return Result<void>::failure(
            ErrorCode::Io,
            "Recording destination directory does not exist or is inaccessible.");
    }
    if (std::filesystem::exists(absolute_destination, error) || error) {
        return Result<void>::failure(
            ErrorCode::Io,
            error ? "Unable to inspect recording destination: " + error.message()
                  : "Recording refuses to overwrite an existing file.");
    }

    try {
        queue_ = std::make_unique<CaptureBlock[]>(queue_capacity);
    } catch (const std::bad_alloc&) {
        return Result<void>::failure(
            ErrorCode::Internal,
            "Insufficient memory to allocate the real-time recording queue.");
    }

    staging_directory_.clear();
    for (std::uint32_t attempt = 0U; attempt < 32U; ++attempt) {
        const auto sequence = staging_sequence.fetch_add(1U, std::memory_order_relaxed);
        auto candidate = parent /
            (".vmsound-recording-" + std::to_string(sequence));
        error.clear();
        if (std::filesystem::create_directory(candidate, error)) {
            staging_directory_ = std::move(candidate);
            break;
        }
        if (error && error != std::errc::file_exists) {
            return Result<void>::failure(
                ErrorCode::Io,
                "Unable to create private recording staging directory: " +
                    error.message());
        }
    }
    if (staging_directory_.empty()) {
        queue_.reset();
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to allocate a unique recording staging directory.");
    }

    destination_file_ = std::move(absolute_destination);

#ifndef _WIN32
    std::filesystem::permissions(
        staging_directory_,
        std::filesystem::perms::owner_all,
        std::filesystem::perm_options::replace,
        error);
    if (error) {
        cleanup_staging();
        destination_file_.clear();
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to restrict recording staging-directory permissions: " +
                error.message());
    }
#endif

    temporary_file_ = staging_directory_ / "capture.part";
    output_stream_.open(
        temporary_file_, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!output_stream_) {
        cleanup_staging();
        destination_file_.clear();
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to create the temporary recording file.");
    }

    sample_rate_ = sample_rate;
    channel_count_ = channel_count;
    write_wav_header(output_stream_, sample_rate_, channel_count_, 0U);
    output_stream_.flush();
    if (!output_stream_) {
        output_stream_.close();
        cleanup_staging();
        destination_file_.clear();
        return Result<void>::failure(
            ErrorCode::Io,
            "Unable to initialize the temporary WAV header.");
    }

    write_index_.store(0U, std::memory_order_relaxed);
    read_index_.store(0U, std::memory_order_relaxed);
    dropped_frames_.store(0U, std::memory_order_relaxed);
    active_capture_calls_.store(0U, std::memory_order_relaxed);
    stop_requested_.store(false, std::memory_order_relaxed);
    worker_failed_.store(false, std::memory_order_relaxed);
    input_discontinuity_detected_.store(false, std::memory_order_relaxed);
    backend_failure_detected_.store(false, std::memory_order_relaxed);
    written_frames_ = 0U;
    written_bytes_ = 0U;
    worker_error_.clear();

    try {
        worker_ = std::thread(&AudioInputRecorder::writer_loop, this);
    } catch (...) {
        output_stream_.close();
        cleanup_staging();
        destination_file_.clear();
        return Result<void>::failure(
            ErrorCode::Internal,
            "Unable to start the recording writer thread.");
    }

    session_active_.store(true, std::memory_order_release);
    accepting_.store(true, std::memory_order_release);
    return Result<void>::success();
}

void AudioInputRecorder::capture(const AudioProcessContext& context) noexcept {
    if (context.frame_count == 0U) return;

    active_capture_calls_.fetch_add(1U, std::memory_order_seq_cst);
    if (!accepting_.load(std::memory_order_seq_cst)) {
        active_capture_calls_.fetch_sub(1U, std::memory_order_seq_cst);
        return;
    }

    if (backend_failure_detected_.load(std::memory_order_acquire)) {
        active_capture_calls_.fetch_sub(1U, std::memory_order_seq_cst);
        return;
    }

    if (context.input_discontinuity ||
        input_discontinuity_detected_.load(std::memory_order_acquire)) {
        input_discontinuity_detected_.store(true, std::memory_order_release);
        active_capture_calls_.fetch_sub(1U, std::memory_order_seq_cst);
        return;
    }

    if (context.input_channels == nullptr ||
        context.input_channel_count != channel_count_ ||
        context.sample_rate != static_cast<double>(sample_rate_)) {
        dropped_frames_.fetch_add(context.frame_count, std::memory_order_relaxed);
        active_capture_calls_.fetch_sub(1U, std::memory_order_seq_cst);
        return;
    }

    for (std::uint32_t channel = 0U; channel < channel_count_; ++channel) {
        if (context.input_channels[channel] == nullptr) {
            dropped_frames_.fetch_add(context.frame_count, std::memory_order_relaxed);
            active_capture_calls_.fetch_sub(1U, std::memory_order_seq_cst);
            return;
        }
    }

    const auto total_frames = static_cast<std::size_t>(context.frame_count);
    constexpr std::size_t maximum_frames_per_callback =
        maximum_block_frames * queue_capacity;
    const auto frames_to_copy = std::min(total_frames, maximum_frames_per_callback);

    std::size_t frame_offset = 0U;
    while (frame_offset < frames_to_copy) {
        const auto frames = std::min(
            maximum_block_frames, frames_to_copy - frame_offset);
        const auto write = write_index_.load(std::memory_order_relaxed);
        const auto read = read_index_.load(std::memory_order_acquire);

        if (write - read >= queue_capacity) {
            dropped_frames_.fetch_add(
                static_cast<std::uint64_t>(frames), std::memory_order_relaxed);
            frame_offset += frames;
            continue;
        }

        auto& block = queue_[static_cast<std::size_t>(write % queue_capacity)];
        block.frame_count = static_cast<std::uint32_t>(frames);
        for (std::size_t frame = 0U; frame < frames; ++frame) {
            for (std::uint32_t channel = 0U; channel < channel_count_; ++channel) {
                const float sample = context.input_channels[channel][frame_offset + frame];
                block.samples[frame * channel_count_ + channel] =
                    std::isfinite(sample) ? sample : 0.0F;
            }
        }

        write_index_.store(write + 1U, std::memory_order_release);
        frame_offset += frames;
    }

    if (frames_to_copy < total_frames) {
        dropped_frames_.fetch_add(
            static_cast<std::uint64_t>(total_frames - frames_to_copy),
            std::memory_order_relaxed);
    }
    active_capture_calls_.fetch_sub(1U, std::memory_order_seq_cst);
}

core::Result<AudioRecordingResult> AudioInputRecorder::stop() {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
    using core::ErrorCode;
    using core::Result;

    if (!session_active_.load(std::memory_order_acquire)) {
        return Result<AudioRecordingResult>::failure(
            ErrorCode::InvalidState,
            "There is no active recording session to stop.");
    }

    accepting_.store(false, std::memory_order_seq_cst);
    while (active_capture_calls_.load(std::memory_order_seq_cst) != 0U) {
        std::this_thread::yield();
    }
    stop_requested_.store(true, std::memory_order_release);
    if (worker_.joinable()) worker_.join();
    session_active_.store(false, std::memory_order_release);

    if (worker_failed_.load(std::memory_order_acquire) || !worker_error_.empty()) {
        const auto message = worker_error_.empty()
            ? std::string("Recording writer failed before the take could be finalized.")
            : worker_error_;
        cleanup_staging();
        destination_file_.clear();
        return Result<AudioRecordingResult>::failure(ErrorCode::Io, message);
    }

    if (backend_failure_detected_.load(std::memory_order_acquire)) {
        cleanup_staging();
        destination_file_.clear();
        return Result<AudioRecordingResult>::failure(
            ErrorCode::Backend,
            "Recording discarded because the audio engine failed or the render endpoint became unavailable. "
            "The take could not be guaranteed complete and was not published.");
    }

    if (input_discontinuity_detected_.load(std::memory_order_acquire)) {
        cleanup_staging();
        destination_file_.clear();
        return Result<AudioRecordingResult>::failure(
            ErrorCode::Io,
            "Recording discarded because WASAPI reported a capture data discontinuity. "
            "The take cannot be guaranteed gap-free and was not published.");
    }

    const auto dropped = dropped_frames_.load(std::memory_order_acquire);
    if (dropped != 0U) {
        cleanup_staging();
        destination_file_.clear();
        return Result<AudioRecordingResult>::failure(
            ErrorCode::Io,
            "Recording discarded because the real-time capture queue overflowed; " +
                std::to_string(dropped) + " frames were lost.");
    }

    std::error_code publish_error;
    if (!publish_without_replace(
            temporary_file_, destination_file_, publish_error)) {
        const auto message =
            "Unable to publish recording without replacing an existing file: " +
            publish_error.message();
        cleanup_staging();
        destination_file_.clear();
        return Result<AudioRecordingResult>::failure(ErrorCode::Io, message);
    }

    auto result = AudioRecordingResult{
        destination_file_,
        sample_rate_,
        channel_count_,
        written_frames_,
        written_bytes_,
        dropped
    };
    cleanup_staging();
    destination_file_.clear();
    return Result<AudioRecordingResult>::success(std::move(result));
}

void AudioInputRecorder::writer_loop() noexcept {
    try {
        for (;;) {
            const auto read = read_index_.load(std::memory_order_relaxed);
            const auto write = write_index_.load(std::memory_order_acquire);
            if (read != write) {
                const auto& block =
                    queue_[static_cast<std::size_t>(read % queue_capacity)];
                const auto sample_count =
                    static_cast<std::size_t>(block.frame_count) * channel_count_;
                const auto byte_count =
                    static_cast<std::uint64_t>(sample_count * sizeof(float));

                if (written_bytes_ > maximum_riff_data_bytes - byte_count) {
                    worker_error_ = "Recording exceeded the 4 GiB RIFF/WAV size limit.";
                    worker_failed_.store(true, std::memory_order_release);
                    accepting_.store(false, std::memory_order_release);
                    break;
                }

                output_stream_.write(
                    reinterpret_cast<const char*>(block.samples.data()),
                    static_cast<std::streamsize>(byte_count));
                if (!output_stream_) {
                    worker_error_ = "A disk write failed while recording audio.";
                    worker_failed_.store(true, std::memory_order_release);
                    accepting_.store(false, std::memory_order_release);
                    break;
                }

                written_frames_ += block.frame_count;
                written_bytes_ += byte_count;
                read_index_.store(read + 1U, std::memory_order_release);
                continue;
            }

            if (stop_requested_.load(std::memory_order_acquire) &&
                active_capture_calls_.load(std::memory_order_seq_cst) == 0U) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        if (worker_failed_.load(std::memory_order_acquire)) return;

        const auto dropped = dropped_frames_.load(std::memory_order_acquire);
        if (dropped != 0U) {
            worker_error_ =
                "Recording discarded because the real-time capture queue overflowed; " +
                std::to_string(dropped) + " frames were lost.";
            worker_failed_.store(true, std::memory_order_release);
            return;
        }

        output_stream_.seekp(0, std::ios::beg);
        write_wav_header(
            output_stream_,
            sample_rate_,
            channel_count_,
            static_cast<std::uint32_t>(written_bytes_));
        output_stream_.flush();
        if (!output_stream_) {
            worker_error_ = "Unable to finalize the recording WAV header.";
            worker_failed_.store(true, std::memory_order_release);
            return;
        }
        output_stream_.close();
        if (output_stream_.fail()) {
            worker_error_ = "Unable to close the finalized recording WAV file.";
            worker_failed_.store(true, std::memory_order_release);
            return;
        }

        // Publishing is deliberately owned by stop(), after it has joined this
        // worker and checked capture continuity / queue overflow. A compromised
        // take must never race ahead and appear as a valid destination WAV.
    } catch (...) {
        worker_failed_.store(true, std::memory_order_release);
        accepting_.store(false, std::memory_order_release);
    }
}

void AudioInputRecorder::cleanup_staging() noexcept {
    if (output_stream_.is_open()) output_stream_.close();
    queue_.reset();

    std::error_code ignored;
    if (!staging_directory_.empty()) {
        std::filesystem::remove_all(staging_directory_, ignored);
    }
    staging_directory_.clear();
    temporary_file_.clear();
}

} // namespace vmsound::audio
