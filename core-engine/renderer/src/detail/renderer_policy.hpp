#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vulkan/vulkan.h>

namespace arpg::renderer::detail {

struct DeviceRank {
    VkPhysicalDeviceType type{VK_PHYSICAL_DEVICE_TYPE_OTHER};
    bool combined_graphics_present_queue{false};
    std::uint64_t device_local_bytes{0U};
    std::uint32_t vendor_id{0U};
    std::uint32_t device_id{0U};
    std::array<std::uint8_t, VK_UUID_SIZE> uuid{};
    std::string_view name{};
};

[[nodiscard]] auto select_physical_device_index(std::span<const DeviceRank> devices) noexcept -> std::size_t;

struct QueueFamilyInfo {
    VkQueueFlags flags{0U};
    bool presentation_supported{false};
};

struct QueueSelection {
    std::uint32_t graphics_family{0U};
    std::uint32_t present_family{0U};
    bool valid{false};

    [[nodiscard]] auto combined() const noexcept -> bool { return valid && graphics_family == present_family; }
};

[[nodiscard]] auto select_queue_families(std::span<const QueueFamilyInfo> families) noexcept -> QueueSelection;
[[nodiscard]] auto select_surface_format(std::span<const VkSurfaceFormatKHR> formats) -> VkSurfaceFormatKHR;
[[nodiscard]] auto select_present_mode(std::span<const VkPresentModeKHR> modes) noexcept -> VkPresentModeKHR;
[[nodiscard]] auto
select_depth_format(std::span<const VkFormatFeatureFlags> optimal_tiling_features) noexcept -> VkFormat;
[[nodiscard]] auto drawable_extent_is_usable(std::int32_t width, std::int32_t height) noexcept -> bool;
[[nodiscard]] auto select_swapchain_extent(const VkSurfaceCapabilitiesKHR& capabilities, std::uint32_t width,
                                           std::uint32_t height) noexcept -> VkExtent2D;
[[nodiscard]] auto select_swapchain_image_count(const VkSurfaceCapabilitiesKHR& capabilities) noexcept -> std::uint32_t;
[[nodiscard]] auto select_composite_alpha(VkCompositeAlphaFlagsKHR supported) noexcept -> VkCompositeAlphaFlagBitsKHR;

struct MemoryPreference {
    VkMemoryPropertyFlags required{0U};
    VkMemoryPropertyFlags preferred{0U};
};

[[nodiscard]] auto select_memory_type(std::uint32_t permitted_types, const VkPhysicalDeviceMemoryProperties& properties,
                                      MemoryPreference preference) noexcept -> std::uint32_t;

struct FlushRange {
    VkDeviceSize offset{0U};
    VkDeviceSize size{0U};
    bool valid{false};
};

[[nodiscard]] auto aligned_flush_range(VkDeviceSize offset, VkDeviceSize size, VkDeviceSize allocation_size,
                                       VkDeviceSize atom_size) noexcept -> FlushRange;

enum class PresentationResult : std::uint8_t {
    success,
    suboptimal,
    out_of_date,
    surface_lost,
    device_lost,
    failure,
};

[[nodiscard]] auto classify_presentation_result(VkResult result) noexcept -> PresentationResult;

} // namespace arpg::renderer::detail
