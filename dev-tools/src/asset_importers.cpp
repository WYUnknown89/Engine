#include "detail/asset_tool_detail.hpp"
#include "detail/process_runner.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cgltf.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <lodepng.h>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace arpg::tools::detail {
namespace {

template <typename T>
[[nodiscard]] auto import_failure(const assets::AssetErrorCode code, std::string message) -> assets::AssetResult<T> {
    return assets::AssetResult<T>::failure(code, std::move(message));
}

[[nodiscard]] auto read_u16(const std::span<const std::byte> bytes, const std::size_t offset) -> std::uint16_t {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(bytes[offset]) |
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U));
}

[[nodiscard]] auto read_u32(const std::span<const std::byte> bytes, const std::size_t offset) -> std::uint32_t {
    std::uint32_t value{};
    for (std::size_t index = 0U; index < 4U; ++index) {
        value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + index])) << (index * 8U);
    }
    return value;
}

[[nodiscard]] auto read_u64(const std::span<const std::byte> bytes, const std::size_t offset) -> std::uint64_t {
    std::uint64_t value{};
    for (std::size_t index = 0U; index < 8U; ++index) {
        value |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(bytes[offset + index])) << (index * 8U);
    }
    return value;
}

[[nodiscard]] auto checked_pixels(const std::uint32_t width, const std::uint32_t height,
                                  std::uint64_t& bytes) noexcept -> bool {
    if (width == 0U || height == 0U ||
        static_cast<std::uint64_t>(width) > std::numeric_limits<std::uint64_t>::max() / height) {
        return false;
    }
    const auto pixels = static_cast<std::uint64_t>(width) * height;
    if (pixels > (256ULL * 1024ULL * 1024ULL) / 4ULL) {
        return false;
    }
    bytes = pixels * 4ULL;
    return true;
}

struct TemporaryShaderFiles {
    std::filesystem::path directory{};
    std::filesystem::path source{};
    std::filesystem::path output{};

    ~TemporaryShaderFiles() {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }
};

[[nodiscard]] auto import_shader(const SourceEntry& entry) -> assets::AssetResult<assets::CpuAsset> {
    const std::string_view source{reinterpret_cast<const char*>(entry.source_bytes.data()), entry.source_bytes.size()};
    if (!validate_utf8(entry.source_bytes) || source.find('\0') != std::string_view::npos ||
        source.find("#include") != std::string_view::npos) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "shader must be UTF-8 without NUL or #include");
    }
    const auto temporary_id = assets::generate_system_asset_id();
    if (!temporary_id) {
        return import_failure<assets::CpuAsset>(temporary_id.error().code, temporary_id.error().message);
    }
    const auto temporary_directory =
        std::filesystem::temp_directory_path() / ("arpg-m5-" + assets::format_asset_id_compact(temporary_id.value()));
    std::error_code directory_error;
    if (!std::filesystem::create_directory(temporary_directory, directory_error) || directory_error) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::io_failure,
                                                "exclusive shader staging directory could not be created");
    }
    TemporaryShaderFiles temporary{
        .directory = temporary_directory,
        .source = temporary_directory / "source.glsl",
        .output = temporary_directory / "output.spv",
    };
    {
        std::ofstream source_stream{temporary.source, std::ios::binary | std::ios::out | std::ios::trunc};
        if (!source_stream ||
            !source_stream.write(reinterpret_cast<const char*>(entry.source_bytes.data()),
                                 static_cast<std::streamsize>(entry.source_bytes.size())) ||
            !source_stream.flush()) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::io_failure,
                                                    "captured shader source could not be staged");
        }
    }
    const auto stage = entry.metadata.shader_stage == assets::ShaderStage::vertex ? "vert" : "frag";
    const auto compile =
        run_process("glslc", {"--target-env=vulkan1.3", std::string{"-fshader-stage="} + stage, "-fentry-point=main",
                              "-Werror", "-O0", temporary.source.string(), "-o", temporary.output.string()});
    if (!compile || compile.value().exit_code != 0) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::shader_compiler_failure,
                                                compile ? "glslc failed: " + compile.value().output
                                                        : compile.error().message);
    }
    const auto validation = run_process("spirv-val", {"--target-env", "vulkan1.3", temporary.output.string()});
    if (!validation || validation.value().exit_code != 0) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::shader_validator_failure,
                                                validation ? "spirv-val failed: " + validation.value().output
                                                           : validation.error().message);
    }
    const auto bytes = read_file(temporary.output, assets::max_spirv_bytes_m5);
    if (!bytes) {
        return import_failure<assets::CpuAsset>(bytes.error().code, bytes.error().message);
    }
    if (bytes.value().empty() || bytes.value().size() % 4U != 0U) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::shader_validator_failure,
                                                "compiled shader has an invalid byte count");
    }
    assets::ShaderAsset shader{.stage = entry.metadata.shader_stage};
    shader.spirv.reserve(bytes.value().size() / 4U);
    for (std::size_t offset = 0U; offset < bytes.value().size(); offset += 4U) {
        shader.spirv.push_back(read_u32(bytes.value(), offset));
    }
    return assets::AssetResult<assets::CpuAsset>::success(std::move(shader));
}

[[nodiscard]] auto import_map(const SourceEntry& entry) -> assets::AssetResult<assets::CpuAsset> {
    constexpr std::array<std::byte, 8U> magic{
        std::byte{'A'}, std::byte{'R'}, std::byte{'P'}, std::byte{'G'},
        std::byte{'A'}, std::byte{'M'}, std::byte{'A'}, std::byte{'P'},
    };
    constexpr std::size_t header_size = 92U;
    const auto bytes = std::span<const std::byte>{entry.source_bytes};
    if (bytes.size() < header_size || !std::equal(magic.begin(), magic.end(), bytes.begin()) ||
        read_u16(bytes, 8U) != 1U || read_u16(bytes, 10U) != header_size || read_u32(bytes, 12U) != 0U ||
        read_u32(bytes, 16U) != 0U || read_u32(bytes, 28U) != 1U || read_u32(bytes, 32U) != 0U ||
        read_u32(bytes, 48U) != 0U) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                "AMAP v1 header is invalid");
    }
    assets::MapAsset map{
        .width = read_u32(bytes, 20U),
        .height = read_u32(bytes, 24U),
        .origin_x = std::bit_cast<float>(read_u32(bytes, 36U)),
        .origin_z = std::bit_cast<float>(read_u32(bytes, 40U)),
        .cell_size = std::bit_cast<float>(read_u32(bytes, 44U)),
    };
    const auto payload_size = read_u64(bytes, 52U);
    if (map.width == 0U || map.height == 0U || static_cast<std::uint64_t>(map.width) * map.height != payload_size ||
        payload_size > assets::max_map_cells_m5 || payload_size != bytes.size() - header_size ||
        !std::isfinite(map.origin_x) || !std::isfinite(map.origin_z) || !std::isfinite(map.cell_size) ||
        map.cell_size <= 0.0F) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "AMAP dimensions, values, or exact size are invalid");
    }
    assets::Sha256Digest expected{};
    std::memcpy(expected.bytes.data(), bytes.data() + 60U, expected.bytes.size());
    const auto payload = bytes.subspan(header_size);
    if (assets::sha256(payload) != expected) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "AMAP payload digest mismatch");
    }
    map.tiles.reserve(payload.size());
    for (const auto tile : payload) {
        const auto value = std::to_integer<std::uint8_t>(tile);
        if (value > 3U) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                    "AMAP contains an invalid tile value");
        }
        map.tiles.push_back(value);
    }
    return assets::AssetResult<assets::CpuAsset>::success(std::move(map));
}

[[nodiscard]] auto import_ui(const SourceEntry& entry) -> assets::AssetResult<assets::CpuAsset> {
    if (entry.source_bytes.empty() || entry.source_bytes.size() > assets::max_ui_bytes_m5 ||
        !validate_utf8(entry.source_bytes) ||
        (entry.source_bytes.size() >= 3U && entry.source_bytes[0U] == std::byte{0xEFU} &&
         entry.source_bytes[1U] == std::byte{0xBBU} && entry.source_bytes[2U] == std::byte{0xBFU})) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "UI layout must be non-BOM UTF-8 within 64 KiB");
    }
    std::vector<std::byte> canonical;
    canonical.reserve(entry.source_bytes.size());
    for (std::size_t index = 0U; index < entry.source_bytes.size(); ++index) {
        const auto byte = std::to_integer<std::uint8_t>(entry.source_bytes[index]);
        if (byte == '\r') {
            if (index + 1U >= entry.source_bytes.size() ||
                std::to_integer<std::uint8_t>(entry.source_bytes[index + 1U]) != '\n') {
                return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                        "UI layout contains a bare CR");
            }
            canonical.push_back(std::byte{'\n'});
            ++index;
            continue;
        }
        if ((byte < 0x20U && byte != '\n' && byte != '\t') || byte == 0x7FU) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                    "UI layout contains a forbidden control character");
        }
        canonical.push_back(entry.source_bytes[index]);
    }
    constexpr std::string_view header = "ARPG_UI_LAYOUT_OPAQUE 1\n";
    const std::string_view text{reinterpret_cast<const char*>(canonical.data()), canonical.size()};
    if (!text.starts_with(header) || canonical.size() <= header.size() || text.back() != '\n' ||
        (text.size() >= 2U && text[text.size() - 2U] == '\n')) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "UI layout header/body/final-LF contract is invalid");
    }
    std::size_t line_start = 0U;
    while (line_start < text.size()) {
        const auto line_end = text.find('\n', line_start);
        if (line_end > line_start && (text[line_end - 1U] == ' ' || text[line_end - 1U] == '\t')) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                    "UI layout lines must not have trailing whitespace");
        }
        line_start = line_end + 1U;
    }
    assets::UiLayoutAsset layout{.canonical_document = std::move(canonical)};
    layout.digest = assets::sha256(layout.canonical_document);
    return assets::AssetResult<assets::CpuAsset>::success(std::move(layout));
}

[[nodiscard]] auto import_texture(const SourceEntry& entry) -> assets::AssetResult<assets::CpuAsset> {
    if (entry.source_bytes.size() > 256ULL * 1024ULL * 1024ULL) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::safety_limit_exceeded,
                                                "PNG input exceeds the M5 safety limit");
    }
    LodePNGState state;
    lodepng_state_init(&state);
    struct Cleanup {
        LodePNGState* state;
        ~Cleanup() { lodepng_state_cleanup(state); }
    } cleanup{&state};
    state.info_raw.colortype = LCT_RGBA;
    state.info_raw.bitdepth = 8U;
    unsigned width{};
    unsigned height{};
    const auto* input = reinterpret_cast<const unsigned char*>(entry.source_bytes.data());
    const auto inspect_error = lodepng_inspect(&width, &height, &state, input, entry.source_bytes.size());
    std::uint64_t decoded_size{};
    if (inspect_error != 0U || !checked_pixels(width, height, decoded_size)) {
        return import_failure<assets::CpuAsset>(
            assets::AssetErrorCode::importer_failure,
            inspect_error != 0U ? std::string{"PNG inspection failed: "} + lodepng_error_text(inspect_error)
                                : "PNG dimensions exceed the M5 decoded-data safety limit");
    }
    unsigned char* decoded{};
    const auto decode_error = lodepng_decode(&decoded, &width, &height, &state, input, entry.source_bytes.size());
    std::unique_ptr<unsigned char, decltype(&std::free)> owner{decoded, &std::free};
    if (decode_error != 0U) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                std::string{"PNG decode failed: "} + lodepng_error_text(decode_error));
    }
    if (state.info_png.iccp_defined != 0U) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                "PNG ICC profiles are unsupported in M5");
    }
    if ((entry.metadata.colour_space == assets::ColourSpace::linear && state.info_png.srgb_defined != 0U) ||
        (state.info_png.gama_defined != 0U &&
         ((entry.metadata.colour_space == assets::ColourSpace::srgb && state.info_png.gama_gamma != 45455U) ||
          (entry.metadata.colour_space == assets::ColourSpace::linear && state.info_png.gama_gamma != 100000U)))) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::invalid_metadata,
                                                "PNG colour declarations conflict with texture metadata");
    }
    assets::TextureAsset texture{.width = width,
                                 .height = height,
                                 .colour_space = entry.metadata.colour_space,
                                 .alpha_mode = entry.metadata.alpha_mode};
    texture.rgba8.assign(decoded, decoded + decoded_size);
    if (texture.alpha_mode == assets::AlphaMode::opaque) {
        for (std::size_t index = 3U; index < texture.rgba8.size(); index += 4U) {
            if (texture.rgba8[index] != 255U) {
                return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                        "opaque texture contains a non-opaque pixel");
            }
        }
    }
    return assets::AssetResult<assets::CpuAsset>::success(std::move(texture));
}

[[nodiscard]] auto import_mesh(const SourceEntry& entry) -> assets::AssetResult<assets::CpuAsset> {
    if (entry.source_bytes.size() > 512ULL * 1024ULL * 1024ULL) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::safety_limit_exceeded,
                                                "GLB exceeds the M5 safety limit");
    }
    cgltf_options options{};
    cgltf_data* raw{};
    const auto parse_result = cgltf_parse(&options, entry.source_bytes.data(), entry.source_bytes.size(), &raw);
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data{raw, &cgltf_free};
    if (parse_result != cgltf_result_success || data == nullptr || data->file_type != cgltf_file_type_glb ||
        cgltf_validate(data.get()) != cgltf_result_success) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "cgltf rejected the binary glTF source");
    }
    if (data->meshes_count != 1U || data->skins_count != 0U || data->animations_count != 0U ||
        data->cameras_count != 0U || data->lights_count != 0U || data->materials_count != 0U ||
        data->images_count != 0U || data->textures_count != 0U || data->samplers_count != 0U ||
        data->nodes_count != 0U || data->scenes_count != 0U || data->extensions_required_count != 0U) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                "GLB uses an unsupported M5 scene feature");
    }
    for (cgltf_size index = 0U; index < data->buffers_count; ++index) {
        if (data->buffers[index].uri != nullptr) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                    "external GLB buffers are unsupported");
        }
    }
    if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "cgltf could not load the embedded GLB buffer");
    }
    assets::MeshAsset mesh;
    auto& source_mesh = data->meshes[0U];
    if (source_mesh.primitives_count == 0U) {
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                "GLB mesh contains no primitives");
    }
    for (cgltf_size primitive_index = 0U; primitive_index < source_mesh.primitives_count; ++primitive_index) {
        const auto& primitive = source_mesh.primitives[primitive_index];
        if (primitive.type != cgltf_primitive_type_triangles || primitive.material != nullptr ||
            primitive.targets_count != 0U) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                    "GLB primitive topology/material/morph is unsupported");
        }
        const cgltf_accessor* position{};
        const cgltf_accessor* normal{};
        const cgltf_accessor* uv{};
        for (cgltf_size attribute_index = 0U; attribute_index < primitive.attributes_count; ++attribute_index) {
            const auto& attribute = primitive.attributes[attribute_index];
            if (attribute.index != 0U) {
                return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                        "GLB attribute set index is unsupported");
            }
            if (attribute.type == cgltf_attribute_type_position) {
                if (position != nullptr) {
                    return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                            "GLB contains a duplicate POSITION attribute");
                }
                position = attribute.data;
            } else if (attribute.type == cgltf_attribute_type_normal) {
                if (normal != nullptr) {
                    return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                            "GLB contains a duplicate NORMAL attribute");
                }
                normal = attribute.data;
            } else if (attribute.type == cgltf_attribute_type_texcoord) {
                if (uv != nullptr) {
                    return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                            "GLB contains a duplicate TEXCOORD_0 attribute");
                }
                uv = attribute.data;
            } else {
                return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                        "GLB contains an attribute outside POSITION/NORMAL/TEXCOORD_0");
            }
        }
        if (position == nullptr || normal == nullptr || uv == nullptr || position->count != normal->count ||
            position->count != uv->count || position->component_type != cgltf_component_type_r_32f ||
            normal->component_type != cgltf_component_type_r_32f || uv->component_type != cgltf_component_type_r_32f ||
            position->type != cgltf_type_vec3 || normal->type != cgltf_type_vec3 || uv->type != cgltf_type_vec2 ||
            position->is_sparse != 0 || normal->is_sparse != 0 || uv->is_sparse != 0) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                    "GLB requires nonsparse float POSITION/NORMAL/TEXCOORD_0");
        }
        if (mesh.vertices.size() + position->count > std::numeric_limits<std::uint32_t>::max()) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::representational_limit_exceeded,
                                                    "mesh vertex count exceeds its wire representation");
        }
        const auto vertex_base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (cgltf_size vertex_index = 0U; vertex_index < position->count; ++vertex_index) {
            assets::MeshVertex vertex;
            if (cgltf_accessor_read_float(position, vertex_index, vertex.position.data(), vertex.position.size()) ==
                    0 ||
                cgltf_accessor_read_float(normal, vertex_index, vertex.normal.data(), vertex.normal.size()) == 0 ||
                cgltf_accessor_read_float(uv, vertex_index, vertex.uv.data(), vertex.uv.size()) == 0) {
                return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                        "cgltf could not read a mesh attribute");
            }
            const auto normal_length =
                std::sqrt(vertex.normal[0U] * vertex.normal[0U] + vertex.normal[1U] * vertex.normal[1U] +
                          vertex.normal[2U] * vertex.normal[2U]);
            if (!std::isfinite(normal_length) || normal_length <= 1.0e-6F ||
                std::any_of(vertex.position.begin(), vertex.position.end(),
                            [](const float value) { return !std::isfinite(value); }) ||
                std::any_of(vertex.uv.begin(), vertex.uv.end(),
                            [](const float value) { return !std::isfinite(value); })) {
                return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                        "mesh attributes must be finite with valid normals");
            }
            mesh.vertices.push_back(vertex);
        }
        const auto first_index = static_cast<std::uint32_t>(mesh.indices.size());
        const auto source_index_count = primitive.indices == nullptr ? position->count : primitive.indices->count;
        if (source_index_count == 0U || source_index_count % 3U != 0U ||
            mesh.indices.size() + source_index_count > std::numeric_limits<std::uint32_t>::max()) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                    "mesh primitive index count is invalid");
        }
        if (primitive.indices != nullptr &&
            (primitive.indices->type != cgltf_type_scalar || primitive.indices->is_sparse != 0 ||
             (primitive.indices->component_type != cgltf_component_type_r_16u &&
              primitive.indices->component_type != cgltf_component_type_r_32u))) {
            return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_format,
                                                    "mesh indices must be nonsparse U16 or U32");
        }
        for (cgltf_size index = 0U; index < source_index_count; ++index) {
            const auto local =
                primitive.indices == nullptr ? index : cgltf_accessor_read_index(primitive.indices, index);
            if (local >= position->count) {
                return import_failure<assets::CpuAsset>(assets::AssetErrorCode::importer_failure,
                                                        "mesh index is out of bounds");
            }
            mesh.indices.push_back(vertex_base + static_cast<std::uint32_t>(local));
        }
        mesh.submeshes.push_back(
            {.first_index = first_index, .index_count = static_cast<std::uint32_t>(source_index_count)});
    }
    mesh.bounds_min = mesh.vertices.front().position;
    mesh.bounds_max = mesh.vertices.front().position;
    for (const auto& vertex : mesh.vertices) {
        for (std::size_t axis = 0U; axis < 3U; ++axis) {
            mesh.bounds_min[axis] = std::min(mesh.bounds_min[axis], vertex.position[axis]);
            mesh.bounds_max[axis] = std::max(mesh.bounds_max[axis], vertex.position[axis]);
        }
    }
    return assets::AssetResult<assets::CpuAsset>::success(std::move(mesh));
}

} // namespace

auto shader_tool_identity() -> assets::AssetResult<std::string> {
    const auto compiler = run_process("glslc", {"--version"});
    const auto validator = run_process("spirv-val", {"--version"});
    if (!compiler || compiler.value().exit_code != 0 || !validator || validator.value().exit_code != 0) {
        return assets::AssetResult<std::string>::failure(assets::AssetErrorCode::shader_compiler_failure,
                                                         "cannot determine glslc/spirv-val tool identity");
    }
    return assets::AssetResult<std::string>::success("glslc[vulkan1.3,main,Werror,O0]\n" + compiler.value().output +
                                                     "\nspirv-val[vulkan1.3]\n" + validator.value().output);
}

auto import_source(const SourceEntry& entry, const std::string_view) -> assets::AssetResult<assets::CpuAsset> {
    switch (entry.metadata.type) {
    case assets::AssetType::shader:
        return import_shader(entry);
    case assets::AssetType::mesh:
        return import_mesh(entry);
    case assets::AssetType::texture:
        return import_texture(entry);
    case assets::AssetType::map:
        return import_map(entry);
    case assets::AssetType::ui_layout:
        return import_ui(entry);
    default:
        return import_failure<assets::CpuAsset>(assets::AssetErrorCode::unsupported_type,
                                                "source asset type is unsupported");
    }
}

} // namespace arpg::tools::detail
