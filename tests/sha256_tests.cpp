#include "audio/sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace {

[[nodiscard]] std::string to_hex(const vmsound::audio::Sha256Digest& digest) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2U);
    for (const auto byte_value : digest) {
        const auto value = std::to_integer<unsigned char>(byte_value);
        result.push_back(digits[(value >> 4U) & 0x0FU]);
        result.push_back(digits[value & 0x0FU]);
    }
    return result;
}

[[nodiscard]] std::span<const std::byte> as_bytes(std::string_view value) {
    return {reinterpret_cast<const std::byte*>(value.data()), value.size()};
}

} // namespace

TEST_CASE("SHA-256 matches the standard empty-input and abc test vectors") {
    REQUIRE(to_hex(vmsound::audio::sha256(as_bytes(""))) ==
        "e3b0c44298fc1c149afbf4c8996fb924"
        "27ae41e4649b934ca495991b7852b855");
    REQUIRE(to_hex(vmsound::audio::sha256(as_bytes("abc"))) ==
        "ba7816bf8f01cfea414140de5dae2223"
        "b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("SHA-256 streaming updates are equivalent to one-shot hashing") {
    using vmsound::audio::Sha256;
    const auto expected = vmsound::audio::sha256(as_bytes("abc"));
    Sha256 hasher;
    hasher.update(as_bytes("a"));
    hasher.update(as_bytes("b"));
    hasher.update(as_bytes("c"));
    REQUIRE(hasher.finish() == expected);
    REQUIRE(hasher.finish() == expected);
}
