include(FetchContent)
FetchContent_Declare(cgltf
    URL https://codeload.github.com/jkuhlmann/cgltf/tar.gz/85cd62382dfea638278962690cf515023f33ed00
    URL_HASH SHA256=793aba47e4bbe7a1a4c5822313e0b187c07cdb0a610d1ff65dcbd0619e90a65b
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
FetchContent_MakeAvailable(cgltf)

add_executable(kinetik-forge-mesh import_triangle.cpp)
target_include_directories(kinetik-forge-mesh SYSTEM PRIVATE "${cgltf_SOURCE_DIR}")
target_link_libraries(kinetik-forge-mesh PRIVATE kinetik-core kinetik-triangle-mesh-format nlohmann_json::nlohmann_json)

if(BUILD_TESTING)
    add_executable(kinetik-triangle-mesh-check "${PROJECT_SOURCE_DIR}/tests/assets/triangle_mesh_check.cpp")
    target_link_libraries(kinetik-triangle-mesh-check PRIVATE kinetik-triangle-mesh-format)
    add_test(NAME assets.triangle-mesh COMMAND kinetik-triangle-mesh-check)
    add_test(NAME assets.forge-mesh-unicode COMMAND "${CMAKE_COMMAND}"
        "-DFORGE=$<TARGET_FILE:kinetik-forge-mesh>"
        "-DSOURCE=${PROJECT_SOURCE_DIR}/tests/assets/triangle.gltf"
        "-DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/unicode"
        -P "${PROJECT_SOURCE_DIR}/tests/assets/forge_mesh_unicode.cmake")
endif()

set(KINETIK_CLIENT_SPIKE_RESOURCES "${PROJECT_BINARY_DIR}/phase1-client" CACHE INTERNAL
    "Directory holding the Windows client resource spike output")
set(mesh_output "${KINETIK_CLIENT_SPIKE_RESOURCES}/triangle.kmesh")
set(mesh_source "${PROJECT_SOURCE_DIR}/tests/assets/triangle.gltf")
add_custom_command(
    OUTPUT "${mesh_output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}"
    COMMAND kinetik-forge-mesh "${mesh_source}" "${mesh_output}.tmp"
    COMMAND "${CMAKE_COMMAND}" -E rename "${mesh_output}.tmp" "${mesh_output}"
    DEPENDS kinetik-forge-mesh "${mesh_source}"
    VERBATIM)
add_custom_target(kinetik-triangle-mesh DEPENDS "${mesh_output}")
