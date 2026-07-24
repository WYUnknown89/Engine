#pragma once

#include "arpg/platform/platform.hpp"

#include <memory>
#include <string>

namespace arpg::platform {

class IVulkanSurfaceCapability;

class IDesktopPlatform : public IPlatform {
  public:
    [[nodiscard]] virtual auto vulkan_surface_capability() noexcept -> IVulkanSurfaceCapability& = 0;
};

struct DesktopPlatformCreateResult {
    std::unique_ptr<IDesktopPlatform> platform{};
    std::string error{};

    [[nodiscard]] auto succeeded() const noexcept -> bool { return platform != nullptr; }
};

[[nodiscard]] auto create_desktop_platform() -> DesktopPlatformCreateResult;

} // namespace arpg::platform
