#pragma once

#include <cstdint>

namespace vmsound::audio {

struct AudioDeviceConfig {
    double sample_rate{48000.0};
    std::uint32_t block_size{512};
    std::uint32_t input_channels{2};
    std::uint32_t output_channels{2};

    [[nodiscard]] bool is_valid() const noexcept {
        return sample_rate >= 8000.0 && sample_rate <= 384000.0 &&
               block_size >= 16U && block_size <= 8192U &&
               input_channels <= 64U &&
               output_channels > 0U && output_channels <= 64U;
    }
};

// Non-owning data. Pointer arrays and sample storage belong to the device
// backend and are valid only for the duration of the callback.
struct AudioCallbackData {
    const float* const* input_channels{nullptr};
    float* const* output_channels{nullptr};
    std::uint32_t input_channel_count{0};
    std::uint32_t output_channel_count{0};
    std::uint32_t frame_count{0};
};

struct AudioProcessContext {
    const float* const* input_channels{nullptr};
    float* const* output_channels{nullptr};
    std::uint32_t input_channel_count{0};
    std::uint32_t output_channel_count{0};
    std::uint32_t frame_count{0};
    double sample_rate{48000.0};
};

} // namespace vmsound::audio
