#include "arpg/tools/asset_compiler.hpp"

#include "arpg/assets/catalog.hpp"
#include "arpg/assets/store.hpp"
#include "detail/asset_tool_detail.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace arpg::tools {
namespace {

[[nodiscard]] auto payload_schema(const assets::AssetType type) noexcept -> std::uint16_t {
    return type == assets::AssetType::ui_layout ? 0U : 1U;
}

[[nodiscard]] auto importer_identity(const assets::AssetType type) noexcept -> std::string_view {
    switch (type) {
    case assets::AssetType::shader:
        return "arpg.shader.glslc.v1";
    case assets::AssetType::mesh:
        return "arpg.mesh.cgltf.360db1a95480fe102ae9c69b27c5d101167ff5ba.v1";
    case assets::AssetType::texture:
        return "arpg.texture.lodepng.ed6fe5825c6a4fbb7f58ab35a4231c7543cd452a.v1";
    case assets::AssetType::map:
        return "arpg.map.amap.v1";
    case assets::AssetType::ui_layout:
        return "arpg.ui.opaque.v1";
    default:
        return "invalid";
    }
}

void append_u16(std::vector<std::byte>& bytes, const std::uint16_t value) {
    bytes.push_back(static_cast<std::byte>(value));
    bytes.push_back(static_cast<std::byte>(value >> 8U));
}

void append_u32(std::vector<std::byte>& bytes, const std::uint32_t value) {
    for (std::size_t index = 0U; index < 4U; ++index) {
        bytes.push_back(static_cast<std::byte>(value >> (index * 8U)));
    }
}

void append_u64(std::vector<std::byte>& bytes, const std::uint64_t value) {
    for (std::size_t index = 0U; index < 8U; ++index) {
        bytes.push_back(static_cast<std::byte>(value >> (index * 8U)));
    }
}

void append_text(std::vector<std::byte>& bytes, const std::string_view text) {
    for (const auto character : text) {
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
    }
}

[[nodiscard]] auto process_id() noexcept -> std::uint64_t {
#if defined(_WIN32)
    return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

[[nodiscard]] auto make_cook_key(const detail::SourceEntry& entry, const std::string_view shader_identity,
                                 const std::vector<std::pair<assets::AssetId, assets::Sha256Digest>>& dependencies)
    -> assets::Sha256Digest {
    std::vector<std::byte> bytes;
    const auto importer = importer_identity(entry.metadata.type);
    bytes.reserve(128U + entry.canonical_metadata.size() + entry.source_bytes.size() + shader_identity.size());
    append_text(bytes, "ARPG_COOK_KEY 1\n");
    bytes.insert(bytes.end(), reinterpret_cast<const std::byte*>(entry.metadata.id.bytes.data()),
                 reinterpret_cast<const std::byte*>(entry.metadata.id.bytes.data() + entry.metadata.id.bytes.size()));
    append_u16(bytes, static_cast<std::uint16_t>(entry.metadata.type));
    append_u16(bytes, 1U);
    append_u16(bytes, payload_schema(entry.metadata.type));
    append_u64(bytes, importer.size());
    append_text(bytes, importer);
    append_u64(bytes, entry.canonical_metadata.size());
    append_text(bytes, entry.canonical_metadata);
    append_u64(bytes, entry.source_bytes.size());
    bytes.insert(bytes.end(), entry.source_bytes.begin(), entry.source_bytes.end());
    append_u32(bytes, static_cast<std::uint32_t>(dependencies.size()));
    for (const auto& [id, digest] : dependencies) {
        bytes.insert(bytes.end(), reinterpret_cast<const std::byte*>(id.bytes.data()),
                     reinterpret_cast<const std::byte*>(id.bytes.data() + id.bytes.size()));
        bytes.insert(bytes.end(), reinterpret_cast<const std::byte*>(digest.bytes.data()),
                     reinterpret_cast<const std::byte*>(digest.bytes.data() + digest.bytes.size()));
    }
    if (entry.metadata.type == assets::AssetType::shader) {
        append_u64(bytes, shader_identity.size());
        append_text(bytes, shader_identity);
    }
    return assets::sha256(bytes);
}

[[nodiscard]] auto write_exact(const std::filesystem::path& path,
                               const std::span<const std::byte> bytes) -> assets::AssetResult<void> {
    std::ofstream stream{path, std::ios::binary | std::ios::out | std::ios::trunc};
    if (!stream ||
        (bytes.size() > 0U &&
         !stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) ||
        !stream.flush()) {
        return assets::AssetResult<void>::failure(assets::AssetErrorCode::io_failure,
                                                  "cannot write file exactly: " + path.string());
    }
    stream.close();
    if (!stream) {
        return assets::AssetResult<void>::failure(assets::AssetErrorCode::io_failure,
                                                  "cannot close file exactly: " + path.string());
    }
    return assets::AssetResult<void>::success();
}

[[nodiscard]] auto atomic_replace(const std::filesystem::path& temporary,
                                  const std::filesystem::path& destination) -> assets::AssetResult<void> {
#if defined(_WIN32)
    if (MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        FALSE) {
        return assets::AssetResult<void>::failure(assets::AssetErrorCode::io_failure,
                                                  "atomic catalog replacement failed");
    }
#else
    std::error_code error;
    std::filesystem::rename(temporary, destination, error);
    if (error) {
        return assets::AssetResult<void>::failure(assets::AssetErrorCode::io_failure,
                                                  "atomic catalog replacement failed: " + error.message());
    }
#endif
    return assets::AssetResult<void>::success();
}

struct PreparedCook {
    AssetToolSummary summary{};
    std::vector<assets::CatalogRecord> records{};
    std::vector<std::pair<std::string, std::vector<std::byte>>> artifacts{};
};

[[nodiscard]] auto prepare(const std::filesystem::path& source_root,
                           const std::filesystem::path* compiled_root) -> assets::AssetResult<PreparedCook> {
    const auto discovered = detail::discover(source_root);
    if (!discovered) {
        return assets::AssetResult<PreparedCook>::failure(discovered.error().code, discovered.error().message);
    }
    std::string shader_identity;
    if (std::any_of(discovered.value().begin(), discovered.value().end(),
                    [](const auto& entry) { return entry.metadata.type == assets::AssetType::shader; })) {
        const auto identity = detail::shader_tool_identity();
        if (!identity) {
            return assets::AssetResult<PreparedCook>::failure(identity.error().code, identity.error().message);
        }
        shader_identity = identity.value();
    }
    try {
        PreparedCook prepared;
        prepared.summary.discovered = discovered.value().size();
        const auto& entries = discovered.value();
        prepared.records.reserve(entries.size());
        prepared.artifacts.reserve(discovered.value().size());
        std::map<assets::AssetId, assets::CatalogRecord> completed;
        std::vector<bool> processed(entries.size(), false);
        while (prepared.records.size() < entries.size()) {
            bool progressed = false;
            for (std::size_t entry_index = 0U; entry_index < entries.size(); ++entry_index) {
                if (processed[entry_index]) {
                    continue;
                }
                const auto& entry = entries[entry_index];
                const auto dependencies_ready =
                    std::all_of(entry.metadata.dependencies.begin(), entry.metadata.dependencies.end(),
                                [&](const assets::AssetId& dependency) { return completed.contains(dependency); });
                if (!dependencies_ready) {
                    continue;
                }
                std::vector<std::pair<assets::AssetId, assets::Sha256Digest>> dependency_digests;
                dependency_digests.reserve(entry.metadata.dependencies.size());
                for (const auto& dependency : entry.metadata.dependencies) {
                    dependency_digests.emplace_back(dependency, completed.at(dependency).body_digest);
                }
                const auto cook_key = make_cook_key(entry, shader_identity, dependency_digests);
                const auto locator = assets::artifact_locator(entry.metadata.id, cook_key);
                const auto schema = payload_schema(entry.metadata.type);
                if (compiled_root != nullptr) {
                    std::error_code error;
                    const auto destination = *compiled_root / std::filesystem::path{locator};
                    const auto exists = std::filesystem::exists(destination, error);
                    if (error) {
                        return assets::AssetResult<PreparedCook>::failure(assets::AssetErrorCode::io_failure,
                                                                          "cannot inspect an incremental artifact");
                    }
                    if (exists) {
                        assets::DirectoryAssetStore store{*compiled_root};
                        const auto existing = store.read(locator);
                        if (!existing) {
                            return assets::AssetResult<PreparedCook>::failure(existing.error().code,
                                                                              existing.error().message);
                        }
                        const auto artifact = assets::deserialize_artifact(existing.value());
                        if (!artifact || artifact.value().id != entry.metadata.id ||
                            artifact.value().type != entry.metadata.type ||
                            artifact.value().payload_schema_version != schema ||
                            artifact.value().cook_key != cook_key ||
                            artifact.value().dependencies != entry.metadata.dependencies) {
                            return assets::AssetResult<PreparedCook>::failure(
                                assets::AssetErrorCode::stale_artifact,
                                "immutable incremental artifact is corrupt or does not match its locator");
                        }
                        assets::CatalogRecord record{
                            .id = entry.metadata.id,
                            .type = entry.metadata.type,
                            .payload_schema_version = schema,
                            .cook_key = cook_key,
                            .body_digest = artifact.value().body_digest,
                            .dependencies = entry.metadata.dependencies,
                            .alias = entry.alias,
                            .locator = locator,
                        };
                        completed.emplace(record.id, record);
                        prepared.records.push_back(std::move(record));
                        ++prepared.summary.reused;
                        processed[entry_index] = true;
                        progressed = true;
                        continue;
                    }
                }
                auto imported = detail::import_source(entry, shader_identity);
                if (!imported) {
                    return assets::AssetResult<PreparedCook>::failure(
                        imported.error().code, std::string{entry.alias.string()} + ": " + imported.error().message);
                }
                ++prepared.summary.imported;
                assets::Artifact artifact{
                    .id = entry.metadata.id,
                    .type = entry.metadata.type,
                    .payload_schema_version = schema,
                    .cook_key = cook_key,
                    .dependencies = entry.metadata.dependencies,
                    .asset = std::move(imported).value(),
                };
                auto serialized = assets::serialize_artifact(artifact);
                if (!serialized) {
                    return assets::AssetResult<PreparedCook>::failure(serialized.error().code,
                                                                      serialized.error().message);
                }
                const auto validated = assets::deserialize_artifact(serialized.value());
                if (!validated) {
                    return assets::AssetResult<PreparedCook>::failure(validated.error().code,
                                                                      validated.error().message);
                }
                assets::CatalogRecord record{
                    .id = artifact.id,
                    .type = artifact.type,
                    .payload_schema_version = artifact.payload_schema_version,
                    .cook_key = artifact.cook_key,
                    .body_digest = validated.value().body_digest,
                    .dependencies = artifact.dependencies,
                    .alias = entry.alias,
                    .locator = locator,
                };
                completed.emplace(record.id, record);
                prepared.records.push_back(std::move(record));
                prepared.artifacts.emplace_back(locator, std::move(serialized).value());
                processed[entry_index] = true;
                progressed = true;
            }
            if (!progressed) {
                return assets::AssetResult<PreparedCook>::failure(assets::AssetErrorCode::cyclic_dependency,
                                                                  "source dependency ordering made no progress");
            }
        }
        const auto catalog = assets::AssetCatalog::create(prepared.records);
        if (!catalog) {
            return assets::AssetResult<PreparedCook>::failure(catalog.error().code, catalog.error().message);
        }
        const auto catalog_bytes = assets::serialize_catalog(catalog.value());
        if (!catalog_bytes) {
            return assets::AssetResult<PreparedCook>::failure(catalog_bytes.error().code,
                                                              catalog_bytes.error().message);
        }
        const auto round_trip = assets::deserialize_catalog(catalog_bytes.value());
        if (!round_trip) {
            return assets::AssetResult<PreparedCook>::failure(round_trip.error().code, round_trip.error().message);
        }
        return assets::AssetResult<PreparedCook>::success(std::move(prepared));
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<PreparedCook>::failure(assets::AssetErrorCode::allocation_failure,
                                                          "cook preparation allocation failed");
    }
}

} // namespace

auto validate_assets(const std::filesystem::path& source_root) -> assets::AssetResult<AssetToolSummary> {
    const auto prepared = prepare(source_root, nullptr);
    if (!prepared) {
        return assets::AssetResult<AssetToolSummary>::failure(prepared.error().code, prepared.error().message);
    }
    return assets::AssetResult<AssetToolSummary>::success(prepared.value().summary);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
auto cook_assets(const std::filesystem::path& source_root,
                 const std::filesystem::path& compiled_root) -> assets::AssetResult<AssetToolSummary> {
    try {
        std::error_code error;
        const auto compiled_status = std::filesystem::symlink_status(compiled_root, error);
        if (!error && std::filesystem::is_symlink(compiled_status)) {
            return assets::AssetResult<AssetToolSummary>::failure(assets::AssetErrorCode::invalid_path,
                                                                  "compiled root must not be a symlink");
        }
        error.clear();
        std::filesystem::create_directories(compiled_root, error);
        if (error) {
            return assets::AssetResult<AssetToolSummary>::failure(assets::AssetErrorCode::io_failure,
                                                                  "cannot create compiled root");
        }
        auto prepared_result = prepare(source_root, &compiled_root);
        if (!prepared_result) {
            return assets::AssetResult<AssetToolSummary>::failure(prepared_result.error().code,
                                                                  prepared_result.error().message);
        }
        auto prepared = std::move(prepared_result).value();
        for (const auto& [locator, bytes] : prepared.artifacts) {
            const auto destination = compiled_root / std::filesystem::path{locator};
            std::filesystem::create_directories(destination.parent_path(), error);
            if (error) {
                return assets::AssetResult<AssetToolSummary>::failure(assets::AssetErrorCode::io_failure,
                                                                      "cannot create artifact object directory");
            }
            if (std::filesystem::exists(destination, error)) {
                const auto existing = detail::read_file(destination, assets::max_artifact_bytes_m5);
                if (!existing || existing.value() != bytes) {
                    return assets::AssetResult<AssetToolSummary>::failure(
                        assets::AssetErrorCode::stale_artifact,
                        "immutable artifact locator exists with different or invalid bytes");
                }
                return assets::AssetResult<AssetToolSummary>::failure(
                    assets::AssetErrorCode::internal_failure,
                    "new artifact unexpectedly became resident before publication");
            }
            const auto temporary = destination.string() + ".tmp." + std::to_string(process_id());
            const auto written = write_exact(temporary, bytes);
            if (!written) {
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                return assets::AssetResult<AssetToolSummary>::failure(written.error().code, written.error().message);
            }
            std::filesystem::rename(temporary, destination, error);
            if (error) {
                const auto existing = detail::read_file(destination, assets::max_artifact_bytes_m5);
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                if (!existing || existing.value() != bytes) {
                    return assets::AssetResult<AssetToolSummary>::failure(
                        assets::AssetErrorCode::io_failure,
                        "cannot publish immutable artifact and no identical concurrent artifact exists");
                }
                ++prepared.summary.reused;
                error.clear();
                continue;
            }
            ++prepared.summary.written;
        }
        const auto catalog = assets::AssetCatalog::create(prepared.records);
        if (!catalog) {
            return assets::AssetResult<AssetToolSummary>::failure(catalog.error().code, catalog.error().message);
        }
        const auto catalog_bytes = assets::serialize_catalog(catalog.value());
        if (!catalog_bytes) {
            return assets::AssetResult<AssetToolSummary>::failure(catalog_bytes.error().code,
                                                                  catalog_bytes.error().message);
        }
        const auto catalog_temporary = compiled_root / ("catalog.arpgcat.tmp." + std::to_string(process_id()));
        const auto written = write_exact(catalog_temporary, catalog_bytes.value());
        if (!written) {
            std::error_code ignored;
            std::filesystem::remove(catalog_temporary, ignored);
            return assets::AssetResult<AssetToolSummary>::failure(written.error().code, written.error().message);
        }
        const auto published = atomic_replace(catalog_temporary, compiled_root / "catalog.arpgcat");
        if (!published) {
            std::error_code ignored;
            std::filesystem::remove(catalog_temporary, ignored);
            return assets::AssetResult<AssetToolSummary>::failure(published.error().code, published.error().message);
        }
        return assets::AssetResult<AssetToolSummary>::success(prepared.summary);
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<AssetToolSummary>::failure(assets::AssetErrorCode::allocation_failure,
                                                              "cook publication allocation failed");
    } catch (const std::filesystem::filesystem_error& error) {
        return assets::AssetResult<AssetToolSummary>::failure(assets::AssetErrorCode::io_failure, error.what());
    }
}

auto inspect_catalog(const std::filesystem::path& compiled_root) -> assets::AssetResult<std::string> {
    auto store = assets::DirectoryAssetStore{compiled_root};
    const auto catalog = assets::read_catalog(store);
    if (!catalog) {
        return assets::AssetResult<std::string>::failure(catalog.error().code, catalog.error().message);
    }
    try {
        std::string output;
        for (const auto& record : catalog.value().records()) {
            output += assets::format_asset_id(record.id);
            output += " type=";
            output += std::to_string(static_cast<std::uint16_t>(record.type));
            output += " schema=";
            output += std::to_string(record.payload_schema_version);
            output += " alias=";
            output += record.alias.string();
            output += " cook_key=";
            output += assets::format_sha256(record.cook_key);
            output += " body=";
            output += assets::format_sha256(record.body_digest);
            output += " locator=";
            output += record.locator;
            output += '\n';
        }
        return assets::AssetResult<std::string>::success(std::move(output));
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<std::string>::failure(assets::AssetErrorCode::allocation_failure,
                                                         "catalog inspection allocation failed");
    }
}

} // namespace arpg::tools
