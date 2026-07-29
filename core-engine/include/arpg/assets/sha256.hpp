#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace arpg::assets {

struct Sha256Digest {
    std::array<std::uint8_t, 32U> bytes{};
    auto operator<=>(const Sha256Digest&) const noexcept = default;
};

[[nodiscard]] auto sha256(std::span<const std::byte> bytes) noexcept -> Sha256Digest;
[[nodiscard]] auto format_sha256(const Sha256Digest& digest) -> std::string;

} // namespace arpg::assets
