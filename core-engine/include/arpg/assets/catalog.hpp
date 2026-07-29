#pragma once

#include "arpg/assets/types.hpp"
#include "arpg/assets/virtual_path.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace arpg::assets {

struct CatalogRecord {
    AssetId id{};
    AssetType type{AssetType::invalid};
    std::uint16_t payload_schema_version{0U};
    Sha256Digest cook_key{};
    Sha256Digest body_digest{};
    std::vector<AssetId> dependencies{};
    VirtualPath alias{};
    std::string locator{};
};

class AssetCatalog {
  public:
    [[nodiscard]] static auto create(std::vector<CatalogRecord> records) -> AssetResult<AssetCatalog>;
    [[nodiscard]] auto find(const AssetId& id) const noexcept -> const CatalogRecord*;
    [[nodiscard]] auto records() const noexcept -> const std::vector<CatalogRecord>& { return records_; }

  private:
    explicit AssetCatalog(std::vector<CatalogRecord> records) : records_(std::move(records)) {}
    std::vector<CatalogRecord> records_{};
};

[[nodiscard]] auto artifact_locator(const AssetId& id, const Sha256Digest& cook_key) -> std::string;
[[nodiscard]] auto serialize_catalog(const AssetCatalog& catalog) -> AssetResult<std::vector<std::byte>>;
[[nodiscard]] auto deserialize_catalog(std::span<const std::byte> bytes) -> AssetResult<AssetCatalog>;

} // namespace arpg::assets
