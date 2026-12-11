#pragma once

#include "audio/audio_engine.hpp"
#include "audio/wav_decoder.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vmsound::audio {

enum class ClipPlaybackState : std::uint8_t {
    Stopped,
    Playing,
    Paused,
    Starting,  // Control-thread restart hand-off; callbacks emit silence until frame zero is queued.
    Finishing, // Internal hand-off state used while EOF competes with a control-thread seek.
    Finished
};

// Plays one fully decoded, immutable mono or stereo clip. Multichannel clips
// are rejected until channel-layout-aware downmix is implemented. Construct/load
// clips on a control or worker thread. prepare(), lifecycle and seek methods are control-thread
// operations and must be serialized with each other. prepare() is only valid while the callback
// is quiescent; AudioEngine enforces this by calling it before backend start. process() is the
// only audio-thread entry.
class AudioClipPlaybackProcessor final : public IAudioProcessor {
public:
    [[nodiscard]] static core::Result<std::unique_ptr<AudioClipPlaybackProcessor>> create(
        DecodedAudioClip clip);
    [[nodiscard]] static core::Result<std::unique_ptr<AudioClipPlaybackProcessor>> create(
        std::shared_ptr<const DecodedAudioClip> clip);

    AudioClipPlaybackProcessor(const AudioClipPlaybackProcessor&) = delete;
    AudioClipPlaybackProcessor& operator=(const AudioClipPlaybackProcessor&) = delete;

    // Builds the immutable polyphase resampling table on the control thread.
    // AudioEngine calls this with the negotiated device format before playback starts.
    [[nodiscard]] core::Result<void> prepare(const AudioDeviceConfig& config) override;
    void release() noexcept override;

    [[nodiscard]] core::Result<void> play();
    [[nodiscard]] core::Result<void> pause();
    void stop() noexcept;
    [[nodiscard]] core::Result<void> seek_to_frame(std::size_t frame);

    [[nodiscard]] ClipPlaybackState state() const noexcept {
        return state_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::size_t position_frames() const noexcept;
    [[nodiscard]] std::size_t duration_frames() const noexcept {
        return clip_->frame_count;
    }
    [[nodiscard]] std::uint32_t source_sample_rate() const noexcept {
        return clip_->sample_rate;
    }

    // Renders a region segment from an absolute source-frame position without
    // changing the user-facing transport state or published playback position.
    // Audio-thread only; the clip must have been prepared for context.sample_rate.
    void process_from_frame(
        const AudioProcessContext& context,
        double source_frame_position) noexcept;
    // Region rendering clamps FIR edge replication to [source_start_frame, source_end_frame).
    void process_from_frame(
        const AudioProcessContext& context,
        double source_frame_position,
        std::size_t source_start_frame,
        std::size_t source_end_frame) noexcept;
    [[nodiscard]] double duration_seconds() const noexcept;

    // Real-time safe: no allocations, locks, I/O, logging or exceptions.
    // Uses a precomputed 64-to-2048-tap Blackman-windowed sinc table for sample-rate conversion.
    void process(const AudioProcessContext& context) noexcept override;

private:
    explicit AudioClipPlaybackProcessor(std::shared_ptr<const DecodedAudioClip> clip) noexcept;

    void request_seek(std::size_t frame) noexcept;
    void resume_after_accepted_seek() noexcept;
    [[nodiscard]] std::uint64_t apply_pending_seek() noexcept;
    void publish_position(std::uint64_t request_sequence) noexcept;
    void clear_output(const AudioProcessContext& context) const noexcept;
    void render_frames(
        const AudioProcessContext& context,
        double source_frames_per_output_frame,
        std::size_t source_start_frame,
        std::size_t source_end_frame) noexcept;
    void render_frame(
        const AudioProcessContext& context,
        std::uint32_t output_frame,
        std::size_t source_start_frame,
        std::size_t source_end_frame) noexcept;
    [[nodiscard]] float filtered_source_sample(
        std::size_t first_frame,
        std::size_t phase_index,
        std::uint32_t source_channel,
        std::size_t source_start_frame,
        std::size_t source_end_frame) const noexcept;

    std::shared_ptr<const DecodedAudioClip> clip_;
    std::vector<float> resampler_coefficients_;
    std::size_t resampler_tap_count_{0U};
    std::size_t resampler_left_taps_{0U};
    double prepared_output_sample_rate_{0.0};
    std::atomic<ClipPlaybackState> state_{ClipPlaybackState::Stopped};
    std::atomic<std::size_t> position_frames_{0U};

    // A sequence/target pair transfers seek requests to the audio thread without
    // locking. cursor_frames_ and applied_seek_sequence_ are audio-thread-only.
    std::atomic<std::size_t> requested_seek_frame_{0U};
    std::atomic<std::uint64_t> seek_sequence_{0U};
    std::uint64_t applied_seek_sequence_{0U};
    double cursor_frames_{0.0};
};

} // namespace vmsound::audio
