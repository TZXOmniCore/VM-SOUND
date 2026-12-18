#include "audio/audio_file_decoder.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Audio file decoder recognizes standard uncompressed containers") {
    using vmsound::audio::is_supported_audio_file_extension;
    REQUIRE(is_supported_audio_file_extension("session.wav"));
    REQUIRE(is_supported_audio_file_extension("session.WAV"));
    REQUIRE(is_supported_audio_file_extension("session.aif"));
    REQUIRE(is_supported_audio_file_extension("session.AIFF"));
}

TEST_CASE("Audio file decoder rejects non-audio and project-document extensions") {
    using vmsound::audio::is_supported_audio_file_extension;
    REQUIRE_FALSE(is_supported_audio_file_extension("session.vmsproj"));
    REQUIRE_FALSE(is_supported_audio_file_extension("cover.png"));
    REQUIRE_FALSE(is_supported_audio_file_extension("notes.txt"));
}

#if defined(_WIN32)
TEST_CASE("Windows decoder routing recognizes Media Foundation audio containers") {
    using vmsound::audio::is_supported_audio_file_extension;
    REQUIRE(is_supported_audio_file_extension("mix.mp3"));
    REQUIRE(is_supported_audio_file_extension("mix.flac"));
    REQUIRE(is_supported_audio_file_extension("mix.m4a"));
    REQUIRE(is_supported_audio_file_extension("mix.aac"));
    REQUIRE(is_supported_audio_file_extension("mix.wma"));
    REQUIRE(is_supported_audio_file_extension("mix.adts"));
    REQUIRE(is_supported_audio_file_extension("mix.asf"));
    REQUIRE(is_supported_audio_file_extension("mix.3gp"));
    REQUIRE(is_supported_audio_file_extension("mix.3gpp"));
    REQUIRE(is_supported_audio_file_extension("mix.3gp2"));
    REQUIRE(is_supported_audio_file_extension("mix.3g2"));
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.ogg"));
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.opus"));
}
#else
TEST_CASE("Non-Windows build does not advertise Windows-only compressed decoders") {
    using vmsound::audio::is_supported_audio_file_extension;
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.mp3"));
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.flac"));
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.ogg"));
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.oga"));
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.m4a"));
    REQUIRE_FALSE(is_supported_audio_file_extension("mix.wma"));
}
#endif
