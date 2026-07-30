#include "arpg/assets/asset_id.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <bcrypt.h>
// clang-format on
#else
#include <sys/random.h>
#endif

namespace arpg::assets {
namespace {

[[nodiscard]] constexpr auto hex_value(const char character) noexcept -> int {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    return -1;
}

class SystemRandomBytes final : public IRandomBytes {
  public:
    [[nodiscard]] auto fill(std::span<std::uint8_t> bytes) noexcept -> bool override {
#if defined(_WIN32)
        if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<unsigned long>::max())) {
            return false;
        }
        return BCryptGenRandom(nullptr, bytes.data(), static_cast<unsigned long>(bytes.size()),
                               BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
        std::size_t offset = 0U;
        while (offset < bytes.size()) {
            const auto read_count = getrandom(bytes.data() + offset, bytes.size() - offset, 0);
            if (read_count < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return false;
            }
            if (read_count == 0) {
                return false;
            }
            offset += static_cast<std::size_t>(read_count);
        }
        return true;
#endif
    }
};

} // namespace

auto AssetIdHash::operator()(const AssetId& id) const noexcept -> std::size_t {
    std::size_t value = static_cast<std::size_t>(1469598103934665603ULL);
    for (const auto byte : id.bytes) {
        value ^= byte;
        value *= static_cast<std::size_t>(1099511628211ULL);
    }
    return value;
}

auto parse_asset_id(const std::string_view text) -> AssetResult<AssetId> {
    if (text.size() != 36U || text[8U] != '-' || text[13U] != '-' || text[18U] != '-' || text[23U] != '-') {
        return AssetResult<AssetId>::failure(AssetErrorCode::invalid_argument,
                                             "AssetId must use canonical 8-4-4-4-12 UUID text");
    }
    AssetId id{};
    std::size_t output = 0U;
    for (std::size_t input = 0U; input < text.size();) {
        if (text[input] == '-') {
            ++input;
            continue;
        }
        const auto high = hex_value(text[input]);
        const auto low = hex_value(text[input + 1U]);
        if (high < 0 || low < 0) {
            return AssetResult<AssetId>::failure(AssetErrorCode::invalid_argument,
                                                 "AssetId must contain lowercase hexadecimal digits");
        }
        id.bytes[output++] = static_cast<std::uint8_t>((high << 4) | low);
        input += 2U;
    }
    if (!id.valid()) {
        return AssetResult<AssetId>::failure(AssetErrorCode::invalid_argument, "the all-zero AssetId is invalid");
    }
    if ((id.bytes[6U] & 0xF0U) != 0x40U || (id.bytes[8U] & 0xC0U) != 0x80U) {
        return AssetResult<AssetId>::failure(AssetErrorCode::invalid_argument,
                                             "AssetId must be an RFC 4122 UUID version 4");
    }
    return AssetResult<AssetId>::success(id);
}

auto format_asset_id_compact(const AssetId& id) -> std::string {
    constexpr std::string_view digits{"0123456789abcdef"};
    std::string text(32U, '0');
    for (std::size_t index = 0U; index < id.bytes.size(); ++index) {
        text[index * 2U] = digits[id.bytes[index] >> 4U];
        text[index * 2U + 1U] = digits[id.bytes[index] & 0x0FU];
    }
    return text;
}

auto format_asset_id(const AssetId& id) -> std::string {
    const auto compact = format_asset_id_compact(id);
    std::string text;
    text.reserve(36U);
    text.append(compact, 0U, 8U);
    text.push_back('-');
    text.append(compact, 8U, 4U);
    text.push_back('-');
    text.append(compact, 12U, 4U);
    text.push_back('-');
    text.append(compact, 16U, 4U);
    text.push_back('-');
    text.append(compact, 20U, 12U);
    return text;
}

auto generate_asset_id(IRandomBytes& random) -> AssetResult<AssetId> {
    AssetId id{};
    if (!random.fill(id.bytes)) {
        return AssetResult<AssetId>::failure(AssetErrorCode::entropy_failure,
                                             "cryptographic random-byte source failed");
    }
    id.bytes[6U] = static_cast<std::uint8_t>((id.bytes[6U] & 0x0FU) | 0x40U);
    id.bytes[8U] = static_cast<std::uint8_t>((id.bytes[8U] & 0x3FU) | 0x80U);
    if (!id.valid()) {
        return AssetResult<AssetId>::failure(AssetErrorCode::entropy_failure,
                                             "random-byte source produced an invalid AssetId");
    }
    return AssetResult<AssetId>::success(id);
}

auto generate_system_asset_id() -> AssetResult<AssetId> {
    SystemRandomBytes random;
    return generate_asset_id(random);
}

} // namespace arpg::assets
