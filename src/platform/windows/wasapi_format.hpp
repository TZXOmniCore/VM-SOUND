#pragma once

#ifdef _WIN32

#include "audio/pcm_conversion.hpp"

#include <Windows.h>
#include <ksmedia.h>

#include <cstdint>

namespace vmsound::audio::detail {

// Pure descriptor validation/conversion: kept separate from COM negotiation so
// malformed endpoint formats can be covered by deterministic unit tests.
[[nodiscard]] inline bool decode_wasapi_wave_format(
    const WAVEFORMATEX* format,
    PcmSampleFormat& pcm,
    std::uint32_t& channel_count) noexcept {
    if (format == nullptr || format->nChannels == 0U || format->nSamplesPerSec == 0U) return false;

    channel_count = format->nChannels;
    WORD tag = format->wFormatTag;
    const WORD bits = format->wBitsPerSample;
    WORD valid_bits = bits;

    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        if (format->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) return false;
        const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
        valid_bits = extensible->Samples.wValidBitsPerSample;
        if (valid_bits == 0U || valid_bits > bits) return false;
        if (IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
            tag = WAVE_FORMAT_IEEE_FLOAT;
        } else if (IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            tag = WAVE_FORMAT_PCM;
        } else {
            return false;
        }
    }

    if (tag == WAVE_FORMAT_IEEE_FLOAT && bits == 32U && valid_bits == 32U) {
        pcm = {PcmEncoding::Float32, 4U, 32U};
    } else if (tag == WAVE_FORMAT_PCM && bits == 16U) {
        pcm = {PcmEncoding::Signed16, 2U, valid_bits};
    } else if (tag == WAVE_FORMAT_PCM && bits == 24U) {
        pcm = {PcmEncoding::Signed24, 3U, valid_bits};
    } else if (tag == WAVE_FORMAT_PCM && bits == 32U) {
        pcm = {PcmEncoding::Signed32, 4U, valid_bits};
    } else {
        return false;
    }

    return format->nBlockAlign ==
        static_cast<std::uint32_t>(format->nChannels) * pcm.bytes_per_sample;
}

} // namespace vmsound::audio::detail

#endif // _WIN32
