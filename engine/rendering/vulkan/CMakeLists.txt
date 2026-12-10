# The Windows SDK also provides DXC. Use both tools from the selected Vulkan SDK.
get_filename_component(vulkan_sdk_directory "${Vulkan_INCLUDE_DIR}" DIRECTORY)
set(shader_tools_directory "${vulkan_sdk_directory}/Bin")
find_program(shader_dxc dxc HINTS "${shader_tools_directory}" NO_DEFAULT_PATH NO_CACHE REQUIRED)
find_program(shader_spirv_val spirv-val HINTS "${shader_tools_directory}" NO_DEFAULT_PATH NO_CACHE REQUIRED)
execute_process(COMMAND "${shader_dxc}" --version
    OUTPUT_VARIABLE dxc_version COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${shader_spirv_val}" --version
    OUTPUT_VARIABLE spirv_tools_version COMMAND_ERROR_IS_FATAL ANY)
if(NOT dxc_version MATCHES "1\\.9\\.0\\.5512" OR
   NOT spirv_tools_version MATCHES "v2026\\.4-0-gef96ed76")
    message(FATAL_ERROR "Phase 1 requires Windows Vulkan SDK 1.4.363.1 shader tools")
endif()

set(shader_source "${PROJECT_SOURCE_DIR}/shaders/triangle.hlsl")
set(shader_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}")
foreach(stage IN ITEMS vs ps)
    if(stage STREQUAL "vs")
        set(entry VSMain)
    else()
        set(entry PSMain)
    endif()
    set(bytecode "${shader_directory}/triangle-lit.${stage}.spv")
    set(temporary_bytecode "${bytecode}.tmp")
    add_custom_command(
        OUTPUT "${bytecode}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_directory}"
        COMMAND "${shader_dxc}" -spirv -fspv-target-env=vulkan1.3 -T "${stage}_6_0"
                -E "${entry}" -Fo "${temporary_bytecode}" "${shader_source}"
        COMMAND "${shader_spirv_val}" --target-env vulkan1.3 "${temporary_bytecode}"
        COMMAND "${CMAKE_COMMAND}" -E rename "${temporary_bytecode}" "${bytecode}"
        DEPENDS "${shader_source}" "${shader_dxc}" "${shader_spirv_val}"
        VERBATIM)
    list(APPEND shader_outputs "${bytecode}")
endforeach()

add_custom_target(kinetik-triangle-shaders DEPENDS ${shader_outputs})
add_library(kinetik-vulkan STATIC color_texture.cpp triangle_renderer.cpp vulkan_validation.cpp)
target_include_directories(kinetik-vulkan PUBLIC include)
target_link_libraries(kinetik-vulkan PUBLIC Vulkan::Vulkan
    PRIVATE kinetik-core kinetik-rendering-camera kinetik-triangle-mesh-format kinetik-visual-material ktx_read)
target_compile_definitions(kinetik-vulkan PRIVATE
    KINETIK_TRIANGLE_RESOURCES=u8"${shader_directory}")
add_dependencies(kinetik-vulkan kinetik-triangle-shaders kinetik-triangle-mesh kinetik-triangle-albedo kinetik-triangle-materials)
