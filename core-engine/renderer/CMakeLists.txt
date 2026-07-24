include(CompileShaders)

set(ARPG_RENDERER_SOURCES
    src/dedicated_gpu_allocator.cpp
    src/renderer.cpp
    src/renderer_policy.cpp
    src/shader_loader.cpp
)
set(ARPG_RENDERER_HEADERS
    include/arpg/renderer/renderer.hpp
    src/detail/dedicated_gpu_allocator.hpp
    src/detail/renderer_policy.hpp
    src/detail/renderer_test_hooks.hpp
    src/detail/shader_loader.hpp
)

add_library(arpg_renderer_vulkan STATIC ${ARPG_RENDERER_SOURCES} ${ARPG_RENDERER_HEADERS})
add_library(arpg::renderer_vulkan ALIAS arpg_renderer_vulkan)

target_include_directories(
    arpg_renderer_vulkan
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(arpg_renderer_vulkan PRIVATE VK_NO_PROTOTYPES)
if(BUILD_TESTING AND ARPG_BUILD_TESTS)
    target_compile_definitions(arpg_renderer_vulkan PRIVATE ARPG_ENABLE_RENDERER_TEST_HOOKS=1)
endif()
target_link_libraries(
    arpg_renderer_vulkan
    PUBLIC
        arpg::core_engine
    PRIVATE
        arpg::desktop_platform_contract
        arpg::project_options
        glm::glm
        volk::volk
        Vulkan::Headers
)
arpg_enable_project_warnings(arpg_renderer_vulkan)
arpg_register_format_sources(${ARPG_RENDERER_SOURCES} ${ARPG_RENDERER_HEADERS})

arpg_add_m4_shaders()
