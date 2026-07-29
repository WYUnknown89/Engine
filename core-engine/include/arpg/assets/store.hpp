#pragma once

#include "arpg/assets/catalog.hpp"

#include <cstddef>
#include <filesystem>
#include <string_view>
#include <vector>

namespace arpg::assets {

class IAssetStore {
  public:
    virtual ~IAssetStore() = default;
    [[nodiscard]] virtual auto read(std::string_view locator) const -> AssetResult<std::vector<std::byte>> = 0;
};

class DirectoryAssetStore final : public IAssetStore {
  public:
    explicit DirectoryAssetStore(std::filesystem::path root);
    [[nodiscard]] auto read(std::string_view locator) const -> AssetResult<std::vector<std::byte>> override;

  private:
    std::filesystem::path root_{};
};

[[nodiscard]] auto read_catalog(const IAssetStore& store) -> AssetResult<AssetCatalog>;

} // namespace arpg::assets
