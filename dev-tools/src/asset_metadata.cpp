#include "arpg/tools/asset_compiler.hpp"
#include "detail/asset_tool_detail.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <map>
#include <new>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace arpg::tools::detail {
namespace {

constexpr std::uint64_t metadata_limit = 64ULL * 1024ULL;

[[nodiscard]] auto process_id() noexcept -> std::uint64_t {
#if defined(_WIN32)
    return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

[[nodiscard]] auto suffix(const std::string_view alias, const std::string_view ending) noexcept -> bool {
    return alias.size() >= ending.size() && alias.substr(alias.size() - ending.size()) == ending;
}

[[nodiscard]] auto type_name(const assets::AssetType type) noexcept -> std::string_view {
    switch (type) {
    case assets::AssetType::shader:
        return "shader";
    case assets::AssetType::mesh:
        return "mesh";
    case assets::AssetType::texture:
        return "texture";
    case assets::AssetType::map:
        return "map";
    case assets::AssetType::ui_layout:
        return "ui_layout";
    default:
        return "invalid";
    }
}

} // namespace

auto read_file(const std::filesystem::path& path,
               const std::uint64_t safety_limit) -> assets::AssetResult<std::vector<std::byte>> {
    try {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error) {
            return assets::AssetResult<std::vector<std::byte>>::failure(assets::AssetErrorCode::io_failure,
                                                                        "cannot determine file size: " + path.string());
        }
        if (size > safety_limit) {
            return assets::AssetResult<std::vector<std::byte>>::failure(
                assets::AssetErrorCode::safety_limit_exceeded, "file exceeds the M5 safety limit: " + path.string());
        }
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        std::ifstream stream{path, std::ios::binary};
        if (!stream || (size != 0U && !stream.read(reinterpret_cast<char*>(bytes.data()),
                                                   static_cast<std::streamsize>(bytes.size())))) {
            return assets::AssetResult<std::vector<std::byte>>::failure(assets::AssetErrorCode::io_failure,
                                                                        "cannot read file exactly: " + path.string());
        }
        char trailing{};
        if (stream.read(&trailing, 1)) {
            return assets::AssetResult<std::vector<std::byte>>::failure(
                assets::AssetErrorCode::io_failure, "file changed while being read: " + path.string());
        }
        return assets::AssetResult<std::vector<std::byte>>::success(std::move(bytes));
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<std::vector<std::byte>>::failure(assets::AssetErrorCode::allocation_failure,
                                                                    "file read allocation failed");
    }
}

auto validate_utf8(const std::span<const std::byte> bytes) noexcept -> bool {
    std::size_t index = 0U;
    while (index < bytes.size()) {
        const auto first = std::to_integer<std::uint8_t>(bytes[index]);
        if (first <= 0x7FU) {
            ++index;
            continue;
        }
        std::size_t continuation_count{};
        std::uint32_t codepoint{};
        if (first >= 0xC2U && first <= 0xDFU) {
            continuation_count = 1U;
            codepoint = first & 0x1FU;
        } else if (first >= 0xE0U && first <= 0xEFU) {
            continuation_count = 2U;
            codepoint = first & 0x0FU;
        } else if (first >= 0xF0U && first <= 0xF4U) {
            continuation_count = 3U;
            codepoint = first & 0x07U;
        } else {
            return false;
        }
        if (index + continuation_count >= bytes.size()) {
            return false;
        }
        for (std::size_t continuation = 0U; continuation < continuation_count; ++continuation) {
            const auto byte = std::to_integer<std::uint8_t>(bytes[index + continuation + 1U]);
            if ((byte & 0xC0U) != 0x80U) {
                return false;
            }
            codepoint = (codepoint << 6U) | (byte & 0x3FU);
        }
        if ((continuation_count == 2U && codepoint < 0x800U) || (continuation_count == 3U && codepoint < 0x10000U) ||
            (codepoint >= 0xD800U && codepoint <= 0xDFFFU) || codepoint > 0x10FFFFU) {
            return false;
        }
        index += continuation_count + 1U;
    }
    return true;
}

auto recognized_type(const std::string_view alias) noexcept -> assets::AssetType {
    if (suffix(alias, ".vert.glsl") || suffix(alias, ".frag.glsl")) {
        return assets::AssetType::shader;
    }
    if (suffix(alias, ".glb")) {
        return assets::AssetType::mesh;
    }
    if (suffix(alias, ".png")) {
        return assets::AssetType::texture;
    }
    if (suffix(alias, ".amap")) {
        return assets::AssetType::map;
    }
    if (suffix(alias, ".uilayout")) {
        return assets::AssetType::ui_layout;
    }
    return assets::AssetType::invalid;
}

auto write_metadata(const Metadata& metadata) -> std::string {
    std::string output{"ARPG_ASSET_META 1\nasset_id="};
    output += assets::format_asset_id(metadata.id);
    output += "\nasset_type=";
    output += type_name(metadata.type);
    output += '\n';
    if (metadata.type == assets::AssetType::shader) {
        output += "shader_stage=";
        output += metadata.shader_stage == assets::ShaderStage::vertex ? "vertex\n" : "fragment\n";
    } else if (metadata.type == assets::AssetType::texture) {
        output += "colour_space=";
        output += metadata.colour_space == assets::ColourSpace::srgb ? "srgb\n" : "linear\n";
        output += "alpha_mode=";
        output += metadata.alpha_mode == assets::AlphaMode::straight ? "straight\n" : "opaque\n";
    }
    if (!metadata.dependencies.empty()) {
        output += "dependencies=";
        for (std::size_t index = 0U; index < metadata.dependencies.size(); ++index) {
            if (index != 0U) {
                output.push_back(',');
            }
            output += assets::format_asset_id(metadata.dependencies[index]);
        }
        output.push_back('\n');
    }
    return output;
}

auto parse_metadata(const std::span<const std::byte> bytes,
                    const std::string_view alias) -> assets::AssetResult<std::pair<Metadata, std::string>> {
    if (bytes.empty() || bytes.size() > metadata_limit || !validate_utf8(bytes) ||
        (bytes.size() >= 3U && bytes[0U] == std::byte{0xEFU} && bytes[1U] == std::byte{0xBBU} &&
         bytes[2U] == std::byte{0xBFU})) {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
            assets::AssetErrorCode::invalid_metadata, "metadata must be non-BOM UTF-8 within 64 KiB");
    }
    std::string text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    if (text.back() != '\n' || text.find('\r') != std::string::npos || text.find('\0') != std::string::npos) {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
            assets::AssetErrorCode::invalid_metadata, "metadata must use LF lines and end in exactly one LF");
    }
    std::vector<std::string_view> lines;
    std::size_t start = 0U;
    while (start < text.size()) {
        const auto end = text.find('\n', start);
        lines.emplace_back(text.data() + start, end - start);
        start = end + 1U;
    }
    if (lines.empty() || lines.front() != "ARPG_ASSET_META 1") {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
            assets::AssetErrorCode::incompatible_version, "metadata header must be ARPG_ASSET_META 1");
    }
    std::map<std::string, std::string, std::less<>> fields;
    for (std::size_t index = 1U; index < lines.size(); ++index) {
        const auto line = lines[index];
        const auto equals = line.find('=');
        if (line.empty() || equals == std::string_view::npos || equals == 0U || equals + 1U >= line.size() ||
            line.find('=', equals + 1U) != std::string_view::npos) {
            return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                assets::AssetErrorCode::invalid_metadata, "metadata contains malformed key=value syntax");
        }
        if (!fields.emplace(std::string{line.substr(0U, equals)}, std::string{line.substr(equals + 1U)}).second) {
            return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                assets::AssetErrorCode::invalid_metadata, "metadata contains a duplicate key");
        }
    }
    const auto id_field = fields.find("asset_id");
    const auto type_field = fields.find("asset_type");
    if (id_field == fields.end() || type_field == fields.end()) {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
            assets::AssetErrorCode::invalid_metadata, "metadata is missing asset_id or asset_type");
    }
    const auto id = assets::parse_asset_id(id_field->second);
    if (!id) {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(assets::AssetErrorCode::invalid_metadata,
                                                                              id.error().message);
    }
    Metadata metadata{.id = id.value()};
    constexpr std::array types{
        std::pair{std::string_view{"shader"}, assets::AssetType::shader},
        std::pair{std::string_view{"mesh"}, assets::AssetType::mesh},
        std::pair{std::string_view{"texture"}, assets::AssetType::texture},
        std::pair{std::string_view{"map"}, assets::AssetType::map},
        std::pair{std::string_view{"ui_layout"}, assets::AssetType::ui_layout},
    };
    const auto type = std::find_if(types.begin(), types.end(),
                                   [&](const auto& candidate) { return candidate.first == type_field->second; });
    if (type == types.end()) {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(assets::AssetErrorCode::invalid_metadata,
                                                                              "metadata asset_type is unsupported");
    }
    metadata.type = type->second;
    if (metadata.type != recognized_type(alias)) {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
            assets::AssetErrorCode::invalid_metadata, "metadata asset_type conflicts with the source extension");
    }
    std::set<std::string> expected{"asset_id", "asset_type"};
    if (metadata.type == assets::AssetType::shader) {
        expected.emplace("shader_stage");
        const auto stage = fields.find("shader_stage");
        if (stage == fields.end() || (stage->second != "vertex" && stage->second != "fragment")) {
            return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                assets::AssetErrorCode::invalid_metadata, "shader metadata requires a valid shader_stage");
        }
        metadata.shader_stage = stage->second == "vertex" ? assets::ShaderStage::vertex : assets::ShaderStage::fragment;
        if ((metadata.shader_stage == assets::ShaderStage::vertex) != suffix(alias, ".vert.glsl")) {
            return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                assets::AssetErrorCode::invalid_metadata, "shader_stage conflicts with the source extension");
        }
    } else if (metadata.type == assets::AssetType::texture) {
        expected.emplace("colour_space");
        expected.emplace("alpha_mode");
        const auto colour = fields.find("colour_space");
        const auto alpha = fields.find("alpha_mode");
        if (colour == fields.end() || (colour->second != "srgb" && colour->second != "linear") ||
            alpha == fields.end() || (alpha->second != "straight" && alpha->second != "opaque")) {
            return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                assets::AssetErrorCode::invalid_metadata, "texture metadata requires colour_space and alpha_mode");
        }
        metadata.colour_space = colour->second == "srgb" ? assets::ColourSpace::srgb : assets::ColourSpace::linear;
        metadata.alpha_mode = alpha->second == "straight" ? assets::AlphaMode::straight : assets::AlphaMode::opaque;
    }
    const auto dependencies = fields.find("dependencies");
    if (dependencies != fields.end()) {
        expected.emplace("dependencies");
        std::size_t dependency_start = 0U;
        while (dependency_start < dependencies->second.size()) {
            const auto end = dependencies->second.find(',', dependency_start);
            const auto dependency_text =
                std::string_view{dependencies->second}.substr(dependency_start, end - dependency_start);
            const auto dependency = assets::parse_asset_id(dependency_text);
            if (!dependency) {
                return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                    assets::AssetErrorCode::invalid_metadata, "dependencies must contain canonical UUIDv4 values");
            }
            metadata.dependencies.push_back(dependency.value());
            if (end == std::string::npos) {
                break;
            }
            dependency_start = end + 1U;
            if (dependency_start == dependencies->second.size()) {
                return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                    assets::AssetErrorCode::invalid_metadata, "dependencies must not contain an empty value");
            }
        }
        if (metadata.dependencies.empty() ||
            !std::is_sorted(metadata.dependencies.begin(), metadata.dependencies.end()) ||
            std::adjacent_find(metadata.dependencies.begin(), metadata.dependencies.end()) !=
                metadata.dependencies.end()) {
            return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                assets::AssetErrorCode::invalid_metadata, "dependencies must be sorted and unique");
        }
        if (std::binary_search(metadata.dependencies.begin(), metadata.dependencies.end(), metadata.id)) {
            return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
                assets::AssetErrorCode::self_dependency, "metadata contains a self-dependency");
        }
    }
    if (fields.size() != expected.size() ||
        std::any_of(fields.begin(), fields.end(), [&](const auto& field) { return !expected.contains(field.first); })) {
        return assets::AssetResult<std::pair<Metadata, std::string>>::failure(
            assets::AssetErrorCode::invalid_metadata, "metadata contains unknown or inapplicable keys");
    }
    return assets::AssetResult<std::pair<Metadata, std::string>>::success({metadata, write_metadata(metadata)});
}

auto validate_source_aliases(const std::span<const std::string_view> aliases) -> assets::AssetResult<void> {
    try {
        std::vector<std::string_view> ordered{aliases.begin(), aliases.end()};
        std::sort(ordered.begin(), ordered.end());
        if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::duplicate_path,
                                                      "source aliases contain an exact duplicate");
        }

        std::vector<std::string> folded;
        folded.reserve(ordered.size());
        std::transform(ordered.begin(), ordered.end(), std::back_inserter(folded),
                       [](const std::string_view alias) { return assets::ascii_case_fold(alias); });
        std::sort(folded.begin(), folded.end());
        if (std::adjacent_find(folded.begin(), folded.end()) != folded.end()) {
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::case_collision,
                                                      "source aliases collide under ASCII case folding");
        }
        return assets::AssetResult<void>::success();
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<void>::failure(assets::AssetErrorCode::allocation_failure,
                                                  "source alias validation allocation failed");
    }
}

auto discover(const std::filesystem::path& source_root) -> assets::AssetResult<std::vector<SourceEntry>> {
    try {
        std::error_code error;
        const auto root_status = std::filesystem::symlink_status(source_root, error);
        if (error || std::filesystem::is_symlink(root_status)) {
            return assets::AssetResult<std::vector<SourceEntry>>::failure(
                assets::AssetErrorCode::invalid_path, "source root must be an existing non-symlink directory");
        }
        const auto canonical_root = std::filesystem::canonical(source_root, error);
        if (error || !std::filesystem::is_directory(canonical_root)) {
            return assets::AssetResult<std::vector<SourceEntry>>::failure(assets::AssetErrorCode::invalid_argument,
                                                                          "source root is not an existing directory");
        }
        std::vector<std::pair<assets::VirtualPath, std::filesystem::path>> sources;
        std::set<std::string> sidecars;
        for (std::filesystem::recursive_directory_iterator iterator{canonical_root, error}, end; iterator != end;
             iterator.increment(error)) {
            if (error) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(
                    assets::AssetErrorCode::io_failure, "source discovery failed during directory iteration");
            }
            const auto status = iterator->symlink_status(error);
            if (error) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(
                    assets::AssetErrorCode::io_failure, "source discovery cannot inspect an entry");
            }
            const auto relative = std::filesystem::relative(iterator->path(), canonical_root, error).generic_string();
            if (error) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(
                    assets::AssetErrorCode::invalid_path, "source entry cannot be made root-relative");
            }
            const auto is_sidecar = suffix(relative, ".assetmeta");
            const auto source_type = recognized_type(relative);
            if (std::filesystem::is_symlink(status)) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(assets::AssetErrorCode::invalid_path,
                                                                              "source trees must not contain symlinks");
            }
            if (!std::filesystem::is_regular_file(status)) {
                continue;
            }
            if (is_sidecar) {
                sidecars.emplace(relative);
                continue;
            }
            if (source_type == assets::AssetType::invalid) {
                continue;
            }
            const auto alias = assets::VirtualPath::parse(relative);
            if (!alias) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(alias.error().code,
                                                                              alias.error().message);
            }
            sources.emplace_back(alias.value(), iterator->path());
        }
        std::sort(sources.begin(), sources.end(),
                  [](const auto& left, const auto& right) { return left.first.string() < right.first.string(); });
        std::vector<std::string_view> aliases;
        aliases.reserve(sources.size());
        std::transform(sources.begin(), sources.end(), std::back_inserter(aliases),
                       [](const auto& source) { return source.first.string(); });
        const auto alias_validation = validate_source_aliases(aliases);
        if (!alias_validation) {
            return assets::AssetResult<std::vector<SourceEntry>>::failure(alias_validation.error().code,
                                                                          alias_validation.error().message);
        }
        std::set<assets::AssetId> ids;
        std::vector<SourceEntry> entries;
        entries.reserve(sources.size());
        for (const auto& [alias, path] : sources) {
            const auto sidecar_alias = std::string{alias.string()} + ".assetmeta";
            if (sidecars.erase(sidecar_alias) == 0U) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(
                    assets::AssetErrorCode::invalid_metadata,
                    "recognized source is missing metadata: " + std::string{alias.string()});
            }
            const auto metadata_path = canonical_root / std::filesystem::path{sidecar_alias};
            const auto metadata_bytes = read_file(metadata_path, metadata_limit);
            if (!metadata_bytes) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(metadata_bytes.error().code,
                                                                              metadata_bytes.error().message);
            }
            const auto metadata = parse_metadata(metadata_bytes.value(), alias.string());
            if (!metadata) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(
                    metadata.error().code, std::string{alias.string()} + ": " + metadata.error().message);
            }
            if (!ids.emplace(metadata.value().first.id).second) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(
                    assets::AssetErrorCode::duplicate_id, "multiple source assets use the same AssetId");
            }
            const auto source_bytes = read_file(path, 512ULL * 1024ULL * 1024ULL);
            if (!source_bytes) {
                return assets::AssetResult<std::vector<SourceEntry>>::failure(source_bytes.error().code,
                                                                              source_bytes.error().message);
            }
            entries.push_back({.source_path = path,
                               .metadata_path = metadata_path,
                               .alias = alias,
                               .metadata = metadata.value().first,
                               .source_bytes = source_bytes.value(),
                               .canonical_metadata = metadata.value().second});
        }
        if (!sidecars.empty()) {
            return assets::AssetResult<std::vector<SourceEntry>>::failure(
                assets::AssetErrorCode::invalid_metadata, "orphan metadata sidecar: " + *sidecars.begin());
        }
        std::map<assets::AssetId, std::size_t> indexes;
        for (std::size_t index = 0U; index < entries.size(); ++index) {
            indexes.emplace(entries[index].metadata.id, index);
        }
        for (const auto& entry : entries) {
            for (const auto& dependency : entry.metadata.dependencies) {
                if (!indexes.contains(dependency)) {
                    return assets::AssetResult<std::vector<SourceEntry>>::failure(
                        assets::AssetErrorCode::missing_dependency,
                        std::string{entry.alias.string()} + ": dependency is absent from the source tree");
                }
            }
        }
        enum class Mark : std::uint8_t { unseen, visiting, visited };
        std::vector<Mark> marks(entries.size(), Mark::unseen);
        struct Frame {
            std::size_t entry{0U};
            std::size_t dependency{0U};
        };
        std::vector<Frame> stack;
        for (std::size_t root = 0U; root < entries.size(); ++root) {
            if (marks[root] != Mark::unseen) {
                continue;
            }
            marks[root] = Mark::visiting;
            stack.push_back({.entry = root});
            while (!stack.empty()) {
                auto& frame = stack.back();
                const auto& dependencies = entries[frame.entry].metadata.dependencies;
                if (frame.dependency == dependencies.size()) {
                    marks[frame.entry] = Mark::visited;
                    stack.pop_back();
                    continue;
                }
                const auto dependency = indexes.at(dependencies[frame.dependency++]);
                if (marks[dependency] == Mark::visiting) {
                    return assets::AssetResult<std::vector<SourceEntry>>::failure(
                        assets::AssetErrorCode::cyclic_dependency, "source dependency graph contains a cycle");
                }
                if (marks[dependency] == Mark::unseen) {
                    marks[dependency] = Mark::visiting;
                    stack.push_back({.entry = dependency});
                }
            }
        }
        return assets::AssetResult<std::vector<SourceEntry>>::success(std::move(entries));
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<std::vector<SourceEntry>>::failure(assets::AssetErrorCode::allocation_failure,
                                                                      "source discovery allocation failed");
    }
}

} // namespace arpg::tools::detail

namespace arpg::tools {

auto initialize_asset_metadata(const std::filesystem::path& source) -> assets::AssetResult<void> {
    try {
        std::error_code error;
        const auto status = std::filesystem::symlink_status(source, error);
        if (error || !std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status)) {
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::invalid_argument,
                                                      "init requires an existing non-symlink source file");
        }
        const auto alias = source.filename().generic_string();
        const auto type = detail::recognized_type(alias);
        if (type == assets::AssetType::invalid) {
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::unsupported_type,
                                                      "source extension is not recognized");
        }
        auto metadata_path = source;
        metadata_path += ".assetmeta";
        if (std::filesystem::exists(metadata_path, error) || error) {
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::invalid_metadata,
                                                      "metadata sidecar already exists");
        }
        const auto id = assets::generate_system_asset_id();
        if (!id) {
            return assets::AssetResult<void>::failure(id.error().code, id.error().message);
        }
        detail::Metadata metadata{.id = id.value(), .type = type};
        if (type == assets::AssetType::shader) {
            metadata.shader_stage =
                alias.ends_with(".vert.glsl") ? assets::ShaderStage::vertex : assets::ShaderStage::fragment;
        }
        const auto text = detail::write_metadata(metadata);
        auto temporary_path = metadata_path;
        temporary_path += ".tmp." + std::to_string(detail::process_id());
        std::ofstream stream{temporary_path, std::ios::binary | std::ios::out | std::ios::trunc};
        if (!stream || !stream.write(text.data(), static_cast<std::streamsize>(text.size())) || !stream.flush()) {
            std::filesystem::remove(temporary_path, error);
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::io_failure,
                                                      "metadata sidecar could not be written");
        }
        stream.close();
        if (!stream) {
            std::filesystem::remove(temporary_path, error);
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::io_failure,
                                                      "metadata sidecar could not be closed");
        }
        std::filesystem::rename(temporary_path, metadata_path, error);
        if (error) {
            std::error_code ignored;
            std::filesystem::remove(temporary_path, ignored);
            return assets::AssetResult<void>::failure(assets::AssetErrorCode::io_failure,
                                                      "metadata sidecar could not be published atomically");
        }
        return assets::AssetResult<void>::success();
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<void>::failure(assets::AssetErrorCode::allocation_failure,
                                                  "metadata initialization allocation failed");
    }
}

} // namespace arpg::tools
