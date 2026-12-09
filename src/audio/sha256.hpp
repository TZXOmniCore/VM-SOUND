#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vmsound::audio {

using Sha256Digest = std::array<std::byte, 32U>;

class Sha256 final {
public:
    Sha256() noexcept;
    void update(std::span<const std::byte> bytes) noexcept;
    [[nodiscard]] Sha256Digest finish() noexcept;

private:
    void transform(const std::byte* block) noexcept;

    std::array<std::uint32_t, 8U> state_{};
    std::array<std::byte, 64U> buffer_{};
    std::uint64_t total_bytes_{0U};
    std::size_t buffered_bytes_{0U};
    bool finished_{false};
};

[[nodiscard]] Sha256Digest sha256(std::span<const std::byte> bytes) noexcept;

} // namespace vmsound::audio
