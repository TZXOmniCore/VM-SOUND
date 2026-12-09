#include "audio/aiff_decoder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace {

void append_tag(std::vector<std::byte>& bytes, const char* tag) {
    for (std::size_t index = 0U; index < 4U; ++index) {
        bytes.push_back(static_cast<std::byte>(
            static_cast<unsigned char>(tag[index])));
    }
}

void append_be_u16(std::vector<std::byte>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::byte>(value & 0xFFU));
}

void append_be_u32(std::vector<std::byte>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::byte>((value >> 24U) & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
    bytes.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::byte>(value & 0xFFU));
}

void append_chunk(
    std::vector<std::byte>& destination,
    const char* tag,
    const std::vector<std::byte>& payload) {
    append_tag(destination, tag);
    append_be_u32(destination, static_cast<std::uint32_t>(payload.size()));
    destination.insert(destination.end(), payload.begin(), payload.end());
    if ((payload.size() & 1U) != 0U) {
        destination.push_back(std::byte{0});
    }
}

[[nodiscard]] std::vector<std::byte> make_aiff(
    const std::vector<std::uint32_t>& raw_samples,
    std::uint16_t significant_bits,
    std::uint16_t channels = 1U,
    std::uint32_t sound_offset = 0U,
    bool include_odd_unknown_chunk = false) {
    const auto sample_bytes = static_cast<std::uint32_t>(
        (static_cast<std::uint32_t>(significant_bits) + 7U) / 8U);
    std::vector<std::byte> pcm;
    for (const auto raw : raw_samples) {
        for (std::uint32_t index = sample_bytes; index > 0U; --index) {
            const auto shift = (index - 1U) * 8U;
            pcm.push_back(static_cast<std::byte>(
                (raw >> shift) & 0xFFU));
        }
    }

    std::vector<std::byte> common;
    append_be_u16(common, channels);
    append_be_u32(common, static_cast<std::uint32_t>(
        raw_samples.size() / channels));
    append_be_u16(common, significant_bits);
    // IEEE 80-bit extended representation of 48000.0.
    append_be_u16(common, 0x400EU);
    const std::uint64_t mantissa = 0xBB80000000000000ULL;
    for (std::uint32_t index = 0U; index < 8U; ++index) {
        const auto shift = (7U - index) * 8U;
        common.push_back(static_cast<std::byte>(
            (mantissa >> shift) & 0xFFU));
    }

    std::vector<std::byte> sound;
    append_be_u32(sound, sound_offset);
    append_be_u32(sound, 0U); // Unblocked PCM.
    for (std::uint32_t index = 0U; index < sound_offset; ++index) {
        sound.push_back(std::byte{0x5A});
    }
    sound.insert(sound.end(), pcm.begin(), pcm.end());

    std::vector<std::byte> form;
    append_tag(form, "AIFF");
    if (include_odd_unknown_chunk) {
        append_chunk(form, "ANNO", {std::byte{0x7F}});
    }
    append_chunk(form, "COMM", common);
    append_chunk(form, "SSND", sound);

    std::vector<std::byte> file;
    append_tag(file, "FORM");
    append_be_u32(file, static_cast<std::uint32_t>(form.size()));
    file.insert(file.end(), form.begin(), form.end());
    return file;
}

} // namespace

TEST_CASE("AIFF decoder reads big-endian signed 16-bit PCM and extended sample rate") {
    const auto file = make_aiff(
        {0x4000U, 0xC000U, 0x7FFFU, 0x8000U},
        16U);

    const auto decoded = vmsound::audio::decode_aiff(
        std::span<const std::byte>(file.data(), file.size()));

    REQUIRE(decoded);
    REQUIRE(decoded.value().sample_rate == 48000U);
    REQUIRE(decoded.value().channel_count == 1U);
    REQUIRE(decoded.value().frame_count == 4U);
    REQUIRE(decoded.value().interleaved_samples.size() == 4U);
    REQUIRE(decoded.value().interleaved_samples[0] == 0.5F);
    REQUIRE(decoded.value().interleaved_samples[1] == -0.5F);
    REQUIRE(decoded.value().interleaved_samples[2] > 0.9999F);
    REQUIRE(decoded.value().interleaved_samples[3] == -1.0F);
}

TEST_CASE("AIFF decoder honors SSND offset and skips odd-sized ancillary chunks") {
    const auto file = make_aiff(
        {0x4000U, 0xC000U},
        16U,
        1U,
        3U,
        true);

    const auto decoded = vmsound::audio::decode_aiff(
        std::span<const std::byte>(file.data(), file.size()));

    REQUIRE(decoded);
    REQUIRE(decoded.value().frame_count == 2U);
    REQUIRE(decoded.value().interleaved_samples[0] == 0.5F);
    REQUIRE(decoded.value().interleaved_samples[1] == -0.5F);
}

TEST_CASE("AIFF decoder handles non-byte-aligned PCM precision in a left-justified container") {
    // 20 valid bits stored in a 24-bit container; the low four bits are padding.
    const auto file = make_aiff(
        {0x400000U, 0x800000U, 0x7FFFF0U},
        20U);

    const auto decoded = vmsound::audio::decode_aiff(
        std::span<const std::byte>(file.data(), file.size()));

    REQUIRE(decoded);
    REQUIRE(decoded.value().interleaved_samples[0] == 0.5F);
    REQUIRE(decoded.value().interleaved_samples[1] == -1.0F);
    REQUIRE(decoded.value().interleaved_samples[2] > 0.9999F);
}

TEST_CASE("AIFF decoder rejects compressed containers, truncated sound data and invalid limits") {
    auto compressed = make_aiff({0x4000U, 0xC000U}, 16U);
    compressed[11U] = std::byte{'C'};
    const auto compressed_result = vmsound::audio::decode_aiff(
        std::span<const std::byte>(compressed.data(), compressed.size()));
    REQUIRE_FALSE(compressed_result);
    REQUIRE(compressed_result.error().code == vmsound::core::ErrorCode::Validation);

    auto truncated = make_aiff({0x4000U, 0xC000U}, 16U);
    truncated.pop_back();
    const auto truncated_result = vmsound::audio::decode_aiff(
        std::span<const std::byte>(truncated.data(), truncated.size()));
    REQUIRE_FALSE(truncated_result);

    const auto valid = make_aiff({0x4000U, 0xC000U}, 16U);
    vmsound::audio::AudioDecodeOptions limits;
    limits.max_decoded_bytes = 4U;
    const auto over_budget = vmsound::audio::decode_aiff(
        std::span<const std::byte>(valid.data(), valid.size()), limits);
    REQUIRE_FALSE(over_budget);
    REQUIRE(over_budget.error().code == vmsound::core::ErrorCode::Validation);
}

TEST_CASE("AIFF decoder rejects unsupported bit depths and inconsistent offsets") {
    const auto invalid_bits = make_aiff({0x10U, 0x20U}, 4U);
    const auto bit_result = vmsound::audio::decode_aiff(
        std::span<const std::byte>(invalid_bits.data(), invalid_bits.size()));
    REQUIRE_FALSE(bit_result);
    REQUIRE(bit_result.error().code == vmsound::core::ErrorCode::Validation);

    auto invalid_offset = make_aiff({0x4000U, 0xC000U}, 16U);
    // SSND begins after FORM, COMM and the SSND chunk header. Offset field at
    // the first SSND data byte is changed to exceed the declared chunk payload.
    std::size_t ssnd_offset_field = 12U;
    while (ssnd_offset_field + 8U <= invalid_offset.size()) {
        const auto tag = invalid_offset[ssnd_offset_field];
        if (tag == std::byte{'S'} &&
            invalid_offset[ssnd_offset_field + 1U] == std::byte{'S'} &&
            invalid_offset[ssnd_offset_field + 2U] == std::byte{'N'} &&
            invalid_offset[ssnd_offset_field + 3U] == std::byte{'D'}) {
            ssnd_offset_field += 8U;
            break;
        }
        const auto chunk_size =
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(
                 invalid_offset[ssnd_offset_field + 4U])) << 24U) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(
                 invalid_offset[ssnd_offset_field + 5U])) << 16U) |
            (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(
                 invalid_offset[ssnd_offset_field + 6U])) << 8U) |
            static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(
                invalid_offset[ssnd_offset_field + 7U]));
        ssnd_offset_field += 8U + chunk_size + (chunk_size & 1U);
    }
    REQUIRE(ssnd_offset_field + 4U <= invalid_offset.size());
    invalid_offset[ssnd_offset_field] = std::byte{0xFF};
    invalid_offset[ssnd_offset_field + 1U] = std::byte{0xFF};
    invalid_offset[ssnd_offset_field + 2U] = std::byte{0xFF};
    invalid_offset[ssnd_offset_field + 3U] = std::byte{0xFF};

    const auto offset_result = vmsound::audio::decode_aiff(
        std::span<const std::byte>(invalid_offset.data(), invalid_offset.size()));
    REQUIRE_FALSE(offset_result);
}
