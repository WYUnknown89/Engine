#pragma once

#include "arpg/assets/error.hpp"

#include <compare>
#include <string>
#include <string_view>
#include <utility>

namespace arpg::assets {

class VirtualPath {
  public:
    VirtualPath() = default;
    [[nodiscard]] static auto parse(std::string_view text) -> AssetResult<VirtualPath>;
    [[nodiscard]] auto string() const noexcept -> std::string_view { return value_; }
    auto operator<=>(const VirtualPath&) const noexcept = default;

  private:
    explicit VirtualPath(std::string value) : value_(std::move(value)) {}
    std::string value_{};
};

[[nodiscard]] auto ascii_case_fold(std::string_view value) -> std::string;

} // namespace arpg::assets
