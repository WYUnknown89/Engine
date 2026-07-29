#include "detail/shader_loader.hpp"

#include <fstream>
#include <limits>

namespace arpg::renderer::detail {

auto validate_spirv_words(const std::span<const std::uint32_t> words,
                          const std::uint64_t maximum_bytes) noexcept -> SpirvLoadError {
    constexpr std::uint32_t spirv_magic = 0x07230203U;
    constexpr std::size_t header_word_count = 5U;
    constexpr std::uint32_t minimum_version = 0x00010000U;
    constexpr std::uint32_t maximum_version = 0x00010600U;

    if (words.empty()) {
        return SpirvLoadError::empty_file;
    }
    if (words.size() > maximum_bytes / sizeof(std::uint32_t)) {
        return SpirvLoadError::oversized;
    }
    if (words.front() != spirv_magic) {
        return SpirvLoadError::invalid_magic;
    }
    if (words.size() < header_word_count || words[1U] < minimum_version || words[1U] > maximum_version ||
        (words[1U] & 0xFF0000FFU) != 0U || words[3U] == 0U || words[4U] != 0U) {
        return SpirvLoadError::invalid_header;
    }
    if (words.size() == header_word_count) {
        return SpirvLoadError::invalid_instruction_stream;
    }

    std::size_t offset = header_word_count;
    while (offset < words.size()) {
        const auto word_count = static_cast<std::size_t>(words[offset] >> 16U);
        if (word_count == 0U || word_count > words.size() - offset) {
            return SpirvLoadError::invalid_instruction_stream;
        }
        offset += word_count;
    }
    return SpirvLoadError::none;
}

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
    const auto validation_error = validate_spirv_words(result.words);
    if (validation_error != SpirvLoadError::none) {
        return {.error = validation_error};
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
    case SpirvLoadError::invalid_header:
        return "SPIR-V module header is invalid or truncated";
    case SpirvLoadError::invalid_instruction_stream:
        return "SPIR-V instruction stream is empty or malformed";
    }
    return "Unknown SPIR-V load failure";
}

} // namespace arpg::renderer::detail
