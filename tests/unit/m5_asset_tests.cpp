#include "arpg/assets/asset_id.hpp"
#include "arpg/assets/asset_manager.hpp"
#include "arpg/assets/catalog.hpp"
#include "arpg/assets/sha256.hpp"
#include "arpg/assets/store.hpp"
#include "arpg/assets/types.hpp"
#include "arpg/assets/virtual_path.hpp"
#include "arpg/tools/asset_compiler.hpp"
#include "m5_asset_fixtures.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

class FixedRandom final : public arpg::assets::IRandomBytes {
  public:
    explicit FixedRandom(const bool succeeds) : succeeds_(succeeds) {}
    auto fill(const std::span<std::uint8_t> bytes) noexcept -> bool override {
        if (!succeeds_) {
            return false;
        }
        std::uint8_t value{};
        for (auto& byte : bytes) {
            byte = value++;
        }
        return true;
    }

  private:
    bool succeeds_;
};

[[nodiscard]] auto bytes_of(const std::string_view text) -> std::span<const std::byte> {
    return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

} // namespace

TEST_CASE("M5 AssetId has canonical UUIDv4 identity and explicit entropy failure", "[unit][m5][assets]") {
    FixedRandom random{true};
    const auto generated = arpg::assets::generate_asset_id(random);
    REQUIRE(generated);
    CHECK(arpg::assets::format_asset_id(generated.value()) == "00010203-0405-4607-8809-0a0b0c0d0e0f");
    const auto parsed = arpg::assets::parse_asset_id(arpg::assets::format_asset_id(generated.value()));
    REQUIRE(parsed);
    CHECK(parsed.value() == generated.value());
    CHECK_FALSE(arpg::assets::parse_asset_id("00000000-0000-0000-0000-000000000000"));
    CHECK_FALSE(arpg::assets::parse_asset_id("00010203-0405-3607-8809-0a0b0c0d0e0f"));
    CHECK_FALSE(arpg::assets::parse_asset_id("00010203-0405-4607-c809-0a0b0c0d0e0f"));
    FixedRandom failure{false};
    const auto failed = arpg::assets::generate_asset_id(failure);
    CHECK_FALSE(failed);
    CHECK(failed.error().code == arpg::assets::AssetErrorCode::entropy_failure);
}

TEST_CASE("M5 SHA-256 matches standard vectors", "[unit][m5][assets]") {
    CHECK(arpg::assets::format_sha256(arpg::assets::sha256({})) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(arpg::assets::format_sha256(arpg::assets::sha256(bytes_of("abc"))) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("M5 virtual paths reject traversal and separator ambiguity", "[unit][m5][assets]") {
    CHECK(arpg::assets::VirtualPath::parse("textures/player.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("../player.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("/player.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("C:/player.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("textures\\player.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("textures//player.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("textures/player?.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("textures/NUL.png"));
    CHECK_FALSE(arpg::assets::VirtualPath::parse("textures/player.png."));
    CHECK(arpg::assets::ascii_case_fold("A/B.PNG") == "a/b.png");
}

TEST_CASE("M5 all five source types cook, catalog, and load as typed CPU assets", "[integration][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    const auto validation = arpg::tools::validate_assets(fixture.source);
    INFO(validation.error().message);
    REQUIRE(validation);
    CHECK(validation.value().discovered == 5U);
    CHECK(validation.value().imported == 5U);

    const auto first_cook = arpg::tools::cook_assets(fixture.source, fixture.compiled);
    REQUIRE(first_cook);
    CHECK(first_cook.value().written == 5U);
    CHECK(first_cook.value().reused == 0U);
    const auto first_catalog = arpg::tools::inspect_catalog(fixture.compiled);
    REQUIRE(first_catalog);

    const auto second_cook = arpg::tools::cook_assets(fixture.source, fixture.compiled);
    REQUIRE(second_cook);
    CHECK(second_cook.value().written == 0U);
    CHECK(second_cook.value().reused == 5U);
    const auto second_catalog = arpg::tools::inspect_catalog(fixture.compiled);
    REQUIRE(second_catalog);
    CHECK(second_catalog.value() == first_catalog.value());

    auto store = std::make_shared<arpg::assets::DirectoryAssetStore>(fixture.compiled);
    const auto catalog = arpg::assets::read_catalog(*store);
    REQUIRE(catalog);
    arpg::assets::AssetManager manager{catalog.value(), store};
    const auto shader_id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
    const auto mesh_id = arpg::assets::parse_asset_id("22222222-2222-4222-8222-222222222222").value();
    const auto texture_id = arpg::assets::parse_asset_id("33333333-3333-4333-8333-333333333333").value();
    const auto map_id = arpg::assets::parse_asset_id("44444444-4444-4444-8444-444444444444").value();
    const auto ui_id = arpg::assets::parse_asset_id("55555555-5555-4555-8555-555555555555").value();
    const auto shader = manager.load<arpg::assets::ShaderAsset>(shader_id);
    const auto mesh = manager.load<arpg::assets::MeshAsset>(mesh_id);
    const auto texture = manager.load<arpg::assets::TextureAsset>(texture_id);
    const auto map = manager.load<arpg::assets::MapAsset>(map_id);
    const auto ui = manager.load<arpg::assets::UiLayoutAsset>(ui_id);
    REQUIRE(shader);
    REQUIRE(mesh);
    REQUIRE(texture);
    REQUIRE(map);
    REQUIRE(ui);
    CHECK(manager.get(shader.value())->spirv.front() == 0x07230203U);
    CHECK(manager.get(mesh.value())->indices.size() == 3U);
    CHECK(manager.get(texture.value())->rgba8 == std::vector<std::uint8_t>{12U, 34U, 56U, 255U});
    CHECK(manager.get(map.value())->tiles == std::vector<std::uint8_t>{1U, 2U, 3U, 0U});
    CHECK(manager.get(ui.value())->canonical_document.size() == 37U);
    CHECK(manager.loaded_count() == 5U);

    const auto same_shader = manager.load<arpg::assets::ShaderAsset>(shader_id);
    REQUIRE(same_shader);
    CHECK(same_shader.value() == shader.value());
    CHECK_FALSE(manager.load<arpg::assets::TextureAsset>(shader_id));
    REQUIRE(manager.clear());
    CHECK(manager.get(shader.value()) == nullptr);
    const auto reloaded = manager.load<arpg::assets::ShaderAsset>(shader_id);
    REQUIRE(reloaded);
    CHECK(reloaded.value() != shader.value());
}

TEST_CASE("M5 malformed metadata and discovery failures are controlled", "[unit][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    arpg::tests::m5::write_text(fixture.source / "bad.png", "not a png");
    auto result = arpg::tools::validate_assets(fixture.source);
    CHECK_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::invalid_metadata);
    arpg::tests::m5::write_text(fixture.source / "bad.png.assetmeta",
                                arpg::tests::m5::metadata("33333333-3333-4333-8333-333333333333", "texture",
                                                          "colour_space=srgb\nalpha_mode=opaque\nunknown=x\n"));
    result = arpg::tools::validate_assets(fixture.source);
    CHECK_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::invalid_metadata);
}

TEST_CASE("M5 artifact and catalog corruption is rejected", "[unit][m5][assets]") {
    const auto id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
    arpg::assets::ShaderAsset shader{.stage = arpg::assets::ShaderStage::vertex,
                                     .spirv = {0x07230203U, 0x00010600U, 0U, 1U, 0U}};
    arpg::assets::Artifact artifact{.id = id,
                                    .type = arpg::assets::AssetType::shader,
                                    .payload_schema_version = 1U,
                                    .cook_key = arpg::assets::sha256(bytes_of("key")),
                                    .asset = shader};
    auto bytes = arpg::assets::serialize_artifact(artifact);
    REQUIRE(bytes);
    CHECK(arpg::assets::deserialize_artifact(bytes.value()));
    bytes.value().back() ^= std::byte{1U};
    const auto corrupt = arpg::assets::deserialize_artifact(bytes.value());
    CHECK_FALSE(corrupt);
    CHECK(corrupt.error().code == arpg::assets::AssetErrorCode::corrupt_artifact);

    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    REQUIRE(arpg::tools::cook_assets(fixture.source, fixture.compiled));
    const auto catalog_bytes = arpg::tests::m5::read_bytes(fixture.compiled / "catalog.arpgcat");
    REQUIRE(arpg::assets::deserialize_catalog(catalog_bytes));
    auto invalid_flags = catalog_bytes;
    invalid_flags[12U] ^= std::byte{1U};
    CHECK_FALSE(arpg::assets::deserialize_catalog(invalid_flags));
    auto invalid_body = catalog_bytes;
    invalid_body.back() ^= std::byte{1U};
    CHECK_FALSE(arpg::assets::deserialize_catalog(invalid_body));
    CHECK_FALSE(
        arpg::assets::deserialize_catalog(std::span<const std::byte>{catalog_bytes}.first(catalog_bytes.size() - 1U)));
}

TEST_CASE("M5 payload serialization rejects mismatched and malformed CPU assets", "[unit][m5][assets]") {
    const auto asset_id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
    arpg::assets::Artifact mismatch{
        .id = asset_id,
        .type = arpg::assets::AssetType::texture,
        .payload_schema_version = 1U,
        .cook_key = arpg::assets::sha256({}),
        .asset = arpg::assets::ShaderAsset{.spirv = {0x07230203U}},
    };
    CHECK_FALSE(arpg::assets::serialize_artifact(mismatch));

    arpg::assets::MeshAsset invalid_mesh{
        .vertices = {{{.position = {NAN, 0.0F, 0.0F}, .normal = {0.0F, 1.0F, 0.0F}, .uv = {0.0F, 0.0F}}}},
        .indices = {0U},
        .submeshes = {{.first_index = 0U, .index_count = 1U}},
    };
    CHECK_FALSE(arpg::assets::serialize_payload(invalid_mesh));

    arpg::assets::UiLayoutAsset invalid_ui{.canonical_document = {std::byte{'x'}}};
    CHECK_FALSE(arpg::assets::serialize_payload(invalid_ui));
}

TEST_CASE("M5 clean cooks are byte-identical and failed cooking preserves the published catalog",
          "[integration][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    const auto second_compiled = fixture.root / "assets-compiled-second";
    REQUIRE(arpg::tools::cook_assets(fixture.source, fixture.compiled));
    REQUIRE(arpg::tools::cook_assets(fixture.source, second_compiled));
    const auto first_snapshot = arpg::tests::m5::snapshot_tree(fixture.compiled);
    CHECK(arpg::tests::m5::snapshot_tree(second_compiled) == first_snapshot);

    arpg::tests::m5::write_text(fixture.source / "proof.vert.glsl", "#version 450\nthis is not GLSL\n");
    const auto failed = arpg::tools::cook_assets(fixture.source, fixture.compiled);
    CHECK_FALSE(failed);
    CHECK(arpg::tests::m5::snapshot_tree(fixture.compiled) == first_snapshot);
}

TEST_CASE("M5 a pure source rename changes only catalog aliases", "[integration][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    REQUIRE(arpg::tools::cook_assets(fixture.source, fixture.compiled));
    auto original = arpg::tests::m5::snapshot_tree(fixture.compiled);
    original.erase("catalog.arpgcat");

    std::filesystem::create_directories(fixture.source / "renamed");
    std::filesystem::rename(fixture.source / "proof.vert.glsl", fixture.source / "renamed/proof.vert.glsl");
    std::filesystem::rename(fixture.source / "proof.vert.glsl.assetmeta",
                            fixture.source / "renamed/proof.vert.glsl.assetmeta");
    const auto renamed_compiled = fixture.root / "assets-compiled-renamed";
    REQUIRE(arpg::tools::cook_assets(fixture.source, renamed_compiled));
    auto renamed = arpg::tests::m5::snapshot_tree(renamed_compiled);
    renamed.erase("catalog.arpgcat");
    CHECK(renamed == original);
}

TEST_CASE("M5 discovery rejects case collisions and orphan metadata deterministically", "[unit][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    arpg::tests::m5::write_bytes(fixture.source / "Proof.png",
                                 arpg::tests::m5::read_bytes(fixture.source / "proof.png"));
    arpg::tests::m5::write_text(fixture.source / "Proof.png.assetmeta",
                                arpg::tests::m5::metadata("66666666-6666-4666-8666-666666666666", "texture",
                                                          "colour_space=srgb\nalpha_mode=opaque\n"));
    auto result = arpg::tools::validate_assets(fixture.source);
    CHECK_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::case_collision);

    std::filesystem::remove(fixture.source / "Proof.png");
    result = arpg::tools::validate_assets(fixture.source);
    CHECK_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::invalid_metadata);
}
