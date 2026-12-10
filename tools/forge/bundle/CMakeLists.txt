set(bundle_directory "${PROJECT_BINARY_DIR}/phase1-bundles")
set(map_source "${PROJECT_SOURCE_DIR}/tests/collision/barrier.map.json")
set(resource_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}")
set(bundle_script "${CMAKE_CURRENT_SOURCE_DIR}/package.cmake")

add_custom_command(
    OUTPUT "${bundle_directory}/windows-client.zip" "${bundle_directory}/linux-server.zip"
    COMMAND "${CMAKE_COMMAND}"
        "-DFORGE=$<TARGET_FILE:kinetik-forge-collision>"
        "-DMAP_SOURCE=${map_source}"
        "-DCLIENT_RESOURCES=${resource_directory}"
        "-DBUNDLE_DIRECTORY=${bundle_directory}"
        -P "${bundle_script}"
    DEPENDS kinetik-forge-collision "${map_source}" "${bundle_script}"
        "${resource_directory}/triangle.kmesh"
        "${resource_directory}/triangle-albedo.ktx2"
        "${resource_directory}/triangle-albedo.vs.spv"
        "${resource_directory}/triangle-albedo.ps.spv"
    VERBATIM)
add_custom_target(kinetik-phase1-bundles
    DEPENDS "${bundle_directory}/windows-client.zip" "${bundle_directory}/linux-server.zip")
add_dependencies(kinetik-phase1-bundles kinetik-triangle-mesh kinetik-triangle-albedo kinetik-triangle-shaders)
