#pragma once

#include "arpg/assets/asset_id.hpp"
#include "arpg/assets/sha256.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>

namespace arpg::assets {

enum class AssetType : std::uint16_t {
    invalid = 0,
    shader = 1,
    mesh = 2,
    texture = 3,
    map = 4,
    ui_layout = 5,
};

enum class ShaderStage : std::uint8_t { vertex = 1, fragment = 2 };
enum class ColourSpace : std::uint8_t { srgb = 1, linear = 2 };
enum class AlphaMode : std::uint8_t { straight = 1, opaque = 2 };

struct ShaderAsset {
    ShaderStage stage{ShaderStage::vertex};
    std::vector<std::uint32_t> spirv{};
};

struct MeshVertex {
    std::array<float, 3U> position{};
    std::array<float, 3U> normal{};
    std::array<float, 2U> uv{};
};

struct MeshSubmesh {
    std::uint32_t first_index{0U};
    std::uint32_t index_count{0U};
};

struct MeshAsset {
    std::vector<MeshVertex> vertices{};
    std::vector<std::uint32_t> indices{};
    std::vector<MeshSubmesh> submeshes{};
    std::array<float, 3U> bounds_min{};
    std::array<float, 3U> bounds_max{};
};

struct TextureAsset {
    std::uint32_t width{0U};
    std::uint32_t height{0U};
    ColourSpace colour_space{ColourSpace::srgb};
    AlphaMode alpha_mode{AlphaMode::straight};
    std::vector<std::uint8_t> rgba8{};
};

struct MapAsset {
    std::uint32_t width{0U};
    std::uint32_t height{0U};
    float origin_x{0.0F};
    float origin_z{0.0F};
    float cell_size{1.0F};
    std::vector<std::uint8_t> tiles{};
};

struct UiLayoutAsset {
    std::vector<std::byte> canonical_document{};
    Sha256Digest digest{};
};

using CpuAsset = std::variant<ShaderAsset, MeshAsset, TextureAsset, MapAsset, UiLayoutAsset>;

struct Artifact {
    AssetId id{};
    AssetType type{AssetType::invalid};
    std::uint16_t payload_schema_version{0U};
    Sha256Digest cook_key{};
    Sha256Digest body_digest{};
    std::vector<AssetId> dependencies{};
    CpuAsset asset{};
};

[[nodiscard]] auto serialize_payload(const CpuAsset& asset) -> AssetResult<std::vector<std::byte>>;
[[nodiscard]] auto deserialize_payload(AssetType type, std::uint16_t schema_version,
                                       std::span<const std::byte> bytes) -> AssetResult<CpuAsset>;
[[nodiscard]] auto serialize_artifact(const Artifact& artifact) -> AssetResult<std::vector<std::byte>>;
[[nodiscard]] auto deserialize_artifact(std::span<const std::byte> bytes) -> AssetResult<Artifact>;

inline constexpr std::uint64_t max_artifact_bytes_m5 = 512ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t max_catalog_bytes_m5 = 256ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t max_spirv_bytes_m5 = 16ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t max_map_cells_m5 = 16'777'216ULL;
inline constexpr std::uint64_t max_ui_bytes_m5 = 64ULL * 1024ULL;

} // namespace arpg::assets
