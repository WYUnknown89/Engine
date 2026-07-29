set(ARPG_TOOLS_SOURCES
    src/asset_compiler.cpp
    src/asset_importers.cpp
    src/asset_metadata.cpp
    src/module_info.cpp
    src/process_runner.cpp
)
set(ARPG_TOOLS_HEADERS
    include/arpg/tools/asset_compiler.hpp
    include/arpg/tools/module_info.hpp
    src/detail/asset_tool_detail.hpp
    src/detail/process_runner.hpp
)

add_library(arpg_tools STATIC ${ARPG_TOOLS_SOURCES} ${ARPG_TOOLS_HEADERS})
add_library(arpg::tools ALIAS arpg_tools)

target_include_directories(
    arpg_tools
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_include_directories(arpg_tools PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(
    arpg_tools
    PUBLIC arpg::core_engine
    PRIVATE arpg::project_options cgltf::cgltf lodepng::lodepng
)
arpg_enable_project_warnings(arpg_tools)
arpg_register_format_sources(${ARPG_TOOLS_SOURCES} ${ARPG_TOOLS_HEADERS})

add_executable(arpg_asset_tool src/asset_tool_main.cpp)
target_link_libraries(arpg_asset_tool PRIVATE arpg::tools arpg::project_options)
arpg_enable_project_warnings(arpg_asset_tool)
arpg_register_format_sources(src/asset_tool_main.cpp)

set(ARPG_COMPILED_ASSET_ROOT "${CMAKE_BINARY_DIR}/assets-compiled")
set(ARPG_TRACKED_M5_ASSET_SOURCES
    "${CMAKE_SOURCE_DIR}/assets-source/shaders/m4/primitive.vert.glsl"
    "${CMAKE_SOURCE_DIR}/assets-source/shaders/m4/primitive.vert.glsl.assetmeta"
    "${CMAKE_SOURCE_DIR}/assets-source/shaders/m4/primitive.frag.glsl"
    "${CMAKE_SOURCE_DIR}/assets-source/shaders/m4/primitive.frag.glsl.assetmeta"
)
add_custom_command(
    OUTPUT "${ARPG_COMPILED_ASSET_ROOT}/catalog.arpgcat"
    COMMAND "$<TARGET_FILE:arpg_asset_tool>" validate "${CMAKE_SOURCE_DIR}/assets-source"
    COMMAND
        "$<TARGET_FILE:arpg_asset_tool>"
        cook
        "${CMAKE_SOURCE_DIR}/assets-source"
        "${ARPG_COMPILED_ASSET_ROOT}"
    DEPENDS arpg_asset_tool ${ARPG_TRACKED_M5_ASSET_SOURCES}
    COMMENT "Validating and cooking tracked M5 assets"
    VERBATIM
)
add_custom_target(arpg_assets DEPENDS "${ARPG_COMPILED_ASSET_ROOT}/catalog.arpgcat")
