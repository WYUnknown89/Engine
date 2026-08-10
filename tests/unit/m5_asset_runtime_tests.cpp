#include "arpg/assets/asset_manager.hpp"
#include "arpg/assets/catalog.hpp"
#include "arpg/assets/store.hpp"
#include "arpg/assets/types.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

class MemoryStore final : public arpg::assets::IAssetStore {
  public:
    auto read(const std::string_view locator) const -> arpg::assets::AssetResult<std::vector<std::byte>> override {
        const auto found = objects.find(std::string{locator});
        if (found == objects.end()) {
            return arpg::assets::AssetResult<std::vector<std::byte>>::failure(arpg::assets::AssetErrorCode::not_found,
                                                                              "not found");
        }
        return arpg::assets::AssetResult<std::vector<std::byte>>::success(found->second);
    }
    std::unordered_map<std::string, std::vector<std::byte>> objects;
};

[[nodiscard]] auto id(const std::string_view text) -> arpg::assets::AssetId {
    return arpg::assets::parse_asset_id(text).value();
}

struct RuntimeFixture {
    std::shared_ptr<MemoryStore> store{std::make_shared<MemoryStore>()};
    std::vector<arpg::assets::CatalogRecord> records;

    void add(const arpg::assets::AssetId asset_id, const arpg::assets::AssetType type, arpg::assets::CpuAsset asset,
             const std::string_view alias) {
        arpg::assets::Artifact artifact{
            .id = asset_id,
            .type = type,
            .payload_schema_version = static_cast<std::uint16_t>(type == arpg::assets::AssetType::ui_layout ? 0U : 1U),
            .cook_key = arpg::assets::sha256({}),
            .asset = std::move(asset)};
        const auto bytes = arpg::assets::serialize_artifact(artifact).value();
        const auto validated = arpg::assets::deserialize_artifact(bytes).value();
        const auto locator = arpg::assets::artifact_locator(asset_id, artifact.cook_key);
        store->objects.emplace(locator, bytes);
        records.push_back({.id = asset_id,
                           .type = type,
                           .payload_schema_version = artifact.payload_schema_version,
                           .cook_key = artifact.cook_key,
                           .body_digest = validated.body_digest,
                           .alias = arpg::assets::VirtualPath::parse(alias).value(),
                           .locator = locator});
    }
};

class AssetManagerStorage final {
  public:
    AssetManagerStorage() = default;
    ~AssetManagerStorage() { reset(); }

    AssetManagerStorage(const AssetManagerStorage&) = delete;
    auto operator=(const AssetManagerStorage&) -> AssetManagerStorage& = delete;

    [[nodiscard]] auto
    construct(arpg::assets::AssetCatalog catalog,
              std::shared_ptr<const arpg::assets::IAssetStore> store) -> arpg::assets::AssetManager& {
        reset();
        manager_ = std::construct_at(reinterpret_cast<arpg::assets::AssetManager*>(storage_.data()), std::move(catalog),
                                     std::move(store));
        return *manager_;
    }

    void reset() noexcept {
        if (manager_ != nullptr) {
            std::destroy_at(manager_);
            manager_ = nullptr;
        }
    }

  private:
    alignas(arpg::assets::AssetManager) std::array<std::byte, sizeof(arpg::assets::AssetManager)> storage_{};
    arpg::assets::AssetManager* manager_{nullptr};
};

} // namespace

TEST_CASE("M5 headless runtime loads every typed CPU payload without tool dependencies", "[unit][m5][headless]") {
    RuntimeFixture fixture;
    const auto shader_id = id("11111111-1111-4111-8111-111111111111");
    const auto mesh_id = id("22222222-2222-4222-8222-222222222222");
    const auto texture_id = id("33333333-3333-4333-8333-333333333333");
    const auto map_id = id("44444444-4444-4444-8444-444444444444");
    const auto ui_id = id("55555555-5555-4555-8555-555555555555");
    fixture.add(shader_id, arpg::assets::AssetType::shader, arpg::assets::ShaderAsset{.spirv = {0x07230203U}},
                "proof.vert.glsl");
    fixture.add(mesh_id, arpg::assets::AssetType::mesh,
                arpg::assets::MeshAsset{
                    .vertices = {{{.position = {0.0F, 0.0F, 0.0F}, .normal = {0.0F, 1.0F, 0.0F}, .uv = {0.0F, 0.0F}}}},
                    .indices = {0U},
                    .submeshes = {{.first_index = 0U, .index_count = 1U}},
                    .bounds_min = {0.0F, 0.0F, 0.0F},
                    .bounds_max = {0.0F, 0.0F, 0.0F},
                },
                "proof.glb");
    fixture.add(texture_id, arpg::assets::AssetType::texture,
                arpg::assets::TextureAsset{.width = 1U, .height = 1U, .rgba8 = {0U, 0U, 0U, 255U}}, "proof.png");
    fixture.add(map_id, arpg::assets::AssetType::map, arpg::assets::MapAsset{.width = 1U, .height = 1U, .tiles = {1U}},
                "proof.amap");
    std::vector<std::byte> document{std::byte{'x'}, std::byte{'\n'}};
    fixture.add(ui_id, arpg::assets::AssetType::ui_layout,
                arpg::assets::UiLayoutAsset{.canonical_document = document, .digest = arpg::assets::sha256(document)},
                "proof.uilayout");
    const auto catalog = arpg::assets::AssetCatalog::create(fixture.records);
    REQUIRE(catalog);
    arpg::assets::AssetManager manager{catalog.value(), fixture.store};
    CHECK(manager.load<arpg::assets::ShaderAsset>(shader_id));
    CHECK(manager.load<arpg::assets::MeshAsset>(mesh_id));
    CHECK(manager.load<arpg::assets::TextureAsset>(texture_id));
    CHECK(manager.load<arpg::assets::MapAsset>(map_id));
    CHECK(manager.load<arpg::assets::UiLayoutAsset>(ui_id));
}

TEST_CASE("M5 catalog graph rejects missing, self, and cyclic dependencies deterministically", "[unit][m5][headless]") {
    const auto first = id("11111111-1111-4111-8111-111111111111");
    const auto second = id("22222222-2222-4222-8222-222222222222");
    const auto make_record = [](const arpg::assets::AssetId asset_id, std::vector<arpg::assets::AssetId> dependencies,
                                const std::string_view alias) {
        const auto key = arpg::assets::sha256({});
        return arpg::assets::CatalogRecord{.id = asset_id,
                                           .type = arpg::assets::AssetType::shader,
                                           .payload_schema_version = 1U,
                                           .cook_key = key,
                                           .dependencies = std::move(dependencies),
                                           .alias = arpg::assets::VirtualPath::parse(alias).value(),
                                           .locator = arpg::assets::artifact_locator(asset_id, key)};
    };
    auto result = arpg::assets::AssetCatalog::create({make_record(first, {second}, "first.vert.glsl")});
    REQUIRE_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::missing_dependency);
    result = arpg::assets::AssetCatalog::create({make_record(first, {first}, "first.vert.glsl")});
    REQUIRE_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::self_dependency);
    result = arpg::assets::AssetCatalog::create(
        {make_record(first, {second}, "first.vert.glsl"), make_record(second, {first}, "second.vert.glsl")});
    REQUIRE_FALSE(result);
    CHECK(result.error().code == arpg::assets::AssetErrorCode::cyclic_dependency);
}

TEST_CASE("M5 typed handles reject wrong managers and prior epochs", "[unit][m5][headless]") {
    RuntimeFixture fixture;
    const auto shader_id = id("11111111-1111-4111-8111-111111111111");
    fixture.add(shader_id, arpg::assets::AssetType::shader, arpg::assets::ShaderAsset{.spirv = {0x07230203U}},
                "proof.vert.glsl");
    const auto catalog = arpg::assets::AssetCatalog::create(fixture.records);
    REQUIRE(catalog);
    arpg::assets::AssetManager first{catalog.value(), fixture.store};
    arpg::assets::AssetManager second{catalog.value(), fixture.store};
    const auto handle = first.load<arpg::assets::ShaderAsset>(shader_id);
    REQUIRE(handle);
    CHECK(first.get(handle.value()) != nullptr);
    CHECK(second.get(handle.value()) == nullptr);
    REQUIRE(first.clear());
    CHECK(first.get(handle.value()) == nullptr);
    const auto reloaded = first.load<arpg::assets::ShaderAsset>(shader_id);
    REQUIRE(reloaded);
    CHECK(reloaded.value() != handle.value());
}

TEST_CASE("M5 AssetManager lifetime identity survives deterministic address reuse", "[unit][m5][headless]") {
    RuntimeFixture fixture;
    const auto shader_id = id("11111111-1111-4111-8111-111111111111");
    fixture.add(shader_id, arpg::assets::AssetType::shader, arpg::assets::ShaderAsset{.spirv = {0x07230203U}},
                "proof.vert.glsl");
    const auto catalog = arpg::assets::AssetCatalog::create(fixture.records);
    REQUIRE(catalog);

    AssetManagerStorage storage;
    auto& first = storage.construct(catalog.value(), fixture.store);
    const auto* const reused_address = &first;
    const auto stale = first.load<arpg::assets::ShaderAsset>(shader_id);
    REQUIRE(stale);
    REQUIRE(first.get(stale.value()) != nullptr);

    storage.reset();
    auto& second = storage.construct(catalog.value(), fixture.store);
    REQUIRE(&second == reused_address);
    const auto current = second.load<arpg::assets::ShaderAsset>(shader_id);
    REQUIRE(current);

    CHECK(second.get(stale.value()) == nullptr);
    CHECK(second.get(current.value()) != nullptr);
}
