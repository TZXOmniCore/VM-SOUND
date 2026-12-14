#pragma once

#include "audio/audio_engine.hpp"
#include "audio/clip_playback_processor.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vmsound::audio {

static_assert(std::atomic<bool>::is_always_lock_free,
              "Timeline transport requires lock-free boolean atomics.");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Timeline frame publication requires lock-free 64-bit atomics.");

// A non-destructive, frame-addressed timeline source for one track.
// Region positions/lengths are expressed in project-sample frames. Source clips
// are shared immutable decoded assets; regions referencing the same asset also
// share one prepared playback/resampler instance, while scratch buffers remain
// region-local for overlap summing.
enum class TimelinePlaybackState : std::uint8_t {
    Stopped,
    Playing,
    Paused,
    Starting,
    Finishing,
    Finished
};

static_assert(std::atomic<TimelinePlaybackState>::is_always_lock_free,
              "Timeline playback state requires lock-free enum atomics.");

class AudioTimelineTrackProcessor final : public IAudioProcessor {
public:
    static constexpr std::size_t maximum_regions = 64U;
    static constexpr std::uint64_t maximum_timeline_frame = (1ULL << 52U);

    explicit AudioTimelineTrackProcessor(std::uint32_t project_sample_rate) noexcept;

    AudioTimelineTrackProcessor(const AudioTimelineTrackProcessor&) = delete;
    AudioTimelineTrackProcessor& operator=(const AudioTimelineTrackProcessor&) = delete;

    [[nodiscard]] core::Result<std::size_t> add_region(
        std::shared_ptr<const DecodedAudioClip> clip,
        std::uint64_t timeline_start_frame,
        std::uint64_t source_start_frame,
        std::uint64_t timeline_length_frames,
        float gain_db = 0.0F,
        std::uint64_t fade_in_frames = 0U,
        std::uint64_t fade_out_frames = 0U);

    [[nodiscard]] core::Result<void> remove_region(std::size_t index);

    [[nodiscard]] core::Result<void> prepare(const AudioDeviceConfig& config) override;
    void release() noexcept override;

    [[nodiscard]] core::Result<void> play();
    [[nodiscard]] core::Result<void> pause();
    void stop() noexcept;
    [[nodiscard]] core::Result<void> seek_to_frame(std::uint64_t frame);

    [[nodiscard]] std::size_t region_count() const noexcept { return region_count_; }
    [[nodiscard]] std::uint32_t project_sample_rate() const noexcept {
        return project_sample_rate_;
    }
    [[nodiscard]] std::uint64_t duration_frames() const noexcept {
        return duration_frames_;
    }
    [[nodiscard]] std::uint64_t position_frames() const noexcept {
        return position_frames_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_prepared() const noexcept { return prepared_; }
    [[nodiscard]] bool is_mono_output() const noexcept override;
    [[nodiscard]] bool is_playing() const noexcept {
        return state_.load(std::memory_order_acquire) == TimelinePlaybackState::Playing;
    }
    [[nodiscard]] TimelinePlaybackState state() const noexcept {
        return state_.load(std::memory_order_acquire);
    }

    // Real-time contract: scans a fixed region array, uses only prepare()-allocated
    // buffers, performs no file access, allocation, locking or exception handling.
    void process(const AudioProcessContext& context) noexcept override;

private:
    struct RegionNode final {
        std::shared_ptr<const DecodedAudioClip> asset;
        std::shared_ptr<AudioClipPlaybackProcessor> playback;
        std::uint64_t timeline_start_frame{0U};
        std::uint64_t source_start_frame{0U};
        std::size_t source_end_frame{0U}; // Exclusive, rounded up in source frames.
        std::uint64_t timeline_length_frames{0U};
        float gain_linear{1.0F};
        std::uint64_t fade_in_frames{0U};
        std::uint64_t fade_out_frames{0U};
        std::array<std::vector<float>, 2U> scratch;
        std::array<float*, 2U> output_channels{nullptr, nullptr};
    };

    void request_seek(std::uint64_t frame) noexcept;
    void apply_pending_seek() noexcept;
    void publish_position() noexcept;
    void clear_output(const AudioProcessContext& context) const noexcept;
    void render_chunk(
        const AudioProcessContext& context,
        std::uint32_t output_offset,
        std::uint32_t frame_count,
        double timeline_start_frame) noexcept;

    std::array<RegionNode, maximum_regions> regions_{};
    std::size_t region_count_{0U};
    std::size_t prepared_region_count_{0U};
    std::uint32_t project_sample_rate_{48000U};
    AudioDeviceConfig prepared_config_{};
    std::uint64_t duration_frames_{0U};
    std::atomic<std::uint64_t> position_frames_{0U};
    std::atomic<std::uint64_t> requested_seek_frame_{0U};
    std::atomic<std::uint64_t> seek_sequence_{0U};
    std::uint64_t applied_seek_sequence_{0U}; // Audio-thread-only.
    double timeline_cursor_frames_{0.0}; // Audio-thread-only.
    std::atomic<TimelinePlaybackState> state_{TimelinePlaybackState::Stopped};
    bool mono_output_{true}; // Derived on the control thread; true for an empty/silent track.
    bool prepared_{false}; // Immutable while callback delivery is active.
};

} // namespace vmsound::audio
