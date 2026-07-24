#include "detail/dedicated_gpu_allocator.hpp"

#include <limits>

namespace arpg::renderer::detail {
namespace {

template <typename Structure> [[nodiscard]] auto vk_structure(const VkStructureType type) noexcept -> Structure {
    Structure result{};
    result.sType = type;
    return result;
}

} // namespace

void DedicatedGpuAllocator::initialize(VkDevice device, VolkDeviceTable& device_table,
                                       const VkPhysicalDeviceMemoryProperties& memory_properties,
                                       const VkDeviceSize non_coherent_atom_size) noexcept {
    device_ = device;
    device_table_ = &device_table;
    memory_properties_ = memory_properties;
    non_coherent_atom_size_ = non_coherent_atom_size;
}

auto DedicatedGpuAllocator::allocate(const VkMemoryRequirements& requirements, const MemoryPreference preference,
                                     const bool mapped, GpuAllocation& output) noexcept -> bool {
    if (device_ == VK_NULL_HANDLE || device_table_ == nullptr || requirements.size == 0U ||
        requirements.alignment == 0U || (requirements.alignment & (requirements.alignment - 1U)) != 0U) {
        return false;
    }
    const auto memory_type = select_memory_type(requirements.memoryTypeBits, memory_properties_, preference);
    if (memory_type == std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    auto allocation_info = vk_structure<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    allocation_info.allocationSize = requirements.size;
    allocation_info.memoryTypeIndex = memory_type;
    if (device_table_->vkAllocateMemory(device_, &allocation_info, nullptr, &output.memory) != VK_SUCCESS) {
        return false;
    }
    output.size = requirements.size;
    output.properties = memory_properties_.memoryTypes[memory_type].propertyFlags;
    if (mapped &&
        device_table_->vkMapMemory(device_, output.memory, 0U, requirements.size, 0U, &output.mapped) != VK_SUCCESS) {
        device_table_->vkFreeMemory(device_, output.memory, nullptr);
        output = {};
        return false;
    }
    if (allocation_count_ != std::numeric_limits<std::uint64_t>::max()) {
        ++allocation_count_;
    }
    return true;
}

void DedicatedGpuAllocator::release(GpuAllocation& allocation) noexcept {
    if (device_ == VK_NULL_HANDLE || device_table_ == nullptr) {
        allocation = {};
        return;
    }
    if (allocation.mapped != nullptr && allocation.memory != VK_NULL_HANDLE) {
        device_table_->vkUnmapMemory(device_, allocation.memory);
    }
    if (allocation.memory != VK_NULL_HANDLE) {
        device_table_->vkFreeMemory(device_, allocation.memory, nullptr);
    }
    allocation = {};
}

auto DedicatedGpuAllocator::flush(const GpuAllocation& allocation, const VkDeviceSize offset,
                                  const VkDeviceSize size) const noexcept -> bool {
    if ((allocation.properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0U) {
        return true;
    }
    const auto range = aligned_flush_range(offset, size, allocation.size, non_coherent_atom_size_);
    if (!range.valid || device_table_ == nullptr) {
        return false;
    }
    auto mapped_range = vk_structure<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
    mapped_range.memory = allocation.memory;
    mapped_range.offset = range.offset;
    mapped_range.size = range.size;
    return device_table_->vkFlushMappedMemoryRanges(device_, 1U, &mapped_range) == VK_SUCCESS;
}

auto DedicatedGpuAllocator::allocation_count() const noexcept -> std::uint64_t { return allocation_count_; }

} // namespace arpg::renderer::detail
