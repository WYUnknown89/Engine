#include "arpg/assets/store.hpp"

#include "arpg/assets/virtual_path.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <system_error>
#include <vector>

namespace arpg::assets {

DirectoryAssetStore::DirectoryAssetStore(std::filesystem::path root) : root_(std::move(root)) {}

auto DirectoryAssetStore::read(const std::string_view locator) const -> AssetResult<std::vector<std::byte>> {
    const auto parsed = VirtualPath::parse(locator);
    if (!parsed) {
        return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::invalid_path,
                                                            "asset-store locator is not a canonical relative path");
    }
    try {
        std::error_code error;
        const auto root = std::filesystem::weakly_canonical(root_, error);
        if (error) {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::io_failure,
                                                                "asset-store root cannot be canonicalized");
        }
        const auto candidate = root / std::filesystem::path{std::string{locator}};
        auto current = root;
        for (const auto& component : std::filesystem::path{std::string{locator}}) {
            current /= component;
            const auto status = std::filesystem::symlink_status(current, error);
            if (error) {
                return AssetResult<std::vector<std::byte>>::failure(error == std::errc::no_such_file_or_directory
                                                                        ? AssetErrorCode::not_found
                                                                        : AssetErrorCode::io_failure,
                                                                    "asset-store entry cannot be inspected");
            }
            if (std::filesystem::is_symlink(status)) {
                return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::invalid_path,
                                                                    "asset-store paths must not contain symlinks");
            }
        }
        if (!std::filesystem::is_regular_file(candidate, error) || error) {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::not_found,
                                                                "asset-store object was not found");
        }
        const auto size = std::filesystem::file_size(candidate, error);
        if (error) {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::io_failure,
                                                                "asset-store object size cannot be read");
        }
        if (size > max_artifact_bytes_m5 && locator != "catalog.arpgcat") {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::safety_limit_exceeded,
                                                                "asset-store object exceeds the M5 safety limit");
        }
        if (size > max_catalog_bytes_m5 && locator == "catalog.arpgcat") {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::safety_limit_exceeded,
                                                                "catalog exceeds the M5 safety limit");
        }
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        std::ifstream stream{candidate, std::ios::binary};
        if (!stream || (size > 0U && !stream.read(reinterpret_cast<char*>(bytes.data()),
                                                  static_cast<std::streamsize>(bytes.size())))) {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::io_failure,
                                                                "asset-store object could not be read exactly");
        }
        char trailing{};
        if (stream.read(&trailing, 1)) {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::io_failure,
                                                                "asset-store object changed while being read");
        }
        return AssetResult<std::vector<std::byte>>::success(std::move(bytes));
    } catch (const std::bad_alloc&) {
        return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::allocation_failure,
                                                            "asset-store read allocation failed");
    } catch (const std::filesystem::filesystem_error& error) {
        return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::io_failure, error.what());
    }
}

auto read_catalog(const IAssetStore& store) -> AssetResult<AssetCatalog> {
    const auto bytes = store.read("catalog.arpgcat");
    if (!bytes) {
        return AssetResult<AssetCatalog>::failure(bytes.error().code, bytes.error().message);
    }
    return deserialize_catalog(bytes.value());
}

} // namespace arpg::assets
