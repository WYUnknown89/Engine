include_guard(GLOBAL)

function(arpg_add_m4_shaders)
    if(NOT ARPG_GLSLC_EXECUTABLE OR NOT ARPG_SPIRV_VAL_EXECUTABLE)
        message(FATAL_ERROR "M4 shader compilation requires glslc and spirv-val")
    endif()

    set(ARPG_SHADER_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders/$<CONFIG>")
    set(ARPG_VERTEX_OUTPUT "${ARPG_SHADER_OUTPUT_DIRECTORY}/primitive.vert.spv")
    set(ARPG_FRAGMENT_OUTPUT "${ARPG_SHADER_OUTPUT_DIRECTORY}/primitive.frag.spv")
    set(ARPG_SHADER_SOURCE_DIRECTORY "${CMAKE_SOURCE_DIR}/assets-source/shaders/m4")

    foreach(ARPG_STAGE IN ITEMS vert frag)
        set(ARPG_SOURCE "${ARPG_SHADER_SOURCE_DIRECTORY}/primitive.${ARPG_STAGE}.glsl")
        set(ARPG_OUTPUT "${ARPG_SHADER_OUTPUT_DIRECTORY}/primitive.${ARPG_STAGE}.spv")
        add_custom_command(
            OUTPUT "${ARPG_OUTPUT}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${ARPG_SHADER_OUTPUT_DIRECTORY}"
            COMMAND
                "${ARPG_GLSLC_EXECUTABLE}"
                --target-env=vulkan1.3
                -Werror
                "$<$<CONFIG:Debug>:-g>"
                "$<$<CONFIG:Release>:-O>"
                -fshader-stage=${ARPG_STAGE}
                -o "${ARPG_OUTPUT}"
                "${ARPG_SOURCE}"
            COMMAND "${ARPG_SPIRV_VAL_EXECUTABLE}" --target-env vulkan1.3 "${ARPG_OUTPUT}"
            DEPENDS "${ARPG_SOURCE}"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
    endforeach()

    add_custom_target(arpg_m4_shaders DEPENDS "${ARPG_VERTEX_OUTPUT}" "${ARPG_FRAGMENT_OUTPUT}")
    set_property(GLOBAL PROPERTY ARPG_M4_VERTEX_SHADER_OUTPUT "${ARPG_VERTEX_OUTPUT}")
    set_property(GLOBAL PROPERTY ARPG_M4_FRAGMENT_SHADER_OUTPUT "${ARPG_FRAGMENT_OUTPUT}")
endfunction()

function(arpg_attach_m4_shaders TARGET_NAME)
    get_property(ARPG_VERTEX_OUTPUT GLOBAL PROPERTY ARPG_M4_VERTEX_SHADER_OUTPUT)
    get_property(ARPG_FRAGMENT_OUTPUT GLOBAL PROPERTY ARPG_M4_FRAGMENT_SHADER_OUTPUT)
    if(NOT ARPG_VERTEX_OUTPUT OR NOT ARPG_FRAGMENT_OUTPUT)
        message(FATAL_ERROR "arpg_add_m4_shaders must run before attaching shaders")
    endif()
    add_dependencies(${TARGET_NAME} arpg_m4_shaders)
    target_compile_definitions(
        ${TARGET_NAME}
        PRIVATE
            "ARPG_M4_VERTEX_SHADER_PATH=\"${ARPG_VERTEX_OUTPUT}\""
            "ARPG_M4_FRAGMENT_SHADER_PATH=\"${ARPG_FRAGMENT_OUTPUT}\""
    )
endfunction()
