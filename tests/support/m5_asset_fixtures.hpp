#pragma once

#include "arpg/assets/sha256.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <lodepng.h>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace arpg::tests::m5 {

inline void write_bytes(const std::filesystem::path& path, const std::vector<std::byte>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream{path, std::ios::binary | std::ios::trunc};
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!stream) {
        throw std::runtime_error{"fixture write failed"};
    }
}

inline void write_text(const std::filesystem::path& path, const std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream{path, std::ios::binary | std::ios::trunc};
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!stream) {
        throw std::runtime_error{"fixture write failed"};
    }
}

[[nodiscard]] inline auto read_bytes(const std::filesystem::path& path) -> std::vector<std::byte> {
    std::ifstream stream{path, std::ios::binary | std::ios::ate};
    if (!stream) {
        throw std::runtime_error{"fixture read failed"};
    }
    const auto size = static_cast<std::size_t>(stream.tellg());
    std::vector<std::byte> bytes(size);
    stream.seekg(0, std::ios::beg);
    if (size > 0U) {
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    }
    if (!stream) {
        throw std::runtime_error{"fixture read failed"};
    }
    return bytes;
}

[[nodiscard]] inline auto
snapshot_tree(const std::filesystem::path& root) -> std::map<std::string, std::vector<std::byte>, std::less<>> {
    std::map<std::string, std::vector<std::byte>, std::less<>> snapshot;
    for (const auto& entry : std::filesystem::recursive_directory_iterator{root}) {
        if (entry.is_regular_file()) {
            snapshot.emplace(std::filesystem::relative(entry.path(), root).generic_string(), read_bytes(entry.path()));
        }
    }
    return snapshot;
}

inline void append_u16(std::vector<std::byte>& bytes, const std::uint16_t value) {
    bytes.push_back(static_cast<std::byte>(value));
    bytes.push_back(static_cast<std::byte>(value >> 8U));
}

inline void append_u32(std::vector<std::byte>& bytes, const std::uint32_t value) {
    for (std::size_t index = 0U; index < 4U; ++index) {
        bytes.push_back(static_cast<std::byte>(value >> (index * 8U)));
    }
}

inline void append_u64(std::vector<std::byte>& bytes, const std::uint64_t value) {
    for (std::size_t index = 0U; index < 8U; ++index) {
        bytes.push_back(static_cast<std::byte>(value >> (index * 8U)));
    }
}

inline void append_f32(std::vector<std::byte>& bytes, const float value) {
    append_u32(bytes, std::bit_cast<std::uint32_t>(value));
}

inline auto metadata(const std::string_view id, const std::string_view type,
                     const std::string_view extra = {}) -> std::string {
    std::string value{"ARPG_ASSET_META 1\nasset_id="};
    value += id;
    value += "\nasset_type=";
    value += type;
    value += '\n';
    value += extra;
    return value;
}

inline auto make_glb() -> std::vector<std::byte> {
    std::string json =
        R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":102}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},{"buffer":0,"byteOffset":72,"byteLength":24},{"buffer":0,"byteOffset":96,"byteLength":6}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},{"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"mode":4}]}]})";
    while (json.size() % 4U != 0U) {
        json.push_back(' ');
    }
    std::vector<std::byte> binary;
    for (const auto value : std::array<float, 9U>{-0.5F, 0.0F, 0.0F, 0.5F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F}) {
        append_f32(binary, value);
    }
    for (std::size_t index = 0U; index < 3U; ++index) {
        append_f32(binary, 0.0F);
        append_f32(binary, 0.0F);
        append_f32(binary, 1.0F);
    }
    for (const auto value : std::array<float, 6U>{0.0F, 0.0F, 1.0F, 0.0F, 0.5F, 1.0F}) {
        append_f32(binary, value);
    }
    append_u16(binary, 0U);
    append_u16(binary, 1U);
    append_u16(binary, 2U);
    while (binary.size() % 4U != 0U) {
        binary.push_back(std::byte{0U});
    }
    std::vector<std::byte> output;
    append_u32(output, 0x46546C67U);
    append_u32(output, 2U);
    append_u32(output, static_cast<std::uint32_t>(12U + 8U + json.size() + 8U + binary.size()));
    append_u32(output, static_cast<std::uint32_t>(json.size()));
    append_u32(output, 0x4E4F534AU);
    for (const auto character : json) {
        output.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
    }
    append_u32(output, static_cast<std::uint32_t>(binary.size()));
    append_u32(output, 0x004E4942U);
    output.insert(output.end(), binary.begin(), binary.end());
    return output;
}

inline auto make_amap() -> std::vector<std::byte> {
    std::vector<std::byte> payload{std::byte{1U}, std::byte{2U}, std::byte{3U}, std::byte{0U}};
    std::vector<std::byte> bytes;
    for (const auto character : std::string_view{"ARPGAMAP"}) {
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
    }
    append_u16(bytes, 1U);
    append_u16(bytes, 92U);
    append_u32(bytes, 0U);
    append_u32(bytes, 0U);
    append_u32(bytes, 2U);
    append_u32(bytes, 2U);
    append_u32(bytes, 1U);
    append_u32(bytes, 0U);
    append_f32(bytes, -1.0F);
    append_f32(bytes, 2.0F);
    append_f32(bytes, 0.5F);
    append_u32(bytes, 0U);
    append_u64(bytes, payload.size());
    const auto digest = assets::sha256(payload);
    for (const auto byte : digest.bytes) {
        bytes.push_back(static_cast<std::byte>(byte));
    }
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

struct FixtureTree {
    std::filesystem::path root;
    std::filesystem::path source;
    std::filesystem::path compiled;

    FixtureTree() {
        static std::uint64_t sequence{};
        ++sequence;
        root = std::filesystem::temp_directory_path() / ("arpg-m5-tests-" + std::to_string(sequence));
        source = root / "assets-source";
        compiled = root / "assets-compiled";
        std::filesystem::create_directories(source);
    }

    ~FixtureTree() {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }

    void populate_all_types() const {
        write_text(source / "proof.vert.glsl", "#version 450\nlayout(location=0) in vec3 in_position;\n"
                                               "void main(){gl_Position=vec4(in_position,1.0);}\n");
        write_text(source / "proof.vert.glsl.assetmeta",
                   metadata("11111111-1111-4111-8111-111111111111", "shader", "shader_stage=vertex\n"));
        write_bytes(source / "proof.glb", make_glb());
        write_text(source / "proof.glb.assetmeta", metadata("22222222-2222-4222-8222-222222222222", "mesh"));
        std::filesystem::create_directories(source);
        const std::array<unsigned char, 4U> pixel{12U, 34U, 56U, 255U};
        if (lodepng_encode32_file((source / "proof.png").string().c_str(), pixel.data(), 1U, 1U) != 0U) {
            throw std::runtime_error{"PNG fixture creation failed"};
        }
        write_text(source / "proof.png.assetmeta", metadata("33333333-3333-4333-8333-333333333333", "texture",
                                                            "colour_space=srgb\nalpha_mode=opaque\n"));
        write_bytes(source / "proof.amap", make_amap());
        write_text(source / "proof.amap.assetmeta", metadata("44444444-4444-4444-8444-444444444444", "map"));
        write_text(source / "proof.uilayout", "ARPG_UI_LAYOUT_OPAQUE 1\r\nopaque-proof\r\n");
        write_text(source / "proof.uilayout.assetmeta", metadata("55555555-5555-4555-8555-555555555555", "ui_layout"));
    }

    void populate_renderer_types() const {
        populate_all_types();
        write_text(source / "proof.vert.glsl", "#version 450\n"
                                               "layout(set=0,binding=0) uniform Camera{mat4 view_projection;} camera;\n"
                                               "layout(location=0) in vec3 in_position;\n"
                                               "layout(location=1) in vec3 in_normal;\n"
                                               "layout(location=2) in vec2 in_uv;\n"
                                               "layout(location=0) out vec3 fragment_colour;\n"
                                               "layout(location=1) out vec2 fragment_uv;\n"
                                               "void main(){gl_Position=camera.view_projection*vec4(in_position,1.0);"
                                               "fragment_colour=abs(normalize(in_normal));fragment_uv=in_uv;}\n");
        write_text(source / "proof.frag.glsl",
                   "#version 450\n"
                   "layout(location=0) in vec3 fragment_colour;\n"
                   "layout(location=1) in vec2 fragment_uv;\n"
                   "layout(set=0,binding=1) uniform sampler2D albedo_texture;\n"
                   "layout(location=0) out vec4 out_colour;\n"
                   "void main(){out_colour=texture(albedo_texture,fragment_uv)*vec4(fragment_colour,1.0);}\n");
        write_text(source / "proof.frag.glsl.assetmeta",
                   metadata("66666666-6666-4666-8666-666666666666", "shader", "shader_stage=fragment\n"));
    }
};

} // namespace arpg::tests::m5
