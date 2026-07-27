#pragma once

#include <span>
#include <vulkan/vulkan.h>

namespace arpg::platform {

class IVulkanSurfaceCapability {
  public:
    virtual ~IVulkanSurfaceCapability() = default;

    [[nodiscard]] virtual auto required_instance_extensions() const noexcept -> std::span<const char* const> = 0;
    [[nodiscard]] virtual auto create_surface(VkInstance instance, VkSurfaceKHR* surface) noexcept -> VkResult = 0;
};

} // namespace arpg::platform
