# The Windows SDK also provides DXC. Use all tools from the selected Vulkan SDK.
get_filename_component(vulkan_sdk_directory "${Vulkan_INCLUDE_DIR}" DIRECTORY)
set(shader_tools_directory "${vulkan_sdk_directory}/Bin")
find_program(shader_dxc dxc HINTS "${shader_tools_directory}" NO_DEFAULT_PATH NO_CACHE REQUIRED)
find_program(shader_spirv_val spirv-val HINTS "${shader_tools_directory}" NO_DEFAULT_PATH NO_CACHE REQUIRED)
find_program(shader_spirv_cross spirv-cross HINTS "${shader_tools_directory}" NO_DEFAULT_PATH NO_CACHE REQUIRED)
execute_process(COMMAND "${shader_dxc}" --version
    OUTPUT_VARIABLE dxc_version COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${shader_spirv_val}" --version
    OUTPUT_VARIABLE spirv_tools_version COMMAND_ERROR_IS_FATAL ANY)
if(NOT dxc_version MATCHES "1\\.9\\.0\\.5512" OR
   NOT spirv_tools_version MATCHES "v2026\\.4-0-gef96ed76")
    message(FATAL_ERROR "Phase 1 requires Windows Vulkan SDK 1.4.363.1 shader tools")
endif()

set(shader_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}")
function(kinetik_compile_scene_shader name filename stage entry)
    set(shader_source "${PROJECT_SOURCE_DIR}/shaders/${filename}")
    set(bytecode "${shader_directory}/${name}.${stage}.spv")
    set(temporary_bytecode "${bytecode}.tmp")
    set(check_layout "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/check_shader.cmake")
    set(compile_args -spirv -fspv-target-env=vulkan1.3 -T "${stage}_6_0" ${ARGN} -E "${entry}")
    # This DXC emits dependencies instead of bytecode with -MD.
    add_custom_command(
        OUTPUT "${bytecode}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_directory}"
        COMMAND "${shader_dxc}" ${compile_args} -MD -MF "${bytecode}.d" "${shader_source}"
        COMMAND "${shader_dxc}" ${compile_args} -Fo "${temporary_bytecode}" "${shader_source}"
        COMMAND "${shader_spirv_val}" --target-env vulkan1.3 "${temporary_bytecode}"
        COMMAND "${CMAKE_COMMAND}" "-DCROSS=${shader_spirv_cross}" "-DOUTPUT=${bytecode}"
                "-DPIPELINE=${name}" "-DSTAGE=${stage}" "-DENTRY=${entry}" -P "${check_layout}"
        COMMAND "${CMAKE_COMMAND}" -E rename "${temporary_bytecode}" "${bytecode}"
        DEPENDS "${shader_source}" "${shader_dxc}" "${shader_spirv_val}" "${shader_spirv_cross}" "${check_layout}"
        DEPFILE "${bytecode}.d"
        VERBATIM)
    list(APPEND shader_outputs "${bytecode}")
    set(shader_outputs "${shader_outputs}" PARENT_SCOPE)
endfunction()

kinetik_compile_scene_shader(triangle-lit triangle.hlsl vs VSMain)
kinetik_compile_scene_shader(triangle-lit triangle.hlsl ps PSMain)
kinetik_compile_scene_shader(triangle-solid triangle.hlsl vs VSSolid -DKINETIK_SOLID_MESH=1)
kinetik_compile_scene_shader(triangle-solid triangle.hlsl ps PSSolid -DKINETIK_SOLID_MESH=1)
kinetik_compile_scene_shader(debug-line debug_line.hlsl vs VSMain)
kinetik_compile_scene_shader(debug-line debug_line.hlsl ps PSMain)
kinetik_compile_scene_shader(tonemap tonemap.hlsl vs VSMain)
kinetik_compile_scene_shader(tonemap tonemap.hlsl ps PSMain)
kinetik_compile_scene_shader(shadow shadow.hlsl vs VSMain)
kinetik_compile_scene_shader(shadow-mask shadow.hlsl vs VSMask)
kinetik_compile_scene_shader(shadow-mask shadow.hlsl ps PSMask)

add_custom_target(kinetik-triangle-shaders DEPENDS ${shader_outputs})
add_library(kinetik-vulkan STATIC color_texture.cpp debug_line_pass.cpp overlay_pass.cpp render_graph.cpp shadow_pass.cpp triangle_renderer.cpp vulkan_validation.cpp)
target_include_directories(kinetik-vulkan PUBLIC include)
target_link_libraries(kinetik-vulkan PUBLIC Vulkan::Vulkan kinetik-rendering-debug-draw kinetik-rendering-surface-material
    PRIVATE kinetik-core kinetik-rendering-camera kinetik-visual-material ktx)
target_compile_definitions(kinetik-vulkan PRIVATE
    KINETIK_TRIANGLE_RESOURCES=u8"${shader_directory}")
add_dependencies(kinetik-vulkan kinetik-triangle-shaders kinetik-triangle-mesh kinetik-triangle-albedo kinetik-triangle-materials)

if(BUILD_TESTING)
    add_executable(kinetik-render-graph-tests "${PROJECT_SOURCE_DIR}/tests/rendering/render_graph.cpp")
    target_include_directories(kinetik-render-graph-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-render-graph-tests PRIVATE kinetik-vulkan)
    add_test(NAME rendering.render-graph COMMAND kinetik-render-graph-tests)

    add_executable(kinetik-texture-mip-tests "${PROJECT_SOURCE_DIR}/tests/rendering/texture_mips.cpp")
    target_link_libraries(kinetik-texture-mip-tests PRIVATE kinetik-vulkan)
    add_test(NAME rendering.texture-mips COMMAND kinetik-texture-mip-tests)
endif()
