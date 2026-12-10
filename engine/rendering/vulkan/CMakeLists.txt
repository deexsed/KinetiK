get_filename_component(shader_tools_directory "${Vulkan_dxc_EXECUTABLE}" DIRECTORY)
find_program(KINETIK_SPIRV_VAL spirv-val
    HINTS "${shader_tools_directory}" NO_DEFAULT_PATH REQUIRED)
execute_process(COMMAND "${Vulkan_dxc_EXECUTABLE}" --version
    OUTPUT_VARIABLE dxc_version COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${KINETIK_SPIRV_VAL}" --version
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
    set(bytecode "${shader_directory}/triangle.${stage}.spv")
    set(temporary_bytecode "${bytecode}.tmp")
    add_custom_command(
        OUTPUT "${bytecode}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_directory}"
        COMMAND Vulkan::dxc_exe -spirv -fspv-target-env=vulkan1.3 -T "${stage}_6_0"
                -E "${entry}" -Fo "${temporary_bytecode}" "${shader_source}"
        COMMAND "${KINETIK_SPIRV_VAL}" --target-env vulkan1.3 "${temporary_bytecode}"
        COMMAND "${CMAKE_COMMAND}" -E rename "${temporary_bytecode}" "${bytecode}"
        DEPENDS "${shader_source}" Vulkan::dxc_exe "${KINETIK_SPIRV_VAL}"
        VERBATIM)
    list(APPEND shader_outputs "${bytecode}")
endforeach()

add_custom_target(kinetik-triangle-shaders DEPENDS ${shader_outputs})
add_library(kinetik-vulkan STATIC triangle_renderer.cpp vulkan_validation.cpp)
target_include_directories(kinetik-vulkan PUBLIC include)
target_link_libraries(kinetik-vulkan PUBLIC Vulkan::Vulkan PRIVATE kinetik-triangle-mesh-format)
target_compile_definitions(kinetik-vulkan PRIVATE
    KINETIK_TRIANGLE_RESOURCES=u8"${shader_directory}")
add_dependencies(kinetik-vulkan kinetik-triangle-shaders kinetik-triangle-mesh)
