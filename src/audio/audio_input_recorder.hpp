#pragma once

#include "audio/audio_engine.hpp"
#include "core/result.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace vmsound::audio {

struct AudioRecordingResult final {
    std::filesystem::path output_file;
    std::uint32_t sample_rate{0U};
    std::uint32_t channel_count{0U};
    std::uint64_t frame_count{0U};
    std::uint64_t data_bytes{0U};
    std::uint64_t dropped_frames{0U};
};

// Captures float input samples from the real-time graph and writes a
// non-destructive source WAV on a dedicated worker thread. capture() is
// bounded, allocation-free and lock-free; file I/O never runs on the callback.
class AudioInputRecorder final {
public:
    static constexpr std::size_t maximum_block_frames = 8192U;
    static constexpr std::uint32_t maximum_channels = 2U;

    AudioInputRecorder() = default;
    ~AudioInputRecorder();

    AudioInputRecorder(const AudioInputRecorder&) = delete;
    AudioInputRecorder& operator=(const AudioInputRecorder&) = delete;

    [[nodiscard]] core::Result<void> start(
        const std::filesystem::path& destination,
        std::uint32_t sample_rate,
        std::uint32_t channel_count);

    // May be called only by the single audio callback producer. Input samples
    // are copied into a preallocated SPSC queue; a queue overrun invalidates
    // the take instead of silently publishing a file with missing audio.
    void capture(const AudioProcessContext& context) noexcept;

    // Marks the current take unusable when the owning audio engine or render
    // endpoint fails. The final WAV is discarded by stop(), never published.
    void invalidate_due_to_backend_failure() noexcept {
        backend_failure_detected_.store(true, std::memory_order_release);
    }

    // The graph must detach the sink and quiesce its callback capture tap before
    // stop() releases queue storage. Direct users must provide the same guarantee.
    // Stops accepting data, drains the queue, finalizes WAV and publishes without replacement.
    [[nodiscard]] core::Result<AudioRecordingResult> stop();

    [[nodiscard]] bool is_recording() const noexcept {
        return accepting_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool has_session() const noexcept {
        return session_active_.load(std::memory_order_acquire);
    }

private:
    static constexpr std::size_t queue_capacity = 16U;

    struct alignas(64) CaptureBlock final {
        std::uint32_t frame_count{0U};
        std::array<float, maximum_block_frames * maximum_channels> samples{};
    };

    void writer_loop() noexcept;
    void cleanup_staging() noexcept;

    // Serializes control-thread start/stop operations. The audio callback never takes this mutex.
    std::mutex lifecycle_mutex_;
    std::unique_ptr<CaptureBlock[]> queue_;
    alignas(64) std::atomic<std::uint64_t> write_index_{0U};
    alignas(64) std::atomic<std::uint64_t> read_index_{0U};
    std::atomic<std::uint64_t> dropped_frames_{0U};
    std::atomic<std::uint32_t> active_capture_calls_{0U};
    std::atomic<bool> accepting_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> session_active_{false};
    std::atomic<bool> worker_failed_{false};
    std::atomic<bool> input_discontinuity_detected_{false};
    std::atomic<bool> backend_failure_detected_{false};

    std::uint32_t sample_rate_{0U};
    std::uint32_t channel_count_{0U};
    std::filesystem::path destination_file_;
    std::filesystem::path staging_directory_;
    std::filesystem::path temporary_file_;
    std::ofstream output_stream_;
    std::thread worker_;
    std::uint64_t written_frames_{0U};
    std::uint64_t written_bytes_{0U};
    std::string worker_error_;
};

static_assert(std::atomic<bool>::is_always_lock_free,
              "Audio recording integrity flags must be lock-free.");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Audio recording queue indices must be lock-free.");
static_assert(std::atomic<AudioInputRecorder*>::is_always_lock_free,
              "Audio graph capture publication must be lock-free.");

} // namespace vmsound::audio
