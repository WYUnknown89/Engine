include_guard(GLOBAL)

function(arpg_assert_target_does_not_link TARGET_NAME)
    get_target_property(ARPG_LINKS ${TARGET_NAME} LINK_LIBRARIES)
    if(NOT ARPG_LINKS)
        return()
    endif()

    foreach(ARPG_FORBIDDEN IN LISTS ARGN)
        if(ARPG_FORBIDDEN IN_LIST ARPG_LINKS)
            message(FATAL_ERROR "Target ${TARGET_NAME} must not link forbidden target ${ARPG_FORBIDDEN}")
        endif()
    endforeach()
endfunction()

function(arpg_validate_target_graph)
    arpg_assert_target_does_not_link(
        arpg_core_engine
        arpg_gameplay
        arpg_tools
        arpg_apps
        arpg_platform_glfw
        arpg_renderer_vulkan
        arpg_desktop_platform_contract
        cgltf::cgltf
        lodepng::lodepng
    )
    arpg_assert_target_does_not_link(
        arpg_gameplay
        arpg_tools
        arpg_apps
        arpg_platform_glfw
        arpg_renderer_vulkan
        arpg_desktop_platform_contract
        glfw
        volk
        cgltf::cgltf
        lodepng::lodepng
    )

    if(TARGET arpg_tools)
        arpg_assert_target_does_not_link(arpg_tools arpg_gameplay arpg_apps)
    endif()
    if(TARGET arpg_platform_glfw)
        arpg_assert_target_does_not_link(arpg_platform_glfw arpg_renderer_vulkan arpg_gameplay arpg_apps)
    endif()
    if(TARGET arpg_renderer_vulkan)
        arpg_assert_target_does_not_link(
            arpg_renderer_vulkan
            arpg_platform_glfw
            arpg_gameplay
            arpg_apps
            cgltf::cgltf
            lodepng::lodepng
        )
    endif()
endfunction()
