#include "audio/clip_playback_processor.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <new>
#include <string>
#include <utility>

namespace vmsound::audio {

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
    const auto current = state_.load(std::memory_order_acquire);
    if (current == ClipPlaybackState::Playing) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState, "Audio clip is already playing.");
    }

    if (current == ClipPlaybackState::Stopped || current == ClipPlaybackState::Finished) {
        request_seek(0U);
    }
    state_.store(ClipPlaybackState::Playing, std::memory_order_release);
    return core::Result<void>::success();
}

core::Result<void> AudioClipPlaybackProcessor::pause() {
    auto expected = ClipPlaybackState::Playing;
    if (!state_.compare_exchange_strong(
            expected, ClipPlaybackState::Paused,
            std::memory_order_acq_rel, std::memory_order_acquire)) {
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
    if (current != ClipPlaybackState::Playing && current != ClipPlaybackState::Paused) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState, "Audio clip can only seek while playing or paused.");
    }

    request_seek(frame);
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

void AudioClipPlaybackProcessor::clear_output(
    const AudioProcessContext& context) const noexcept {
    if (context.output_channels == nullptr) return;

    for (std::uint32_t channel = 0; channel < context.output_channel_count; ++channel) {
        if (context.output_channels[channel] != nullptr) {
            std::fill_n(context.output_channels[channel], context.frame_count, 0.0F);
        }
    }
}

float AudioClipPlaybackProcessor::interpolated_sample(
    std::size_t first_frame,
    std::size_t second_frame,
    float fraction,
    std::uint32_t output_channel,
    std::uint32_t output_channel_count) const noexcept {
    const auto source_channels = clip_->channel_count;
    const auto& samples = clip_->interleaved_samples;

    const auto sample_for_channel = [&](std::uint32_t source_channel) noexcept {
        const auto first_offset =
            first_frame * static_cast<std::size_t>(source_channels) + source_channel;
        const auto second_offset =
            second_frame * static_cast<std::size_t>(source_channels) + source_channel;
        const float first = samples[first_offset];
        const float second = samples[second_offset];
        const float safe_first = std::isfinite(first) ? first : 0.0F;
        const float safe_second = std::isfinite(second) ? second : 0.0F;
        return safe_first + (safe_second - safe_first) * fraction;
    };

    if (output_channel_count == 1U && source_channels > 1U) {
        float sum = 0.0F;
        for (std::uint32_t channel = 0; channel < source_channels; ++channel) {
            sum += sample_for_channel(channel);
        }
        return sum / static_cast<float>(source_channels);
    }

    if (source_channels == 1U) return sample_for_channel(0U);
    if (output_channel < source_channels) return sample_for_channel(output_channel);

    // Extra device outputs stay silent; do not duplicate or synthesize channels.
    return 0.0F;
}

void AudioClipPlaybackProcessor::process(const AudioProcessContext& context) noexcept {
    clear_output(context);
    if (context.output_channels == nullptr || context.output_channel_count == 0U ||
        context.frame_count == 0U) {
        return;
    }

    const auto request_sequence = seek_sequence_.load(std::memory_order_acquire);
    if (request_sequence != applied_seek_sequence_) {
        cursor_frames_ = static_cast<double>(
            requested_seek_frame_.load(std::memory_order_relaxed));
        applied_seek_sequence_ = request_sequence;
    }

    const auto current_state = state_.load(std::memory_order_acquire);
    if (current_state != ClipPlaybackState::Playing) {
        if (seek_sequence_.load(std::memory_order_acquire) == request_sequence) {
            const auto bounded_position = std::min(
                static_cast<std::size_t>(cursor_frames_), clip_->frame_count);
            position_frames_.store(bounded_position, std::memory_order_release);
        }
        return;
    }

    if (!std::isfinite(context.sample_rate) ||
        context.sample_rate < 8000.0 || context.sample_rate > 384000.0) {
        return;
    }

    const double source_frames_per_output_frame =
        static_cast<double>(clip_->sample_rate) / context.sample_rate;
    const auto total_frames = clip_->frame_count;

    for (std::uint32_t output_frame = 0; output_frame < context.frame_count; ++output_frame) {
        if (cursor_frames_ >= static_cast<double>(total_frames)) break;

        const auto first_frame = static_cast<std::size_t>(cursor_frames_);
        const auto second_frame = std::min(first_frame + 1U, total_frames - 1U);
        const float fraction = static_cast<float>(
            cursor_frames_ - static_cast<double>(first_frame));

        for (std::uint32_t output_channel = 0;
             output_channel < context.output_channel_count;
             ++output_channel) {
            auto* output = context.output_channels[output_channel];
            if (output != nullptr) {
                output[output_frame] = interpolated_sample(
                    first_frame, second_frame, fraction,
                    output_channel, context.output_channel_count);
            }
        }

        cursor_frames_ += source_frames_per_output_frame;
    }

    if (seek_sequence_.load(std::memory_order_acquire) != request_sequence) {
        return;
    }

    if (cursor_frames_ >= static_cast<double>(total_frames)) {
        cursor_frames_ = static_cast<double>(total_frames);
        auto expected = ClipPlaybackState::Playing;
        (void)state_.compare_exchange_strong(
            expected, ClipPlaybackState::Finished,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }

    const auto bounded_position = std::min(
        static_cast<std::size_t>(cursor_frames_), total_frames);
    position_frames_.store(bounded_position, std::memory_order_release);
}

} // namespace vmsound::audio
