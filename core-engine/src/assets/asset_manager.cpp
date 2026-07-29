#include "arpg/assets/asset_manager.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>

namespace arpg::assets {

AssetManager::AssetManager(AssetCatalog catalog, std::shared_ptr<const IAssetStore> store)
    : catalog_(std::move(catalog)), store_(std::move(store)), owner_token_(reinterpret_cast<std::uintptr_t>(this)) {
    if (owner_token_ == 0U) {
        owner_token_ = 1U;
    }
}

template <typename T>
auto AssetManager::load_typed(const AssetId& id, const AssetType expected) -> AssetResult<AssetHandle<T>> {
    if (retired_ || !id.valid() || store_ == nullptr) {
        return AssetResult<AssetHandle<T>>::failure(AssetErrorCode::invalid_argument,
                                                    "asset manager cannot service this load");
    }
    const auto* record = catalog_.find(id);
    if (record == nullptr) {
        return AssetResult<AssetHandle<T>>::failure(AssetErrorCode::not_found, "AssetId is absent from catalog");
    }
    if (record->type != expected) {
        return AssetResult<AssetHandle<T>>::failure(AssetErrorCode::type_mismatch,
                                                    "catalog record has a different asset type");
    }
    const auto loaded = loaded_.find(id);
    if (loaded != loaded_.end()) {
        return AssetResult<AssetHandle<T>>::success(AssetHandle<T>{owner_token_, loaded->second, epoch_});
    }
    const auto bytes = store_->read(record->locator);
    if (!bytes) {
        return AssetResult<AssetHandle<T>>::failure(bytes.error().code, bytes.error().message);
    }
    auto artifact_result = deserialize_artifact(bytes.value());
    if (!artifact_result) {
        return AssetResult<AssetHandle<T>>::failure(artifact_result.error().code, artifact_result.error().message);
    }
    auto artifact = std::move(artifact_result).value();
    if (artifact.id != record->id || artifact.type != record->type ||
        artifact.payload_schema_version != record->payload_schema_version || artifact.cook_key != record->cook_key ||
        artifact.body_digest != record->body_digest || artifact.dependencies != record->dependencies) {
        return AssetResult<AssetHandle<T>>::failure(AssetErrorCode::stale_artifact,
                                                    "artifact does not match its catalog record");
    }
    if (std::get_if<T>(&artifact.asset) == nullptr) {
        return AssetResult<AssetHandle<T>>::failure(AssetErrorCode::type_mismatch,
                                                    "artifact payload does not match the requested type");
    }
    try {
        const auto slot = slots_.size();
        slots_.push_back({.id = id, .asset = std::move(artifact.asset)});
        try {
            loaded_.emplace(id, slot);
        } catch (...) {
            slots_.pop_back();
            throw;
        }
        return AssetResult<AssetHandle<T>>::success(AssetHandle<T>{owner_token_, slot, epoch_});
    } catch (const std::bad_alloc&) {
        return AssetResult<AssetHandle<T>>::failure(AssetErrorCode::allocation_failure,
                                                    "asset slot publication allocation failed");
    }
}

auto AssetManager::clear() noexcept -> AssetResult<void> {
    if (epoch_ == std::numeric_limits<std::uint64_t>::max()) {
        slots_.clear();
        loaded_.clear();
        retired_ = true;
        return AssetResult<void>::failure(AssetErrorCode::invalid_handle,
                                          "asset manager epoch is exhausted and the manager is retired");
    }
    slots_.clear();
    loaded_.clear();
    ++epoch_;
    return AssetResult<void>::success();
}

template auto AssetManager::load_typed<ShaderAsset>(const AssetId&, AssetType) -> AssetResult<AssetHandle<ShaderAsset>>;
template auto AssetManager::load_typed<MeshAsset>(const AssetId&, AssetType) -> AssetResult<AssetHandle<MeshAsset>>;
template auto AssetManager::load_typed<TextureAsset>(const AssetId&,
                                                     AssetType) -> AssetResult<AssetHandle<TextureAsset>>;
template auto AssetManager::load_typed<MapAsset>(const AssetId&, AssetType) -> AssetResult<AssetHandle<MapAsset>>;
template auto AssetManager::load_typed<UiLayoutAsset>(const AssetId&,
                                                      AssetType) -> AssetResult<AssetHandle<UiLayoutAsset>>;

} // namespace arpg::assets
