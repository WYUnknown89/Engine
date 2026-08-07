#pragma once

#include "arpg/assets/catalog.hpp"
#include "arpg/assets/types.hpp"
#include "arpg/assets/virtual_path.hpp"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace arpg::tools::detail {

struct Metadata {
    assets::AssetId id{};
    assets::AssetType type{assets::AssetType::invalid};
    assets::ShaderStage shader_stage{assets::ShaderStage::vertex};
    assets::ColourSpace colour_space{assets::ColourSpace::srgb};
    assets::AlphaMode alpha_mode{assets::AlphaMode::straight};
    std::vector<assets::AssetId> dependencies{};
};

struct SourceEntry {
    std::filesystem::path source_path{};
    std::filesystem::path metadata_path{};
    assets::VirtualPath alias{};
    Metadata metadata{};
    std::vector<std::byte> source_bytes{};
    std::string canonical_metadata{};
};

[[nodiscard]] auto read_file(const std::filesystem::path& path,
                             std::uint64_t safety_limit) -> assets::AssetResult<std::vector<std::byte>>;
[[nodiscard]] auto validate_utf8(std::span<const std::byte> bytes) noexcept -> bool;
[[nodiscard]] auto recognized_type(std::string_view alias) noexcept -> assets::AssetType;
[[nodiscard]] auto parse_metadata(std::span<const std::byte> bytes,
                                  std::string_view alias) -> assets::AssetResult<std::pair<Metadata, std::string>>;
[[nodiscard]] auto write_metadata(const Metadata& metadata) -> std::string;
[[nodiscard]] auto validate_source_aliases(std::span<const std::string_view> aliases) -> assets::AssetResult<void>;
[[nodiscard]] auto discover(const std::filesystem::path& source_root) -> assets::AssetResult<std::vector<SourceEntry>>;
[[nodiscard]] auto import_source(const SourceEntry& entry,
                                 std::string_view shader_tool_identity) -> assets::AssetResult<assets::CpuAsset>;
[[nodiscard]] auto shader_tool_identity() -> assets::AssetResult<std::string>;

} // namespace arpg::tools::detail
