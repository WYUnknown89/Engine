#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <span>
#include <string_view>
#include <vector>

namespace arpg::renderer::detail {

inline constexpr std::uint64_t maximum_spirv_bytes = std::uint64_t{1024U} * 1024U;

enum class SpirvLoadError : std::uint8_t {
    none,
    missing_file,
    empty_file,
    invalid_size,
    oversized,
    truncated,
    invalid_magic,
    invalid_header,
    invalid_instruction_stream,
};

struct SpirvLoadResult {
    std::vector<std::uint32_t> words{};
    SpirvLoadError error{SpirvLoadError::none};

    [[nodiscard]] auto succeeded() const noexcept -> bool { return error == SpirvLoadError::none; }
};

[[nodiscard]] auto validate_spirv_words(std::span<const std::uint32_t> words,
                                        std::uint64_t maximum_bytes = maximum_spirv_bytes) noexcept -> SpirvLoadError;
[[nodiscard]] auto load_spirv_stream(std::istream& stream, std::uint64_t declared_bytes) -> SpirvLoadResult;
[[nodiscard]] auto load_spirv_file(const std::filesystem::path& path) -> SpirvLoadResult;
[[nodiscard]] auto spirv_load_error_message(SpirvLoadError error) noexcept -> std::string_view;

} // namespace arpg::renderer::detail
