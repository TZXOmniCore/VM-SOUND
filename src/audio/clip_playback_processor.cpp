#include "audio/clip_playback_processor.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <new>
#include <string>
#include <utility>

namespace vmsound::audio {
namespace {

constexpr double minimum_output_sample_rate = 8000.0;
constexpr double maximum_output_sample_rate = 384000.0;

[[nodiscard]] bool is_valid_output_sample_rate(double sample_rate) noexcept {
    return std::isfinite(sample_rate) &&
        sample_rate >= minimum_output_sample_rate &&
        sample_rate <= maximum_output_sample_rate;
}

} // namespace

AudioClipPlaybackProcessor::AudioClipPlaybackProcessor(
    std::shared_ptr<const DecodedAudioClip> clip) noexcept
    : clip_(std::move(clip)) {}

core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>
AudioClipPlaybackProcessor::create(DecodedAudioClip clip) {
    if (!clip.is_valid()) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Validation,
            "Playback processor requires a valid decoded audio clip.");
    }
    if (clip.channel_count > 2U) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Validation,
            "Playback currently supports mono and stereo clips only; multichannel downmix is not implemented.");
    }

    try {
        auto immutable_clip = std::make_shared<const DecodedAudioClip>(std::move(clip));
        auto processor = std::unique_ptr<AudioClipPlaybackProcessor>(
            new AudioClipPlaybackProcessor(std::move(immutable_clip)));
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::success(
            std::move(processor));
    } catch (const std::bad_alloc&) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to create the clip playback processor.");
    } catch (const std::exception& exception) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to create clip playback processor: ") + exception.what());
    } catch (...) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Internal,
            "Unable to create clip playback processor due to an unknown exception.");
    }
}

core::Result<void> AudioClipPlaybackProcessor::play() {
    auto observed = state_.load(std::memory_order_acquire);
    for (;;) {
        if (observed == ClipPlaybackState::Playing) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState, "Audio clip is already playing.");
        }
        if (observed == ClipPlaybackState::Finishing ||
            observed == ClipPlaybackState::Starting) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState,
                "Audio clip is changing playback state; retry after the transition.");
        }

        if (observed == ClipPlaybackState::Paused) {
            if (state_.compare_exchange_weak(
                    observed,
                    ClipPlaybackState::Playing,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                return core::Result<void>::success();
            }
            continue;
        }

        // Claim the restart before queuing frame zero. A callback that races
        // with this operation sees Starting and emits silence; it cannot
        // publish EOF over a stale control-thread store to Playing.
        if (observed == ClipPlaybackState::Stopped ||
            observed == ClipPlaybackState::Finished) {
            if (!state_.compare_exchange_weak(
                    observed,
                    ClipPlaybackState::Starting,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                continue;
            }
            request_seek(0U);
            state_.store(ClipPlaybackState::Playing, std::memory_order_release);
            return core::Result<void>::success();
        }
    }
}

core::Result<void> AudioClipPlaybackProcessor::pause() {
    auto expected = ClipPlaybackState::Playing;
    const bool paused = state_.compare_exchange_strong(
        expected,
        ClipPlaybackState::Paused,
        std::memory_order_acq_rel,
        std::memory_order_acquire);
    if (!paused) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState, "Audio clip can only pause while playing.");
    }
    return core::Result<void>::success();
}

void AudioClipPlaybackProcessor::stop() noexcept {
    state_.store(ClipPlaybackState::Stopped, std::memory_order_release);
    request_seek(0U);
    position_frames_.store(0U, std::memory_order_release);
}

core::Result<void> AudioClipPlaybackProcessor::seek_to_frame(std::size_t frame) {
    if (frame > clip_->frame_count) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument, "Seek frame is beyond the end of the audio clip.");
    }

    const auto current = state_.load(std::memory_order_acquire);
    const bool can_seek =
        current == ClipPlaybackState::Playing ||
        current == ClipPlaybackState::Paused ||
        current == ClipPlaybackState::Finishing;
    if (!can_seek) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState, "Audio clip can only seek while playing or paused.");
    }

    request_seek(frame);
    resume_after_accepted_seek();
    return core::Result<void>::success();
}

std::size_t AudioClipPlaybackProcessor::position_frames() const noexcept {
    if (state_.load(std::memory_order_acquire) == ClipPlaybackState::Stopped) {
        return 0U;
    }
    return position_frames_.load(std::memory_order_acquire);
}

double AudioClipPlaybackProcessor::duration_seconds() const noexcept {
    return static_cast<double>(clip_->frame_count) /
        static_cast<double>(clip_->sample_rate);
}

void AudioClipPlaybackProcessor::request_seek(std::size_t frame) noexcept {
    requested_seek_frame_.store(frame, std::memory_order_relaxed);
    seek_sequence_.fetch_add(1U, std::memory_order_release);
}

void AudioClipPlaybackProcessor::resume_after_accepted_seek() noexcept {
    auto observed = state_.load(std::memory_order_acquire);
    while (observed == ClipPlaybackState::Finishing ||
           observed == ClipPlaybackState::Finished) {
        if (state_.compare_exchange_weak(
                observed,
                ClipPlaybackState::Playing,
                std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            return;
        }
    }
}

std::uint64_t AudioClipPlaybackProcessor::apply_pending_seek() noexcept {
    const auto request_sequence = seek_sequence_.load(std::memory_order_acquire);
    if (request_sequence != applied_seek_sequence_) {
        cursor_frames_ = static_cast<double>(
            requested_seek_frame_.load(std::memory_order_relaxed));
        applied_seek_sequence_ = request_sequence;
    }
    return request_sequence;
}

void AudioClipPlaybackProcessor::publish_position(
    std::uint64_t request_sequence) noexcept {
    if (seek_sequence_.load(std::memory_order_acquire) != request_sequence) return;

    const auto total_frames = clip_->frame_count;
    if (cursor_frames_ >= static_cast<double>(total_frames)) {
        cursor_frames_ = static_cast<double>(total_frames);

        // Publish Finishing before the final sequence check. A seek accepted
        // during this window can atomically restore Playing, so EOF cannot
        // overwrite a control-thread request that already returned success.
        auto expected = ClipPlaybackState::Playing;
        if (state_.compare_exchange_strong(
                expected,
                ClipPlaybackState::Finishing,
                std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            const auto final_state =
                seek_sequence_.load(std::memory_order_acquire) == request_sequence
                    ? ClipPlaybackState::Finished
                    : ClipPlaybackState::Playing;
            expected = ClipPlaybackState::Finishing;
            (void)state_.compare_exchange_strong(
                expected,
                final_state,
                std::memory_order_acq_rel,
                std::memory_order_acquire);
        }
    }

    if (seek_sequence_.load(std::memory_order_acquire) != request_sequence) return;
    const auto bounded_position = std::min(
        static_cast<std::size_t>(cursor_frames_), total_frames);
    position_frames_.store(bounded_position, std::memory_order_release);
}

void AudioClipPlaybackProcessor::clear_output(
    const AudioProcessContext& context) const noexcept {
    if (context.output_channels == nullptr) return;

    for (std::uint32_t channel = 0; channel < context.output_channel_count; ++channel) {
        auto* output = context.output_channels[channel];
        if (output != nullptr) {
            std::fill_n(output, context.frame_count, 0.0F);
        }
    }
}

float AudioClipPlaybackProcessor::interpolated_source_sample(
    std::size_t first_frame,
    std::size_t second_frame,
    float fraction,
    std::uint32_t source_channel) const noexcept {
    const auto source_channels = static_cast<std::size_t>(clip_->channel_count);
    const auto first_offset = first_frame * source_channels + source_channel;
    const auto second_offset = second_frame * source_channels + source_channel;
    const float first_sample = clip_->interleaved_samples[first_offset];
    const float second_sample = clip_->interleaved_samples[second_offset];

    const double first = std::isfinite(first_sample)
        ? static_cast<double>(first_sample) : 0.0;
    const double second = std::isfinite(second_sample)
        ? static_cast<double>(second_sample) : 0.0;
    const double interpolated = first + (second - first) * static_cast<double>(fraction);
    const float result = static_cast<float>(interpolated);
    return std::isfinite(result) ? result : 0.0F;
}

float AudioClipPlaybackProcessor::interpolated_sample(
    std::size_t first_frame,
    std::size_t second_frame,
    float fraction,
    std::uint32_t output_channel,
    std::uint32_t output_channel_count) const noexcept {
    const auto source_channels = clip_->channel_count;
    if (output_channel_count == 1U && source_channels > 1U) {
        double sum = 0.0;
        for (std::uint32_t channel = 0; channel < source_channels; ++channel) {
            sum += static_cast<double>(interpolated_source_sample(
                first_frame, second_frame, fraction, channel));
        }
        const float downmixed = static_cast<float>(sum / static_cast<double>(source_channels));
        return std::isfinite(downmixed) ? downmixed : 0.0F;
    }

    if (source_channels == 1U) {
        return interpolated_source_sample(first_frame, second_frame, fraction, 0U);
    }
    if (output_channel < source_channels) {
        return interpolated_source_sample(first_frame, second_frame, fraction, output_channel);
    }
    return 0.0F;
}

void AudioClipPlaybackProcessor::render_frame(
    const AudioProcessContext& context,
    std::uint32_t output_frame) noexcept {
    const auto first_frame = static_cast<std::size_t>(cursor_frames_);
    const auto second_frame = std::min(first_frame + 1U, clip_->frame_count - 1U);
    const float fraction = static_cast<float>(
        cursor_frames_ - static_cast<double>(first_frame));

    for (std::uint32_t output_channel = 0;
         output_channel < context.output_channel_count;
         ++output_channel) {
        auto* output = context.output_channels[output_channel];
        if (output == nullptr) continue;
        output[output_frame] = interpolated_sample(
            first_frame,
            second_frame,
            fraction,
            output_channel,
            context.output_channel_count);
    }
}

void AudioClipPlaybackProcessor::render_frames(
    const AudioProcessContext& context,
    double source_frames_per_output_frame) noexcept {
    const auto total_frames = clip_->frame_count;
    for (std::uint32_t output_frame = 0; output_frame < context.frame_count; ++output_frame) {
        if (cursor_frames_ >= static_cast<double>(total_frames)) break;
        render_frame(context, output_frame);
        cursor_frames_ += source_frames_per_output_frame;
    }
}

void AudioClipPlaybackProcessor::process(const AudioProcessContext& context) noexcept {
    clear_output(context);
    const bool has_output = context.output_channels != nullptr &&
        context.output_channel_count > 0U && context.frame_count > 0U;
    if (!has_output) return;

    const auto request_sequence = apply_pending_seek();
    if (state_.load(std::memory_order_acquire) != ClipPlaybackState::Playing) {
        publish_position(request_sequence);
        return;
    }
    if (!is_valid_output_sample_rate(context.sample_rate)) {
        // A seek may have been applied above even though this callback cannot
        // render at the supplied rate. Publish that control-thread position
        // without advancing the audio cursor or leaving transport telemetry stale.
        publish_position(request_sequence);
        return;
    }

    const double source_frames_per_output_frame =
        static_cast<double>(clip_->sample_rate) / context.sample_rate;
    render_frames(context, source_frames_per_output_frame);
    publish_position(request_sequence);
}

} // namespace vmsound::audio
