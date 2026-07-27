add_executable(arpg_client main.cpp)
target_link_libraries(
    arpg_client
    PRIVATE
        arpg::apps
        arpg::platform_glfw
        arpg::renderer_vulkan
        arpg::project_options
)
arpg_attach_m4_shaders(arpg_client)
arpg_enable_project_warnings(arpg_client)
arpg_register_format_sources(main.cpp)
