#pragma once

#include <cstdint>

#if !defined(ARPG_ENABLE_RENDERER_TEST_HOOKS)
#error "Renderer test hooks are available only in test-enabled builds."
#endif

namespace arpg::renderer::detail::testing {

enum class RecreationAllocationPoint : std::uint8_t {
    none,
    swapchain_image_handles,
    swapchain_image_storage,
};

struct SwapchainLifetimeObservations {
    std::uint64_t swapchains_created{0U};
    std::uint64_t swapchains_destroyed{0U};
    std::uint64_t image_resource_sets_created{0U};
    std::uint64_t image_resource_sets_destroyed{0U};
};

void reset_swapchain_lifetime_observations() noexcept;
[[nodiscard]] auto swapchain_lifetime_observations() noexcept -> SwapchainLifetimeObservations;
void force_next_swapchain_recreation() noexcept;
void fail_next_recreation_allocation_at(RecreationAllocationPoint point) noexcept;

} // namespace arpg::renderer::detail::testing
