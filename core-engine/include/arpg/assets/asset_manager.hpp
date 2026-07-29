#pragma once

#include "arpg/assets/catalog.hpp"
#include "arpg/assets/store.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace arpg::assets {

template <typename T> class AssetHandle {
  public:
    [[nodiscard]] constexpr auto valid() const noexcept -> bool {
        return owner_token_ != 0U && epoch_ != 0U && slot_ != invalid_slot;
    }
    auto operator<=>(const AssetHandle&) const noexcept = default;

  private:
    static constexpr std::size_t invalid_slot = static_cast<std::size_t>(-1);
    constexpr AssetHandle(const std::uintptr_t owner_token, const std::size_t slot, const std::uint64_t epoch) noexcept
        : owner_token_(owner_token), slot_(slot), epoch_(epoch) {}
    std::uintptr_t owner_token_{0U};
    std::size_t slot_{invalid_slot};
    std::uint64_t epoch_{0U};
    friend class AssetManager;
};

class AssetManager {
  public:
    AssetManager(AssetCatalog catalog, std::shared_ptr<const IAssetStore> store);
    AssetManager(const AssetManager&) = delete;
    auto operator=(const AssetManager&) -> AssetManager& = delete;

    template <typename T> [[nodiscard]] auto load(const AssetId& id) -> AssetResult<AssetHandle<T>> {
        return load_typed<T>(id, expected_type<T>());
    }

    template <typename T> [[nodiscard]] auto get(const AssetHandle<T>& handle) const noexcept -> const T* {
        if (!handle.valid() || handle.owner_token_ != owner_token_ || handle.epoch_ != epoch_ ||
            handle.slot_ >= slots_.size()) {
            return nullptr;
        }
        return std::get_if<T>(&slots_[handle.slot_].asset);
    }

    [[nodiscard]] auto clear() noexcept -> AssetResult<void>;
    [[nodiscard]] auto catalog() const noexcept -> const AssetCatalog& { return catalog_; }
    [[nodiscard]] auto loaded_count() const noexcept -> std::size_t { return slots_.size(); }

  private:
    struct Slot {
        AssetId id{};
        CpuAsset asset{};
    };

    template <typename T> [[nodiscard]] static consteval auto expected_type() -> AssetType {
        if constexpr (std::is_same_v<T, ShaderAsset>) {
            return AssetType::shader;
        } else if constexpr (std::is_same_v<T, MeshAsset>) {
            return AssetType::mesh;
        } else if constexpr (std::is_same_v<T, TextureAsset>) {
            return AssetType::texture;
        } else if constexpr (std::is_same_v<T, MapAsset>) {
            return AssetType::map;
        } else {
            static_assert(std::is_same_v<T, UiLayoutAsset>);
            return AssetType::ui_layout;
        }
    }

    template <typename T>
    [[nodiscard]] auto load_typed(const AssetId& id, AssetType expected) -> AssetResult<AssetHandle<T>>;

    AssetCatalog catalog_;
    std::shared_ptr<const IAssetStore> store_;
    std::vector<Slot> slots_{};
    std::unordered_map<AssetId, std::size_t, AssetIdHash> loaded_{};
    std::uintptr_t owner_token_{0U};
    std::uint64_t epoch_{1U};
    bool retired_{false};
};

extern template auto AssetManager::load_typed<ShaderAsset>(const AssetId&,
                                                           AssetType) -> AssetResult<AssetHandle<ShaderAsset>>;
extern template auto AssetManager::load_typed<MeshAsset>(const AssetId&,
                                                         AssetType) -> AssetResult<AssetHandle<MeshAsset>>;
extern template auto AssetManager::load_typed<TextureAsset>(const AssetId&,
                                                            AssetType) -> AssetResult<AssetHandle<TextureAsset>>;
extern template auto AssetManager::load_typed<MapAsset>(const AssetId&,
                                                        AssetType) -> AssetResult<AssetHandle<MapAsset>>;
extern template auto AssetManager::load_typed<UiLayoutAsset>(const AssetId&,
                                                             AssetType) -> AssetResult<AssetHandle<UiLayoutAsset>>;

} // namespace arpg::assets
