#pragma once

#include "arpg/assets/error.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace arpg::assets {

struct AssetId {
    std::array<std::uint8_t, 16U> bytes{};

    [[nodiscard]] constexpr auto valid() const noexcept -> bool {
        for (const auto byte : bytes) {
            if (byte != 0U) {
                return true;
            }
        }
        return false;
    }

    auto operator<=>(const AssetId&) const noexcept = default;
};

struct AssetIdHash {
    [[nodiscard]] auto operator()(const AssetId& id) const noexcept -> std::size_t;
};

class IRandomBytes {
  public:
    virtual ~IRandomBytes() = default;
    [[nodiscard]] virtual auto fill(std::span<std::uint8_t> bytes) noexcept -> bool = 0;
};

[[nodiscard]] auto parse_asset_id(std::string_view text) -> AssetResult<AssetId>;
[[nodiscard]] auto format_asset_id(const AssetId& id) -> std::string;
[[nodiscard]] auto format_asset_id_compact(const AssetId& id) -> std::string;
[[nodiscard]] auto generate_asset_id(IRandomBytes& random) -> AssetResult<AssetId>;
[[nodiscard]] auto generate_system_asset_id() -> AssetResult<AssetId>;

} // namespace arpg::assets
