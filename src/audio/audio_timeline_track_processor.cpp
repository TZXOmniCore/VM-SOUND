#include "audio/audio_timeline_track_processor.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <new>
#include <string>
#include <utility>

namespace vmsound::audio {
namespace {

[[nodiscard]] float finite_float_sum(float left, float right) noexcept {
    const double sum = static_cast<double>(left) + static_cast<double>(right);
    if (!std::isfinite(sum)) return 0.0F;
    const double maximum = static_cast<double>(std::numeric_limits<float>::max());
    return static_cast<float>(std::clamp(sum, -maximum, maximum));
}

[[nodiscard]] bool valid_project_sample_rate(std::uint32_t sample_rate) noexcept {
    return sample_rate >= 8000U && sample_rate <= 384000U;
}

} // namespace

AudioTimelineTrackProcessor::AudioTimelineTrackProcessor(
    std::uint32_t project_sample_rate) noexcept
    : project_sample_rate_(project_sample_rate) {}

core::Result<std::size_t> AudioTimelineTrackProcessor::add_region(
    std::shared_ptr<const DecodedAudioClip> clip,
    std::uint64_t timeline_start_frame,
    std::uint64_t source_start_frame,
    std::uint64_t timeline_length_frames,
    float gain_db,
    std::uint64_t fade_in_frames,
    std::uint64_t fade_out_frames) {
    if (prepared_) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::InvalidState,
            "Timeline regions cannot change while the track is prepared.");
    }
    if (!valid_project_sample_rate(project_sample_rate_)) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::InvalidArgument,
            "Timeline track project sample rate must be between 8000 and 384000 Hz.");
    }
    if (clip == nullptr || !clip->is_valid()) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::InvalidArgument,
            "A timeline region requires a valid immutable decoded clip.");
    }
    if (region_count_ >= maximum_regions) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::Validation,
            "A timeline track cannot contain more than 64 regions.");
    }
    if (!std::isfinite(gain_db) || gain_db < -90.0F || gain_db > 12.0F) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::Validation,
            "Timeline region gain must be finite and between -90 and +12 dB.");
    }
    if (timeline_length_frames == 0U ||
        fade_in_frames > timeline_length_frames ||
        fade_out_frames > timeline_length_frames -
            std::min(fade_in_frames, timeline_length_frames) ||
        timeline_start_frame > maximum_timeline_frame ||
        timeline_length_frames > maximum_timeline_frame - timeline_start_frame) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::Validation,
            "Timeline region start and length are outside the supported frame range.");
    }

    const long double source_length =
        static_cast<long double>(timeline_length_frames) *
        static_cast<long double>(clip->sample_rate) /
        static_cast<long double>(project_sample_rate_);
    const long double source_end =
        static_cast<long double>(source_start_frame) + source_length;
    if (source_start_frame >= clip->frame_count ||
        source_end > static_cast<long double>(clip->frame_count) + 1.0e-9L) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::Validation,
            "Timeline region source range exceeds the decoded clip duration.");
    }
    // Compute ceil(timeline_length * source_rate / project_rate) with
    // integer quotient/remainder arithmetic. This avoids rounding an exact
    // source-frame boundary up by one due to floating-point representation.
    const auto project_rate = static_cast<std::uint64_t>(project_sample_rate_);
    const auto source_rate = static_cast<std::uint64_t>(clip->sample_rate);
    const auto whole_timeline_seconds = timeline_length_frames / project_rate;
    const auto remaining_timeline_frames = timeline_length_frames % project_rate;
    const auto maximum_u64 = std::numeric_limits<std::uint64_t>::max();
    const auto available_source_frames = static_cast<std::uint64_t>(
        clip->frame_count - static_cast<std::size_t>(source_start_frame));

    std::uint64_t source_length_ceiling = maximum_u64;
    if (whole_timeline_seconds <= maximum_u64 / source_rate) {
        const auto whole_source_frames = whole_timeline_seconds * source_rate;
        // project_rate is constrained to 8-384 kHz and source_rate is uint32,
        // so this remainder product fits in uint64_t.
        const auto remainder_product = remaining_timeline_frames * source_rate;
        const auto remainder_ceiling =
            remainder_product / project_rate +
            (remainder_product % project_rate == 0U ? 0U : 1U);
        if (whole_source_frames <= maximum_u64 - remainder_ceiling) {
            source_length_ceiling = whole_source_frames + remainder_ceiling;
        }
    }
    const auto bounded_source_length = std::min(
        source_length_ceiling, available_source_frames);
    const auto exclusive_source_end = static_cast<std::size_t>(
        source_start_frame + bounded_source_length);

    std::shared_ptr<AudioClipPlaybackProcessor> shared_playback;
    for (std::size_t index = 0U; index < region_count_; ++index) {
        if (regions_[index].asset == clip) {
            shared_playback = regions_[index].playback;
            break;
        }
    }

    if (shared_playback == nullptr) {
        auto playback_result = AudioClipPlaybackProcessor::create(clip);
        if (!playback_result) {
            return core::Result<std::size_t>::failure(
                playback_result.error().code, playback_result.error().message);
        }
        try {
            shared_playback = std::shared_ptr<AudioClipPlaybackProcessor>(
                std::move(playback_result).value());
        } catch (const std::bad_alloc&) {
            return core::Result<std::size_t>::failure(
                core::ErrorCode::Internal,
                "Insufficient memory to share the timeline clip playback state.");
        }
    }

    const auto index = region_count_;
    auto& region = regions_[index];
    region.asset = std::move(clip);
    mono_output_ = mono_output_ && region.asset->channel_count == 1U;
    region.playback = std::move(shared_playback);
    region.timeline_start_frame = timeline_start_frame;
    region.source_start_frame = source_start_frame;
    region.source_end_frame = exclusive_source_end;
    region.timeline_length_frames = timeline_length_frames;
    region.gain_linear = static_cast<float>(
        std::pow(10.0, static_cast<double>(gain_db) / 20.0));
    region.fade_in_frames = fade_in_frames;
    region.fade_out_frames = fade_out_frames;
    duration_frames_ = std::max(
        duration_frames_, timeline_start_frame + timeline_length_frames);
    ++region_count_;
    return core::Result<std::size_t>::success(index);
}

core::Result<void> AudioTimelineTrackProcessor::remove_region(std::size_t index) {
    if (prepared_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Timeline regions cannot change while the track is prepared.");
    }
    if (index >= region_count_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Timeline region index is out of range.");
    }

    for (std::size_t current = index; current + 1U < region_count_; ++current) {
        regions_[current] = std::move(regions_[current + 1U]);
    }
    regions_[region_count_ - 1U] = RegionNode{};
    --region_count_;

    duration_frames_ = 0U;
    mono_output_ = true;
    for (std::size_t region_index = 0U;
         region_index < region_count_;
         ++region_index) {
        const auto& region = regions_[region_index];
        duration_frames_ = std::max(
            duration_frames_,
            region.timeline_start_frame + region.timeline_length_frames);
        mono_output_ = mono_output_ &&
            region.asset != nullptr && region.asset->channel_count == 1U;
    }
    return core::Result<void>::success();
}

core::Result<void> AudioTimelineTrackProcessor::prepare(
    const AudioDeviceConfig& config) {
    if (prepared_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Timeline track must be released before preparing it again.");
    }
    if (!valid_project_sample_rate(project_sample_rate_) ||
        !config.is_valid() || config.output_channels != 2U) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Timeline track requires a valid stereo output configuration.");
    }

    prepared_region_count_ = 0U;
    try {
        for (std::size_t index = 0U; index < region_count_; ++index) {
            auto& region = regions_[index];
            for (auto& channel_buffer : region.scratch) {
                channel_buffer.assign(config.block_size, 0.0F);
            }
            region.output_channels[0] = region.scratch[0].data();
            region.output_channels[1] = region.scratch[1].data();

            const bool already_prepared_for_track = std::any_of(
                regions_.begin(),
                regions_.begin() + static_cast<std::ptrdiff_t>(index),
                [&region](const RegionNode& previous) noexcept {
                    return previous.playback == region.playback;
                });
            if (!already_prepared_for_track) {
                // Count the current region before prepare(): the resampler can
                // acquire partial resources before returning or throwing.
                prepared_region_count_ = index + 1U;
                const auto result = region.playback->prepare(config);
                if (!result) {
                    const std::string message =
                        "Unable to prepare timeline asset for region " +
                        std::to_string(index) + ": " + result.error().message;
                    release();
                    return core::Result<void>::failure(result.error().code, message);
                }
            } else {
                prepared_region_count_ = index + 1U;
            }
        }
    } catch (const std::bad_alloc&) {
        release();
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to prepare timeline region buffers.");
    } catch (const std::exception& exception) {
        const std::string message =
            std::string("Timeline track preparation failed: ") + exception.what();
        release();
        return core::Result<void>::failure(core::ErrorCode::Internal, message);
    } catch (...) {
        release();
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Timeline track preparation failed with an unknown exception.");
    }

    prepared_config_ = config;
    timeline_cursor_frames_ = 0.0;
    position_frames_.store(0U, std::memory_order_release);
    requested_seek_frame_.store(0U, std::memory_order_relaxed);
    seek_sequence_.store(0U, std::memory_order_relaxed);
    applied_seek_sequence_ = 0U;
    state_.store(TimelinePlaybackState::Stopped, std::memory_order_release);
    prepared_ = true;
    return core::Result<void>::success();
}

bool AudioTimelineTrackProcessor::is_mono_output() const noexcept {
    // The value is derived only on the stopped/control thread. An empty track
    // is silent, and is treated as mono so a mono live-input monitor uses the
    // same constant-power center pan law as a decoded mono clip.
    return mono_output_;
}

void AudioTimelineTrackProcessor::release() noexcept {
    prepared_ = false;
    state_.store(TimelinePlaybackState::Stopped, std::memory_order_release);
    prepared_config_ = AudioDeviceConfig{};

    for (std::size_t index = 0U; index < region_count_; ++index) {
        auto& region = regions_[index];
        if (index < prepared_region_count_) {
            const bool released_by_previous_region = std::any_of(
                regions_.begin(),
                regions_.begin() + static_cast<std::ptrdiff_t>(index),
                [&region](const RegionNode& previous) noexcept {
                    return previous.playback == region.playback;
                });
            if (!released_by_previous_region) {
                region.playback->release();
            }
        }
        for (auto& channel_buffer : region.scratch) {
            std::vector<float>().swap(channel_buffer);
        }
        region.output_channels = {nullptr, nullptr};
    }
    prepared_region_count_ = 0U;
    timeline_cursor_frames_ = 0.0;
    position_frames_.store(0U, std::memory_order_release);
    requested_seek_frame_.store(0U, std::memory_order_relaxed);
    seek_sequence_.store(0U, std::memory_order_relaxed);
    applied_seek_sequence_ = 0U;
}

core::Result<void> AudioTimelineTrackProcessor::play() {
    if (!prepared_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Timeline track must be prepared before playback.");
    }
    if (duration_frames_ == 0U) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Timeline track has no playable regions.");
    }

    auto observed = state_.load(std::memory_order_acquire);
    for (;;) {
        if (observed == TimelinePlaybackState::Playing) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState,
                "Timeline track is already playing.");
        }
        if (observed == TimelinePlaybackState::Starting ||
            observed == TimelinePlaybackState::Finishing) {
            return core::Result<void>::failure(
                core::ErrorCode::InvalidState,
                "Timeline transport is changing state; retry after the transition.");
        }
        if (observed == TimelinePlaybackState::Paused) {
            if (state_.compare_exchange_weak(
                    observed,
                    TimelinePlaybackState::Playing,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                return core::Result<void>::success();
            }
            continue;
        }

        if (observed == TimelinePlaybackState::Stopped ||
            observed == TimelinePlaybackState::Finished) {
            if (!state_.compare_exchange_weak(
                    observed,
                    TimelinePlaybackState::Starting,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                continue;
            }
            if (position_frames_.load(std::memory_order_acquire) >= duration_frames_) {
                request_seek(0U);
            }
            state_.store(TimelinePlaybackState::Playing, std::memory_order_release);
            return core::Result<void>::success();
        }
    }
}

core::Result<void> AudioTimelineTrackProcessor::seek_to_frame(std::uint64_t frame) {
    if (!prepared_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Timeline track must be prepared before seeking.");
    }
    if (frame > duration_frames_) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "Seek target is beyond the timeline duration.");
    }

    const auto current_state = state_.load(std::memory_order_acquire);
    if (current_state == TimelinePlaybackState::Starting ||
        current_state == TimelinePlaybackState::Finishing) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Timeline transport is changing state; retry the seek after the transition.");
    }

    // Publish the target atomically. The audio thread applies it at the next
    // process boundary; no callback lock or cross-thread cursor access is used.
    request_seek(frame);
    return core::Result<void>::success();
}

core::Result<void> AudioTimelineTrackProcessor::pause() {
    auto expected = TimelinePlaybackState::Playing;
    if (!state_.compare_exchange_strong(
            expected,
            TimelinePlaybackState::Paused,
            std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Timeline track can only pause while playing.");
    }
    return core::Result<void>::success();
}

void AudioTimelineTrackProcessor::stop() noexcept {
    state_.store(TimelinePlaybackState::Stopped, std::memory_order_release);
    request_seek(0U);
}

void AudioTimelineTrackProcessor::request_seek(std::uint64_t frame) noexcept {
    requested_seek_frame_.store(frame, std::memory_order_relaxed);
    seek_sequence_.fetch_add(1U, std::memory_order_release);
    position_frames_.store(frame, std::memory_order_release);
}

void AudioTimelineTrackProcessor::apply_pending_seek() noexcept {
    const auto sequence = seek_sequence_.load(std::memory_order_acquire);
    if (sequence == applied_seek_sequence_) return;

    const auto target = requested_seek_frame_.load(std::memory_order_relaxed);
    timeline_cursor_frames_ = static_cast<double>(target);
    applied_seek_sequence_ = sequence;
}

void AudioTimelineTrackProcessor::publish_position() noexcept {
    if (seek_sequence_.load(std::memory_order_acquire) != applied_seek_sequence_) {
        return;
    }

    const auto bounded = (!std::isfinite(timeline_cursor_frames_) ||
                          timeline_cursor_frames_ <= 0.0)
        ? 0.0
        : std::min(
            timeline_cursor_frames_, static_cast<double>(duration_frames_));
    position_frames_.store(
        static_cast<std::uint64_t>(bounded),
        std::memory_order_release);

    // A seek can race the store above. If its sequence changed after the first
    // check, restore the latest requested target instead of publishing stale
    // callback position over the control-thread request.
    if (seek_sequence_.load(std::memory_order_acquire) != applied_seek_sequence_) {
        position_frames_.store(
            requested_seek_frame_.load(std::memory_order_relaxed),
            std::memory_order_release);
    }
}

void AudioTimelineTrackProcessor::clear_output(
    const AudioProcessContext& context) const noexcept {
    if (context.output_channels == nullptr) return;
    const auto channel_count = std::min<std::uint32_t>(
        context.output_channel_count, 64U);
    for (std::uint32_t channel = 0U; channel < channel_count; ++channel) {
        if (context.output_channels[channel] != nullptr) {
            std::fill_n(
                context.output_channels[channel], context.frame_count, 0.0F);
        }
    }
}

void AudioTimelineTrackProcessor::render_chunk(
    const AudioProcessContext& context,
    std::uint32_t output_offset,
    std::uint32_t frame_count,
    double timeline_start_frame) noexcept {
    const double frames_per_output_frame =
        static_cast<double>(project_sample_rate_) / context.sample_rate;
    const double timeline_end_frame =
        timeline_start_frame + static_cast<double>(frame_count) *
            frames_per_output_frame;

    const auto boundary_to_output_frame = [frame_count](
        double project_frame, double callback_start, double step) noexcept {
        const double relative = (project_frame - callback_start) / step;
        if (!std::isfinite(relative) || relative <= 0.0) return 0U;
        if (relative >= static_cast<double>(frame_count)) return frame_count;
        const double rounded = std::ceil(relative - 1.0e-12);
        return static_cast<std::uint32_t>(std::clamp(
            rounded, 0.0, static_cast<double>(frame_count)));
    };

    for (std::size_t index = 0U; index < region_count_; ++index) {
        auto& region = regions_[index];
        const double region_start =
            static_cast<double>(region.timeline_start_frame);
        const double region_end = static_cast<double>(
            region.timeline_start_frame + region.timeline_length_frames);

        if (region_end <= timeline_start_frame ||
            region_start >= timeline_end_frame) {
            continue;
        }

        const auto first_output_frame = boundary_to_output_frame(
            region_start, timeline_start_frame, frames_per_output_frame);
        const auto end_output_frame = boundary_to_output_frame(
            region_end, timeline_start_frame, frames_per_output_frame);
        if (end_output_frame <= first_output_frame) continue;

        const auto segment_frames = end_output_frame - first_output_frame;
        const double first_timeline_frame = timeline_start_frame +
            static_cast<double>(first_output_frame) * frames_per_output_frame;
        const double project_offset = std::max(0.0, first_timeline_frame - region_start);
        const double source_frame_position =
            static_cast<double>(region.source_start_frame) +
            project_offset *
                static_cast<double>(region.playback->source_sample_rate()) /
                static_cast<double>(project_sample_rate_);

        const AudioProcessContext region_context{
            nullptr,
            region.output_channels.data(),
            0U,
            2U,
            segment_frames,
            context.sample_rate
        };
        region.playback->process_from_frame(
            region_context,
            source_frame_position,
            static_cast<std::size_t>(region.source_start_frame),
            region.source_end_frame);

        auto* destination_left = context.output_channels[0] +
            output_offset + first_output_frame;
        auto* destination_right = context.output_channels[1] +
            output_offset + first_output_frame;
        for (std::uint32_t frame = 0U; frame < segment_frames; ++frame) {
            const double project_frame = first_timeline_frame +
                static_cast<double>(frame) * frames_per_output_frame;
            const double local_frame = std::clamp(
                project_frame - region_start,
                0.0,
                static_cast<double>(region.timeline_length_frames));
            double envelope = static_cast<double>(region.gain_linear);
            if (region.fade_in_frames > 0U &&
                local_frame < static_cast<double>(region.fade_in_frames)) {
                envelope *= local_frame /
                    static_cast<double>(region.fade_in_frames);
            }
            if (region.fade_out_frames > 0U) {
                const double remaining_frames =
                    static_cast<double>(region.timeline_length_frames) - local_frame;
                if (remaining_frames < static_cast<double>(region.fade_out_frames)) {
                    envelope *= std::clamp(
                        remaining_frames /
                            static_cast<double>(region.fade_out_frames),
                        0.0,
                        1.0);
                }
            }
            const float processed_left = static_cast<float>(
                static_cast<double>(region.output_channels[0][frame]) * envelope);
            const float processed_right = static_cast<float>(
                static_cast<double>(region.output_channels[1][frame]) * envelope);
            destination_left[frame] = finite_float_sum(
                destination_left[frame], processed_left);
            destination_right[frame] = finite_float_sum(
                destination_right[frame], processed_right);
        }
    }
}

void AudioTimelineTrackProcessor::process(
    const AudioProcessContext& context) noexcept {
    clear_output(context);

    if (!prepared_ ||
        context.output_channels == nullptr ||
        context.output_channel_count != 2U ||
        context.output_channels[0] == nullptr ||
        context.output_channels[1] == nullptr ||
        context.output_channels[0] == context.output_channels[1] ||
        context.sample_rate != prepared_config_.sample_rate ||
        context.frame_count == 0U) {
        return;
    }

    apply_pending_seek();
    if (state_.load(std::memory_order_acquire) != TimelinePlaybackState::Playing) {
        publish_position();
        return;
    }

    const auto maximum_block_frames =
        static_cast<std::size_t>(prepared_config_.block_size);
    const auto total_frames = static_cast<std::size_t>(context.frame_count);
    const double frames_per_output_frame =
        static_cast<double>(project_sample_rate_) / context.sample_rate;

    for (std::size_t frame_offset = 0U;
         frame_offset < total_frames;
         frame_offset += maximum_block_frames) {
        const auto block_frames = static_cast<std::uint32_t>(std::min(
            maximum_block_frames, total_frames - frame_offset));

        render_chunk(
            context,
            static_cast<std::uint32_t>(frame_offset),
            block_frames,
            timeline_cursor_frames_);

        timeline_cursor_frames_ +=
            static_cast<double>(block_frames) * frames_per_output_frame;
        if (timeline_cursor_frames_ >= static_cast<double>(duration_frames_)) {
            timeline_cursor_frames_ = static_cast<double>(duration_frames_);
            // Claim the EOF transition before the final seek-sequence check.
            // seek_to_frame() rejects Finishing, so no request can return success
            // in the window between the sequence check and Finished publication.
            auto expected = TimelinePlaybackState::Playing;
            if (state_.compare_exchange_strong(
                    expected,
                    TimelinePlaybackState::Finishing,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                const auto final_state =
                    seek_sequence_.load(std::memory_order_acquire) ==
                            applied_seek_sequence_
                        ? TimelinePlaybackState::Finished
                        : TimelinePlaybackState::Playing;
                expected = TimelinePlaybackState::Finishing;
                (void)state_.compare_exchange_strong(
                    expected,
                    final_state,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire);
            }
            publish_position();
            break;
        }
    }

    publish_position();
}

} // namespace vmsound::audio
