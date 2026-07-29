#include "arpg/assets/types.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace arpg::assets {
namespace {

constexpr std::array<std::byte, 8U> artifact_magic{
    std::byte{'A'}, std::byte{'R'}, std::byte{'P'}, std::byte{'G'},
    std::byte{'A'}, std::byte{'S'}, std::byte{'T'}, std::byte{0U},
};
constexpr std::uint16_t artifact_version = 1U;
constexpr std::uint16_t artifact_header_size = 128U;

class Writer {
  public:
    void u8(const std::uint8_t value) { bytes_.push_back(static_cast<std::byte>(value)); }
    void u16(const std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value));
        u8(static_cast<std::uint8_t>(value >> 8U));
    }
    void u32(const std::uint32_t value) {
        for (std::size_t index = 0U; index < 4U; ++index) {
            u8(static_cast<std::uint8_t>(value >> (index * 8U)));
        }
    }
    void u64(const std::uint64_t value) {
        for (std::size_t index = 0U; index < 8U; ++index) {
            u8(static_cast<std::uint8_t>(value >> (index * 8U)));
        }
    }
    void f32(const float value) { u32(std::bit_cast<std::uint32_t>(value == 0.0F ? 0.0F : value)); }
    void raw(const std::span<const std::byte> bytes) { bytes_.insert(bytes_.end(), bytes.begin(), bytes.end()); }
    void raw(const std::span<const std::uint8_t> bytes) {
        for (const auto byte : bytes) {
            u8(byte);
        }
    }
    [[nodiscard]] auto take() && -> std::vector<std::byte> { return std::move(bytes_); }

  private:
    std::vector<std::byte> bytes_{};
};

class Reader {
  public:
    explicit Reader(const std::span<const std::byte> bytes) : bytes_(bytes) {}

    [[nodiscard]] auto remaining() const noexcept -> std::size_t { return bytes_.size() - offset_; }
    [[nodiscard]] auto offset() const noexcept -> std::size_t { return offset_; }
    [[nodiscard]] auto u8(std::uint8_t& value) noexcept -> bool {
        if (remaining() < 1U) {
            return false;
        }
        value = std::to_integer<std::uint8_t>(bytes_[offset_++]);
        return true;
    }
    [[nodiscard]] auto u16(std::uint16_t& value) noexcept -> bool {
        std::uint8_t low{};
        std::uint8_t high{};
        if (!u8(low) || !u8(high)) {
            return false;
        }
        value = static_cast<std::uint16_t>(low | (static_cast<std::uint16_t>(high) << 8U));
        return true;
    }
    [[nodiscard]] auto u32(std::uint32_t& value) noexcept -> bool {
        value = 0U;
        for (std::size_t index = 0U; index < 4U; ++index) {
            std::uint8_t byte{};
            if (!u8(byte)) {
                return false;
            }
            value |= static_cast<std::uint32_t>(byte) << (index * 8U);
        }
        return true;
    }
    [[nodiscard]] auto u64(std::uint64_t& value) noexcept -> bool {
        value = 0U;
        for (std::size_t index = 0U; index < 8U; ++index) {
            std::uint8_t byte{};
            if (!u8(byte)) {
                return false;
            }
            value |= static_cast<std::uint64_t>(byte) << (index * 8U);
        }
        return true;
    }
    [[nodiscard]] auto f32(float& value) noexcept -> bool {
        std::uint32_t bits{};
        if (!u32(bits)) {
            return false;
        }
        value = std::bit_cast<float>(bits);
        return true;
    }
    [[nodiscard]] auto raw(const std::size_t count, std::span<const std::byte>& bytes) noexcept -> bool {
        if (count > remaining()) {
            return false;
        }
        bytes = bytes_.subspan(offset_, count);
        offset_ += count;
        return true;
    }

  private:
    std::span<const std::byte> bytes_;
    std::size_t offset_{0U};
};

[[nodiscard]] auto fail_payload(std::string message) -> AssetResult<CpuAsset> {
    return AssetResult<CpuAsset>::failure(AssetErrorCode::corrupt_artifact, std::move(message));
}

[[nodiscard]] auto checked_product(const std::uint64_t left, const std::uint64_t right,
                                   std::uint64_t& result) noexcept -> bool {
    if (right != 0U && left > std::numeric_limits<std::uint64_t>::max() / right) {
        return false;
    }
    result = left * right;
    return true;
}

[[nodiscard]] auto valid_type(const AssetType type) noexcept -> bool {
    return type >= AssetType::shader && type <= AssetType::ui_layout;
}

[[nodiscard]] auto payload_matches_type(const AssetType type, const CpuAsset& asset) noexcept -> bool {
    switch (type) {
    case AssetType::shader:
        return std::holds_alternative<ShaderAsset>(asset);
    case AssetType::mesh:
        return std::holds_alternative<MeshAsset>(asset);
    case AssetType::texture:
        return std::holds_alternative<TextureAsset>(asset);
    case AssetType::map:
        return std::holds_alternative<MapAsset>(asset);
    case AssetType::ui_layout:
        return std::holds_alternative<UiLayoutAsset>(asset);
    default:
        return false;
    }
}

[[nodiscard]] auto valid_payload_schema(const AssetType type, const std::uint16_t schema_version) noexcept -> bool {
    return (type == AssetType::ui_layout && schema_version == 0U) ||
           (type != AssetType::ui_layout && valid_type(type) && schema_version == 1U);
}

[[nodiscard]] auto validate_payload_for_serialization(const CpuAsset& asset) -> AssetResult<void> {
    return std::visit(
        [](const auto& typed) -> AssetResult<void> {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, ShaderAsset>) {
                if ((typed.stage != ShaderStage::vertex && typed.stage != ShaderStage::fragment) ||
                    typed.spirv.empty() || typed.spirv.front() != 0x07230203U ||
                    typed.spirv.size() > max_spirv_bytes_m5 / sizeof(std::uint32_t) ||
                    typed.spirv.size() > std::numeric_limits<std::uint32_t>::max()) {
                    return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                      "shader payload is invalid or exceeds M5 limits");
                }
            } else if constexpr (std::is_same_v<T, MeshAsset>) {
                if (typed.vertices.empty() || typed.indices.empty() || typed.submeshes.empty() ||
                    typed.vertices.size() > std::numeric_limits<std::uint32_t>::max() ||
                    typed.indices.size() > std::numeric_limits<std::uint32_t>::max() ||
                    typed.submeshes.size() > std::numeric_limits<std::uint32_t>::max()) {
                    return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                      "mesh counts are invalid or exceed their wire representation");
                }
                const auto required = static_cast<std::uint64_t>(typed.vertices.size()) * 32ULL +
                                      static_cast<std::uint64_t>(typed.indices.size()) * 4ULL +
                                      static_cast<std::uint64_t>(typed.submeshes.size()) * 8ULL + 36ULL;
                if (required > max_artifact_bytes_m5) {
                    return AssetResult<void>::failure(AssetErrorCode::safety_limit_exceeded,
                                                      "mesh payload exceeds the M5 safety limit");
                }
                for (std::size_t axis = 0U; axis < typed.bounds_min.size(); ++axis) {
                    if (!std::isfinite(typed.bounds_min[axis]) || !std::isfinite(typed.bounds_max[axis]) ||
                        typed.bounds_min[axis] > typed.bounds_max[axis]) {
                        return AssetResult<void>::failure(AssetErrorCode::invalid_argument, "mesh bounds are invalid");
                    }
                }
                for (const auto& vertex : typed.vertices) {
                    const auto finite = [](const float value) { return std::isfinite(value); };
                    if (!std::all_of(vertex.position.begin(), vertex.position.end(), finite) ||
                        !std::all_of(vertex.normal.begin(), vertex.normal.end(), finite) ||
                        !std::all_of(vertex.uv.begin(), vertex.uv.end(), finite)) {
                        return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                          "mesh attributes must be finite");
                    }
                }
                if (std::any_of(typed.indices.begin(), typed.indices.end(),
                                [&](const std::uint32_t index) { return index >= typed.vertices.size(); })) {
                    return AssetResult<void>::failure(AssetErrorCode::invalid_argument, "mesh index is out of bounds");
                }
                for (const auto& submesh : typed.submeshes) {
                    if (submesh.index_count == 0U || submesh.first_index > typed.indices.size() ||
                        submesh.index_count > typed.indices.size() - submesh.first_index) {
                        return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                          "mesh submesh range is invalid");
                    }
                }
            } else if constexpr (std::is_same_v<T, TextureAsset>) {
                std::uint64_t pixels{};
                if (typed.width == 0U || typed.height == 0U ||
                    (typed.colour_space != ColourSpace::srgb && typed.colour_space != ColourSpace::linear) ||
                    (typed.alpha_mode != AlphaMode::straight && typed.alpha_mode != AlphaMode::opaque) ||
                    !checked_product(typed.width, typed.height, pixels) ||
                    pixels > (256ULL * 1024ULL * 1024ULL) / 4ULL || typed.rgba8.size() != pixels * 4ULL) {
                    return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                      "texture payload is invalid or exceeds M5 limits");
                }
                if (typed.alpha_mode == AlphaMode::opaque) {
                    for (std::size_t index = 3U; index < typed.rgba8.size(); index += 4U) {
                        if (typed.rgba8[index] != 255U) {
                            return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                              "opaque texture contains non-opaque alpha");
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, MapAsset>) {
                std::uint64_t cells{};
                if (typed.width == 0U || typed.height == 0U || !std::isfinite(typed.origin_x) ||
                    !std::isfinite(typed.origin_z) || !std::isfinite(typed.cell_size) || typed.cell_size <= 0.0F ||
                    !checked_product(typed.width, typed.height, cells) || cells > max_map_cells_m5 ||
                    typed.tiles.size() != cells ||
                    std::any_of(typed.tiles.begin(), typed.tiles.end(),
                                [](const std::uint8_t tile) { return tile > 3U; })) {
                    return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                      "map payload is invalid or exceeds M5 limits");
                }
            } else {
                if (typed.canonical_document.empty() || typed.canonical_document.size() > max_ui_bytes_m5 ||
                    sha256(typed.canonical_document) != typed.digest) {
                    return AssetResult<void>::failure(AssetErrorCode::invalid_argument,
                                                      "UI layout payload or digest is invalid");
                }
            }
            return AssetResult<void>::success();
        },
        asset);
}

} // namespace

auto serialize_payload(const CpuAsset& asset) -> AssetResult<std::vector<std::byte>> {
    const auto validation = validate_payload_for_serialization(asset);
    if (!validation) {
        return AssetResult<std::vector<std::byte>>::failure(validation.error().code, validation.error().message);
    }
    try {
        Writer writer;
        std::visit(
            [&writer](const auto& typed) {
                using T = std::decay_t<decltype(typed)>;
                if constexpr (std::is_same_v<T, ShaderAsset>) {
                    writer.u8(static_cast<std::uint8_t>(typed.stage));
                    writer.u8(0U);
                    writer.u16(0U);
                    writer.u32(static_cast<std::uint32_t>(typed.spirv.size()));
                    for (const auto word : typed.spirv) {
                        writer.u32(word);
                    }
                } else if constexpr (std::is_same_v<T, MeshAsset>) {
                    writer.u32(static_cast<std::uint32_t>(typed.vertices.size()));
                    writer.u32(static_cast<std::uint32_t>(typed.indices.size()));
                    writer.u32(static_cast<std::uint32_t>(typed.submeshes.size()));
                    for (const auto value : typed.bounds_min) {
                        writer.f32(value);
                    }
                    for (const auto value : typed.bounds_max) {
                        writer.f32(value);
                    }
                    for (const auto& vertex : typed.vertices) {
                        for (const auto value : vertex.position) {
                            writer.f32(value);
                        }
                        for (const auto value : vertex.normal) {
                            writer.f32(value);
                        }
                        for (const auto value : vertex.uv) {
                            writer.f32(value);
                        }
                    }
                    for (const auto index : typed.indices) {
                        writer.u32(index);
                    }
                    for (const auto& submesh : typed.submeshes) {
                        writer.u32(submesh.first_index);
                        writer.u32(submesh.index_count);
                    }
                } else if constexpr (std::is_same_v<T, TextureAsset>) {
                    writer.u32(typed.width);
                    writer.u32(typed.height);
                    writer.u8(static_cast<std::uint8_t>(typed.colour_space));
                    writer.u8(static_cast<std::uint8_t>(typed.alpha_mode));
                    writer.u16(0U);
                    writer.u64(typed.rgba8.size());
                    writer.raw(typed.rgba8);
                } else if constexpr (std::is_same_v<T, MapAsset>) {
                    writer.u32(typed.width);
                    writer.u32(typed.height);
                    writer.u32(1U);
                    writer.u32(0U);
                    writer.f32(typed.origin_x);
                    writer.f32(typed.origin_z);
                    writer.f32(typed.cell_size);
                    writer.u32(0U);
                    writer.u64(typed.tiles.size());
                    writer.raw(typed.tiles);
                } else {
                    writer.u16(1U);
                    writer.u16(0U);
                    writer.u32(0U);
                    writer.u64(typed.canonical_document.size());
                    writer.raw(typed.digest.bytes);
                    writer.raw(typed.canonical_document);
                }
            },
            asset);
        return AssetResult<std::vector<std::byte>>::success(std::move(writer).take());
    } catch (const std::bad_alloc&) {
        return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::allocation_failure,
                                                            "payload serialization allocation failed");
    }
}

auto deserialize_payload(const AssetType type, const std::uint16_t schema_version,
                         const std::span<const std::byte> bytes) -> AssetResult<CpuAsset> {
    if ((type == AssetType::ui_layout && schema_version != 0U) ||
        (type != AssetType::ui_layout && schema_version != 1U)) {
        return AssetResult<CpuAsset>::failure(AssetErrorCode::incompatible_version,
                                              "unsupported typed payload schema version");
    }
    try {
        Reader reader{bytes};
        if (type == AssetType::shader) {
            std::uint8_t stage{};
            std::uint8_t reserved8{};
            std::uint16_t reserved16{};
            std::uint32_t count{};
            if (!reader.u8(stage) || !reader.u8(reserved8) || !reader.u16(reserved16) || !reader.u32(count) ||
                reserved8 != 0U || reserved16 != 0U || (stage != 1U && stage != 2U) ||
                static_cast<std::uint64_t>(count) * 4ULL > max_spirv_bytes_m5 ||
                reader.remaining() != static_cast<std::size_t>(count) * 4U) {
                return fail_payload("invalid shader payload");
            }
            ShaderAsset shader{.stage = static_cast<ShaderStage>(stage)};
            shader.spirv.reserve(count);
            for (std::uint32_t index = 0U; index < count; ++index) {
                std::uint32_t word{};
                if (!reader.u32(word)) {
                    return fail_payload("truncated shader payload");
                }
                shader.spirv.push_back(word);
            }
            if (shader.spirv.empty() || shader.spirv.front() != 0x07230203U) {
                return fail_payload("shader payload does not contain SPIR-V");
            }
            return AssetResult<CpuAsset>::success(std::move(shader));
        }
        if (type == AssetType::texture) {
            TextureAsset texture;
            std::uint8_t colour{};
            std::uint8_t alpha{};
            std::uint16_t reserved{};
            std::uint64_t payload_size{};
            std::uint64_t pixel_count{};
            if (!reader.u32(texture.width) || !reader.u32(texture.height) || !reader.u8(colour) || !reader.u8(alpha) ||
                !reader.u16(reserved) || !reader.u64(payload_size) || reserved != 0U || colour < 1U || colour > 2U ||
                alpha < 1U || alpha > 2U || texture.width == 0U || texture.height == 0U ||
                !checked_product(texture.width, texture.height, pixel_count) ||
                pixel_count > (256ULL * 1024ULL * 1024ULL) / 4ULL || payload_size != pixel_count * 4ULL ||
                payload_size != reader.remaining()) {
                return fail_payload("invalid texture payload");
            }
            texture.colour_space = static_cast<ColourSpace>(colour);
            texture.alpha_mode = static_cast<AlphaMode>(alpha);
            texture.rgba8.resize(static_cast<std::size_t>(payload_size));
            std::span<const std::byte> pixels;
            static_cast<void>(reader.raw(texture.rgba8.size(), pixels));
            std::memcpy(texture.rgba8.data(), pixels.data(), pixels.size());
            if (texture.alpha_mode == AlphaMode::opaque) {
                for (std::size_t index = 3U; index < texture.rgba8.size(); index += 4U) {
                    if (texture.rgba8[index] != 255U) {
                        return fail_payload("opaque texture contains non-opaque alpha");
                    }
                }
            }
            return AssetResult<CpuAsset>::success(std::move(texture));
        }
        if (type == AssetType::map) {
            MapAsset map;
            std::uint32_t encoding{};
            std::uint32_t reserved0{};
            std::uint32_t reserved1{};
            std::uint64_t payload_size{};
            std::uint64_t cells{};
            if (!reader.u32(map.width) || !reader.u32(map.height) || !reader.u32(encoding) || !reader.u32(reserved0) ||
                !reader.f32(map.origin_x) || !reader.f32(map.origin_z) || !reader.f32(map.cell_size) ||
                !reader.u32(reserved1) || !reader.u64(payload_size) || encoding != 1U || reserved0 != 0U ||
                reserved1 != 0U || map.width == 0U || map.height == 0U || !std::isfinite(map.origin_x) ||
                !std::isfinite(map.origin_z) || !std::isfinite(map.cell_size) || map.cell_size <= 0.0F ||
                !checked_product(map.width, map.height, cells) || cells > max_map_cells_m5 || payload_size != cells ||
                payload_size != reader.remaining()) {
                return fail_payload("invalid map payload");
            }
            map.tiles.resize(static_cast<std::size_t>(payload_size));
            std::span<const std::byte> tiles;
            static_cast<void>(reader.raw(map.tiles.size(), tiles));
            for (std::size_t index = 0U; index < map.tiles.size(); ++index) {
                map.tiles[index] = std::to_integer<std::uint8_t>(tiles[index]);
                if (map.tiles[index] > 3U) {
                    return fail_payload("map payload contains an invalid tile value");
                }
            }
            return AssetResult<CpuAsset>::success(std::move(map));
        }
        if (type == AssetType::ui_layout) {
            std::uint16_t container{};
            std::uint16_t semantic{};
            std::uint32_t flags{};
            std::uint64_t size{};
            if (!reader.u16(container) || !reader.u16(semantic) || !reader.u32(flags) || !reader.u64(size) ||
                container != 1U || semantic != 0U || flags != 0U || size > max_ui_bytes_m5 ||
                reader.remaining() != 32U + size) {
                return fail_payload("invalid UI layout payload");
            }
            UiLayoutAsset layout;
            std::span<const std::byte> digest;
            std::span<const std::byte> document;
            static_cast<void>(reader.raw(32U, digest));
            static_cast<void>(reader.raw(static_cast<std::size_t>(size), document));
            std::memcpy(layout.digest.bytes.data(), digest.data(), digest.size());
            layout.canonical_document.assign(document.begin(), document.end());
            if (layout.canonical_document.empty() || sha256(layout.canonical_document) != layout.digest) {
                return fail_payload("UI layout digest mismatch");
            }
            return AssetResult<CpuAsset>::success(std::move(layout));
        }
        if (type != AssetType::mesh) {
            return fail_payload("invalid asset type");
        }
        MeshAsset mesh;
        std::uint32_t vertex_count{};
        std::uint32_t index_count{};
        std::uint32_t submesh_count{};
        if (!reader.u32(vertex_count) || !reader.u32(index_count) || !reader.u32(submesh_count)) {
            return fail_payload("truncated mesh header");
        }
        for (auto& value : mesh.bounds_min) {
            if (!reader.f32(value) || !std::isfinite(value)) {
                return fail_payload("invalid mesh bounds");
            }
        }
        for (auto& value : mesh.bounds_max) {
            if (!reader.f32(value) || !std::isfinite(value)) {
                return fail_payload("invalid mesh bounds");
            }
        }
        for (std::size_t axis = 0U; axis < mesh.bounds_min.size(); ++axis) {
            if (mesh.bounds_min[axis] > mesh.bounds_max[axis]) {
                return fail_payload("invalid mesh bounds");
            }
        }
        constexpr std::uint64_t vertex_bytes = 32U;
        const auto required = static_cast<std::uint64_t>(vertex_count) * vertex_bytes +
                              static_cast<std::uint64_t>(index_count) * 4ULL +
                              static_cast<std::uint64_t>(submesh_count) * 8ULL;
        if (required != reader.remaining() || vertex_count == 0U || index_count == 0U || submesh_count == 0U ||
            required > max_artifact_bytes_m5) {
            return fail_payload("invalid mesh counts or sizes");
        }
        mesh.vertices.resize(vertex_count);
        for (auto& vertex : mesh.vertices) {
            for (auto& value : vertex.position) {
                if (!reader.f32(value) || !std::isfinite(value)) {
                    return fail_payload("invalid mesh position");
                }
            }
            for (auto& value : vertex.normal) {
                if (!reader.f32(value) || !std::isfinite(value)) {
                    return fail_payload("invalid mesh normal");
                }
            }
            for (auto& value : vertex.uv) {
                if (!reader.f32(value) || !std::isfinite(value)) {
                    return fail_payload("invalid mesh UV");
                }
            }
        }
        mesh.indices.resize(index_count);
        for (auto& index : mesh.indices) {
            if (!reader.u32(index) || index >= vertex_count) {
                return fail_payload("mesh index is out of bounds");
            }
        }
        mesh.submeshes.resize(submesh_count);
        for (auto& submesh : mesh.submeshes) {
            if (!reader.u32(submesh.first_index) || !reader.u32(submesh.index_count) || submesh.index_count == 0U ||
                submesh.first_index > index_count || submesh.index_count > index_count - submesh.first_index) {
                return fail_payload("invalid mesh submesh range");
            }
        }
        return AssetResult<CpuAsset>::success(std::move(mesh));
    } catch (const std::bad_alloc&) {
        return AssetResult<CpuAsset>::failure(AssetErrorCode::allocation_failure, "payload parsing allocation failed");
    }
}

auto serialize_artifact(const Artifact& artifact) -> AssetResult<std::vector<std::byte>> {
    if (!artifact.id.valid() || !valid_type(artifact.type) ||
        !valid_payload_schema(artifact.type, artifact.payload_schema_version) ||
        !payload_matches_type(artifact.type, artifact.asset) ||
        !std::is_sorted(artifact.dependencies.begin(), artifact.dependencies.end()) ||
        std::adjacent_find(artifact.dependencies.begin(), artifact.dependencies.end()) != artifact.dependencies.end() ||
        std::binary_search(artifact.dependencies.begin(), artifact.dependencies.end(), artifact.id) ||
        std::any_of(artifact.dependencies.begin(), artifact.dependencies.end(),
                    [](const AssetId& dependency) { return !dependency.valid(); })) {
        return AssetResult<std::vector<std::byte>>::failure(
            AssetErrorCode::invalid_argument, "artifact identity, schema, payload type, or dependencies are invalid");
    }
    if (artifact.dependencies.size() > 65'535U) {
        return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::safety_limit_exceeded,
                                                            "artifact exceeds the M5 dependency safety limit");
    }
    const auto payload_result = serialize_payload(artifact.asset);
    if (!payload_result) {
        return AssetResult<std::vector<std::byte>>::failure(payload_result.error().code,
                                                            payload_result.error().message);
    }
    const auto& payload = payload_result.value();
    try {
        Writer body;
        for (const auto& dependency : artifact.dependencies) {
            body.raw(dependency.bytes);
        }
        body.raw(payload);
        auto body_bytes = std::move(body).take();
        const auto body_digest = sha256(body_bytes);
        Writer writer;
        writer.raw(artifact_magic);
        writer.u16(artifact_version);
        writer.u16(artifact_header_size);
        writer.u16(static_cast<std::uint16_t>(artifact.type));
        writer.u16(artifact.payload_schema_version);
        writer.u32(0U);
        writer.u32(0U);
        writer.raw(artifact.id.bytes);
        writer.u32(static_cast<std::uint32_t>(artifact.dependencies.size()));
        writer.u32(0U);
        writer.u64(artifact.dependencies.size() * 16ULL);
        writer.u64(payload.size());
        writer.raw(artifact.cook_key.bytes);
        writer.raw(body_digest.bytes);
        writer.raw(body_bytes);
        auto bytes = std::move(writer).take();
        if (bytes.size() > max_artifact_bytes_m5) {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::safety_limit_exceeded,
                                                                "artifact exceeds the M5 size safety limit");
        }
        return AssetResult<std::vector<std::byte>>::success(std::move(bytes));
    } catch (const std::bad_alloc&) {
        return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::allocation_failure,
                                                            "artifact serialization allocation failed");
    }
}

auto deserialize_artifact(const std::span<const std::byte> bytes) -> AssetResult<Artifact> {
    if (bytes.size() > max_artifact_bytes_m5) {
        return AssetResult<Artifact>::failure(AssetErrorCode::safety_limit_exceeded,
                                              "artifact exceeds the M5 size safety limit");
    }
    if (bytes.size() < artifact_header_size) {
        return AssetResult<Artifact>::failure(AssetErrorCode::corrupt_artifact, "artifact header is truncated");
    }
    try {
        Reader reader{bytes};
        std::span<const std::byte> magic;
        std::uint16_t version{};
        std::uint16_t header_size{};
        std::uint16_t raw_type{};
        Artifact artifact;
        std::uint32_t flags{};
        std::uint32_t reserved0{};
        std::uint32_t dependency_count{};
        std::uint32_t reserved1{};
        std::uint64_t dependency_bytes{};
        std::uint64_t payload_bytes{};
        std::span<const std::byte> id;
        std::span<const std::byte> cook_key;
        std::span<const std::byte> body_digest;
        if (!reader.raw(8U, magic) || !reader.u16(version) || !reader.u16(header_size) || !reader.u16(raw_type) ||
            !reader.u16(artifact.payload_schema_version) || !reader.u32(flags) || !reader.u32(reserved0) ||
            !reader.raw(16U, id) || !reader.u32(dependency_count) || !reader.u32(reserved1) ||
            !reader.u64(dependency_bytes) || !reader.u64(payload_bytes) || !reader.raw(32U, cook_key) ||
            !reader.raw(32U, body_digest)) {
            return AssetResult<Artifact>::failure(AssetErrorCode::corrupt_artifact, "artifact header is truncated");
        }
        artifact.type = static_cast<AssetType>(raw_type);
        std::memcpy(artifact.id.bytes.data(), id.data(), id.size());
        std::memcpy(artifact.cook_key.bytes.data(), cook_key.data(), cook_key.size());
        std::memcpy(artifact.body_digest.bytes.data(), body_digest.data(), body_digest.size());
        if (!std::equal(magic.begin(), magic.end(), artifact_magic.begin()) || version != artifact_version ||
            header_size != artifact_header_size || !valid_type(artifact.type) ||
            !valid_payload_schema(artifact.type, artifact.payload_schema_version) || flags != 0U || reserved0 != 0U ||
            reserved1 != 0U || !artifact.id.valid() || dependency_count > 65'535U ||
            dependency_bytes != static_cast<std::uint64_t>(dependency_count) * 16ULL ||
            dependency_bytes > std::numeric_limits<std::uint64_t>::max() - payload_bytes ||
            dependency_bytes + payload_bytes != reader.remaining()) {
            return AssetResult<Artifact>::failure(AssetErrorCode::corrupt_artifact,
                                                  "artifact header fields or exact sizes are invalid");
        }
        const auto body = bytes.subspan(reader.offset());
        if (sha256(body) != artifact.body_digest) {
            return AssetResult<Artifact>::failure(AssetErrorCode::corrupt_artifact, "artifact body digest mismatch");
        }
        artifact.dependencies.reserve(dependency_count);
        for (std::uint32_t index = 0U; index < dependency_count; ++index) {
            std::span<const std::byte> dependency;
            static_cast<void>(reader.raw(16U, dependency));
            AssetId id_value{};
            std::memcpy(id_value.bytes.data(), dependency.data(), dependency.size());
            artifact.dependencies.push_back(id_value);
        }
        if (!std::is_sorted(artifact.dependencies.begin(), artifact.dependencies.end()) ||
            std::adjacent_find(artifact.dependencies.begin(), artifact.dependencies.end()) !=
                artifact.dependencies.end() ||
            std::binary_search(artifact.dependencies.begin(), artifact.dependencies.end(), artifact.id) ||
            std::any_of(artifact.dependencies.begin(), artifact.dependencies.end(),
                        [](const AssetId& dependency) { return !dependency.valid(); })) {
            return AssetResult<Artifact>::failure(AssetErrorCode::corrupt_artifact,
                                                  "artifact dependencies are not sorted, unique, and non-self");
        }
        std::span<const std::byte> payload;
        static_cast<void>(reader.raw(static_cast<std::size_t>(payload_bytes), payload));
        auto payload_result = deserialize_payload(artifact.type, artifact.payload_schema_version, payload);
        if (!payload_result) {
            return AssetResult<Artifact>::failure(payload_result.error().code, payload_result.error().message);
        }
        artifact.asset = std::move(payload_result).value();
        return AssetResult<Artifact>::success(std::move(artifact));
    } catch (const std::bad_alloc&) {
        return AssetResult<Artifact>::failure(AssetErrorCode::allocation_failure, "artifact parsing allocation failed");
    }
}

} // namespace arpg::assets
