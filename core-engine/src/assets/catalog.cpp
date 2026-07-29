#include "arpg/assets/catalog.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace arpg::assets {
namespace {

constexpr std::array<std::byte, 8U> catalog_magic{
    std::byte{'A'}, std::byte{'R'}, std::byte{'P'}, std::byte{'G'},
    std::byte{'C'}, std::byte{'A'}, std::byte{'T'}, std::byte{0U},
};
constexpr std::uint16_t catalog_version = 1U;
constexpr std::uint16_t catalog_header_size = 68U;
constexpr std::size_t catalog_record_header_size = 100U;

class Writer {
  public:
    void u8(const std::uint8_t value) { bytes_.push_back(static_cast<std::byte>(value)); }
    void u16(const std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value));
        u8(static_cast<std::uint8_t>(value >> 8U));
    }
    void u32(const std::uint32_t value) {
        for (std::size_t index = 0U; index < 4U; ++index) {
            u8(static_cast<std::uint8_t>(value >> (index * 8U)));
        }
    }
    void u64(const std::uint64_t value) {
        for (std::size_t index = 0U; index < 8U; ++index) {
            u8(static_cast<std::uint8_t>(value >> (index * 8U)));
        }
    }
    void raw(const std::span<const std::byte> bytes) { bytes_.insert(bytes_.end(), bytes.begin(), bytes.end()); }
    void raw(const std::span<const std::uint8_t> bytes) {
        for (const auto byte : bytes) {
            u8(byte);
        }
    }
    void text(const std::string_view text_value) {
        for (const auto character : text_value) {
            u8(static_cast<std::uint8_t>(character));
        }
    }
    [[nodiscard]] auto take() && -> std::vector<std::byte> { return std::move(bytes_); }

  private:
    std::vector<std::byte> bytes_{};
};

class Reader {
  public:
    explicit Reader(const std::span<const std::byte> bytes) : bytes_(bytes) {}
    [[nodiscard]] auto remaining() const noexcept -> std::size_t { return bytes_.size() - offset_; }
    [[nodiscard]] auto offset() const noexcept -> std::size_t { return offset_; }
    [[nodiscard]] auto u8(std::uint8_t& value) noexcept -> bool {
        if (remaining() == 0U) {
            return false;
        }
        value = std::to_integer<std::uint8_t>(bytes_[offset_++]);
        return true;
    }
    [[nodiscard]] auto u16(std::uint16_t& value) noexcept -> bool {
        std::uint8_t first{};
        std::uint8_t second{};
        if (!u8(first) || !u8(second)) {
            return false;
        }
        value = static_cast<std::uint16_t>(first | (static_cast<std::uint16_t>(second) << 8U));
        return true;
    }
    [[nodiscard]] auto u32(std::uint32_t& value) noexcept -> bool {
        value = 0U;
        for (std::size_t index = 0U; index < 4U; ++index) {
            std::uint8_t byte{};
            if (!u8(byte)) {
                return false;
            }
            value |= static_cast<std::uint32_t>(byte) << (index * 8U);
        }
        return true;
    }
    [[nodiscard]] auto u64(std::uint64_t& value) noexcept -> bool {
        value = 0U;
        for (std::size_t index = 0U; index < 8U; ++index) {
            std::uint8_t byte{};
            if (!u8(byte)) {
                return false;
            }
            value |= static_cast<std::uint64_t>(byte) << (index * 8U);
        }
        return true;
    }
    [[nodiscard]] auto raw(const std::size_t count, std::span<const std::byte>& output) noexcept -> bool {
        if (count > remaining()) {
            return false;
        }
        output = bytes_.subspan(offset_, count);
        offset_ += count;
        return true;
    }

  private:
    std::span<const std::byte> bytes_;
    std::size_t offset_{0U};
};

[[nodiscard]] auto validate_locator(const CatalogRecord& record) -> bool {
    return record.locator == artifact_locator(record.id, record.cook_key);
}

[[nodiscard]] auto validate_graph(const std::vector<CatalogRecord>& records) -> AssetResult<void> {
    std::unordered_map<AssetId, std::size_t, AssetIdHash> indexes;
    indexes.reserve(records.size());
    for (std::size_t index = 0U; index < records.size(); ++index) {
        indexes.emplace(records[index].id, index);
    }
    for (const auto& record : records) {
        for (const auto& dependency : record.dependencies) {
            if (dependency == record.id) {
                return AssetResult<void>::failure(AssetErrorCode::self_dependency,
                                                  "catalog contains a self-dependency");
            }
            if (!indexes.contains(dependency)) {
                return AssetResult<void>::failure(AssetErrorCode::missing_dependency,
                                                  "catalog references a missing dependency");
            }
        }
    }
    enum class Mark : std::uint8_t { unseen, visiting, visited };
    std::vector<Mark> marks(records.size(), Mark::unseen);
    struct Frame {
        std::size_t record_index{0U};
        std::size_t next_dependency{0U};
    };
    std::vector<Frame> stack;
    for (std::size_t root = 0U; root < records.size(); ++root) {
        if (marks[root] != Mark::unseen) {
            continue;
        }
        marks[root] = Mark::visiting;
        stack.push_back({.record_index = root});
        while (!stack.empty()) {
            auto& frame = stack.back();
            const auto& dependencies = records[frame.record_index].dependencies;
            if (frame.next_dependency == dependencies.size()) {
                marks[frame.record_index] = Mark::visited;
                stack.pop_back();
                continue;
            }
            const auto dependency_index = indexes.at(dependencies[frame.next_dependency++]);
            if (marks[dependency_index] == Mark::visiting) {
                return AssetResult<void>::failure(AssetErrorCode::cyclic_dependency,
                                                  "catalog dependency graph contains a cycle");
            }
            if (marks[dependency_index] == Mark::unseen) {
                marks[dependency_index] = Mark::visiting;
                stack.push_back({.record_index = dependency_index});
            }
        }
    }
    return AssetResult<void>::success();
}

} // namespace

auto artifact_locator(const AssetId& id, const Sha256Digest& cook_key) -> std::string {
    return "objects/" + format_asset_id_compact(id) + "/" + format_sha256(cook_key) + ".arpgasset";
}

auto AssetCatalog::create(std::vector<CatalogRecord> records) -> AssetResult<AssetCatalog> {
    if (records.size() > 1'000'000U) {
        return AssetResult<AssetCatalog>::failure(AssetErrorCode::safety_limit_exceeded,
                                                  "catalog exceeds the M5 record safety limit");
    }
    try {
        std::sort(records.begin(), records.end(),
                  [](const CatalogRecord& left, const CatalogRecord& right) { return left.id < right.id; });
        std::set<std::string> aliases;
        std::set<std::string> folded_aliases;
        for (std::size_t index = 0U; index < records.size(); ++index) {
            auto& record = records[index];
            const auto valid_schema = (record.type == AssetType::ui_layout && record.payload_schema_version == 0U) ||
                                      (record.type != AssetType::ui_layout && record.type >= AssetType::shader &&
                                       record.type <= AssetType::map && record.payload_schema_version == 1U);
            if (!record.id.valid() || record.type < AssetType::shader || record.type > AssetType::ui_layout ||
                !valid_schema || record.alias.string().empty() || !validate_locator(record) ||
                std::any_of(record.dependencies.begin(), record.dependencies.end(),
                            [](const AssetId& dependency) { return !dependency.valid(); })) {
                return AssetResult<AssetCatalog>::failure(
                    AssetErrorCode::corrupt_catalog,
                    "catalog record identity, type, schema, alias, locator, or dependency is invalid");
            }
            if (index > 0U && records[index - 1U].id == record.id) {
                return AssetResult<AssetCatalog>::failure(AssetErrorCode::duplicate_id,
                                                          "catalog contains a duplicate AssetId");
            }
            if (!aliases.emplace(record.alias.string()).second) {
                return AssetResult<AssetCatalog>::failure(AssetErrorCode::duplicate_path,
                                                          "catalog contains a duplicate alias");
            }
            if (!folded_aliases.emplace(ascii_case_fold(record.alias.string())).second) {
                return AssetResult<AssetCatalog>::failure(AssetErrorCode::case_collision,
                                                          "catalog aliases collide under ASCII case folding");
            }
            if (!std::is_sorted(record.dependencies.begin(), record.dependencies.end()) ||
                std::adjacent_find(record.dependencies.begin(), record.dependencies.end()) !=
                    record.dependencies.end()) {
                return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog,
                                                          "catalog dependencies must be sorted and unique");
            }
        }
        const auto graph = validate_graph(records);
        if (!graph) {
            return AssetResult<AssetCatalog>::failure(graph.error().code, graph.error().message);
        }
        return AssetResult<AssetCatalog>::success(AssetCatalog{std::move(records)});
    } catch (const std::bad_alloc&) {
        return AssetResult<AssetCatalog>::failure(AssetErrorCode::allocation_failure,
                                                  "catalog validation allocation failed");
    }
}

auto AssetCatalog::find(const AssetId& id) const noexcept -> const CatalogRecord* {
    const auto found =
        std::lower_bound(records_.begin(), records_.end(), id,
                         [](const CatalogRecord& record, const AssetId& value) { return record.id < value; });
    return found != records_.end() && found->id == id ? &*found : nullptr;
}

auto serialize_catalog(const AssetCatalog& catalog) -> AssetResult<std::vector<std::byte>> {
    try {
        Writer body;
        for (const auto& record : catalog.records()) {
            if (record.alias.string().size() > std::numeric_limits<std::uint32_t>::max() ||
                record.locator.size() > std::numeric_limits<std::uint32_t>::max() ||
                record.dependencies.size() > 65'535U) {
                return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::representational_limit_exceeded,
                                                                    "catalog record exceeds its wire representation");
            }
            body.raw(record.id.bytes);
            body.u16(static_cast<std::uint16_t>(record.type));
            body.u16(record.payload_schema_version);
            body.raw(record.cook_key.bytes);
            body.raw(record.body_digest.bytes);
            body.u32(static_cast<std::uint32_t>(record.dependencies.size()));
            body.u32(static_cast<std::uint32_t>(record.alias.string().size()));
            body.u32(static_cast<std::uint32_t>(record.locator.size()));
            body.u32(0U);
            for (const auto& dependency : record.dependencies) {
                body.raw(dependency.bytes);
            }
            body.text(record.alias.string());
            body.text(record.locator);
        }
        auto body_bytes = std::move(body).take();
        Writer output;
        output.raw(catalog_magic);
        output.u16(catalog_version);
        output.u16(catalog_header_size);
        output.u32(0U);
        output.u32(0U);
        output.u32(static_cast<std::uint32_t>(catalog.records().size()));
        output.u32(0U);
        output.u64(body_bytes.size());
        output.raw(sha256(body_bytes).bytes);
        output.raw(body_bytes);
        auto bytes = std::move(output).take();
        if (bytes.size() > max_catalog_bytes_m5) {
            return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::safety_limit_exceeded,
                                                                "catalog exceeds the M5 size safety limit");
        }
        return AssetResult<std::vector<std::byte>>::success(std::move(bytes));
    } catch (const std::bad_alloc&) {
        return AssetResult<std::vector<std::byte>>::failure(AssetErrorCode::allocation_failure,
                                                            "catalog serialization allocation failed");
    }
}

auto deserialize_catalog(const std::span<const std::byte> bytes) -> AssetResult<AssetCatalog> {
    if (bytes.size() > max_catalog_bytes_m5) {
        return AssetResult<AssetCatalog>::failure(AssetErrorCode::safety_limit_exceeded,
                                                  "catalog exceeds the M5 size safety limit");
    }
    if (bytes.size() < catalog_header_size) {
        return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog, "catalog header is truncated");
    }
    try {
        Reader reader{bytes};
        std::span<const std::byte> magic;
        std::uint16_t version{};
        std::uint16_t header_size{};
        std::uint32_t flags{};
        std::uint32_t reserved0{};
        std::uint32_t count{};
        std::uint32_t reserved1{};
        std::uint64_t body_size{};
        std::span<const std::byte> digest;
        if (!reader.raw(8U, magic) || !reader.u16(version) || !reader.u16(header_size) || !reader.u32(flags) ||
            !reader.u32(reserved0) || !reader.u32(count) || !reader.u32(reserved1) || !reader.u64(body_size) ||
            !reader.raw(32U, digest) || !std::equal(magic.begin(), magic.end(), catalog_magic.begin()) ||
            version != catalog_version || header_size != catalog_header_size || flags != 0U || reserved0 != 0U ||
            reserved1 != 0U || count > 1'000'000U || body_size != reader.remaining()) {
            return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog,
                                                      "catalog header fields or exact sizes are invalid");
        }
        Sha256Digest expected_digest{};
        std::memcpy(expected_digest.bytes.data(), digest.data(), digest.size());
        if (sha256(bytes.subspan(reader.offset())) != expected_digest) {
            return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog, "catalog body digest mismatch");
        }
        std::vector<CatalogRecord> records;
        records.reserve(count);
        for (std::uint32_t record_index = 0U; record_index < count; ++record_index) {
            if (reader.remaining() < catalog_record_header_size) {
                return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog,
                                                          "catalog record header is truncated");
            }
            CatalogRecord record;
            std::span<const std::byte> id;
            std::span<const std::byte> cook_key;
            std::span<const std::byte> body_digest;
            std::uint16_t type{};
            std::uint32_t dependency_count{};
            std::uint32_t alias_size{};
            std::uint32_t locator_size{};
            std::uint32_t reserved{};
            if (!reader.raw(16U, id) || !reader.u16(type) || !reader.u16(record.payload_schema_version) ||
                !reader.raw(32U, cook_key) || !reader.raw(32U, body_digest) || !reader.u32(dependency_count) ||
                !reader.u32(alias_size) || !reader.u32(locator_size) || !reader.u32(reserved) || reserved != 0U ||
                dependency_count > 65'535U ||
                static_cast<std::uint64_t>(dependency_count) * 16ULL + alias_size + locator_size > reader.remaining()) {
                return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog,
                                                          "catalog record sizes are invalid");
            }
            record.type = static_cast<AssetType>(type);
            std::memcpy(record.id.bytes.data(), id.data(), id.size());
            std::memcpy(record.cook_key.bytes.data(), cook_key.data(), cook_key.size());
            std::memcpy(record.body_digest.bytes.data(), body_digest.data(), body_digest.size());
            record.dependencies.reserve(dependency_count);
            for (std::uint32_t index = 0U; index < dependency_count; ++index) {
                std::span<const std::byte> dependency_bytes;
                static_cast<void>(reader.raw(16U, dependency_bytes));
                AssetId dependency{};
                std::memcpy(dependency.bytes.data(), dependency_bytes.data(), dependency_bytes.size());
                record.dependencies.push_back(dependency);
            }
            std::span<const std::byte> alias_bytes;
            std::span<const std::byte> locator_bytes;
            static_cast<void>(reader.raw(alias_size, alias_bytes));
            static_cast<void>(reader.raw(locator_size, locator_bytes));
            const std::string alias{reinterpret_cast<const char*>(alias_bytes.data()), alias_bytes.size()};
            const auto alias_result = VirtualPath::parse(alias);
            if (!alias_result) {
                return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog,
                                                          "catalog contains an invalid virtual alias");
            }
            record.alias = alias_result.value();
            record.locator.assign(reinterpret_cast<const char*>(locator_bytes.data()), locator_bytes.size());
            records.push_back(std::move(record));
        }
        if (reader.remaining() != 0U) {
            return AssetResult<AssetCatalog>::failure(AssetErrorCode::corrupt_catalog,
                                                      "catalog contains trailing bytes");
        }
        return AssetCatalog::create(std::move(records));
    } catch (const std::bad_alloc&) {
        return AssetResult<AssetCatalog>::failure(AssetErrorCode::allocation_failure,
                                                  "catalog parsing allocation failed");
    }
}

} // namespace arpg::assets
