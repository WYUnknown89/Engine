#pragma once

#include "arpg/assets/asset_id.hpp"
#include "arpg/assets/types.hpp"

#include <filesystem>
#include <string>

namespace arpg::tools {

struct AssetToolSummary {
    std::size_t discovered{0U};
    std::size_t imported{0U};
    std::size_t written{0U};
    std::size_t reused{0U};
};

[[nodiscard]] auto initialize_asset_metadata(const std::filesystem::path& source) -> assets::AssetResult<void>;
[[nodiscard]] auto validate_assets(const std::filesystem::path& source_root) -> assets::AssetResult<AssetToolSummary>;
// The public command API intentionally mirrors the CLI's ordered source/destination operands.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] auto cook_assets(const std::filesystem::path& source_root,
                               const std::filesystem::path& compiled_root) -> assets::AssetResult<AssetToolSummary>;
[[nodiscard]] auto inspect_catalog(const std::filesystem::path& compiled_root) -> assets::AssetResult<std::string>;

} // namespace arpg::tools
