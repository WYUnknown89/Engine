#include "detail/renderer_policy.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <tuple>

namespace arpg::renderer::detail {

namespace {

[[nodiscard]] auto physical_device_rank(const VkPhysicalDeviceType type) noexcept -> std::uint32_t {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return 4U;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return 3U;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return 2U;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return 1U;
    default:
        return 0U;
    }
}

[[nodiscard]] auto device_precedes(const DeviceRank& left, const DeviceRank& right) noexcept -> bool {
    const auto left_primary =
        std::tuple{physical_device_rank(left.type), left.combined_graphics_present_queue, left.device_local_bytes};
    const auto right_primary =
        std::tuple{physical_device_rank(right.type), right.combined_graphics_present_queue, right.device_local_bytes};
    if (left_primary != right_primary) {
        return left_primary > right_primary;
    }
    if (left.vendor_id != right.vendor_id) {
        return left.vendor_id < right.vendor_id;
    }
    if (left.device_id != right.device_id) {
        return left.device_id < right.device_id;
    }
    if (left.uuid != right.uuid) {
        return left.uuid < right.uuid;
    }
    return left.name < right.name;
}

} // namespace

auto device_is_suitable(const DeviceCapabilities& capabilities) noexcept -> bool {
    return capabilities.api_version >= VK_API_VERSION_1_3 && capabilities.dynamic_rendering &&
           capabilities.synchronization2 && capabilities.swapchain_extension &&
           capabilities.graphics_and_present_queues && capabilities.surface_formats && capabilities.present_modes &&
           capabilities.depth_attachment && capabilities.host_visible_memory && capabilities.device_local_memory;
}

auto select_physical_device_index(const std::span<const DeviceRank> devices) noexcept -> std::size_t {
    if (devices.empty()) {
        return devices.size();
    }
    std::size_t selected = 0U;
    for (std::size_t index = 1U; index < devices.size(); ++index) {
        if (device_precedes(devices[index], devices[selected])) {
            selected = index;
        }
    }
    return selected;
}

auto select_queue_families(const std::span<const QueueFamilyInfo> families) noexcept -> QueueSelection {
    for (std::uint32_t index = 0U; index < families.size(); ++index) {
        if ((families[index].flags & VK_QUEUE_GRAPHICS_BIT) != 0U && families[index].presentation_supported) {
            return {.graphics_family = index, .present_family = index, .valid = true};
        }
    }

    auto graphics = std::numeric_limits<std::uint32_t>::max();
    auto present = std::numeric_limits<std::uint32_t>::max();
    for (std::uint32_t index = 0U; index < families.size(); ++index) {
        if (graphics == std::numeric_limits<std::uint32_t>::max() &&
            (families[index].flags & VK_QUEUE_GRAPHICS_BIT) != 0U) {
            graphics = index;
        }
        if (present == std::numeric_limits<std::uint32_t>::max() && families[index].presentation_supported) {
            present = index;
        }
    }
    if (graphics == std::numeric_limits<std::uint32_t>::max() || present == std::numeric_limits<std::uint32_t>::max()) {
        return {};
    }
    return {.graphics_family = graphics, .present_family = present, .valid = true};
}

auto select_surface_format(const std::span<const VkSurfaceFormatKHR> formats) -> VkSurfaceFormatKHR {
    constexpr std::array preferred{
        VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        VkSurfaceFormatKHR{VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        VkSurfaceFormatKHR{VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    };
    for (const auto requested : preferred) {
        const auto found = std::find_if(formats.begin(), formats.end(), [requested](const auto available) {
            return available.format == requested.format && available.colorSpace == requested.colorSpace;
        });
        if (found != formats.end()) {
            return *found;
        }
    }
    if (formats.empty()) {
        return {};
    }
    return *std::min_element(formats.begin(), formats.end(), [](const auto left, const auto right) {
        return std::tie(left.colorSpace, left.format) < std::tie(right.colorSpace, right.format);
    });
}

auto select_present_mode(const std::span<const VkPresentModeKHR> modes) noexcept -> VkPresentModeKHR {
    return std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()
               ? VK_PRESENT_MODE_MAILBOX_KHR
               : VK_PRESENT_MODE_FIFO_KHR;
}

auto select_depth_format(const std::span<const VkFormatFeatureFlags> optimal_tiling_features) noexcept -> VkFormat {
    constexpr std::array formats{VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT};
    const auto count = std::min(formats.size(), optimal_tiling_features.size());
    for (std::size_t index = 0U; index < count; ++index) {
        if ((optimal_tiling_features[index] & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0U) {
            return formats[index];
        }
    }
    return VK_FORMAT_UNDEFINED;
}

auto drawable_extent_is_usable(const std::int32_t width, const std::int32_t height) noexcept -> bool {
    return width > 0 && height > 0;
}

auto select_swapchain_extent(const VkSurfaceCapabilitiesKHR& capabilities, const std::uint32_t width,
                             const std::uint32_t height) noexcept -> VkExtent2D {
    if (capabilities.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
        return capabilities.currentExtent;
    }
    return {
        .width = std::clamp(width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width),
        .height = std::clamp(height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height),
    };
}

auto select_swapchain_image_count(const VkSurfaceCapabilitiesKHR& capabilities) noexcept -> std::uint32_t {
    auto count = capabilities.minImageCount == std::numeric_limits<std::uint32_t>::max()
                     ? capabilities.minImageCount
                     : capabilities.minImageCount + 1U;
    if (capabilities.maxImageCount != 0U) {
        count = std::min(count, capabilities.maxImageCount);
    }
    return count;
}

auto select_composite_alpha(const VkCompositeAlphaFlagsKHR supported) noexcept -> VkCompositeAlphaFlagBitsKHR {
    constexpr std::array choices{VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                                 VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR};
    for (const auto choice : choices) {
        if ((supported & static_cast<VkCompositeAlphaFlagsKHR>(choice)) != 0U) {
            return choice;
        }
    }
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

auto select_memory_type(const std::uint32_t permitted_types, const VkPhysicalDeviceMemoryProperties& properties,
                        const MemoryPreference preference) noexcept -> std::uint32_t {
    constexpr auto invalid = std::numeric_limits<std::uint32_t>::max();
    auto fallback = invalid;
    for (std::uint32_t index = 0U; index < properties.memoryTypeCount; ++index) {
        const auto permitted = (permitted_types & (1U << index)) != 0U;
        const auto flags = properties.memoryTypes[index].propertyFlags;
        if (!permitted || (flags & preference.required) != preference.required) {
            continue;
        }
        if ((flags & preference.preferred) == preference.preferred) {
            return index;
        }
        if (fallback == invalid) {
            fallback = index;
        }
    }
    return fallback;
}

auto aligned_flush_range(const VkDeviceSize offset, const VkDeviceSize size, const VkDeviceSize allocation_size,
                         const VkDeviceSize atom_size) noexcept -> FlushRange {
    if (size == 0U || atom_size == 0U || offset >= allocation_size || size > allocation_size - offset) {
        return {};
    }
    const auto aligned_offset = offset - offset % atom_size;
    const auto end = offset + size;
    const auto remainder = end % atom_size;
    auto aligned_end = end;
    if (remainder != 0U) {
        const auto increase = atom_size - remainder;
        aligned_end = increase > allocation_size - end ? allocation_size : end + increase;
    }
    return {.offset = aligned_offset, .size = aligned_end - aligned_offset, .valid = true};
}

auto camera_matrices_are_finite(const CameraMatrices& camera) noexcept -> bool {
    const auto finite = [](const Matrix4& matrix) {
        return std::all_of(matrix.elements.begin(), matrix.elements.end(),
                           [](const float value) { return std::isfinite(value); });
    };
    return finite(camera.view) && finite(camera.projection);
}

auto compose_camera_view_projection(const CameraMatrices& camera) noexcept -> Matrix4 {
    Matrix4 result{};
    for (std::size_t column = 0U; column < 4U; ++column) {
        for (std::size_t row = 0U; row < 4U; ++row) {
            auto value = 0.0F;
            for (std::size_t element = 0U; element < 4U; ++element) {
                value += camera.projection.elements[element * 4U + row] * camera.view.elements[column * 4U + element];
            }
            result.elements[column * 4U + row] = value;
        }
    }
    return result;
}

auto classify_presentation_result(const VkResult result) noexcept -> PresentationResult {
    switch (result) {
    case VK_SUCCESS:
        return PresentationResult::success;
    case VK_SUBOPTIMAL_KHR:
        return PresentationResult::suboptimal;
    case VK_ERROR_OUT_OF_DATE_KHR:
        return PresentationResult::out_of_date;
    case VK_ERROR_SURFACE_LOST_KHR:
        return PresentationResult::surface_lost;
    case VK_ERROR_DEVICE_LOST:
        return PresentationResult::device_lost;
    default:
        return PresentationResult::failure;
    }
}

auto select_presentation_action(const PresentationResult result,
                                const bool surface_recovery_already_attempted) noexcept -> PresentationAction {
    switch (result) {
    case PresentationResult::success:
        return PresentationAction::proceed;
    case PresentationResult::suboptimal:
        return PresentationAction::proceed_and_recreate;
    case PresentationResult::out_of_date:
        return PresentationAction::recreate;
    case PresentationResult::surface_lost:
        return surface_recovery_already_attempted ? PresentationAction::fatal_surface
                                                  : PresentationAction::recover_surface;
    case PresentationResult::device_lost:
        return PresentationAction::fatal_device;
    case PresentationResult::failure:
        return PresentationAction::fatal_swapchain;
    }
    return PresentationAction::fatal_swapchain;
}

auto image_fence_to_wait(const VkFence current_image_fence, const VkFence submitting_frame_fence) noexcept -> VkFence {
    return current_image_fence != VK_NULL_HANDLE && current_image_fence != submitting_frame_fence ? current_image_fence
                                                                                                  : VK_NULL_HANDLE;
}

} // namespace arpg::renderer::detail
