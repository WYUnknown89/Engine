#pragma once

#include "arpg/assets/asset_id.hpp"
#include "arpg/assets/sha256.hpp"
#include "arpg/assets/types.hpp"
#include "arpg/renderer/renderer.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace arpg::tests::m5 {

[[nodiscard]] inline auto load_spirv(const std::filesystem::path& path) -> std::vector<std::uint32_t> {
    std::ifstream stream{path, std::ios::binary | std::ios::ate};
    if (!stream) {
        throw std::runtime_error{"SPIR-V fixture is missing"};
    }
    const auto size = static_cast<std::size_t>(stream.tellg());
    std::vector<std::uint32_t> words(size / sizeof(std::uint32_t));
    stream.seekg(0, std::ios::beg);
    stream.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(size));
    if (!stream || size == 0U || size % sizeof(std::uint32_t) != 0U) {
        throw std::runtime_error{"SPIR-V fixture is invalid"};
    }
    return words;
}

struct RendererProofAssets {
    std::vector<std::uint32_t> vertex_shader{load_spirv(ARPG_M4_VERTEX_SHADER_PATH)};
    std::vector<std::uint32_t> fragment_shader{load_spirv(ARPG_M4_FRAGMENT_SHADER_PATH)};
    assets::MeshAsset mesh{
        .vertices =
            {
                {.position = {-0.5F, -0.5F, 0.0F}, .normal = {0.2F, 0.3F, 1.0F}, .uv = {0.0F, 0.0F}},
                {.position = {0.5F, -0.5F, 0.0F}, .normal = {1.0F, 0.3F, 0.2F}, .uv = {1.0F, 0.0F}},
                {.position = {0.0F, 0.5F, 0.0F}, .normal = {0.2F, 1.0F, 0.3F}, .uv = {0.5F, 1.0F}},
            },
        .indices = {0U, 1U, 2U},
        .submeshes = {{.first_index = 0U, .index_count = 3U}},
        .bounds_min = {-0.5F, -0.5F, 0.0F},
        .bounds_max = {0.5F, 0.5F, 0.0F},
    };
    assets::TextureAsset texture{
        .width = 1U,
        .height = 1U,
        .colour_space = assets::ColourSpace::srgb,
        .alpha_mode = assets::AlphaMode::opaque,
        .rgba8 = {255U, 255U, 255U, 255U},
    };

    [[nodiscard]] auto shader_views() const noexcept -> renderer::ShaderProgramViews {
        return {.vertex = vertex_shader, .fragment = fragment_shader};
    }

    [[nodiscard]] auto
    upload(renderer::Renderer& target) -> std::pair<renderer::GpuMeshHandle, renderer::GpuTextureHandle> {
        const auto mesh_bytes = assets::serialize_payload(mesh).value();
        const auto texture_bytes = assets::serialize_payload(texture).value();
        const auto mesh_upload = target.upload_mesh(
            assets::parse_asset_id("66666666-6666-4666-8666-666666666666").value(), assets::sha256(mesh_bytes), mesh);
        const auto texture_upload =
            target.upload_texture(assets::parse_asset_id("77777777-7777-4777-8777-777777777777").value(),
                                  assets::sha256(texture_bytes), texture);
        if (!mesh_upload || !texture_upload) {
            throw std::runtime_error{"renderer proof upload failed"};
        }
        return {mesh_upload.handle, texture_upload.handle};
    }
};

} // namespace arpg::tests::m5
