#pragma once

#include "audio/audio_engine.hpp"
#include "audio/audio_input_recorder.hpp"
#include "audio/stereo_mixer.hpp"
#include "audio/parametric_equalizer.hpp"
#include "audio/stereo_compressor.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace vmsound::audio {

// A fixed-capacity source-track graph for the first stereo playback milestone.
// Each child processor renders into a graph-owned planar scratch buffer; the
// graph then applies the track's mixer controls and sums to the device output.
//
// Track topology and prepare/release are control-thread operations. They must
// only be changed while the owning AudioEngine callback is quiescent. Runtime
// gain/pan/mute/solo controls may be changed concurrently through MixerChannel.
class AudioGraphProcessor final : public IAudioProcessor {
public:
    AudioGraphProcessor();

    AudioGraphProcessor(const AudioGraphProcessor&) = delete;
    AudioGraphProcessor& operator=(const AudioGraphProcessor&) = delete;

    [[nodiscard]] core::Result<std::size_t> add_track(
        std::unique_ptr<IAudioProcessor> processor);
    [[nodiscard]] core::Result<void> remove_track(std::size_t index);

    // prepare() allocates per-track scratch memory and prepares all children
    // before the AudioEngine enables callback delivery. This initial graph
    // milestone intentionally requires a two-channel output device.
    [[nodiscard]] core::Result<void> prepare(const AudioDeviceConfig& config) override;

    // Must be called only after the owning AudioEngine has stopped and joined
    // its callback. Retains track processors and mixer controls, but permits
    // topology changes and a subsequent prepare() for another device format.
    void release() noexcept;

    [[nodiscard]] std::size_t track_count() const noexcept { return track_count_; }
    [[nodiscard]] bool is_prepared() const noexcept { return prepared_; }

    // Invalid track indices throw std::out_of_range. These accessors are for
    // control/UI code, not the audio callback.
    [[nodiscard]] MixerChannel& track_channel(std::size_t index);
    [[nodiscard]] const MixerChannel& track_channel(std::size_t index) const;

    // Per-track eight-band insert EQ, updated through the control-thread API.
    [[nodiscard]] ParametricEqualizer& track_equalizer(std::size_t index);
    [[nodiscard]] const ParametricEqualizer& track_equalizer(std::size_t index) const;
    [[nodiscard]] StereoCompressor& track_compressor(std::size_t index);
    [[nodiscard]] const StereoCompressor& track_compressor(std::size_t index) const;

    // Live input metering is published atomically for control/UI readers.
    // An unconfigured input channel returns nullopt.
    [[nodiscard]] std::optional<float> input_peak_level(
        std::size_t channel) const noexcept;
    [[nodiscard]] std::optional<float> input_rms_level(
        std::size_t channel) const noexcept;

    // Add selected live device input channels to one track before its EQ/compressor.
    // This runtime-only route is cleared when the graph is released.
    [[nodiscard]] core::Result<void> set_track_input_monitor(
        std::size_t track_index,
        bool enabled,
        std::uint32_t left_input_channel = 0U,
        std::uint32_t right_input_channel = 0U);
    [[nodiscard]] bool track_input_monitor_enabled(
        std::size_t track_index) const noexcept;

    // Publish or detach the single capture sink. The recorder is non-owning and
    // must outlive its attachment; atomic publication is safe while callbacks run.
    void set_input_recorder(AudioInputRecorder* recorder) noexcept;

    // Master controls are independent of per-track controls and are applied
    // after all source tracks have been summed.
    [[nodiscard]] MixerChannel& master_channel() noexcept {
        return master_mixer_.channel(0U);
    }
    [[nodiscard]] const MixerChannel& master_channel() const noexcept {
        return master_mixer_.channel(0U);
    }

    // Real-time contract: no allocation, locks, I/O, logging or exceptions.
    // Processes large callbacks in prepared block-sized chunks.
    void process(const AudioProcessContext& context) noexcept override;

private:
    struct TrackNode final {
        std::unique_ptr<IAudioProcessor> processor;
        std::unique_ptr<ParametricEqualizer> equalizer;
        std::unique_ptr<StereoCompressor> compressor;
        std::array<std::vector<float>, 2U> scratch;
        std::array<float*, 2U> output_channels{nullptr, nullptr};
    };

    static constexpr std::size_t maximum_input_channels = 64U;

    void clear_outputs(const AudioProcessContext& context) const noexcept;
    void clear_track_meters() noexcept;
    void clear_input_meters() noexcept;

    std::array<TrackNode, maximum_mixer_channels> tracks_{};
    std::array<std::vector<float>, 2U> master_scratch_{};
    StereoMixer mixer_{};
    StereoMixer master_mixer_{};
    std::atomic<AudioInputRecorder*> input_recorder_{nullptr};
    std::atomic<std::uint32_t> active_recording_taps_{0U};
    std::array<std::atomic<std::uint32_t>, maximum_input_channels> input_peak_bits_{};
    std::array<std::atomic<std::uint32_t>, maximum_input_channels> input_rms_bits_{};
    std::atomic<std::uint32_t> active_input_channels_{0U};
    std::array<std::atomic<std::uint64_t>, maximum_mixer_channels>
        input_monitor_routes_{};
    std::size_t track_count_{0U}; // Control-thread-only topology.
    std::size_t prepared_track_count_{0U}; // Includes a child with a failed partial prepare.
    AudioDeviceConfig prepared_config_{};
    bool prepared_{false}; // Immutable while callback delivery is active.
};

static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
              "Input meter publication must be lock-free.");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Input monitor route publication must be lock-free.");

} // namespace vmsound::audio
