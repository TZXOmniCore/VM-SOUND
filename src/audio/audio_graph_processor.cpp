#include "audio/audio_graph_processor.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <exception>
#include <limits>
#include <new>
#include <string>
#include <thread>
#include <utility>

namespace vmsound::audio {
namespace {

constexpr std::uint32_t kDisabledMonitorChannel =
    std::numeric_limits<std::uint32_t>::max();
constexpr std::uint64_t kDisabledInputMonitorRoute =
    static_cast<std::uint64_t>(kDisabledMonitorChannel) |
    (static_cast<std::uint64_t>(kDisabledMonitorChannel) << 32U);

[[nodiscard]] constexpr std::uint64_t pack_input_monitor_route(
    std::uint32_t left_channel,
    std::uint32_t right_channel) noexcept {
    return static_cast<std::uint64_t>(left_channel) |
        (static_cast<std::uint64_t>(right_channel) << 32U);
}

[[nodiscard]] constexpr std::uint32_t monitor_route_left(
    std::uint64_t route) noexcept {
    return static_cast<std::uint32_t>(route & 0xFFFFFFFFULL);
}

[[nodiscard]] constexpr std::uint32_t monitor_route_right(
    std::uint64_t route) noexcept {
    return static_cast<std::uint32_t>(route >> 32U);
}

} // namespace

AudioGraphProcessor::AudioGraphProcessor() {
    for (auto& route : input_monitor_routes_) {
        route.store(kDisabledInputMonitorRoute, std::memory_order_relaxed);
    }
}

core::Result<std::size_t> AudioGraphProcessor::add_track(
    std::unique_ptr<IAudioProcessor> processor) {
    if (prepared_) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::InvalidState,
            "Audio graph topology cannot change while the graph is prepared. "
            "Stop the audio engine and call release() first.");
    }
    if (processor == nullptr) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::InvalidArgument,
            "An audio graph track requires a valid processor.");
    }
    if (track_count_ >= maximum_mixer_channels) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::InvalidArgument,
            "The initial stereo graph supports at most 32 tracks.");
    }

    const auto index = track_count_;
    try {
        auto equalizer = std::make_unique<ParametricEqualizer>();
        auto compressor = std::make_unique<StereoCompressor>();
        tracks_[index].processor = std::move(processor);
        tracks_[index].equalizer = std::move(equalizer);
        tracks_[index].compressor = std::move(compressor);
    } catch (const std::bad_alloc&) {
        return core::Result<std::size_t>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to allocate the track equalizer.");
    }
    ++track_count_;
    return core::Result<std::size_t>::success(index);
}

core::Result<void> AudioGraphProcessor::remove_track(std::size_t index) {
    if (prepared_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Audio graph topology cannot change while the graph is prepared. "
            "Stop the audio engine and call release() first.");
    }
    if (index >= track_count_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio graph track index is out of range.");
    }

    for (std::size_t current = index; current + 1U < track_count_; ++current) {
        tracks_[current] = std::move(tracks_[current + 1U]);
        input_monitor_routes_[current].store(
            input_monitor_routes_[current + 1U].load(std::memory_order_acquire),
            std::memory_order_release);
        tracks_[current].output_channels = {nullptr, nullptr};

        const auto& following_channel = mixer_.channel(current + 1U);
        auto& destination_channel = mixer_.channel(current);
        destination_channel.set_gain_db(following_channel.gain_db());
        destination_channel.set_pan(following_channel.pan());
        destination_channel.set_muted(following_channel.muted());
        destination_channel.set_solo(following_channel.solo());
    }

    tracks_[track_count_ - 1U] = TrackNode{};
    input_monitor_routes_[track_count_ - 1U].store(
        kDisabledInputMonitorRoute, std::memory_order_release);
    auto& released_channel = mixer_.channel(track_count_ - 1U);
    released_channel.set_gain_db(0.0F);
    released_channel.set_pan(0.0F);
    released_channel.set_muted(false);
    released_channel.set_solo(false);
    --track_count_;
    clear_track_meters();
    return core::Result<void>::success();
}

core::Result<void> AudioGraphProcessor::prepare(const AudioDeviceConfig& config) {
    if (prepared_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Audio graph must be released before preparing it again.");
    }
    prepared_track_count_ = 0U;
    active_input_channels_.store(0U, std::memory_order_release);
    clear_input_meters();
    clear_track_meters();

    if (!config.is_valid()) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "Audio graph received an invalid device configuration.");
    }
    if (config.output_channels != 2U) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "The initial audio graph supports stereo output devices only.");
    }

    try {
        for (auto& channel_buffer : master_scratch_) {
            channel_buffer.assign(config.block_size, 0.0F);
        }

        for (std::size_t index = 0U; index < track_count_; ++index) {
            auto& track = tracks_[index];
            for (auto& channel_buffer : track.scratch) {
                channel_buffer.assign(config.block_size, 0.0F);
            }
            track.output_channels[0] = track.scratch[0].data();
            track.output_channels[1] = track.scratch[1].data();

            // Include the current child before invoking prepare(): it may
            // allocate partially and then report failure or throw.
            prepared_track_count_ = index + 1U;
            const auto child_prepared = track.processor->prepare(config);
            if (!child_prepared) {
                const std::string message =
                    "Unable to prepare audio graph track " + std::to_string(index) +
                    ": " + child_prepared.error().message;
                release();
                return core::Result<void>::failure(child_prepared.error().code, message);
            }
            const auto equalizer_prepared = track.equalizer->prepare(config.sample_rate);
            if (!equalizer_prepared) {
                const std::string message =
                    "Unable to prepare track equalizer " + std::to_string(index) +
                    ": " + equalizer_prepared.error().message;
                release();
                return core::Result<void>::failure(equalizer_prepared.error().code, message);
            }
            const auto compressor_prepared = track.compressor->prepare(config.sample_rate);
            if (!compressor_prepared) {
                const std::string message =
                    "Unable to prepare track compressor " + std::to_string(index) +
                    ": " + compressor_prepared.error().message;
                release();
                return core::Result<void>::failure(compressor_prepared.error().code, message);
            }
        }
    } catch (const std::bad_alloc&) {
        release();
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to prepare audio graph track buffers.");
    } catch (const std::exception& exception) {
        const std::string message =
            std::string("Audio graph preparation failed: ") + exception.what();
        release();
        return core::Result<void>::failure(core::ErrorCode::Internal, message);
    } catch (...) {
        release();
        return core::Result<void>::failure(
            core::ErrorCode::Internal,
            "Audio graph preparation failed with an unknown exception.");
    }

    prepared_config_ = config;
    active_input_channels_.store(config.input_channels, std::memory_order_release);
    prepared_ = true;
    return core::Result<void>::success();
}

void AudioGraphProcessor::release() noexcept {
    // The owner must guarantee callback quiescence before this method is called.
    prepared_ = false;
    active_input_channels_.store(0U, std::memory_order_release);
    clear_input_meters();
    prepared_config_ = AudioDeviceConfig{};
    for (std::size_t index = 0U; index < track_count_; ++index) {
        auto& track = tracks_[index];
        if (index < prepared_track_count_) {
            track.processor->release();
        }
        if (track.equalizer != nullptr) track.equalizer->release();
        if (track.compressor != nullptr) track.compressor->release();
        for (auto& channel_buffer : track.scratch) {
            std::vector<float>().swap(channel_buffer);
        }
        track.output_channels = {nullptr, nullptr};
    }
    for (auto& channel_buffer : master_scratch_) {
        std::vector<float>().swap(channel_buffer);
    }
    for (auto& route : input_monitor_routes_) {
        route.store(kDisabledInputMonitorRoute, std::memory_order_release);
    }
    prepared_track_count_ = 0U;
    clear_track_meters();
}

MixerChannel& AudioGraphProcessor::track_channel(std::size_t index) {
    if (index >= track_count_) {
        throw std::out_of_range("Audio graph track index is out of range.");
    }
    return mixer_.channel(index);
}

const MixerChannel& AudioGraphProcessor::track_channel(std::size_t index) const {
    if (index >= track_count_) {
        throw std::out_of_range("Audio graph track index is out of range.");
    }
    return mixer_.channel(index);
}

ParametricEqualizer& AudioGraphProcessor::track_equalizer(std::size_t index) {
    if (index >= track_count_ || tracks_[index].equalizer == nullptr) {
        throw std::out_of_range("Audio graph track equalizer is unavailable.");
    }
    return *tracks_[index].equalizer;
}

const ParametricEqualizer& AudioGraphProcessor::track_equalizer(std::size_t index) const {
    if (index >= track_count_ || tracks_[index].equalizer == nullptr) {
        throw std::out_of_range("Audio graph track equalizer is unavailable.");
    }
    return *tracks_[index].equalizer;
}

StereoCompressor& AudioGraphProcessor::track_compressor(std::size_t index) {
    if (index >= track_count_ || tracks_[index].compressor == nullptr) {
        throw std::out_of_range("Audio graph track compressor is unavailable.");
    }
    return *tracks_[index].compressor;
}

const StereoCompressor& AudioGraphProcessor::track_compressor(std::size_t index) const {
    if (index >= track_count_ || tracks_[index].compressor == nullptr) {
        throw std::out_of_range("Audio graph track compressor is unavailable.");
    }
    return *tracks_[index].compressor;
}

void AudioGraphProcessor::set_input_recorder(AudioInputRecorder* recorder) noexcept {
    input_recorder_.store(recorder, std::memory_order_seq_cst);
    if (recorder == nullptr) {
        // Readers increment before loading the pointer. Sequential consistency
        // ensures an in-flight reader is visible here, or it observes nullptr.
        while (active_recording_taps_.load(std::memory_order_seq_cst) != 0U) {
            std::this_thread::yield();
        }
    }
}


std::optional<float> AudioGraphProcessor::input_peak_level(
    std::size_t channel) const noexcept {
    if (channel >= active_input_channels_.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return std::bit_cast<float>(
        input_peak_bits_[channel].load(std::memory_order_acquire));
}

std::optional<float> AudioGraphProcessor::input_rms_level(
    std::size_t channel) const noexcept {
    if (channel >= active_input_channels_.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return std::bit_cast<float>(
        input_rms_bits_[channel].load(std::memory_order_acquire));
}

core::Result<void> AudioGraphProcessor::set_track_input_monitor(
    std::size_t track_index,
    bool enabled,
    std::uint32_t left_input_channel,
    std::uint32_t right_input_channel) {
    if (track_index >= track_count_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidArgument,
            "The requested audio graph track index is out of range.");
    }
    if (!enabled) {
        input_monitor_routes_[track_index].store(
            kDisabledInputMonitorRoute, std::memory_order_release);
        return core::Result<void>::success();
    }
    if (!prepared_) {
        return core::Result<void>::failure(
            core::ErrorCode::InvalidState,
            "Prepare the audio graph before enabling track input monitoring.");
    }
    if (prepared_config_.input_channels == 0U) {
        return core::Result<void>::failure(
            core::ErrorCode::Backend,
            "The active audio device has no capture input channels.");
    }
    if (left_input_channel >= prepared_config_.input_channels ||
        right_input_channel >= prepared_config_.input_channels) {
        return core::Result<void>::failure(
            core::ErrorCode::Validation,
            "The selected track monitor input channel is not available on the active device.");
    }

    input_monitor_routes_[track_index].store(
        pack_input_monitor_route(left_input_channel, right_input_channel),
        std::memory_order_release);
    return core::Result<void>::success();
}

bool AudioGraphProcessor::track_input_monitor_enabled(
    std::size_t track_index) const noexcept {
    if (track_index >= track_count_) return false;
    const auto route =
        input_monitor_routes_[track_index].load(std::memory_order_acquire);
    return monitor_route_left(route) != kDisabledMonitorChannel &&
        monitor_route_right(route) != kDisabledMonitorChannel;
}

void AudioGraphProcessor::clear_outputs(const AudioProcessContext& context) const noexcept {
    if (context.output_channels == nullptr) {
        return;
    }

    const auto output_count = std::min<std::uint32_t>(context.output_channel_count, 64U);
    for (std::uint32_t channel = 0U; channel < output_count; ++channel) {
        auto* output = context.output_channels[channel];
        if (output != nullptr) {
            std::fill_n(output, context.frame_count, 0.0F);
        }
    }
}

void AudioGraphProcessor::clear_input_meters() noexcept {
    const auto zero = std::bit_cast<std::uint32_t>(0.0F);
    for (auto& peak : input_peak_bits_) {
        peak.store(zero, std::memory_order_relaxed);
    }
    for (auto& rms : input_rms_bits_) {
        rms.store(zero, std::memory_order_relaxed);
    }
}

void AudioGraphProcessor::clear_track_meters() noexcept {
    float unused_left = 0.0F;
    float unused_right = 0.0F;
    (void)mixer_.process(nullptr, 0U, &unused_left, &unused_right, 0U);
    (void)master_mixer_.process(nullptr, 0U, &unused_left, &unused_right, 0U);
}

void AudioGraphProcessor::process(const AudioProcessContext& context) noexcept {
    if (!prepared_ ||
        context.output_channels == nullptr ||
        context.output_channel_count != 2U ||
        context.output_channels[0] == nullptr ||
        context.output_channels[1] == nullptr ||
        context.output_channels[0] == context.output_channels[1] ||
        context.sample_rate != prepared_config_.sample_rate ||
        context.input_channel_count != prepared_config_.input_channels ||
        context.input_channel_count > maximum_input_channels ||
        (context.input_channel_count > 0U && context.input_channels == nullptr)) {
        clear_outputs(context);
        clear_input_meters();
        clear_track_meters();
        return;
    }

    for (std::uint32_t input_channel = 0U;
         input_channel < context.input_channel_count;
         ++input_channel) {
        if (context.input_channels[input_channel] == nullptr) {
            clear_outputs(context);
            clear_input_meters();
            clear_track_meters();
            return;
        }
    }

    const auto maximum_block_frames = static_cast<std::size_t>(prepared_config_.block_size);
    const auto total_frames = static_cast<std::size_t>(context.frame_count);
    if (total_frames == 0U) {
        clear_input_meters();
        clear_track_meters();
        return;
    }

    // Publish input peak/RMS once per device callback. Local accumulators keep
    // the audio path bounded; UI reads only lock-free atomic snapshots.
    for (std::uint32_t channel = 0U;
         channel < context.input_channel_count;
         ++channel) {
        double sum_squares = 0.0;
        float peak = 0.0F;
        const auto* input = context.input_channels[channel];
        for (std::uint32_t frame = 0U; frame < context.frame_count; ++frame) {
            const float sample =
                std::isfinite(input[frame]) ? input[frame] : 0.0F;
            peak = std::max(peak, std::fabs(sample));
            const double wide_sample = static_cast<double>(sample);
            sum_squares += wide_sample * wide_sample;
        }
        const float rms = static_cast<float>(std::sqrt(
            sum_squares / static_cast<double>(context.frame_count)));
        input_peak_bits_[channel].store(
            std::bit_cast<std::uint32_t>(peak), std::memory_order_release);
        input_rms_bits_[channel].store(
            std::bit_cast<std::uint32_t>(rms), std::memory_order_release);
    }
    const auto zero = std::bit_cast<std::uint32_t>(0.0F);
    for (std::uint32_t channel = context.input_channel_count;
         channel < maximum_input_channels;
         ++channel) {
        input_peak_bits_[channel].store(zero, std::memory_order_relaxed);
        input_rms_bits_[channel].store(zero, std::memory_order_relaxed);
    }

    // Capture the physical input once per device callback, before per-track
    // processing. The recorder's producer path performs only bounded copies
    // into its preallocated queue; the worker owns all disk operations.
    active_recording_taps_.fetch_add(1U, std::memory_order_seq_cst);
    if (auto* recorder = input_recorder_.load(std::memory_order_seq_cst)) {
        recorder->capture(context);
    }
    active_recording_taps_.fetch_sub(1U, std::memory_order_seq_cst);

    std::array<const float*, maximum_input_channels> block_inputs{};
    std::array<MixerChannelInput, maximum_mixer_channels> mixer_inputs{};
    const MixerChannelInput master_input{
        master_scratch_[0].data(), master_scratch_[1].data(), false};

    mixer_.begin_meter_window();
    master_mixer_.begin_meter_window();

    for (std::size_t frame_offset = 0U;
         frame_offset < total_frames;
         frame_offset += maximum_block_frames) {
        const auto block_frames = std::min(
            maximum_block_frames, total_frames - frame_offset);

        for (std::uint32_t input_channel = 0U;
             input_channel < context.input_channel_count;
             ++input_channel) {
            const auto* input = context.input_channels[input_channel];
            block_inputs[input_channel] = input != nullptr
                ? input + frame_offset
                : nullptr;
        }

        for (std::size_t track_index = 0U;
             track_index < track_count_;
             ++track_index) {
            auto& track = tracks_[track_index];
            std::fill_n(track.output_channels[0], block_frames, 0.0F);
            std::fill_n(track.output_channels[1], block_frames, 0.0F);

            const AudioProcessContext track_context{
                context.input_channel_count > 0U ? block_inputs.data() : nullptr,
                track.output_channels.data(),
                context.input_channel_count,
                2U,
                static_cast<std::uint32_t>(block_frames),
                context.sample_rate,
                context.input_discontinuity
            };
            track.processor->process(track_context);

            const auto monitor_route =
                input_monitor_routes_[track_index].load(std::memory_order_acquire);
            const auto monitor_left = monitor_route_left(monitor_route);
            const auto monitor_right = monitor_route_right(monitor_route);
            if (monitor_left < context.input_channel_count &&
                monitor_right < context.input_channel_count) {
                const auto* input_left = block_inputs[monitor_left];
                const auto* input_right = block_inputs[monitor_right];
                if (input_left != nullptr && input_right != nullptr) {
                    for (std::size_t frame = 0U; frame < block_frames; ++frame) {
                        const float left_sample = std::isfinite(input_left[frame])
                            ? input_left[frame]
                            : 0.0F;
                        const float right_sample = std::isfinite(input_right[frame])
                            ? input_right[frame]
                            : 0.0F;
                        track.output_channels[0][frame] += left_sample;
                        track.output_channels[1][frame] += right_sample;
                    }
                }
            }

            track.equalizer->process(
                track.output_channels[0], track.output_channels[1],
                static_cast<std::uint32_t>(block_frames));
            track.compressor->process(
                track.output_channels[0], track.output_channels[1],
                static_cast<std::uint32_t>(block_frames));

            const bool monitor_is_mono =
                monitor_left == kDisabledMonitorChannel ||
                monitor_left == monitor_right;
            mixer_inputs[track_index] = {
                track.output_channels[0],
                track.output_channels[1],
                track.processor->is_mono_output() && monitor_is_mono
            };
        }

        const auto mixer_result = mixer_.process(
            mixer_inputs.data(),
            track_count_,
            master_scratch_[0].data(),
            master_scratch_[1].data(),
            block_frames);

        if (mixer_result != MixerProcessResult::Processed) {
            std::fill_n(master_scratch_[0].data(), block_frames, 0.0F);
            std::fill_n(master_scratch_[1].data(), block_frames, 0.0F);
        }

        const auto master_result = master_mixer_.process(
            &master_input,
            1U,
            context.output_channels[0] + frame_offset,
            context.output_channels[1] + frame_offset,
            block_frames);

        if (master_result != MixerProcessResult::Processed) {
            std::fill_n(context.output_channels[0] + frame_offset, block_frames, 0.0F);
            std::fill_n(context.output_channels[1] + frame_offset, block_frames, 0.0F);
        }
    }

    mixer_.end_meter_window();
    master_mixer_.end_meter_window();
}

} // namespace vmsound::audio
