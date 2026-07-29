#include "arpg/assets/sha256.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace arpg::assets {
namespace {

constexpr std::array<std::uint32_t, 64U> round_constants{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

void transform(std::array<std::uint32_t, 8U>& state, const std::byte* block) noexcept {
    std::array<std::uint32_t, 64U> words{};
    for (std::size_t index = 0U; index < 16U; ++index) {
        const auto offset = index * 4U;
        words[index] = (std::to_integer<std::uint32_t>(block[offset]) << 24U) |
                       (std::to_integer<std::uint32_t>(block[offset + 1U]) << 16U) |
                       (std::to_integer<std::uint32_t>(block[offset + 2U]) << 8U) |
                       std::to_integer<std::uint32_t>(block[offset + 3U]);
    }
    for (std::size_t index = 16U; index < words.size(); ++index) {
        const auto s0 =
            std::rotr(words[index - 15U], 7) ^ std::rotr(words[index - 15U], 18) ^ (words[index - 15U] >> 3U);
        const auto s1 =
            std::rotr(words[index - 2U], 17) ^ std::rotr(words[index - 2U], 19) ^ (words[index - 2U] >> 10U);
        words[index] = words[index - 16U] + s0 + words[index - 7U] + s1;
    }
    auto a = state[0U];
    auto b = state[1U];
    auto c = state[2U];
    auto d = state[3U];
    auto e = state[4U];
    auto f = state[5U];
    auto g = state[6U];
    auto h = state[7U];
    for (std::size_t index = 0U; index < 64U; ++index) {
        const auto sum1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const auto choice = (e & f) ^ (~e & g);
        const auto temporary1 = h + sum1 + choice + round_constants[index] + words[index];
        const auto sum0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const auto majority = (a & b) ^ (a & c) ^ (b & c);
        const auto temporary2 = sum0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + temporary1;
        d = c;
        c = b;
        b = a;
        a = temporary1 + temporary2;
    }
    state[0U] += a;
    state[1U] += b;
    state[2U] += c;
    state[3U] += d;
    state[4U] += e;
    state[5U] += f;
    state[6U] += g;
    state[7U] += h;
}

} // namespace

auto sha256(const std::span<const std::byte> bytes) noexcept -> Sha256Digest {
    std::array<std::uint32_t, 8U> state{
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU, 0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };
    std::size_t offset = 0U;
    while (bytes.size() - offset >= 64U) {
        transform(state, bytes.data() + offset);
        offset += 64U;
    }
    std::array<std::byte, 128U> tail{};
    const auto remaining = bytes.size() - offset;
    if (remaining > 0U) {
        std::memcpy(tail.data(), bytes.data() + offset, remaining);
    }
    tail[remaining] = std::byte{0x80U};
    const auto padded_size = remaining < 56U ? 64U : 128U;
    const auto bit_length = static_cast<std::uint64_t>(bytes.size()) * 8ULL;
    for (std::size_t index = 0U; index < 8U; ++index) {
        tail[padded_size - 1U - index] = static_cast<std::byte>(bit_length >> (index * 8U));
    }
    transform(state, tail.data());
    if (padded_size == 128U) {
        transform(state, tail.data() + 64U);
    }
    Sha256Digest digest{};
    for (std::size_t index = 0U; index < state.size(); ++index) {
        digest.bytes[index * 4U] = static_cast<std::uint8_t>(state[index] >> 24U);
        digest.bytes[index * 4U + 1U] = static_cast<std::uint8_t>(state[index] >> 16U);
        digest.bytes[index * 4U + 2U] = static_cast<std::uint8_t>(state[index] >> 8U);
        digest.bytes[index * 4U + 3U] = static_cast<std::uint8_t>(state[index]);
    }
    return digest;
}

auto format_sha256(const Sha256Digest& digest) -> std::string {
    constexpr std::string_view digits{"0123456789abcdef"};
    std::string text(64U, '0');
    for (std::size_t index = 0U; index < digest.bytes.size(); ++index) {
        text[index * 2U] = digits[digest.bytes[index] >> 4U];
        text[index * 2U + 1U] = digits[digest.bytes[index] & 0x0FU];
    }
    return text;
}

} // namespace arpg::assets
