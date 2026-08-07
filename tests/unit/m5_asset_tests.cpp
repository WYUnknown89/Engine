#include "arpg/assets/asset_id.hpp"
#include "arpg/assets/asset_manager.hpp"
#include "arpg/assets/catalog.hpp"
#include "arpg/assets/sha256.hpp"
#include "arpg/assets/store.hpp"
#include "arpg/assets/types.hpp"
#include "arpg/assets/virtual_path.hpp"
#include "arpg/tools/asset_compiler.hpp"
#include "detail/asset_tool_detail.hpp"
#include "m5_asset_fixtures.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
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
    REQUIRE_FALSE(failed);
    CHECK(failed.error().code == arpg::assets::AssetErrorCode::entropy_failure);
}

TEST_CASE("M5 AssetResult constructs only its active success or failure state", "[unit][m5][assets]") {
    auto value_success = arpg::assets::AssetResult<int>::success(42);
    REQUIRE(value_success);
    CHECK(value_success.value() == 42);

    auto value_failure = arpg::assets::AssetResult<int>::failure(arpg::assets::AssetErrorCode::internal_failure,
                                                                 "actionable value failure");
    REQUIRE_FALSE(value_failure);
    CHECK(value_failure.error().code == arpg::assets::AssetErrorCode::internal_failure);
    CHECK(value_failure.error().message == "actionable value failure");

    auto void_success = arpg::assets::AssetResult<void>::success();
    REQUIRE(void_success);

    auto void_failure =
        arpg::assets::AssetResult<void>::failure(arpg::assets::AssetErrorCode::io_failure, "actionable void failure");
    REQUIRE_FALSE(void_failure);
    CHECK(void_failure.error().code == arpg::assets::AssetErrorCode::io_failure);
    CHECK(void_failure.error().message == "actionable void failure");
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
    CHECK(second_cook.value().imported == 0U);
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
    REQUIRE_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::invalid_metadata);
    arpg::tests::m5::write_text(fixture.source / "bad.png.assetmeta",
                                arpg::tests::m5::metadata("33333333-3333-4333-8333-333333333333", "texture",
                                                          "colour_space=srgb\nalpha_mode=opaque\nunknown=x\n"));
    result = arpg::tools::validate_assets(fixture.source);
    REQUIRE_FALSE(result);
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
    REQUIRE_FALSE(corrupt);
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

TEST_CASE("M5 source alias collision policy is host-filesystem independent and deterministic", "[unit][m5][assets]") {
    constexpr std::array<std::string_view, 2> case_collision{"proof.png", "Proof.png"};
    constexpr std::array<std::string_view, 2> reversed_case_collision{"Proof.png", "proof.png"};
    const auto first_case = arpg::tools::detail::validate_source_aliases(case_collision);
    const auto second_case = arpg::tools::detail::validate_source_aliases(reversed_case_collision);
    REQUIRE_FALSE(first_case);
    REQUIRE_FALSE(second_case);
    CHECK(first_case.error().code == arpg::assets::AssetErrorCode::case_collision);
    CHECK(second_case.error().code == first_case.error().code);
    CHECK(second_case.error().message == first_case.error().message);

    constexpr std::array<std::string_view, 3> duplicate_before_case{"proof.png", "Proof.png", "proof.png"};
    constexpr std::array<std::string_view, 3> reversed_duplicate_before_case{"proof.png", "proof.png", "Proof.png"};
    const auto first_duplicate = arpg::tools::detail::validate_source_aliases(duplicate_before_case);
    const auto second_duplicate = arpg::tools::detail::validate_source_aliases(reversed_duplicate_before_case);
    REQUIRE_FALSE(first_duplicate);
    REQUIRE_FALSE(second_duplicate);
    CHECK(first_duplicate.error().code == arpg::assets::AssetErrorCode::duplicate_path);
    CHECK(second_duplicate.error().code == first_duplicate.error().code);
    CHECK(second_duplicate.error().message == first_duplicate.error().message);

    constexpr std::array<std::string_view, 2> distinct{"proof.png", "proof2.png"};
    CHECK(arpg::tools::detail::validate_source_aliases(distinct));
}

TEST_CASE("M5 discovery rejects orphan metadata deterministically", "[unit][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    arpg::tests::m5::write_text(fixture.source / "orphan.png.assetmeta",
                                arpg::tests::m5::metadata("66666666-6666-4666-8666-666666666666", "texture",
                                                          "colour_space=srgb\nalpha_mode=opaque\n"));
    const auto result = arpg::tools::validate_assets(fixture.source);
    REQUIRE_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::invalid_metadata);
    CHECK(result.error().message == "orphan metadata sidecar: orphan.png.assetmeta");
}

TEST_CASE("M5 dependency metadata rejects invalid graphs and propagates incremental cook keys",
          "[integration][m5][assets]") {
    constexpr std::string_view texture_id{"33333333-3333-4333-8333-333333333333"};
    constexpr std::string_view map_id{"44444444-4444-4444-8444-444444444444"};
    constexpr std::string_view ui_id{"55555555-5555-4555-8555-555555555555"};

    SECTION("missing, self, and cyclic source edges fail before importing") {
        arpg::tests::m5::FixtureTree fixture;
        fixture.populate_all_types();
        arpg::tests::m5::write_text(
            fixture.source / "proof.uilayout.assetmeta",
            arpg::tests::m5::metadata(ui_id, "ui_layout", "dependencies=66666666-6666-4666-8666-666666666666\n"));
        auto result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::missing_dependency);

        arpg::tests::m5::write_text(
            fixture.source / "proof.uilayout.assetmeta",
            arpg::tests::m5::metadata(ui_id, "ui_layout", "dependencies=55555555-5555-4555-8555-555555555555\n"));
        result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::self_dependency);

        arpg::tests::m5::write_text(
            fixture.source / "proof.uilayout.assetmeta",
            arpg::tests::m5::metadata(ui_id, "ui_layout", "dependencies=44444444-4444-4444-8444-444444444444\n"));
        arpg::tests::m5::write_text(
            fixture.source / "proof.amap.assetmeta",
            arpg::tests::m5::metadata(map_id, "map", "dependencies=55555555-5555-4555-8555-555555555555\n"));
        result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::cyclic_dependency);
    }

    SECTION("a dependency body change recooks the direct dependent and reuses unrelated artifacts") {
        arpg::tests::m5::FixtureTree fixture;
        fixture.populate_all_types();
        arpg::tests::m5::write_text(
            fixture.source / "proof.uilayout.assetmeta",
            arpg::tests::m5::metadata(ui_id, "ui_layout", "dependencies=33333333-3333-4333-8333-333333333333\n"));
        const auto first = arpg::tools::cook_assets(fixture.source, fixture.compiled);
        REQUIRE(first);
        CHECK(first.value().imported == 5U);
        CHECK(first.value().written == 5U);
        auto store = arpg::assets::DirectoryAssetStore{fixture.compiled};
        const auto before = arpg::assets::read_catalog(store);
        REQUIRE(before);

        const std::array<unsigned char, 4U> changed_pixel{90U, 80U, 70U, 255U};
        REQUIRE(lodepng_encode32_file((fixture.source / "proof.png").string().c_str(), changed_pixel.data(), 1U, 1U) ==
                0U);
        const auto incremental = arpg::tools::cook_assets(fixture.source, fixture.compiled);
        REQUIRE(incremental);
        CHECK(incremental.value().imported == 2U);
        CHECK(incremental.value().written == 2U);
        CHECK(incremental.value().reused == 3U);
        const auto after = arpg::assets::read_catalog(store);
        REQUIRE(after);

        const auto parsed_texture = arpg::assets::parse_asset_id(texture_id).value();
        const auto parsed_ui = arpg::assets::parse_asset_id(ui_id).value();
        CHECK(before.value().find(parsed_texture)->locator != after.value().find(parsed_texture)->locator);
        CHECK(before.value().find(parsed_ui)->locator != after.value().find(parsed_ui)->locator);
        CHECK(after.value().find(parsed_ui)->dependencies == std::vector{parsed_texture});
    }
}

TEST_CASE("M5 importer contracts reject malformed GLB PNG AMAP and opaque UI sources", "[unit][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();

    SECTION("GLB") {
        arpg::tests::m5::write_text(fixture.source / "proof.glb", "not a GLB");
        const auto result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::importer_failure);
    }
    SECTION("PNG") {
        arpg::tests::m5::write_text(fixture.source / "proof.png", "not a PNG");
        const auto result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::importer_failure);
    }
    SECTION("AMAP") {
        auto bytes = arpg::tests::m5::read_bytes(fixture.source / "proof.amap");
        bytes.back() ^= std::byte{1U};
        arpg::tests::m5::write_bytes(fixture.source / "proof.amap", bytes);
        const auto result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::importer_failure);
    }
    SECTION("UI layout") {
        arpg::tests::m5::write_text(fixture.source / "proof.uilayout",
                                    "ARPG_UI_LAYOUT_OPAQUE 1\ntrailing whitespace \n");
        const auto result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::importer_failure);
    }
}

TEST_CASE("M5 metadata initialization is exclusive and creates a usable persistent UUID sidecar",
          "[integration][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    arpg::tests::m5::write_text(fixture.source / "proof.uilayout", "ARPG_UI_LAYOUT_OPAQUE 1\nproof\n");
    const auto initialized = arpg::tools::initialize_asset_metadata(fixture.source / "proof.uilayout");
    REQUIRE(initialized);
    CHECK(std::filesystem::is_regular_file(fixture.source / "proof.uilayout.assetmeta"));
    CHECK_FALSE(arpg::tools::initialize_asset_metadata(fixture.source / "proof.uilayout"));
    const auto validation = arpg::tools::validate_assets(fixture.source);
    REQUIRE(validation);
    CHECK(validation.value().discovered == 1U);
    CHECK(validation.value().imported == 1U);
}

TEST_CASE("M5 catalog publication failure preserves the prior catalog", "[integration][m5][assets]") {
#if defined(_WIN32)
    SUCCEED("Windows catalog replacement is covered by MoveFileExW and Windows CI smoke");
#else
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    REQUIRE(arpg::tools::cook_assets(fixture.source, fixture.compiled));
    const auto catalog_path = fixture.compiled / "catalog.arpgcat";
    const auto original = arpg::tests::m5::read_bytes(catalog_path);

    struct PermissionRestore {
        std::filesystem::path path;
        ~PermissionRestore() {
            std::error_code ignored;
            std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::add,
                                         ignored);
        }
    } restore{fixture.compiled};
    std::error_code error;
    std::filesystem::permissions(fixture.compiled,
                                 std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
                                 std::filesystem::perm_options::replace, error);
    REQUIRE_FALSE(error);
    const auto failed = arpg::tools::cook_assets(fixture.source, fixture.compiled);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().code == arpg::assets::AssetErrorCode::io_failure);
    CHECK(arpg::tests::m5::read_bytes(catalog_path) == original);
#endif
}

TEST_CASE("M5 shader compiler and validator failures remain distinct and actionable", "[unit][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();

    SECTION("compiler") {
        arpg::tests::m5::write_text(fixture.source / "proof.vert.glsl",
                                    "#version 450\nthis is deliberately invalid GLSL\n");
        const auto result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::shader_compiler_failure);
        CHECK_FALSE(result.error().message.empty());
    }

    SECTION("validator") {
#if defined(_WIN32)
        SUCCEED("Windows process execution and validator diagnostics are exercised by Windows CI asset cooking");
#else
        const auto fake_tools = fixture.root / "fake-tools";
        std::filesystem::create_directories(fake_tools);
        arpg::tests::m5::write_text(fake_tools / "glslc",
                                    "#!/bin/sh\n"
                                    "if [ \"$1\" = \"--version\" ]; then echo fake-glslc; exit 0; fi\n"
                                    "output=\n"
                                    "while [ \"$#\" -gt 0 ]; do\n"
                                    "  if [ \"$1\" = \"-o\" ]; then shift; output=$1; fi\n"
                                    "  shift\n"
                                    "done\n"
                                    "printf '\\003\\002#\\007' > \"$output\"\n");
        arpg::tests::m5::write_text(fake_tools / "spirv-val",
                                    "#!/bin/sh\n"
                                    "if [ \"$1\" = \"--version\" ]; then echo fake-spirv-val; exit 0; fi\n"
                                    "echo deliberately-invalid-spirv >&2\n"
                                    "exit 1\n");
        std::filesystem::permissions(fake_tools / "glslc", std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace);
        std::filesystem::permissions(fake_tools / "spirv-val", std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace);
        const auto* original_path_value = std::getenv("PATH");
        REQUIRE(original_path_value != nullptr);
        const std::string original_path{original_path_value};
        const auto fake_path = fake_tools.string() + ":" + original_path;
        struct PathRestore {
            std::string value;
            ~PathRestore() { static_cast<void>(::setenv("PATH", value.c_str(), 1)); }
        } restore{original_path};
        REQUIRE(::setenv("PATH", fake_path.c_str(), 1) == 0);
        const auto result = arpg::tools::validate_assets(fixture.source);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == arpg::assets::AssetErrorCode::shader_validator_failure);
        CHECK(result.error().message.find("deliberately-invalid-spirv") != std::string::npos);
#endif
    }
}

TEST_CASE("M5 directory store enforces path containment and object safety limits", "[unit][m5][assets]") {
    arpg::tests::m5::FixtureTree fixture;
    std::filesystem::create_directories(fixture.compiled / "objects");
    arpg::tests::m5::write_text(fixture.compiled / "objects/proof.arpgasset", "proof");
    arpg::assets::DirectoryAssetStore store{fixture.compiled};
    CHECK(store.read("objects/proof.arpgasset"));
    CHECK_FALSE(store.read("../outside"));

    std::error_code error;
    std::filesystem::create_symlink(fixture.compiled / "objects/proof.arpgasset",
                                    fixture.compiled / "objects/link.arpgasset", error);
    if (!error) {
        const auto symlink = store.read("objects/link.arpgasset");
        REQUIRE_FALSE(symlink);
        CHECK(symlink.error().code == arpg::assets::AssetErrorCode::invalid_path);
    }

    const auto oversized = fixture.compiled / "objects/oversized.arpgasset";
    arpg::tests::m5::write_text(oversized, "");
    std::filesystem::resize_file(oversized, arpg::assets::max_artifact_bytes_m5 + 1U, error);
    REQUIRE_FALSE(error);
    const auto limited = store.read("objects/oversized.arpgasset");
    REQUIRE_FALSE(limited);
    CHECK(limited.error().code == arpg::assets::AssetErrorCode::safety_limit_exceeded);
}

TEST_CASE("M5 wire readers distinguish incompatible schemas from corrupt bytes", "[unit][m5][assets]") {
    const auto ui_schema =
        arpg::assets::deserialize_payload(arpg::assets::AssetType::ui_layout, 1U, std::span<const std::byte>{});
    REQUIRE_FALSE(ui_schema);
    CHECK(ui_schema.error().code == arpg::assets::AssetErrorCode::incompatible_version);

    const auto id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
    arpg::assets::Artifact artifact{
        .id = id,
        .type = arpg::assets::AssetType::shader,
        .payload_schema_version = 1U,
        .cook_key = arpg::assets::sha256({}),
        .asset = arpg::assets::ShaderAsset{.spirv = {0x07230203U}},
    };
    auto serialized = arpg::assets::serialize_artifact(artifact).value();
    serialized[8U] = std::byte{2U};
    const auto incompatible_artifact = arpg::assets::deserialize_artifact(serialized);
    REQUIRE_FALSE(incompatible_artifact);
    CHECK(incompatible_artifact.error().code == arpg::assets::AssetErrorCode::corrupt_artifact);

    serialized = arpg::assets::serialize_artifact(artifact).value();
    serialized[20U] = std::byte{1U};
    const auto reserved_artifact = arpg::assets::deserialize_artifact(serialized);
    REQUIRE_FALSE(reserved_artifact);
    CHECK(reserved_artifact.error().code == arpg::assets::AssetErrorCode::corrupt_artifact);
}
