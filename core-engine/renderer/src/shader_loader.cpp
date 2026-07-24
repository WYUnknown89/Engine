#include "detail/shader_loader.hpp"

#include <fstream>
#include <limits>

namespace arpg::renderer::detail {

auto load_spirv_stream(std::istream& stream, const std::uint64_t declared_bytes) -> SpirvLoadResult {
    if (declared_bytes == 0U) {
        return {.error = SpirvLoadError::empty_file};
    }
    if (declared_bytes > maximum_spirv_bytes) {
        return {.error = SpirvLoadError::oversized};
    }
    if (declared_bytes % sizeof(std::uint32_t) != 0U ||
        declared_bytes > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return {.error = SpirvLoadError::invalid_size};
    }

    SpirvLoadResult result{};
    result.words.resize(static_cast<std::size_t>(declared_bytes / sizeof(std::uint32_t)));
    stream.read(reinterpret_cast<char*>(result.words.data()), static_cast<std::streamsize>(declared_bytes));
    if (stream.gcount() != static_cast<std::streamsize>(declared_bytes) || !stream) {
        return {.error = SpirvLoadError::truncated};
    }
    if (result.words.front() != 0x07230203U) {
        return {.error = SpirvLoadError::invalid_magic};
    }
    return result;
}

auto load_spirv_file(const std::filesystem::path& path) -> SpirvLoadResult {
    std::ifstream stream{path, std::ios::binary | std::ios::ate};
    if (!stream) {
        return {.error = SpirvLoadError::missing_file};
    }
    const auto byte_count = static_cast<std::streamoff>(stream.tellg());
    if (byte_count < 0) {
        return {.error = SpirvLoadError::truncated};
    }
    stream.seekg(0, std::ios::beg);
    return load_spirv_stream(stream, static_cast<std::uint64_t>(byte_count));
}

auto spirv_load_error_message(const SpirvLoadError error) noexcept -> std::string_view {
    switch (error) {
    case SpirvLoadError::none:
        return {};
    case SpirvLoadError::missing_file:
        return "SPIR-V file is missing";
    case SpirvLoadError::empty_file:
        return "SPIR-V file is empty";
    case SpirvLoadError::invalid_size:
        return "SPIR-V file size is not a valid four-byte word sequence";
    case SpirvLoadError::oversized:
        return "SPIR-V file exceeds the M4 size limit";
    case SpirvLoadError::truncated:
        return "SPIR-V file read was truncated";
    case SpirvLoadError::invalid_magic:
        return "SPIR-V file has invalid magic";
    }
    return "Unknown SPIR-V load failure";
}

} // namespace arpg::renderer::detail
