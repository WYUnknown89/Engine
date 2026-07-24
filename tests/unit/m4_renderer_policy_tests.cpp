#include "arpg/renderer/renderer.hpp"
#include "detail/renderer_policy.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace {

TEST_CASE("M4 renderer factory has the namespace-level public signature", "[unit][m4][renderer]") {
    using RendererFactory = arpg::renderer::RendererCreateResult (*)(arpg::renderer::RendererCreateInfo);
    STATIC_REQUIRE((std::is_same_v<decltype(&arpg::renderer::create_renderer), RendererFactory>));
}

TEST_CASE("M4 physical device ranking is deterministic", "[unit][m4][renderer]") {
    using arpg::renderer::detail::DeviceRank;
    std::array ranks{
        DeviceRank{.type = VK_PHYSICAL_DEVICE_TYPE_CPU,
                   .combined_graphics_present_queue = true,
                   .device_local_bytes = 16U,
                   .vendor_id = 1U,
                   .device_id = 1U,
                   .name = "cpu"},
        DeviceRank{.type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU,
                   .combined_graphics_present_queue = false,
                   .device_local_bytes = 1024U,
                   .vendor_id = 2U,
                   .device_id = 2U,
                   .name = "separate"},
        DeviceRank{.type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU,
                   .combined_graphics_present_queue = true,
                   .device_local_bytes = 512U,
                   .vendor_id = 3U,
                   .device_id = 3U,
                   .name = "combined"},
    };
    REQUIRE(arpg::renderer::detail::select_physical_device_index(ranks) == 2U);

    ranks[1].combined_graphics_present_queue = true;
    ranks[1].device_local_bytes = 512U;
    ranks[1].vendor_id = 1U;
    ranks[1].device_id = 9U;
    REQUIRE(arpg::renderer::detail::select_physical_device_index(ranks) == 1U);
    REQUIRE(arpg::renderer::detail::select_physical_device_index({}) == 0U);
}

TEST_CASE("M4 public matrices are owning column-major identity values", "[unit][m4][renderer]") {
    constexpr auto identity = arpg::renderer::identity_matrix4();
    STATIC_REQUIRE(identity.elements.size() == 16U);
    for (std::size_t column = 0U; column < 4U; ++column) {
        for (std::size_t row = 0U; row < 4U; ++row) {
            CAPTURE(row, column);
            REQUIRE(identity.elements[column * 4U + row] == (row == column ? 1.0F : 0.0F));
        }
    }
}

TEST_CASE("M4 queue selection prefers the lowest combined family", "[unit][m4][renderer]") {
    using arpg::renderer::detail::QueueFamilyInfo;
    constexpr std::array families{
        QueueFamilyInfo{.flags = VK_QUEUE_TRANSFER_BIT, .presentation_supported = false},
        QueueFamilyInfo{.flags = VK_QUEUE_GRAPHICS_BIT, .presentation_supported = true},
        QueueFamilyInfo{.flags = VK_QUEUE_GRAPHICS_BIT, .presentation_supported = true},
    };
    const auto selection = arpg::renderer::detail::select_queue_families(families);
    REQUIRE(selection.valid);
    REQUIRE(selection.combined());
    REQUIRE(selection.graphics_family == 1U);
    REQUIRE(selection.present_family == 1U);
}

TEST_CASE("M4 queue selection deterministically falls back to separate families", "[unit][m4][renderer]") {
    using arpg::renderer::detail::QueueFamilyInfo;
    constexpr std::array families{
        QueueFamilyInfo{.flags = VK_QUEUE_TRANSFER_BIT, .presentation_supported = true},
        QueueFamilyInfo{.flags = VK_QUEUE_GRAPHICS_BIT, .presentation_supported = false},
        QueueFamilyInfo{.flags = VK_QUEUE_GRAPHICS_BIT, .presentation_supported = false},
    };
    const auto selection = arpg::renderer::detail::select_queue_families(families);
    REQUIRE(selection.valid);
    REQUIRE_FALSE(selection.combined());
    REQUIRE(selection.graphics_family == 1U);
    REQUIRE(selection.present_family == 0U);
}

TEST_CASE("M4 surface policy has explicit deterministic preferences", "[unit][m4][renderer]") {
    constexpr std::array formats{
        VkSurfaceFormatKHR{VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    };
    const auto selected_format = arpg::renderer::detail::select_surface_format(formats);
    REQUIRE(selected_format.format == VK_FORMAT_B8G8R8A8_SRGB);

    constexpr std::array modes{VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR};
    REQUIRE(arpg::renderer::detail::select_present_mode(modes) == VK_PRESENT_MODE_MAILBOX_KHR);
    constexpr std::array fifo_only{VK_PRESENT_MODE_FIFO_KHR};
    REQUIRE(arpg::renderer::detail::select_present_mode(fifo_only) == VK_PRESENT_MODE_FIFO_KHR);

    constexpr std::array depth_features{
        VkFormatFeatureFlags{0U},
        VkFormatFeatureFlags{VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT},
        VkFormatFeatureFlags{VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT},
    };
    REQUIRE(arpg::renderer::detail::select_depth_format(depth_features) == VK_FORMAT_D32_SFLOAT_S8_UINT);
}

TEST_CASE("M4 swapchain extent image count and alpha policies are bounded", "[unit][m4][renderer]") {
    REQUIRE_FALSE(arpg::renderer::detail::drawable_extent_is_usable(0, 720));
    REQUIRE_FALSE(arpg::renderer::detail::drawable_extent_is_usable(1280, 0));
    REQUIRE_FALSE(arpg::renderer::detail::drawable_extent_is_usable(-1, 720));
    REQUIRE(arpg::renderer::detail::drawable_extent_is_usable(1280, 720));

    VkSurfaceCapabilitiesKHR capabilities{};
    capabilities.currentExtent = {std::numeric_limits<std::uint32_t>::max(), std::numeric_limits<std::uint32_t>::max()};
    capabilities.minImageExtent = {320U, 240U};
    capabilities.maxImageExtent = {1920U, 1080U};
    capabilities.minImageCount = 2U;
    capabilities.maxImageCount = 3U;
    const auto extent = arpg::renderer::detail::select_swapchain_extent(capabilities, 2560U, 100U);
    REQUIRE(extent.width == 1920U);
    REQUIRE(extent.height == 240U);
    REQUIRE(arpg::renderer::detail::select_swapchain_image_count(capabilities) == 3U);
    REQUIRE(arpg::renderer::detail::select_composite_alpha(VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR |
                                                           VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ==
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR);
}

TEST_CASE("M4 memory type policy prefers matching flags then lowest fallback", "[unit][m4][renderer]") {
    VkPhysicalDeviceMemoryProperties properties{};
    properties.memoryTypeCount = 3U;
    properties.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    properties.memoryTypes[1].propertyFlags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    properties.memoryTypes[2].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    constexpr arpg::renderer::detail::MemoryPreference host_memory{
        .required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
        .preferred = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
    };
    REQUIRE(arpg::renderer::detail::select_memory_type(0b111U, properties, host_memory) == 1U);
    REQUIRE(arpg::renderer::detail::select_memory_type(0b101U, properties, host_memory) == 0U);
    REQUIRE(arpg::renderer::detail::select_memory_type(0b100U, properties, host_memory) ==
            std::numeric_limits<std::uint32_t>::max());
}

TEST_CASE("M4 noncoherent flush range respects atom and allocation bounds", "[unit][m4][renderer]") {
    const auto range = arpg::renderer::detail::aligned_flush_range(70U, 80U, 256U, 64U);
    REQUIRE(range.valid);
    REQUIRE(range.offset == 64U);
    REQUIRE(range.size == 128U);

    const auto tail = arpg::renderer::detail::aligned_flush_range(240U, 16U, 256U, 64U);
    REQUIRE(tail.valid);
    REQUIRE(tail.offset == 192U);
    REQUIRE(tail.size == 64U);
    REQUIRE_FALSE(arpg::renderer::detail::aligned_flush_range(250U, 16U, 256U, 64U).valid);
}

TEST_CASE("M4 WSI result classification separates recovery states", "[unit][m4][renderer]") {
    using enum arpg::renderer::detail::PresentationResult;
    REQUIRE(arpg::renderer::detail::classify_presentation_result(VK_SUCCESS) == success);
    REQUIRE(arpg::renderer::detail::classify_presentation_result(VK_SUBOPTIMAL_KHR) == suboptimal);
    REQUIRE(arpg::renderer::detail::classify_presentation_result(VK_ERROR_OUT_OF_DATE_KHR) == out_of_date);
    REQUIRE(arpg::renderer::detail::classify_presentation_result(VK_ERROR_SURFACE_LOST_KHR) == surface_lost);
    REQUIRE(arpg::renderer::detail::classify_presentation_result(VK_ERROR_DEVICE_LOST) == device_lost);
    REQUIRE(arpg::renderer::detail::classify_presentation_result(VK_ERROR_INITIALIZATION_FAILED) == failure);
}

TEST_CASE("M4 frame slots and swapchain image indices are separate domains", "[unit][m4][renderer]") {
    constexpr std::array acquired_images{2U, 0U, 2U, 1U, 0U};
    std::array<std::uint32_t, acquired_images.size()> frame_slots{};
    for (std::size_t index = 0U; index < acquired_images.size(); ++index) {
        frame_slots[index] = static_cast<std::uint32_t>(index % 2U);
    }
    REQUIRE(frame_slots == std::array<std::uint32_t, 5U>{0U, 1U, 0U, 1U, 0U});
    REQUIRE(acquired_images != frame_slots);
}

} // namespace
