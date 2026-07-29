#include "arpg/renderer/renderer.hpp"
#include "detail/renderer_policy.hpp"
#include "detail/shader_loader.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <type_traits>

namespace {

TEST_CASE("M4 renderer factory has the namespace-level public signature", "[unit][m4][renderer]") {
    using RendererFactory = arpg::renderer::RendererCreateResult (*)(arpg::renderer::RendererCreateInfo);
    STATIC_REQUIRE((std::is_same_v<decltype(&arpg::renderer::create_renderer), RendererFactory>));
}

TEST_CASE("M4 device suitability requires every Vulkan capability", "[unit][m4][renderer]") {
    arpg::renderer::detail::DeviceCapabilities capabilities{
        .api_version = VK_API_VERSION_1_3,
        .dynamic_rendering = true,
        .synchronization2 = true,
        .swapchain_extension = true,
        .graphics_and_present_queues = true,
        .surface_formats = true,
        .present_modes = true,
        .depth_attachment = true,
        .host_visible_memory = true,
        .device_local_memory = true,
    };
    REQUIRE(arpg::renderer::detail::device_is_suitable(capabilities));

    capabilities.api_version = VK_API_VERSION_1_2;
    REQUIRE_FALSE(arpg::renderer::detail::device_is_suitable(capabilities));
    capabilities.api_version = VK_API_VERSION_1_3;

    const auto require_boolean_capability = [&capabilities](bool arpg::renderer::detail::DeviceCapabilities::*member) {
        capabilities.*member = false;
        REQUIRE_FALSE(arpg::renderer::detail::device_is_suitable(capabilities));
        capabilities.*member = true;
    };
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::dynamic_rendering);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::synchronization2);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::swapchain_extension);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::graphics_and_present_queues);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::surface_formats);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::present_modes);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::depth_attachment);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::host_visible_memory);
    require_boolean_capability(&arpg::renderer::detail::DeviceCapabilities::device_local_memory);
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

TEST_CASE("M4 physical device ranking applies every stable tie-break", "[unit][m4][renderer]") {
    using arpg::renderer::detail::DeviceRank;
    const DeviceRank baseline{
        .type = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU,
        .combined_graphics_present_queue = false,
        .device_local_bytes = 512U,
        .vendor_id = 20U,
        .device_id = 30U,
        .uuid = {2U},
        .name = "z-device",
    };
    const auto challenger_wins = [baseline](const auto mutate) {
        std::array ranks{baseline, baseline};
        mutate(ranks[1]);
        return arpg::renderer::detail::select_physical_device_index(ranks) == 1U;
    };

    REQUIRE(challenger_wins([](auto& rank) { rank.type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU; }));
    REQUIRE(challenger_wins([](auto& rank) { rank.combined_graphics_present_queue = true; }));
    REQUIRE(challenger_wins([](auto& rank) { rank.device_local_bytes = 1024U; }));
    REQUIRE(challenger_wins([](auto& rank) { rank.vendor_id = 10U; }));
    REQUIRE(challenger_wins([](auto& rank) { rank.device_id = 10U; }));
    REQUIRE(challenger_wins([](auto& rank) { rank.uuid = {1U}; }));
    REQUIRE(challenger_wins([](auto& rank) { rank.name = "a-device"; }));

    std::array equal{baseline, baseline};
    REQUIRE(arpg::renderer::detail::select_physical_device_index(equal) == 0U);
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

TEST_CASE("M4 camera validation and column-major composition match the shader boundary", "[unit][m4][renderer]") {
    arpg::renderer::CameraMatrices camera{};
    REQUIRE(arpg::renderer::detail::camera_matrices_are_finite(camera));
    REQUIRE(arpg::renderer::detail::compose_camera_view_projection(camera).elements ==
            arpg::renderer::identity_matrix4().elements);

    camera.view.elements = {
        2.0F, 0.0F, 0.0F, 0.0F, 0.0F, 3.0F, 0.0F, 0.0F, 0.0F, 0.0F, 4.0F, 0.0F, 1.0F, 2.0F, 3.0F, 1.0F,
    };
    camera.projection.elements = {
        5.0F, 0.0F, 0.0F, 0.0F, 0.0F, 6.0F, 0.0F, 0.0F, 0.0F, 0.0F, 7.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F,
    };
    const auto composed = arpg::renderer::detail::compose_camera_view_projection(camera);
    REQUIRE(composed.elements[0U] == 10.0F);
    REQUIRE(composed.elements[5U] == 18.0F);
    REQUIRE(composed.elements[10U] == 28.0F);
    REQUIRE(composed.elements[12U] == 5.0F);
    REQUIRE(composed.elements[13U] == 12.0F);
    REQUIRE(composed.elements[14U] == 21.0F);
    REQUIRE(composed.elements[15U] == 1.0F);

    camera.view.elements[6U] = std::numeric_limits<float>::infinity();
    REQUIRE_FALSE(arpg::renderer::detail::camera_matrices_are_finite(camera));
    camera.view.elements[6U] = 0.0F;
    camera.projection.elements[3U] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE_FALSE(arpg::renderer::detail::camera_matrices_are_finite(camera));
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

TEST_CASE("M4 queue selection rejects missing graphics or presentation support", "[unit][m4][renderer]") {
    using arpg::renderer::detail::QueueFamilyInfo;
    REQUIRE_FALSE(arpg::renderer::detail::select_queue_families({}).valid);
    constexpr std::array no_graphics{
        QueueFamilyInfo{.flags = VK_QUEUE_TRANSFER_BIT, .presentation_supported = true},
    };
    REQUIRE_FALSE(arpg::renderer::detail::select_queue_families(no_graphics).valid);
    constexpr std::array no_presentation{
        QueueFamilyInfo{.flags = VK_QUEUE_GRAPHICS_BIT, .presentation_supported = false},
    };
    REQUIRE_FALSE(arpg::renderer::detail::select_queue_families(no_presentation).valid);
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

TEST_CASE("M4 surface format fallback is numeric and depth preference is complete", "[unit][m4][renderer]") {
    constexpr std::array fallback_formats{
        VkSurfaceFormatKHR{VK_FORMAT_R16G16_SFLOAT, VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT},
        VkSurfaceFormatKHR{VK_FORMAT_R8_SNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        VkSurfaceFormatKHR{VK_FORMAT_R8_UINT, VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT},
    };
    const auto fallback = arpg::renderer::detail::select_surface_format(fallback_formats);
    REQUIRE(fallback.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
    REQUIRE(fallback.format == VK_FORMAT_R8_SNORM);
    REQUIRE(arpg::renderer::detail::select_surface_format({}).format == VK_FORMAT_UNDEFINED);

    constexpr auto supported = VkFormatFeatureFlags{VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT};
    REQUIRE(arpg::renderer::detail::select_depth_format(
                std::array{supported, VkFormatFeatureFlags{0U}, VkFormatFeatureFlags{0U}}) == VK_FORMAT_D32_SFLOAT);
    REQUIRE(arpg::renderer::detail::select_depth_format(std::array{
                VkFormatFeatureFlags{0U}, supported, VkFormatFeatureFlags{0U}}) == VK_FORMAT_D32_SFLOAT_S8_UINT);
    REQUIRE(arpg::renderer::detail::select_depth_format(std::array{VkFormatFeatureFlags{0U}, VkFormatFeatureFlags{0U},
                                                                   supported}) == VK_FORMAT_D24_UNORM_S8_UINT);
    REQUIRE(arpg::renderer::detail::select_depth_format(std::array<VkFormatFeatureFlags, 3U>{}) == VK_FORMAT_UNDEFINED);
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

TEST_CASE("M4 swapchain fixed extent image counts and alpha preference are deterministic", "[unit][m4][renderer]") {
    VkSurfaceCapabilitiesKHR capabilities{};
    capabilities.currentExtent = {800U, 600U};
    capabilities.minImageExtent = {100U, 100U};
    capabilities.maxImageExtent = {2000U, 2000U};
    REQUIRE(arpg::renderer::detail::select_swapchain_extent(capabilities, 1920U, 1080U).width == 800U);
    REQUIRE(arpg::renderer::detail::select_swapchain_extent(capabilities, 1920U, 1080U).height == 600U);

    capabilities.minImageCount = 2U;
    capabilities.maxImageCount = 0U;
    REQUIRE(arpg::renderer::detail::select_swapchain_image_count(capabilities) == 3U);
    capabilities.maxImageCount = 2U;
    REQUIRE(arpg::renderer::detail::select_swapchain_image_count(capabilities) == 2U);

    REQUIRE(arpg::renderer::detail::select_composite_alpha(VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR |
                                                           VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) ==
            VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
    REQUIRE(arpg::renderer::detail::select_composite_alpha(VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR |
                                                           VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) ==
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR);
    REQUIRE(arpg::renderer::detail::select_composite_alpha(VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR |
                                                           VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ==
            VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR);
    REQUIRE(arpg::renderer::detail::select_composite_alpha(VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ==
            VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR);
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
    REQUIRE_FALSE(arpg::renderer::detail::aligned_flush_range(0U, 0U, 256U, 64U).valid);
    REQUIRE_FALSE(arpg::renderer::detail::aligned_flush_range(0U, 1U, 256U, 0U).valid);
    REQUIRE_FALSE(arpg::renderer::detail::aligned_flush_range(256U, 1U, 256U, 64U).valid);
    REQUIRE_FALSE(arpg::renderer::detail::aligned_flush_range(std::numeric_limits<VkDeviceSize>::max() - 1U, 4U,
                                                              std::numeric_limits<VkDeviceSize>::max(), 64U)
                      .valid);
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

TEST_CASE("M4 presentation policy drives recreation recovery and fatal transitions", "[unit][m4][renderer]") {
    using enum arpg::renderer::detail::PresentationAction;
    using arpg::renderer::detail::PresentationResult;
    REQUIRE(arpg::renderer::detail::select_presentation_action(PresentationResult::success, false) == proceed);
    REQUIRE(arpg::renderer::detail::select_presentation_action(PresentationResult::suboptimal, false) ==
            proceed_and_recreate);
    REQUIRE(arpg::renderer::detail::select_presentation_action(PresentationResult::out_of_date, false) == recreate);
    REQUIRE(arpg::renderer::detail::select_presentation_action(PresentationResult::surface_lost, false) ==
            recover_surface);
    REQUIRE(arpg::renderer::detail::select_presentation_action(PresentationResult::surface_lost, true) ==
            fatal_surface);
    REQUIRE(arpg::renderer::detail::select_presentation_action(PresentationResult::device_lost, false) == fatal_device);
    REQUIRE(arpg::renderer::detail::select_presentation_action(PresentationResult::failure, false) == fatal_swapchain);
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

TEST_CASE("M4 per-image in-flight association waits only for a different frame fence", "[unit][m4][renderer]") {
    std::byte first_fence_storage{};
    std::byte second_fence_storage{};
    const auto first_fence = reinterpret_cast<VkFence>(&first_fence_storage);
    const auto second_fence = reinterpret_cast<VkFence>(&second_fence_storage);
    REQUIRE(arpg::renderer::detail::image_fence_to_wait(VK_NULL_HANDLE, first_fence) == VK_NULL_HANDLE);
    REQUIRE(arpg::renderer::detail::image_fence_to_wait(first_fence, first_fence) == VK_NULL_HANDLE);
    REQUIRE(arpg::renderer::detail::image_fence_to_wait(first_fence, second_fence) == first_fence);
}

TEST_CASE("M4 SPIR-V loader rejects malformed input without a Vulkan driver", "[unit][m4][renderer]") {
    const auto directory = std::filesystem::temp_directory_path() / "arpg-m4-shader-loader-tests";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    struct DirectoryCleanup {
        std::filesystem::path path;
        ~DirectoryCleanup() { std::filesystem::remove_all(path); }
    } cleanup{directory};

    const auto missing = arpg::renderer::detail::load_spirv_file(directory / "missing.spv");
    REQUIRE(missing.error == arpg::renderer::detail::SpirvLoadError::missing_file);

    const auto empty_path = directory / "empty.spv";
    {
        std::ofstream empty_file{empty_path, std::ios::binary};
        REQUIRE(empty_file.good());
    }
    REQUIRE(arpg::renderer::detail::load_spirv_file(empty_path).error ==
            arpg::renderer::detail::SpirvLoadError::empty_file);

    std::istringstream non_word_stream{std::string(3U, '\0')};
    REQUIRE(arpg::renderer::detail::load_spirv_stream(non_word_stream, 3U).error ==
            arpg::renderer::detail::SpirvLoadError::invalid_size);

    std::istringstream oversized_stream{};
    REQUIRE(arpg::renderer::detail::load_spirv_stream(oversized_stream, arpg::renderer::detail::maximum_spirv_bytes +
                                                                            sizeof(std::uint32_t))
                .error == arpg::renderer::detail::SpirvLoadError::oversized);

    std::uint32_t bad_magic = 0xDEADBEEFU;
    std::string bad_magic_bytes(sizeof(bad_magic), '\0');
    std::memcpy(bad_magic_bytes.data(), &bad_magic, sizeof(bad_magic));
    std::istringstream bad_magic_stream{bad_magic_bytes};
    REQUIRE(arpg::renderer::detail::load_spirv_stream(bad_magic_stream, sizeof(bad_magic)).error ==
            arpg::renderer::detail::SpirvLoadError::invalid_magic);

    constexpr std::uint32_t valid_magic = 0x07230203U;
    const std::array magic_only{valid_magic};
    REQUIRE(arpg::renderer::detail::validate_spirv_words(magic_only) ==
            arpg::renderer::detail::SpirvLoadError::invalid_header);
    std::string magic_only_bytes(sizeof(valid_magic), '\0');
    std::memcpy(magic_only_bytes.data(), &valid_magic, sizeof(valid_magic));
    std::istringstream magic_only_stream{magic_only_bytes};
    REQUIRE(arpg::renderer::detail::load_spirv_stream(magic_only_stream, sizeof(valid_magic)).error ==
            arpg::renderer::detail::SpirvLoadError::invalid_header);

    constexpr std::array header_only{valid_magic, 0x00010600U, 0U, 1U, 0U};
    REQUIRE(arpg::renderer::detail::validate_spirv_words(header_only) ==
            arpg::renderer::detail::SpirvLoadError::invalid_instruction_stream);
    constexpr std::array zero_word_count{valid_magic, 0x00010600U, 0U, 1U, 0U, 0U};
    REQUIRE(arpg::renderer::detail::validate_spirv_words(zero_word_count) ==
            arpg::renderer::detail::SpirvLoadError::invalid_instruction_stream);
    constexpr std::array truncated_instruction{valid_magic, 0x00010600U, 0U, 1U, 0U, 0x00020000U};
    REQUIRE(arpg::renderer::detail::validate_spirv_words(truncated_instruction) ==
            arpg::renderer::detail::SpirvLoadError::invalid_instruction_stream);
    constexpr std::array structurally_framed{valid_magic, 0x00010600U, 0U, 1U, 0U, 0x00010000U};
    REQUIRE(arpg::renderer::detail::validate_spirv_words(structurally_framed) ==
            arpg::renderer::detail::SpirvLoadError::none);

    std::string truncated_bytes(sizeof(valid_magic), '\0');
    std::memcpy(truncated_bytes.data(), &valid_magic, sizeof(valid_magic));
    std::istringstream truncated_stream{truncated_bytes};
    REQUIRE(arpg::renderer::detail::load_spirv_stream(truncated_stream, sizeof(valid_magic) * 2U).error ==
            arpg::renderer::detail::SpirvLoadError::truncated);
}

} // namespace
