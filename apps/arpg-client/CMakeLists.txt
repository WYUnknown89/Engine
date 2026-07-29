add_executable(arpg_client main.cpp)
if(NOT TARGET arpg_assets)
    message(FATAL_ERROR "The M5 desktop client requires ARPG_BUILD_TOOLS=ON so tracked assets can be cooked")
endif()
target_link_libraries(
    arpg_client
    PRIVATE
        arpg::apps
        arpg::platform_glfw
        arpg::renderer_vulkan
        arpg::project_options
)
add_dependencies(arpg_client arpg_assets)
target_compile_definitions(arpg_client PRIVATE ARPG_M5_CLIENT_ASSET_ROOT="${CMAKE_BINARY_DIR}/assets-compiled")
arpg_enable_project_warnings(arpg_client)
arpg_register_format_sources(main.cpp)
