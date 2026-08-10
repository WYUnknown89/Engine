#pragma once

#include <atomic>
#include <cstdint>
#include <exception>
#include <limits>

namespace arpg::core::detail {

using LifetimeToken = std::uint64_t;

[[nodiscard]] inline auto acquire_lifetime_token() noexcept -> LifetimeToken {
    static std::atomic<LifetimeToken> next_token{1U};
    auto candidate = next_token.load(std::memory_order_relaxed);
    for (;;) {
        if (candidate == std::numeric_limits<LifetimeToken>::max()) {
            std::terminate();
        }
        const auto successor = candidate + 1U;
        if (next_token.compare_exchange_weak(candidate, successor, std::memory_order_relaxed,
                                             std::memory_order_relaxed)) {
            return candidate;
        }
    }
}

} // namespace arpg::core::detail
