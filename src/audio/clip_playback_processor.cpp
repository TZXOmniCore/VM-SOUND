#include "audio/clip_playback_processor.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <limits>
#include <new>
#include <numbers>
#include <string>
#include <utility>

namespace vmsound::audio {
namespace {

constexpr double minimum_output_sample_rate = 8000.0;
constexpr double maximum_output_sample_rate = 384000.0;
constexpr std::size_t resampler_phase_count = 1024U;
constexpr std::size_t resampler_base_tap_count = 64U;
constexpr std::size_t resampler_max_tap_count = 2048U;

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
    try {
        auto immutable_clip =
            std::make_shared<const DecodedAudioClip>(std::move(clip));
        return create(std::move(immutable_clip));
    } catch (const std::bad_alloc&) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to create immutable audio clip storage.");
    } catch (const std::exception& exception) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to create immutable audio clip storage: ") + exception.what());
    } catch (...) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Internal,
            "Unable to create immutable audio clip storage due to an unknown exception.");
    }
}

core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>
AudioClipPlaybackProcessor::create(std::shared_ptr<const DecodedAudioClip> clip) {
    if (clip == nullptr || !clip->is_valid()) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Validation,
            "Clip playback requires valid immutable decoded audio storage.");
    }
    if (clip->channel_count > 2U) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Validation,
            "Clip playback currently supports mono and stereo clips only; "
            "layout-aware multichannel downmix is not implemented.");
    }

    const bool has_only_finite_samples = std::all_of(
        clip->interleaved_samples.begin(),
        clip->interleaved_samples.end(),
        [](float sample) noexcept { return std::isfinite(sample); });
    if (!has_only_finite_samples) {
        return core::Result<std::unique_ptr<AudioClipPlaybackProcessor>>::failure(
            core::ErrorCode::Validation,
            "Clip playback requires finite Float32 sample values.");
    }

    try {
        auto processor = std::unique_ptr<AudioClipPlaybackProcessor>(
            new AudioClipPlaybackProcessor(std::move(clip)));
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

core::Result<void> AudioClipPlaybackProcessor::prepare(const AudioDeviceConfig& config) {
    if (!config.is_valid()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Clip playback processor received an invalid output configuration.");
    }

    try {
        const double source_rate = static_cast<double>(clip_->sample_rate);
        const double decimation_ratio = std::max(1.0, source_rate / config.sample_rate);
        const auto tap_groups = std::min(
            resampler_max_tap_count / resampler_base_tap_count,
            static_cast<std::size_t>(std::ceil(decimation_ratio / 1.5)));
        const auto tap_count = std::max(std::size_t{1U}, tap_groups) * resampler_base_tap_count;
        const auto left_taps = (tap_count / 2U) - 1U;
        const double window_radius = static_cast<double>(tap_count / 2U);
        const double cutoff = 0.5 * std::min(1.0, config.sample_rate / source_rate);
        std::vector<float> coefficients(resampler_phase_count * tap_count, 0.0F);
        constexpr double pi = std::numbers::pi_v<double>;
        std::array<double, resampler_max_tap_count> phase_coefficients{};

        for (std::size_t phase_index = 0U;
             phase_index < resampler_phase_count;
             ++phase_index) {
            const auto phase_offset = phase_index * tap_count;

            // At an exact unity-rate/integer phase, preserve source samples
            // bit-for-bit instead of introducing floating-point FIR residue.
            if (config.sample_rate == source_rate && phase_index == 0U) {
                coefficients[phase_offset + left_taps] = 1.0F;
                continue;
            }

            const double phase = static_cast<double>(phase_index) /
                static_cast<double>(resampler_phase_count);
            double coefficient_sum = 0.0;

            for (std::size_t tap = 0U; tap < tap_count; ++tap) {
                const double tap_offset = static_cast<double>(tap) -
                    static_cast<double>(left_taps);
                const double distance = tap_offset - phase;
                const double window_position = distance / window_radius;

                double window = 0.0;
                if (std::fabs(window_position) < 1.0) {
                    window = 0.42 +
                        0.5 * std::cos(pi * window_position) +
                        0.08 * std::cos(2.0 * pi * window_position);
                }

                const double argument = 2.0 * cutoff * distance;
                const double sinc = argument == 0.0
                    ? 1.0
                    : std::sin(pi * argument) / (pi * argument);
                const double coefficient = 2.0 * cutoff * sinc * window;
                phase_coefficients[tap] = coefficient;
                coefficient_sum += coefficient;
            }

            if (!std::isfinite(coefficient_sum) ||
                std::fabs(coefficient_sum) < 1.0e-12) {
                return core::Result<void>::failure(
                    core::ErrorCode::Internal,
                    "Unable to normalize the clip playback resampling filter.");
            }

            const double inverse_sum = 1.0 / coefficient_sum;
            for (std::size_t tap = 0U; tap < tap_count; ++tap) {
                coefficients[phase_offset + tap] =
                    static_cast<float>(phase_coefficients[tap] * inverse_sum);
            }
        }

        // The tap count scales with the decimation ratio (64..2048), keeping
        // the transition band narrow even when reducing high-rate source audio.
        // AudioEngine invokes this before the backend releases its callback.
        resampler_coefficients_.swap(coefficients);
        resampler_tap_count_ = tap_count;
        resampler_left_taps_ = left_taps;
        prepared_output_sample_rate_ = config.sample_rate;
        return core::Result<void>::success();
    } catch (const std::bad_alloc&) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to prepare the clip playback resampling filter.");
    } catch (const std::exception& exception) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            std::string("Unable to prepare clip playback resampling: ") + exception.what());
    } catch (...) {
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Unable to prepare clip playback resampling due to an unknown exception.");
    }
}

// AudioEngine invokes release() on the control thread only after the
// device callback has been stopped and joined. Keep this idempotent so it is
// also safe when prepare() fails partway through a graph preparation.
void AudioClipPlaybackProcessor::release() noexcept {
    state_.store(ClipPlaybackState::Stopped, std::memory_order_release);
    position_frames_.store(0U, std::memory_order_release);
    requested_seek_frame_.store(0U, std::memory_order_relaxed);
    seek_sequence_.store(0U, std::memory_order_relaxed);
    applied_seek_sequence_ = 0U;
    cursor_frames_ = 0.0;

    std::vector<float>().swap(resampler_coefficients_);
    resampler_tap_count_ = 0U;
    resampler_left_taps_ = 0U;
    prepared_output_sample_rate_ = 0.0;
}

core::Result<void> AudioClipPlaybackProcessor::play() {
    if (resampler_tap_count_ == 0U ||
        resampler_coefficients_.empty() ||
        prepared_output_sample_rate_ <= 0.0) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Audio clip must be prepared for a device format before playback.");
    }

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
        current == ClipPlaybackState::Finishing ||
        current == ClipPlaybackState::Finished;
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

float AudioClipPlaybackProcessor::filtered_source_sample(
    std::size_t first_frame,
    std::size_t phase_index,
    std::uint32_t source_channel,
    std::size_t source_start_frame,
    std::size_t source_end_frame) const noexcept {
    const auto source_channels = static_cast<std::size_t>(clip_->channel_count);
    const auto* coefficients =
        resampler_coefficients_.data() + (phase_index * resampler_tap_count_);
    const auto final_frame = source_end_frame - 1U;

    // Replicate the selected region's own endpoints, not the file's endpoints.
    // This prevents samples outside a non-destructive timeline trim from leaking
    // through the FIR kernel at either edge of the region.
    const auto frames_since_source_start = first_frame - source_start_frame;
    const auto left_padding_end = frames_since_source_start < resampler_left_taps_
        ? resampler_left_taps_ - frames_since_source_start + 1U
        : 0U;
    const auto remaining_frames = final_frame - first_frame;
    const auto right_padding_begin = std::min(
        resampler_tap_count_,
        resampler_left_taps_ + remaining_frames + 1U);

    double sum = 0.0;
    if (left_padding_end > 0U) {
        double coefficient_sum = 0.0;
        for (std::size_t tap = 0U; tap < left_padding_end; ++tap) {
            coefficient_sum += static_cast<double>(coefficients[tap]);
        }
        const auto first_sample_offset =
            source_start_frame * source_channels + source_channel;
        const float first_sample = clip_->interleaved_samples[first_sample_offset];
        const double finite_sample = std::isfinite(first_sample)
            ? static_cast<double>(first_sample)
            : 0.0;
        sum += finite_sample * coefficient_sum;
    }

    // All frames in this span are valid and contiguous; one pointer increment
    // replaces the sample-index and boundary-selection arithmetic per tap.
    if (left_padding_end < right_padding_begin) {
        const auto first_interior_frame = left_padding_end == 0U
            ? first_frame - resampler_left_taps_
            : source_start_frame + 1U;
        const auto first_sample_offset =
            first_interior_frame * source_channels + source_channel;
        const float* source_sample =
            clip_->interleaved_samples.data() + first_sample_offset;
        for (std::size_t tap = left_padding_end; tap < right_padding_begin; ++tap) {
            const double sample = std::isfinite(*source_sample)
                ? static_cast<double>(*source_sample)
                : 0.0;
            sum += sample * static_cast<double>(coefficients[tap]);

            // Do not form an out-of-range pointer after the final interior
            // sample. This matters for a final tap that lands on the last
            // interleaved channel and for a one-frame clip with no interior.
            if (tap + 1U < right_padding_begin) {
                source_sample += source_channels;
            }
        }
    }

    if (right_padding_begin < resampler_tap_count_) {
        double coefficient_sum = 0.0;
        for (std::size_t tap = right_padding_begin;
             tap < resampler_tap_count_;
             ++tap) {
            coefficient_sum += static_cast<double>(coefficients[tap]);
        }
        const auto final_sample_offset =
            final_frame * source_channels + source_channel;
        const float final_sample = clip_->interleaved_samples[final_sample_offset];
        const double finite_sample = std::isfinite(final_sample)
            ? static_cast<double>(final_sample)
            : 0.0;
        sum += finite_sample * coefficient_sum;
    }

    if (!std::isfinite(sum)) return 0.0F;

    // A band-limited filter can overshoot near transients and clip boundaries.
    // Preserve Float32 headroom, but saturate before conversion so finite
    // double-precision sums outside the Float32 range cannot become infinity.
    const double maximum_sample =
        static_cast<double>(std::numeric_limits<float>::max());
    const double bounded_sum = std::clamp(sum, -maximum_sample, maximum_sample);
    return static_cast<float>(bounded_sum);
}

void AudioClipPlaybackProcessor::render_frame(
    const AudioProcessContext& context,
    std::uint32_t output_frame,
    std::size_t source_start_frame,
    std::size_t source_end_frame) noexcept {
    const auto first_frame = static_cast<std::size_t>(cursor_frames_);
    const double fraction = cursor_frames_ - static_cast<double>(first_frame);
    const auto phase_index = std::min(
        static_cast<std::size_t>(
            fraction * static_cast<double>(resampler_phase_count)),
        resampler_phase_count - 1U);

    // A mono source is duplicated to every output. Calculate its FIR result
    // once per frame instead of repeating the full convolution for each output.
    std::array<float, 2U> source_samples{};
    for (std::uint32_t source_channel = 0U;
         source_channel < clip_->channel_count;
         ++source_channel) {
        source_samples[source_channel] = filtered_source_sample(
            first_frame,
            phase_index,
            source_channel,
            source_start_frame,
            source_end_frame);
    }

    for (std::uint32_t output_channel = 0U;
         output_channel < context.output_channel_count;
         ++output_channel) {
        auto* output = context.output_channels[output_channel];
        if (output == nullptr) continue;

        if (context.output_channel_count == 1U && clip_->channel_count == 2U) {
            const double average =
                (static_cast<double>(source_samples[0]) +
                 static_cast<double>(source_samples[1])) * 0.5;
            output[output_frame] = std::isfinite(average)
                ? static_cast<float>(average)
                : 0.0F;
        } else if (clip_->channel_count == 1U) {
            output[output_frame] = source_samples[0];
        } else if (output_channel < clip_->channel_count) {
            output[output_frame] = source_samples[output_channel];
        } else {
            output[output_frame] = 0.0F;
        }
    }
}

void AudioClipPlaybackProcessor::render_frames(
    const AudioProcessContext& context,
    double source_frames_per_output_frame,
    std::size_t source_start_frame,
    std::size_t source_end_frame) noexcept {
    for (std::uint32_t output_frame = 0; output_frame < context.frame_count; ++output_frame) {
        if (cursor_frames_ >= static_cast<double>(source_end_frame)) break;
        render_frame(
            context, output_frame, source_start_frame, source_end_frame);
        cursor_frames_ += source_frames_per_output_frame;
    }
}

void AudioClipPlaybackProcessor::process_from_frame(
    const AudioProcessContext& context,
    double source_frame_position) noexcept {
    process_from_frame(context, source_frame_position, 0U, clip_->frame_count);
}

void AudioClipPlaybackProcessor::process_from_frame(
    const AudioProcessContext& context,
    double source_frame_position,
    std::size_t source_start_frame,
    std::size_t source_end_frame) noexcept {
    clear_output(context);
    if (context.output_channels == nullptr ||
        context.output_channel_count == 0U ||
        context.frame_count == 0U ||
        source_start_frame >= source_end_frame ||
        source_end_frame > clip_->frame_count ||
        !std::isfinite(source_frame_position) ||
        source_frame_position < static_cast<double>(source_start_frame) ||
        source_frame_position >= static_cast<double>(source_end_frame) ||
        !is_valid_output_sample_rate(context.sample_rate) ||
        context.sample_rate != prepared_output_sample_rate_ ||
        resampler_tap_count_ == 0U ||
        resampler_coefficients_.size() != resampler_phase_count * resampler_tap_count_) {
        return;
    }

    cursor_frames_ = source_frame_position;
    const double source_frames_per_output_frame =
        static_cast<double>(clip_->sample_rate) / context.sample_rate;
    render_frames(
        context,
        source_frames_per_output_frame,
        source_start_frame,
        source_end_frame);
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
    if (context.sample_rate != prepared_output_sample_rate_ ||
        resampler_tap_count_ == 0U ||
        resampler_coefficients_.size() != resampler_phase_count * resampler_tap_count_) {
        // A rate change requires a new filter table on the control thread.
        // Never rebuild DSP state from the real-time callback.
        publish_position(request_sequence);
        return;
    }

    const double source_frames_per_output_frame =
        static_cast<double>(clip_->sample_rate) / context.sample_rate;
    render_frames(
        context, source_frames_per_output_frame, 0U, clip_->frame_count);
    publish_position(request_sequence);
}

} // namespace vmsound::audio
