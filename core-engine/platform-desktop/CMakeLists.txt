add_library(arpg_desktop_platform_contract INTERFACE)
add_library(arpg::desktop_platform_contract ALIAS arpg_desktop_platform_contract)

target_sources(
    arpg_desktop_platform_contract
    INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/arpg/platform/vulkan_surface_capability.hpp>"
)
target_include_directories(
    arpg_desktop_platform_contract
    INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
)
target_compile_definitions(arpg_desktop_platform_contract INTERFACE VK_NO_PROTOTYPES)
target_link_libraries(
    arpg_desktop_platform_contract
    INTERFACE
        arpg::project_options
        Vulkan::Headers
)
arpg_register_format_sources(include/arpg/platform/vulkan_surface_capability.hpp)
