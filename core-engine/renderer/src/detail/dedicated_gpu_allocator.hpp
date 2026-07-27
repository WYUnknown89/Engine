#pragma once

#include "detail/renderer_policy.hpp"

#include <cstdint>
#include <volk.h>

namespace arpg::renderer::detail {

struct GpuAllocation {
    VkDeviceMemory memory{VK_NULL_HANDLE};
    VkDeviceSize size{0U};
    VkMemoryPropertyFlags properties{0U};
    void* mapped{nullptr};
};

class DedicatedGpuAllocator final {
  public:
    void initialize(VkDevice device, VolkDeviceTable& device_table,
                    const VkPhysicalDeviceMemoryProperties& memory_properties,
                    VkDeviceSize non_coherent_atom_size) noexcept;

    [[nodiscard]] auto allocate(const VkMemoryRequirements& requirements, MemoryPreference preference, bool mapped,
                                GpuAllocation& output) noexcept -> bool;
    void release(GpuAllocation& allocation) noexcept;
    [[nodiscard]] auto flush(const GpuAllocation& allocation, VkDeviceSize offset,
                             VkDeviceSize size) const noexcept -> bool;
    [[nodiscard]] auto allocation_count() const noexcept -> std::uint64_t;

  private:
    VkDevice device_{VK_NULL_HANDLE};
    VolkDeviceTable* device_table_{nullptr};
    VkPhysicalDeviceMemoryProperties memory_properties_{};
    VkDeviceSize non_coherent_atom_size_{1U};
    std::uint64_t allocation_count_{0U};
};

} // namespace arpg::renderer::detail
